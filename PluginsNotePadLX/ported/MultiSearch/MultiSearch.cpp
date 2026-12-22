// NotePadLX rewrite of Multi-Search 0.1.0.0 by NachoMarengo (C#, MIT).
//
// Several words that must match on the same line, in any order: each field "must contain", "must not contain" or
// "any of"; matching case, whole words or regular expressions; in the current document (saved or not) or in the files
// of a folder (filters such as *.log;*.txt, subfolders); the matching lines listed (the first 100,000), opened at their
// line with a double-click or Enter, copied with Ctrl+C; "count by" a regular expression with a group, each value's
// count and its first and last line.
//
// NPLX: a rewrite in Qt of upstream's LineQuery, FileSearcher, GroupCounter, SearchForm and Settings; the search on a
// worker thread, its results passed to the window in batches (as upstream); the settings in upstream's
// NppMultiSearch.ini. The window is in English (upstream's is in Spanish).

#include <QAbstractTableModel>
#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QDialog>
#include <QDir>
#include <QDirIterator>
#include <QElapsedTimer>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMutex>
#include <QPointer>
#include <QPushButton>
#include <QRadioButton>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>
#include <QTabWidget>
#include <QTableView>
#include <QTextStream>
#include <QThread>
#include <QTimer>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <atomic>
#include <memory>
#include <string>

#include "NplxPluginKit.h"

using nplx::host;

namespace
{
constexpr int kMaxShownHits = 100000;
constexpr int kMaxTextChars = 2000;

QWidget* mainWindow() { return static_cast<QWidget*>(host().data()._nppHandle); }

enum TermMode { MUST, MUST_NOT, ANY };
const char* const kModeNames[] = { "Must", "MustNot", "Any" };

struct Term
{
	QString text;
	TermMode mode = MUST;
};

// upstream LineQuery
class LineQuery
{
public:
	struct Matcher
	{
		QString literal;
		QRegularExpression regex;
		Qt::CaseSensitivity cs = Qt::CaseInsensitive;
		bool isMatch(const QString& line) const { return literal.isNull() ? regex.match(line).hasMatch() : line.contains(literal, cs); }
	};
	QList<Matcher> must, mustNot, any;
	QString error;

	LineQuery(const QList<Term>& terms, bool matchCase, bool wholeWord, bool useRegex)
	{
		for (const Term& t : terms)
		{
			if (t.text.isEmpty())
				continue;
			Matcher m;
			m.cs = matchCase ? Qt::CaseSensitive : Qt::CaseInsensitive;
			if (!useRegex && !wholeWord)
				m.literal = t.text;
			else
			{
				QString pattern = useRegex ? t.text : QRegularExpression::escape(t.text);
				if (wholeWord)
					pattern = QStringLiteral("(?<!\\w)(?:") + pattern + QStringLiteral(")(?!\\w)");
				m.regex = QRegularExpression(pattern, matchCase ? QRegularExpression::NoPatternOption : QRegularExpression::CaseInsensitiveOption);
				if (!m.regex.isValid())
				{
					error = m.regex.errorString() + QStringLiteral(": ") + t.text;
					return;
				}
				m.regex.optimize();
			}
			(t.mode == MUST ? must : t.mode == MUST_NOT ? mustNot : any) << m;
		}
	}

	bool isEmpty() const { return must.isEmpty() && any.isEmpty(); }

	bool isMatch(const QString& line) const
	{
		if (isEmpty())
			return false;
		for (const Matcher& m : must)
			if (!m.isMatch(line))
				return false;
		for (const Matcher& m : mustNot)
			if (m.isMatch(line))
				return false;
		if (!any.isEmpty())
		{
			for (const Matcher& m : any)
				if (m.isMatch(line))
					return true;
			return false;
		}
		return true;
	}
};

struct Hit
{
	QString file;
	int line = 0;
	QString text;
};

// upstream GroupCounter
struct GroupRow
{
	QString key;
	int count = 0;
	QString firstFile, lastFile;
	int firstLine = 0, lastLine = 0;
};

class GroupCounter
{
public:
	QRegularExpression regex;
	QHash<QString, GroupRow> rows;
	int linesWithoutValue = 0;

	void add(const Hit& h)
	{
		const auto m = regex.match(h.text);
		if (!m.hasMatch())
		{
			++linesWithoutValue;
			return;
		}
		const QString key = regex.captureCount() >= 1 && m.capturedStart(1) >= 0 ? m.captured(1) : m.captured(0);
		GroupRow& r = rows[key];
		if (r.count == 0)
		{
			r.key = key;
			r.firstFile = h.file;
			r.firstLine = h.line;
		}
		++r.count;
		r.lastFile = h.file;
		r.lastLine = h.line;
	}

	QList<GroupRow> sorted() const
	{
		QList<GroupRow> out = rows.values();
		std::sort(out.begin(), out.end(), [](const GroupRow& a, const GroupRow& b) {
			return a.count != b.count ? a.count > b.count : a.key.compare(b.key, Qt::CaseInsensitive) < 0;
		});
		return out;
	}
};

// upstream SearchRun: shared by the worker and the window
struct Run
{
	std::atomic<bool> cancelled{ false };
	std::atomic<bool> done{ false };
	std::atomic<int> total{ 0 };
	std::atomic<int> files{ 0 };
	bool truncated = false;
	QString error;
	QString currentFile;
	QMutex mutex;
	QList<Hit> queue;
	std::unique_ptr<GroupCounter> counter;
	qint64 elapsedMs = 0;
};

// upstream FileSearcher: a folder's files by the filters, subfolders optionally
QStringList folderFiles(const QString& folder, const QString& filters, bool recursive)
{
	QStringList patterns = filters.split(QRegularExpression(QStringLiteral("[;, ]")), Qt::SkipEmptyParts);
	if (patterns.isEmpty())
		patterns << QStringLiteral("*");
	QStringList out;
	QSet<QString> seen;
	QDirIterator it(folder, patterns, QDir::Files | QDir::Hidden | QDir::NoSymLinks, recursive ? QDirIterator::Subdirectories : QDirIterator::NoIteratorFlags);
	while (it.hasNext())
	{
		const QString f = it.next();
		if (!seen.contains(f))
		{
			seen.insert(f);
			out << f;
		}
	}
	return out;
}

void searchLines(Run& run, const LineQuery& query, const QString& path, QTextStream& in, int& queued, QSet<QString>& filesWithHits)
{
	int n = 0;
	while (!in.atEnd())
	{
		const QString line = in.readLine();
		++n;
		if ((n & 0x3FFF) == 0 && run.cancelled)
			return;
		if (!query.isMatch(line))
			continue;
		++run.total;
		if (!filesWithHits.contains(path))
		{
			filesWithHits.insert(path);
			run.files = static_cast<int>(filesWithHits.size());
		}
		Hit h{ path, n, line.size() > kMaxTextChars ? line.left(kMaxTextChars) + QStringLiteral("...") : line };
		if (run.counter)
			run.counter->add(Hit{ path, n, line });
		if (queued < kMaxShownHits)
		{
			QMutexLocker lock(&run.mutex);
			run.queue << h;
			++queued;
		}
		else
			run.truncated = true;
	}
}

// upstream SearchForm.Worker
void worker(Run* run, const LineQuery& query, const QString& folder, const QString& filters, bool recursive, const QString& docPath, const QString& docText)
{
	QElapsedTimer t;
	t.start();
	int queued = 0;
	QSet<QString> filesWithHits;
	if (folder.isEmpty())
	{
		QString text = docText;
		QTextStream in(&text, QIODevice::ReadOnly);
		searchLines(*run, query, docPath, in, queued, filesWithHits);
	}
	else
	{
		for (const QString& f : folderFiles(folder, filters, recursive))
		{
			if (run->cancelled || (run->truncated && !run->counter))
				break;
			{
				QMutexLocker lock(&run->mutex);
				run->currentFile = f;
			}
			QFile file(f);
			if (!file.open(QIODevice::ReadOnly))
				continue;
			QTextStream in(&file);
			in.setEncoding(QStringConverter::Utf8);
			searchLines(*run, query, f, in, queued, filesWithHits);
		}
	}
	run->elapsedMs = t.elapsed();
	run->done = true;
}

class ResultsModel : public QAbstractTableModel
{
public:
	QList<Hit> hits;
	int rowCount(const QModelIndex& = {}) const override { return static_cast<int>(hits.size()); }
	int columnCount(const QModelIndex& = {}) const override { return 3; }
	QVariant data(const QModelIndex& i, int role) const override
	{
		if (!i.isValid() || i.row() >= hits.size())
			return {};
		const Hit& h = hits[i.row()];
		if (role == Qt::DisplayRole)
			return i.column() == 0 ? QFileInfo(h.file).fileName() : i.column() == 1 ? QVariant(h.line) : QVariant(h.text);
		if (role == Qt::ToolTipRole)
			return h.file;
		return {};
	}
	QVariant headerData(int section, Qt::Orientation o, int role) const override
	{
		if (o == Qt::Horizontal && role == Qt::DisplayRole)
			return section == 0 ? QStringLiteral("File") : section == 1 ? QStringLiteral("Line") : QStringLiteral("Text");
		return {};
	}
	void append(const QList<Hit>& more)
	{
		if (more.isEmpty())
			return;
		beginInsertRows({}, static_cast<int>(hits.size()), static_cast<int>(hits.size() + more.size() - 1));
		hits += more;
		endInsertRows();
	}
	void clear()
	{
		beginResetModel();
		hits.clear();
		endResetModel();
	}
};

QString settingsPath() { return QString::fromStdString(host().pluginsConfigDir()) + QStringLiteral("/NppMultiSearch.ini"); }

void openAt(const QString& path, int line)
{
	if (path != QString::fromStdString(host().currentPath()))
	{
		const std::wstring w = nplx::widen(path.toStdString());
		if (!host().npp(NPPM_SWITCHTOFILE, 0, reinterpret_cast<LPARAM>(w.c_str())))
			host().npp(NPPM_DOOPEN, 0, reinterpret_cast<LPARAM>(w.c_str()));
	}
	if (path != QString::fromStdString(host().currentPath()) && QFileInfo(path).isAbsolute())
		return;
	host().sci(SCI_ENSUREVISIBLEENFORCEPOLICY, static_cast<WPARAM>(line - 1));
	host().sci(SCI_GOTOLINE, static_cast<WPARAM>(line - 1));
	const auto start = host().sci(SCI_POSITIONFROMLINE, static_cast<WPARAM>(line - 1));
	host().sci(SCI_SETSEL, static_cast<WPARAM>(start), host().sci(SCI_GETLINEENDPOSITION, static_cast<WPARAM>(line - 1)));
	host().sci(SCI_GRABFOCUS);
}

class SearchWindow : public QDialog
{
public:
	struct Row
	{
		QWidget* widget;
		QComboBox* mode;
		QLineEdit* text;
	};
	QList<Row> rows;
	QVBoxLayout* rowsLayout;
	QRadioButton *scopeDoc, *scopeFolder;
	QLineEdit *folder, *filters, *group;
	QCheckBox *recursive, *matchCase, *wholeWord, *useRegex;
	QPushButton *searchButton, *stopButton;
	QLabel* status;
	QTabWidget* tabs;
	QTableView* results;
	ResultsModel model;
	QTreeWidget* counts;
	QTimer timer;
	std::shared_ptr<Run> run;
	QThread* thread = nullptr;

	SearchWindow() : QDialog(mainWindow())
	{
		setObjectName(QStringLiteral("MultiSearch"));
		setWindowTitle(QStringLiteral("Multi-Search - several matches on the same line"));
		setModal(false);
		resize(900, 600);
		auto* layout = new QVBoxLayout(this);
		auto* scope = new QHBoxLayout;
		scope->addWidget(new QLabel(QStringLiteral("Search in:"), this));
		scopeDoc = new QRadioButton(QStringLiteral("Current document"), this);
		scopeDoc->setObjectName(QStringLiteral("scopeDoc"));
		scopeFolder = new QRadioButton(QStringLiteral("Folder"), this);
		scopeFolder->setObjectName(QStringLiteral("scopeFolder"));
		scope->addWidget(scopeDoc);
		scope->addWidget(scopeFolder);
		scope->addStretch(1);
		layout->addLayout(scope);
		auto* folderRow = new QHBoxLayout;
		folderRow->addWidget(new QLabel(QStringLiteral("Folder:"), this));
		folder = new QLineEdit(this);
		folder->setObjectName(QStringLiteral("folder"));
		auto* browse = new QPushButton(QStringLiteral("..."), this);
		browse->setMaximumWidth(34);
		filters = new QLineEdit(this);
		filters->setObjectName(QStringLiteral("filters"));
		recursive = new QCheckBox(QStringLiteral("Subfolders"), this);
		recursive->setObjectName(QStringLiteral("recursive"));
		folderRow->addWidget(folder, 3);
		folderRow->addWidget(browse);
		folderRow->addWidget(new QLabel(QStringLiteral("Filters:"), this));
		folderRow->addWidget(filters, 1);
		folderRow->addWidget(recursive);
		auto* folderBox = new QWidget(this);
		folderBox->setLayout(folderRow);
		folderRow->setContentsMargins(0, 0, 0, 0);
		layout->addWidget(folderBox);
		rowsLayout = new QVBoxLayout;
		layout->addLayout(rowsLayout);
		auto* options = new QHBoxLayout;
		matchCase = new QCheckBox(QStringLiteral("Match case"), this);
		matchCase->setObjectName(QStringLiteral("matchCase"));
		wholeWord = new QCheckBox(QStringLiteral("Whole words only"), this);
		wholeWord->setObjectName(QStringLiteral("wholeWord"));
		useRegex = new QCheckBox(QStringLiteral("Regular expression"), this);
		useRegex->setObjectName(QStringLiteral("useRegex"));
		options->addWidget(matchCase);
		options->addWidget(wholeWord);
		options->addWidget(useRegex);
		options->addStretch(1);
		layout->addLayout(options);
		auto* groupRow = new QHBoxLayout;
		groupRow->addWidget(new QLabel(QStringLiteral("Count by (regex with a group):"), this));
		group = new QLineEdit(this);
		group->setObjectName(QStringLiteral("group"));
		groupRow->addWidget(group, 1);
		layout->addLayout(groupRow);
		auto* buttons = new QHBoxLayout;
		searchButton = new QPushButton(QStringLiteral("Search"), this);
		searchButton->setObjectName(QStringLiteral("search"));
		searchButton->setDefault(true);
		stopButton = new QPushButton(QStringLiteral("Stop"), this);
		stopButton->setObjectName(QStringLiteral("stop"));
		stopButton->setEnabled(false);
		auto* addTerm = new QPushButton(QStringLiteral("+ Add field"), this);
		addTerm->setObjectName(QStringLiteral("addTerm"));
		auto* clearTerms = new QPushButton(QStringLiteral("Clear fields"), this);
		buttons->addWidget(searchButton);
		buttons->addWidget(stopButton);
		buttons->addWidget(addTerm);
		buttons->addWidget(clearTerms);
		buttons->addStretch(1);
		layout->addLayout(buttons);
		tabs = new QTabWidget(this);
		results = new QTableView(this);
		results->setObjectName(QStringLiteral("results"));
		results->setModel(&model);
		results->setSelectionBehavior(QAbstractItemView::SelectRows);
		results->setEditTriggers(QAbstractItemView::NoEditTriggers);
		results->verticalHeader()->hide();
		results->horizontalHeader()->setStretchLastSection(true);
		results->setColumnWidth(0, 200);
		results->setColumnWidth(1, 60);
		results->setWordWrap(false);
		results->installEventFilter(this);
		counts = new QTreeWidget(this);
		counts->setObjectName(QStringLiteral("counts"));
		counts->setHeaderLabels({ QStringLiteral("Value"), QStringLiteral("Count"), QStringLiteral("First"), QStringLiteral("Last") });
		counts->setRootIsDecorated(false);
		tabs->addTab(results, QStringLiteral("Results"));
		tabs->addTab(counts, QStringLiteral("Count by value"));
		layout->addWidget(tabs, 1);
		status = new QLabel(this);
		status->setObjectName(QStringLiteral("status"));
		layout->addWidget(status);

		connect(scopeFolder, &QRadioButton::toggled, folderBox, &QWidget::setVisible);
		connect(browse, &QPushButton::clicked, this, [this] {
			const QString d = QFileDialog::getExistingDirectory(this, QStringLiteral("Folder to search"), folder->text());
			if (!d.isEmpty())
				folder->setText(d);
		});
		connect(searchButton, &QPushButton::clicked, this, [this] { startSearch(); });
		connect(stopButton, &QPushButton::clicked, this, [this] { stopSearch(); });
		connect(addTerm, &QPushButton::clicked, this, [this] { addRow(QString(), MUST)->setFocus(); });
		connect(clearTerms, &QPushButton::clicked, this, [this] {
			for (Row& r : rows)
				r.text->clear();
			rows[0].text->setFocus();
		});
		connect(results, &QTableView::doubleClicked, this, [this](const QModelIndex& i) { openResult(i.row()); });
		connect(counts, &QTreeWidget::itemDoubleClicked, this, [](QTreeWidgetItem* item) {
			openAt(item->data(0, Qt::UserRole).toString(), item->data(1, Qt::UserRole).toInt());
		});
		connect(&timer, &QTimer::timeout, this, [this] { tick(); });
		load();
		folderBox->setVisible(scopeFolder->isChecked());
	}

	~SearchWindow() override { stopSearch(true); }

	QLineEdit* addRow(const QString& text, TermMode mode)
	{
		Row r;
		r.widget = new QWidget(this);
		auto* h = new QHBoxLayout(r.widget);
		h->setContentsMargins(0, 0, 0, 0);
		r.mode = new QComboBox(r.widget);
		r.mode->addItems({ QStringLiteral("Must contain"), QStringLiteral("Must not contain"), QStringLiteral("Any of") });
		r.mode->setCurrentIndex(mode);
		r.mode->setObjectName(QStringLiteral("mode%1").arg(rows.size()));
		r.text = new QLineEdit(text, r.widget);
		r.text->setObjectName(QStringLiteral("term%1").arg(rows.size()));
		auto* remove = new QPushButton(QStringLiteral("x"), r.widget);
		remove->setMaximumWidth(30);
		remove->setToolTip(QStringLiteral("Remove this field"));
		h->addWidget(r.mode);
		h->addWidget(r.text, 1);
		h->addWidget(remove);
		rowsLayout->addWidget(r.widget);
		connect(r.text, &QLineEdit::returnPressed, this, [this] { startSearch(); });
		QWidget* w = r.widget;
		connect(remove, &QPushButton::clicked, this, [this, w] {
			for (int i = 0; i < rows.size(); ++i)
				if (rows[i].widget == w)
				{
					if (rows.size() <= 1)
					{
						rows[i].text->clear();
						return; // one field always stays
					}
					rows.removeAt(i);
					w->deleteLater();
					return;
				}
		});
		rows << r;
		return r.text;
	}

	// upstream Settings.Load
	void load()
	{
		QFile f(settingsPath());
		bool inFolder = false, rec = true, mc = false, ww = false, re = false;
		QString fold, filt = QStringLiteral("*"), grp;
		QList<Term> terms;
		if (f.open(QIODevice::ReadOnly))
			for (const QString& raw : QString::fromUtf8(f.readAll()).split(QLatin1Char('\n')))
			{
				QString line = raw;
				if (line.endsWith(QLatin1Char('\r')))
					line.chop(1);
				const qsizetype eq = line.indexOf(QLatin1Char('='));
				if (eq <= 0)
					continue;
				const QString k = line.left(eq), v = line.mid(eq + 1);
				if (k == QLatin1String("scopeFolder")) inFolder = v == QLatin1String("1");
				else if (k == QLatin1String("folder")) fold = v;
				else if (k == QLatin1String("filters")) filt = v;
				else if (k == QLatin1String("recursive")) rec = v != QLatin1String("0");
				else if (k == QLatin1String("matchCase")) mc = v == QLatin1String("1");
				else if (k == QLatin1String("wholeWord")) ww = v == QLatin1String("1");
				else if (k == QLatin1String("useRegex")) re = v == QLatin1String("1");
				else if (k == QLatin1String("groupRegex")) grp = v;
				else if (k == QLatin1String("term"))
				{
					const qsizetype bar = v.indexOf(QLatin1Char('|'));
					for (int m = 0; m < 3 && bar > 0; ++m)
						if (v.left(bar) == QLatin1String(kModeNames[m]))
							terms << Term{ v.mid(bar + 1), static_cast<TermMode>(m) };
				}
			}
		if (terms.isEmpty())
			terms = { Term{ QString(), MUST }, Term{ QString(), MUST }, Term{ QString(), MUST_NOT } };
		(inFolder ? scopeFolder : scopeDoc)->setChecked(true);
		folder->setText(fold);
		filters->setText(filt.trimmed().isEmpty() ? QStringLiteral("*") : filt);
		recursive->setChecked(rec);
		matchCase->setChecked(mc);
		wholeWord->setChecked(ww);
		useRegex->setChecked(re);
		group->setText(grp);
		for (const Term& t : terms)
			addRow(t.text, t.mode);
	}

	QList<Term> terms() const
	{
		QList<Term> out;
		for (const Row& r : rows)
			out << Term{ r.text->text(), static_cast<TermMode>(r.mode->currentIndex()) };
		return out;
	}

	void save() const
	{
		QString s;
		s += QStringLiteral("scopeFolder=%1\n").arg(scopeFolder->isChecked() ? 1 : 0);
		s += QStringLiteral("folder=") + folder->text() + QLatin1Char('\n');
		s += QStringLiteral("filters=") + filters->text() + QLatin1Char('\n');
		s += QStringLiteral("recursive=%1\n").arg(recursive->isChecked() ? 1 : 0);
		s += QStringLiteral("matchCase=%1\n").arg(matchCase->isChecked() ? 1 : 0);
		s += QStringLiteral("wholeWord=%1\n").arg(wholeWord->isChecked() ? 1 : 0);
		s += QStringLiteral("useRegex=%1\n").arg(useRegex->isChecked() ? 1 : 0);
		s += QStringLiteral("groupRegex=") + group->text() + QLatin1Char('\n');
		for (const Term& t : terms())
			s += QStringLiteral("term=") + QLatin1String(kModeNames[t.mode]) + QLatin1Char('|') + t.text + QLatin1Char('\n');
		QDir().mkpath(QFileInfo(settingsPath()).absolutePath());
		QSaveFile f(settingsPath());
		if (f.open(QIODevice::WriteOnly))
		{
			f.write(s.toUtf8());
			f.commit();
		}
	}

	void showAndFocus(const QString& selected)
	{
		if (!selected.trimmed().isEmpty() && selected.size() <= 200 && !selected.contains(QLatin1Char('\n')) && !selected.contains(QLatin1Char('\r')))
			rows[0].text->setText(selected.trimmed());
		show();
		raise();
		activateWindow();
		rows[0].text->setFocus();
		rows[0].text->selectAll();
	}

	bool running() const { return run && !run->done; }

	void startSearch()
	{
		if (running())
			return;
		QList<Term> ts;
		for (Term t : terms())
		{
			t.text = t.text.trimmed();
			ts << t;
		}
		auto query = std::make_shared<LineQuery>(ts, matchCase->isChecked(), wholeWord->isChecked(), useRegex->isChecked());
		if (!query->error.isEmpty())
		{
			nplx::messageBox("Multi-Search", ("A regular expression is not valid:\n\n" + query->error).toStdString(), true);
			return;
		}
		if (query->isEmpty())
		{
			status->setText(QStringLiteral("Fill in at least one 'Must contain' or 'Any of' field."));
			return;
		}
		auto r = std::make_shared<Run>();
		if (!group->text().trimmed().isEmpty())
		{
			r->counter = std::make_unique<GroupCounter>();
			r->counter->regex = QRegularExpression(group->text(), matchCase->isChecked() ? QRegularExpression::NoPatternOption : QRegularExpression::CaseInsensitiveOption);
			if (!r->counter->regex.isValid())
			{
				nplx::messageBox("Multi-Search", ("The 'Count by' expression is not valid:\n\n" + r->counter->regex.errorString()).toStdString(), true);
				return;
			}
		}
		QString dir, docPath, docText;
		if (scopeFolder->isChecked())
		{
			if (!QFileInfo(folder->text()).isDir())
			{
				status->setText(QStringLiteral("The folder does not exist: ") + folder->text());
				return;
			}
			dir = folder->text();
		}
		else
		{
			docPath = QString::fromStdString(host().currentPath());
			docText = QString::fromStdString(host().textRange(0, static_cast<intptr_t>(host().sci(SCI_GETLENGTH))));
		}
		model.clear();
		counts->clear();
		tabs->setTabText(1, QStringLiteral("Count by value"));
		tabs->setCurrentWidget(results);
		run = r;
		searchButton->setEnabled(false);
		stopButton->setEnabled(true);
		status->setText(QStringLiteral("Searching..."));
		save();
		const QString filt = filters->text();
		const bool rec = recursive->isChecked();
		thread = QThread::create([r, query, dir, filt, rec, docPath, docText] { worker(r.get(), *query, dir, filt, rec, docPath, docText); });
		connect(thread, &QThread::finished, thread, &QObject::deleteLater);
		thread->start(QThread::LowPriority);
		timer.start(100);
	}

	void stopSearch(bool wait = false)
	{
		if (running())
			run->cancelled = true;
		if (wait && thread)
		{
			QPointer<QThread> t = thread;
			if (t)
				t->wait(5000);
		}
	}

	// upstream OnTick: the results moved to the list in batches
	void tick()
	{
		if (!run)
			return timer.stop();
		QList<Hit> batch;
		QString file;
		{
			QMutexLocker lock(&run->mutex);
			const int n = static_cast<int>(std::min<qsizetype>(run->queue.size(), 5000));
			batch = run->queue.mid(0, n);
			run->queue.remove(0, n);
			file = run->currentFile;
		}
		model.append(batch);
		if (!run->done)
		{
			status->setText(QStringLiteral("Searching...  %1 matches").arg(QLocale().toString(run->total.load()))
				+ (file.isEmpty() ? QString() : QStringLiteral("   -   ") + QFileInfo(file).fileName()));
			return;
		}
		{
			QMutexLocker lock(&run->mutex);
			if (!run->queue.isEmpty())
				return;
		}
		timer.stop();
		thread = nullptr;
		searchButton->setEnabled(true);
		stopButton->setEnabled(false);
		showCounts();
		QString end = run->error.isEmpty() ? QString() : QStringLiteral("Error: ") + run->error;
		if (end.isEmpty())
			end = (run->cancelled ? QStringLiteral("Stopped. ") : QString())
				+ QStringLiteral("%1 matches in %2 file(s)  (%3 ms)").arg(QLocale().toString(run->total.load())).arg(run->files.load()).arg(run->elapsedMs);
		if (run->truncated)
			end += QStringLiteral("  -  only the first %1 are shown").arg(QLocale().toString(kMaxShownHits));
		status->setText(end);
	}

	void showCounts()
	{
		if (!run->counter)
			return;
		const QList<GroupRow> list = run->counter->sorted();
		for (const GroupRow& r : list)
		{
			auto* item = new QTreeWidgetItem(counts, { r.key, QLocale().toString(r.count), QStringLiteral("%1(%2)").arg(QFileInfo(r.firstFile).fileName()).arg(r.firstLine),
														  QStringLiteral("%1(%2)").arg(QFileInfo(r.lastFile).fileName()).arg(r.lastLine) });
			item->setData(0, Qt::UserRole, r.firstFile);
			item->setData(1, Qt::UserRole, r.firstLine);
			item->setTextAlignment(1, Qt::AlignRight);
		}
		if (!list.isEmpty())
			tabs->setCurrentWidget(counts);
		tabs->setTabText(1, run->counter->linesWithoutValue > 0
				? QStringLiteral("Count by value (%1)  -  %2 line(s) without a value").arg(list.size()).arg(run->counter->linesWithoutValue)
				: QStringLiteral("Count by value (%1)").arg(list.size()));
	}

	void openResult(int row)
	{
		if (row >= 0 && row < model.hits.size())
			openAt(model.hits[row].file, model.hits[row].line);
	}

	void copyResults()
	{
		QString s;
		const QModelIndexList sel = results->selectionModel()->selectedRows();
		for (const QModelIndex& i : sel)
		{
			const Hit& h = model.hits[i.row()];
			s += QStringLiteral("%1(%2): %3\n").arg(h.file).arg(h.line).arg(h.text);
		}
		if (s.isEmpty())
			return;
		QApplication::clipboard()->setText(s);
		status->setText(QStringLiteral("Copied to the clipboard."));
	}

protected:
	bool eventFilter(QObject* o, QEvent* e) override
	{
		if (o == results && e->type() == QEvent::KeyPress)
		{
			auto* k = static_cast<QKeyEvent*>(e);
			if (k->key() == Qt::Key_Return || k->key() == Qt::Key_Enter)
			{
				openResult(results->currentIndex().row());
				return true;
			}
			if (k->matches(QKeySequence::Copy))
			{
				copyResults();
				return true;
			}
		}
		return QDialog::eventFilter(o, e);
	}

	void keyPressEvent(QKeyEvent* e) override
	{
		if (e->key() == Qt::Key_Escape)
		{
			if (running())
				stopSearch();
			else
				hide();
			return;
		}
		QDialog::keyPressEvent(e);
	}

	// upstream: closing only hides the window (its fields and results kept)
	void closeEvent(QCloseEvent* e) override
	{
		save();
		QDialog::closeEvent(e);
	}
};

QPointer<SearchWindow> g_window;

void showSearch()
{
	const QString selected = QString::fromStdString(host().selectedText());
	if (!g_window)
		g_window = new SearchWindow;
	g_window->showAndFocus(selected);
}

void about()
{
	nplx::showAbout(NPLX_PORT_INFO, "By NachoMarengo. MIT License.\nSeveral words that match on the same line (must contain / must not contain / any of), in the current document or in a folder of log files.");
}

FuncItem g_funcs[2];
ShortcutKey g_key{ true, true, false, 'M' }; // Ctrl+Alt+M

FuncItem* menuItems()
{
	nplx::setItemName(g_funcs[0], "Search with several fields...");
	g_funcs[0]._pFunc = showSearch;
	g_funcs[0]._pShKey = &g_key;
	nplx::setItemName(g_funcs[1], "About...");
	g_funcs[1]._pFunc = about;
	return g_funcs;
}

void onNotify(SCNotification* n)
{
	if (n->nmhdr.hwndFrom == host().data()._nppHandle && n->nmhdr.code == NPPN_SHUTDOWN && g_window)
		g_window->stopSearch(true);
}

LRESULT onMessage(UINT, WPARAM, LPARAM) { return TRUE; }
} // namespace

NPLX_PLUGIN_ENTRY_POINTS("Multi-Search", menuItems(), 2, onNotify, onMessage)
