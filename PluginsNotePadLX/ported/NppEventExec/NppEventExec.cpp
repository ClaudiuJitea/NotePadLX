// NppEventExec (https://github.com/MIvanchev/NppEventExec), Copyright (C) 2016-2017 Mihail Ivanchev.
// GNU General Public License, Version 3 (LICENSE). Toolbar icons: modified icons from the set "16x16 free
// application icons" by Aha-Soft, Creative Commons Attribution 3.0 United States (CC BY 3.0 US).
//
// NPLX: NppEventExec 0.9.0, rewritten in C++/Qt for NotePadLX (Linux) from upstream's C sources, with its menu
// (Edit rules..., Execution queue..., About...), its rules file (<plugins config dir>/NppEventExec_rules.csv: the
// header row, then Event,Enabled?,Name,Regex,Command,Background? per rule; UTF-8, CRLF, the text fields quoted, the
// booleans written yes/no and read as 0/1/off/on/no/yes/false/true), its validation and its queue: on an event, every
// enabled rule of that event whose regular expression matches the whole path of the document is queued; the head of
// the queue is sent to NppExec (NPEM_NPPEXEC through NPPM_MSGTOPLUGIN, to NppExec.so) with the arguments
// "<buffer ID>" "<path>" ($(ARGV[1]) and $(ARGV[2])), and NppExec's state is polled every 100 ms until it is ready
// again. A foreground rule opens the modal queue dialog, which closes when no foreground rule is left.
// NPLX: the regular expressions are QRegularExpression (PCRE2) where upstream had boost::wregex (Perl syntax); they
// match case-sensitively, as upstream's, which on Windows matched case-insensitive paths.
// NPLX: the rules file is written with QSaveFile (a temporary file renamed over it) where upstream wrote a file in the
// temp folder and copied it over the rules file. Lines ending in LF alone are read too.
// NPLX: the queue dialog has no "<< Basic" button (upstream's was always disabled). A rules file that cannot be read
// makes the menu commands show the error (upstream greyed them out).

#include <QAbstractItemView>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QFile>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QIcon>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPointer>
#include <QPushButton>
#include <QRegularExpression>
#include <QSaveFile>
#include <QTimer>
#include <QToolButton>
#include <QTreeWidget>
#include <QUrl>
#include <QVBoxLayout>

#include <dlfcn.h>

#include <algorithm>
#include <deque>
#include <functional>
#include <string>

#include "NplxPluginKit.h"
#include "NplxIcons.h"

namespace
{
	const char* const kPluginName = "NppEventExec";
	const QString kDlgTitle = QStringLiteral("NppEventExec");

	// ---- NppExec's plugin messages (nppexec_msgs.h)
	constexpr long NPEM_GETVERDWORD = 0x0201;
	constexpr long NPEM_GETSTATE = 0x0301;
	constexpr long NPEM_NPPEXEC = 0x0102;
	constexpr DWORD NPE_STATEREADY = 0x01;
	constexpr DWORD NPE_NPPEXEC_OK = NPE_STATEREADY;
	struct NpeNppExecParam
	{
		const wchar_t* szScriptName;
		const wchar_t* szScriptArguments;
		DWORD dwResult;
	};

	LRESULT sendNppExecMsg(long msg, void* info)
	{
		static const wchar_t srcModule[] = L"NppEventExec.so";
		static const wchar_t destModule[] = L"NppExec.so";
		CommunicationInfo ci { msg, srcModule, info };
		return nplx::host().npp(NPPM_MSGTOPLUGIN, reinterpret_cast<WPARAM>(destModule), reinterpret_cast<LPARAM>(&ci));
	}

	// ---- the events (event_map.c)
	struct EventEntry
	{
		unsigned int code;
		const char* name;
	};
#define NPLX_EVENT(c) { NPPN_##c, "NPPN_" #c }
	const EventEntry kEvents[] = {
		NPLX_EVENT(READY), NPLX_EVENT(FILEBEFORECLOSE), NPLX_EVENT(FILECLOSED), NPLX_EVENT(FILEBEFOREOPEN),
		NPLX_EVENT(FILEOPENED), NPLX_EVENT(FILEBEFORESAVE), NPLX_EVENT(FILESAVED), NPLX_EVENT(FILEBEFORELOAD),
		NPLX_EVENT(FILELOADFAILED), NPLX_EVENT(FILEBEFOREDELETE), NPLX_EVENT(FILEDELETEFAILED), NPLX_EVENT(FILEDELETED),
		NPLX_EVENT(FILEBEFORERENAME), NPLX_EVENT(FILERENAMECANCEL), NPLX_EVENT(FILERENAMED), NPLX_EVENT(BEFORESHUTDOWN),
		NPLX_EVENT(CANCELSHUTDOWN), NPLX_EVENT(SHUTDOWN), NPLX_EVENT(BUFFERACTIVATED), NPLX_EVENT(LANGCHANGED),
		NPLX_EVENT(WORDSTYLESUPDATED), NPLX_EVENT(SHORTCUTREMAPPED), NPLX_EVENT(READONLYCHANGED),
		NPLX_EVENT(DOCORDERCHANGED), NPLX_EVENT(SNAPSHOTDIRTYFILELOADED),
	};
#undef NPLX_EVENT

	const EventEntry* eventByCode(unsigned int code)
	{
		for (const EventEntry& e : kEvents)
			if (e.code == code)
				return &e;
		return nullptr;
	}

	QString eventName(unsigned int code)
	{
		const EventEntry* e = eventByCode(code);
		return e ? QString::fromLatin1(e->name) : QString();
	}

	// ---- the rules (rule.c)
	struct Rule
	{
		unsigned int event = NPPN_FILEBEFORESAVE;
		bool enabled = false;
		QString name;
		QString regex;
		QString cmd;
		bool background = false;
	};
	using Rules = QList<Rule>;

	Rules g_rules;
	bool g_rulesRead = false;
	bool g_initFailed = false;
	bool g_nppExecLoaded = false;

	QString rulesPath() { return QString::fromStdString(nplx::host().pluginsConfigDir()) + QStringLiteral("/NppEventExec_rules.csv"); }

	bool isSpace(QChar c) { return c == u' ' || c == u'\t' || c == u'\r' || c == u'\n'; }

	QString trimmed(const QString& s)
	{
		qsizetype b = 0, e = s.size();
		while (b < e && isSpace(s[b]))
			++b;
		while (e > b && isSpace(s[e - 1]))
			--e;
		return s.mid(b, e - b);
	}

	// edit_dlg.c's validators: an empty string when the value is valid
	QString validateName(const QString& v)
	{
		if (v.isEmpty())
			return QStringLiteral("The value cannot be empty.");
		if (isSpace(v.front()))
			return QStringLiteral("The value cannot begin with spaces.");
		if (isSpace(v.back()))
			return QStringLiteral("The value cannot end with spaces.");
		return {};
	}

	QString validateRegex(const QString& v)
	{
		return QRegularExpression(v).isValid() ? QString() : QStringLiteral("The value is not a valid regular expression.");
	}

	QString validateCmd(const QString& v)
	{
		if (v.isEmpty())
			return QStringLiteral("The value cannot be empty.");
		if (isSpace(v.front()))
			return QStringLiteral("The value cannot begin with spaces.");
		return {}; // trailing spaces are accepted by NppExec
	}

	bool isRegexMatch(const QString& pattern, const QString& path)
	{
		const QRegularExpression re(QRegularExpression::anchoredPattern(pattern));
		return re.isValid() && re.match(path).hasMatch();
	}

	// the CSV records of text (csv.c): quoted or unquoted fields, "" in a quoted one
	bool parseCsv(const QString& text, int fieldCnt, QList<QStringList>& records)
	{
		const qsizetype n = text.size();
		qsizetype i = 0;
		while (i < n)
		{
			// blank lines at the end
			qsizetype j = i;
			while (j < n && (text[j] == u'\r' || text[j] == u'\n'))
				++j;
			if (j == n)
				break;
			QStringList rec;
			for (int f = 0; f < fieldCnt; ++f)
			{
				QString v;
				if (i < n && text[i] == u'"')
				{
					++i;
					for (;;)
					{
						if (i >= n)
							return false; // an unterminated quoted value
						if (text[i] == u'"')
						{
							if (i + 1 < n && text[i + 1] == u'"')
							{
								v += u'"';
								i += 2;
								continue;
							}
							++i;
							break;
						}
						v += text[i++];
					}
				}
				else
				{
					while (i < n && text[i] != u',' && text[i] != u'\r' && text[i] != u'\n')
					{
						if (text[i] == u'"')
							return false;
						v += text[i++];
					}
				}
				rec << v;
				if (f < fieldCnt - 1)
				{
					if (i >= n || text[i] != u',')
						return false; // too few fields
					++i;
				}
				else if (i < n)
				{
					if (text[i] == u'\r')
						++i;
					if (i < n && text[i] == u'\n')
						++i;
					else if (i < n)
						return false; // too many fields or garbage after a quoted value
				}
			}
			records << rec;
		}
		return true;
	}

	int parseBool(const QString& raw)
	{
		const QString v = trimmed(raw).toLower();
		if (v == u"0" || v == u"off" || v == u"no" || v == u"false")
			return 0;
		if (v == u"1" || v == u"on" || v == u"yes" || v == u"true")
			return 1;
		return -1;
	}

	bool readRules(Rules& out)
	{
		out.clear();
		QFile f(rulesPath());
		if (!f.exists())
			return true;
		if (!f.open(QIODevice::ReadOnly))
			return false;
		QList<QStringList> records;
		if (!parseCsv(QString::fromUtf8(f.readAll()), 6, records))
			return false;
		for (qsizetype r = 1; r < records.size(); ++r) // the header row is skipped
		{
			const QStringList& rec = records[r];
			Rule rule;
			const EventEntry* ev = nullptr;
			const QString evName = trimmed(rec[0]);
			for (const EventEntry& e : kEvents)
				if (evName.compare(QLatin1String(e.name), Qt::CaseInsensitive) == 0)
					ev = &e;
			const int enabled = parseBool(rec[1]);
			const int background = parseBool(rec[5]);
			if (!ev || enabled < 0 || background < 0)
				return false;
			rule.event = ev->code;
			rule.enabled = enabled != 0;
			rule.name = rec[2];
			rule.regex = rec[3];
			rule.cmd = rec[4];
			rule.background = background != 0;
			if (!validateName(rule.name).isEmpty() || !validateRegex(rule.regex).isEmpty() || !validateCmd(rule.cmd).isEmpty())
				return false;
			out << rule;
		}
		return true;
	}

	QByteArray quoted(const QString& s)
	{
		QString q = s;
		q.replace(QLatin1String("\""), QLatin1String("\"\""));
		return '"' + q.toUtf8() + '"';
	}

	bool writeRules(const Rules& rules)
	{
		QSaveFile f(rulesPath());
		if (!f.open(QIODevice::WriteOnly))
			return false;
		QByteArray out;
		const char* const headers[] = { "Event", "Enabled?", "Name", "Regex", "Command", "Background?" };
		for (int i = 0; i < 6; ++i)
			out += quoted(QString::fromLatin1(headers[i])) + (i < 5 ? "," : "\r\n");
		for (const Rule& r : rules)
		{
			out += eventName(r.event).toLatin1() + ',';
			out += QByteArray(r.enabled ? "yes" : "no") + ',';
			out += quoted(r.name) + ',' + quoted(r.regex) + ',' + quoted(r.cmd) + ',';
			out += QByteArray(r.background ? "yes" : "no") + "\r\n";
		}
		f.write(out);
		return f.commit();
	}

	QWidget* mainWindow() { return static_cast<QWidget*>(nplx::host().data()._nppHandle); }

	void errorBox(QWidget* parent, const QString& text)
	{
		QMessageBox box(QMessageBox::Critical, kDlgTitle + QStringLiteral(": Error"), text, QMessageBox::Ok, parent);
		box.setObjectName(QStringLiteral("NppEventExecError"));
		box.exec();
	}

	// ---- the execution queue (exec.c)
	enum class ExecState { Queued, Waiting, Executing };
	struct Exec
	{
		Rule rule;
		QString path;
		std::wstring cmd;
		std::wstring args;
		ExecState state = ExecState::Queued;
	};
	std::deque<Exec> g_queue;
	int g_foregroundCnt = 0;
	QPointer<QTimer> g_timer;

	enum class QueueReason { PluginMenu, ForegroundRule, SavingChanges, NppClosing };
	class QueueDialog;
	QueueDialog* g_queueDlg = nullptr;

	void queueChanged();

	void stopQueue()
	{
		if (g_timer)
			g_timer->stop();
	}

	void updateQueue()
	{
		if (g_queue.empty())
		{
			stopQueue();
			return;
		}
		if (g_queue.front().state == ExecState::Executing)
		{
			DWORD state = 0;
			sendNppExecMsg(NPEM_GETSTATE, &state);
			if (state != NPE_STATEREADY)
				return;
			g_foregroundCnt -= g_queue.front().rule.background ? 0 : 1;
			g_queue.pop_front();
			if (g_queue.empty())
			{
				stopQueue();
				queueChanged();
				return;
			}
		}
		Exec& head = g_queue.front();
		NpeNppExecParam npep { head.cmd.c_str(), head.args.c_str(), 0 };
		sendNppExecMsg(NPEM_NPPEXEC, &npep);
		head.state = npep.dwResult == NPE_NPPEXEC_OK ? ExecState::Executing : ExecState::Waiting;
		queueChanged();
	}

	void startQueue()
	{
		if (!g_timer)
		{
			g_timer = new QTimer(qApp);
			g_timer->setInterval(100);
			QObject::connect(g_timer, &QTimer::timeout, [] { updateQueue(); });
		}
		g_timer->start();
	}

	// removes the queued items at the given positions; the head is kept while NppExec executes it
	void abortExecs(QList<int> positions)
	{
		std::sort(positions.begin(), positions.end(), std::greater<int>());
		for (int pos : positions)
		{
			if (pos < 0 || pos >= int(g_queue.size()) || (pos == 0 && g_queue.front().state == ExecState::Executing))
				continue;
			g_foregroundCnt -= g_queue[size_t(pos)].rule.background ? 0 : 1;
			g_queue.erase(g_queue.begin() + pos);
		}
		if (g_queue.empty())
			stopQueue();
	}

	class QueueDialog : public QDialog
	{
	public:
		QueueDialog(QWidget* parent, QueueReason reason) : QDialog(parent), _reason(reason)
		{
			setObjectName(QStringLiteral("NppEventExecQueue"));
			setWindowTitle(kDlgTitle);
			_list = new QTreeWidget(this);
			_list->setObjectName(QStringLiteral("queue"));
			_list->setRootIsDecorated(false);
			_list->setSelectionMode(QAbstractItemView::ExtendedSelection);
			_list->setHeaderLabels({ QStringLiteral("#"), QStringLiteral("Rule"), QStringLiteral("State"),
									 QStringLiteral("Path"), QStringLiteral("Background?") });
			_list->header()->setSectionsClickable(false);
			_abort = new QPushButton(QStringLiteral("&Abort"), this);
			_abort->setObjectName(QStringLiteral("abort"));
			_close = new QPushButton(QStringLiteral("&Close"), this);
			_close->setObjectName(QStringLiteral("close"));
			_abort->setAutoDefault(false);
			_close->setAutoDefault(false);
			auto* buttons = new QHBoxLayout;
			buttons->addWidget(_abort);
			buttons->addStretch();
			auto* closeRow = new QHBoxLayout;
			closeRow->addStretch();
			closeRow->addWidget(_close);
			closeRow->addStretch();
			auto* lay = new QVBoxLayout(this);
			lay->addWidget(_list);
			lay->addLayout(buttons);
			lay->addLayout(closeRow);
			resize(560, 300);
			connect(_abort, &QPushButton::clicked, this, [this] { onAbort(); });
			connect(_close, &QPushButton::clicked, this, [this] { reject(); });
			connect(_list, &QTreeWidget::itemSelectionChanged, this, [this] { updateAbortBtn(); });

			// a foreground rule alone in the queue goes to NppExec at once
			if (_reason == QueueReason::ForegroundRule && g_queue.size() == 1)
				updateQueue();
			switch (_reason)
			{
				case QueueReason::PluginMenu:
					_closing = false;
					break;
				case QueueReason::SavingChanges:
					_closing = true;
					_close->setText(QStringLiteral("Cancel"));
					break;
				case QueueReason::ForegroundRule:
				case QueueReason::NppClosing:
					deferClosing();
					break;
			}
			refresh();
			g_queueDlg = this;
		}

		~QueueDialog() override
		{
			if (g_queueDlg == this)
				g_queueDlg = nullptr;
		}

		bool canceled() const { return _canceled; }

		// the queue changed: shows it, and closes when the dialog waited for that
		void onQueueChanged()
		{
			if (_closing && tryClose())
				return;
			refresh();
		}

		// at exec(): the queue may have emptied before the dialog was shown
		bool closeIfDone() { return _closing && tryClose(); }

		void reject() override
		{
			if (_reason == QueueReason::SavingChanges)
			{
				if (QMessageBox::question(this, QStringLiteral("Cancel"),
										  QStringLiteral("Are you sure you want to cancel saving the changes to the rule list?"))
					== QMessageBox::Yes)
				{
					_canceled = true;
					if (!tryClose())
					{
						deferClosing();
						setWindowTitle(windowTitle() + QStringLiteral(" (canceled)"));
					}
				}
			}
			else if (!tryClose())
			{
				deferClosing();
				setWindowTitle(windowTitle() + QStringLiteral(" (closing)"));
			}
		}

	private:
		bool tryClose()
		{
			bool close = false;
			switch (_reason)
			{
				case QueueReason::SavingChanges:
					close = (_canceled && !g_foregroundCnt) || g_queue.empty();
					break;
				case QueueReason::NppClosing:
					close = g_queue.empty();
					break;
				default:
					close = !g_foregroundCnt;
					break;
			}
			if (close)
				QDialog::reject();
			return close;
		}

		void deferClosing()
		{
			_closing = true;
			_close->setEnabled(false);
		}

		void refresh()
		{
			QList<int> selected;
			for (QTreeWidgetItem* it : _list->selectedItems())
				selected << _list->indexOfTopLevelItem(it);
			_list->clear();
			int pos = 0;
			for (const Exec& e : g_queue)
			{
				const char* state = e.state == ExecState::Queued ? "Queued" : e.state == ExecState::Waiting ? "Waiting" : "Executing";
				auto* it = new QTreeWidgetItem(_list, { QString::number(++pos), e.rule.name, QString::fromLatin1(state), e.path,
														QString::fromLatin1(e.rule.background ? "yes" : "no") });
				if (selected.contains(pos - 1))
					it->setSelected(true);
			}
			updateAbortBtn();
		}

		void updateAbortBtn()
		{
			bool enabled = false;
			for (QTreeWidgetItem* it : _list->selectedItems())
			{
				const int pos = _list->indexOfTopLevelItem(it);
				if (pos > 0 || (pos == 0 && !g_queue.empty() && g_queue.front().state != ExecState::Executing))
					enabled = true;
			}
			_abort->setEnabled(enabled);
		}

		void onAbort()
		{
			QList<int> positions;
			for (QTreeWidgetItem* it : _list->selectedItems())
				positions << _list->indexOfTopLevelItem(it);
			const bool headAborted = positions.contains(0);
			abortExecs(positions);
			_list->clearSelection();
			if (_closing && tryClose())
				return;
			if (headAborted && !g_queue.empty())
				updateQueue();
			refresh();
		}

		QueueReason _reason;
		QTreeWidget* _list;
		QPushButton* _abort;
		QPushButton* _close;
		bool _closing = false;
		bool _canceled = false;
	};

	void queueChanged()
	{
		if (g_queueDlg)
			g_queueDlg->onQueueChanged();
	}

	// the modal queue dialog; false if saving was canceled there
	bool openQueueDlg(QWidget* parent, QueueReason reason)
	{
		QueueDialog dlg(parent, reason);
		if (!dlg.closeIfDone())
			dlg.exec();
		return !dlg.canceled();
	}

	void execRule(UINT_PTR bufId, const QString& path, const Rule& rule)
	{
		Exec e;
		e.rule = rule;
		e.path = path;
		e.cmd = rule.cmd.toStdWString();
		e.args = QStringLiteral("\"%1\" \"%2\"").arg(QString::number(quint64(bufId)), path).toStdWString();
		const bool wasEmpty = g_queue.empty();
		g_queue.push_back(std::move(e));
		g_foregroundCnt += rule.background ? 0 : 1;
		if (wasEmpty)
		{
			startQueue();
			// a background rule goes to NppExec at once; a foreground one when its dialog opens
			if (rule.background)
				updateQueue();
		}
		if (g_queueDlg)
			queueChanged();
		else if (!rule.background)
			openQueueDlg(mainWindow(), QueueReason::ForegroundRule);
	}

	void execRules(UINT_PTR bufId, unsigned int code)
	{
		const QString path = QString::fromStdString(nplx::host().pathOfBuffer(bufId));
		const Rules rules = g_rules; // a foreground rule's dialog may save new rules meanwhile
		for (const Rule& rule : rules)
			if (rule.event == code && rule.enabled && isRegexMatch(rule.regex, path))
				execRule(bufId, path, rule);
	}

	// ---- the rule editing dialog (edit_dlg.c)
	class EditDialog : public QDialog
	{
	public:
		EditDialog(QWidget* parent, Rule& rule) : QDialog(parent), _rule(rule)
		{
			setObjectName(QStringLiteral("NppEventExecEdit"));
			setWindowTitle(QStringLiteral("Edit rule"));
			auto* form = new QFormLayout;
			_name = addLine(form, QStringLiteral("Name: *"), QStringLiteral("name"), rule.name, _nameError);
			_event = new QComboBox(this);
			_event->setObjectName(QStringLiteral("event"));
			for (const EventEntry& e : kEvents)
				_event->addItem(QString::fromLatin1(e.name), e.code);
			_event->setCurrentIndex(std::max(0, _event->findData(rule.event)));
			form->addRow(QStringLiteral("Event:"), _event);
			_regex = addLine(form, QStringLiteral("Regex:"), QStringLiteral("regex"), rule.regex, _regexError);
			_cmd = addLine(form, QStringLiteral("NppExec command: *"), QStringLiteral("command"), rule.cmd, _cmdError);
			_enabled = new QCheckBox(QStringLiteral("Enabled?"), this);
			_enabled->setObjectName(QStringLiteral("enabled"));
			_enabled->setChecked(rule.enabled);
			_foreground = new QCheckBox(QStringLiteral("Run in the foreground (block UI)?"), this);
			_foreground->setObjectName(QStringLiteral("foreground"));
			_foreground->setChecked(!rule.background);
			auto* apply = new QPushButton(QStringLiteral("&Apply"), this);
			apply->setObjectName(QStringLiteral("apply"));
			apply->setDefault(true);
			auto* cancel = new QPushButton(QStringLiteral("&Cancel"), this);
			cancel->setObjectName(QStringLiteral("cancel"));
			auto* buttons = new QHBoxLayout;
			buttons->addStretch();
			buttons->addWidget(apply);
			buttons->addWidget(cancel);
			buttons->addStretch();
			auto* lay = new QVBoxLayout(this);
			lay->addLayout(form);
			lay->addWidget(_enabled);
			lay->addWidget(_foreground);
			lay->addStretch();
			lay->addLayout(buttons);
			resize(520, height());
			connect(_event, &QComboBox::currentIndexChanged, this, [this] { _applied = false; });
			connect(_enabled, &QCheckBox::toggled, this, [this] { _applied = false; });
			connect(_foreground, &QCheckBox::toggled, this, [this] { _applied = false; });
			connect(apply, &QPushButton::clicked, this, [this] {
				if (validateAndApply())
					accept();
			});
			connect(cancel, &QPushButton::clicked, this, [this] { reject(); });
		}

		void reject() override
		{
			if (_applied)
			{
				QDialog::reject();
				return;
			}
			if (hasErrors())
			{
				if (QMessageBox::question(this, QStringLiteral("Rule modified"),
										  QStringLiteral("The changes contain errors; Click OK to leave the rule unchanged and close or click Cancel to fix the errors."),
										  QMessageBox::Ok | QMessageBox::Cancel)
					== QMessageBox::Ok)
					QDialog::reject();
				return;
			}
			switch (QMessageBox::question(this, QStringLiteral("Rule modified"),
										  QStringLiteral("Do you wish to apply the changes before closing?"),
										  QMessageBox::Yes | QMessageBox::No | QMessageBox::Cancel))
			{
				case QMessageBox::Yes:
					if (validateAndApply())
						accept();
					break;
				case QMessageBox::No:
					QDialog::reject();
					break;
				default:
					break;
			}
		}

	private:
		QLineEdit* addLine(QFormLayout* form, const QString& label, const QString& name, const QString& value, QLabel*& error)
		{
			auto* edit = new QLineEdit(value, this);
			edit->setObjectName(name);
			error = new QLabel(this);
			error->setObjectName(name + QStringLiteral("Error"));
			error->hide();
			auto* box = new QVBoxLayout;
			box->setContentsMargins(0, 0, 0, 0);
			box->setSpacing(1);
			box->addWidget(edit);
			box->addWidget(error);
			form->addRow(label, box);
			connect(edit, &QLineEdit::textEdited, this, [this, error] {
				_applied = false;
				error->clear();
				error->hide();
			});
			return edit;
		}

		bool hasErrors() const
		{
			return !validateName(_name->text()).isEmpty() || !validateRegex(_regex->text()).isEmpty() || !validateCmd(_cmd->text()).isEmpty();
		}

		static bool check(QLineEdit* edit, QLabel* error, const QString& msg)
		{
			if (msg.isEmpty())
				return true;
			error->setText(QStringLiteral("^ ") + msg);
			error->show();
			edit->setFocus();
			return false;
		}

		bool validateAndApply()
		{
			const bool cmdOk = check(_cmd, _cmdError, validateCmd(_cmd->text()));
			const bool regexOk = check(_regex, _regexError, validateRegex(_regex->text()));
			const bool nameOk = check(_name, _nameError, validateName(_name->text()));
			if (!(nameOk && regexOk && cmdOk))
				return false;
			_rule.name = _name->text();
			_rule.event = _event->currentData().toUInt();
			_rule.regex = _regex->text();
			_rule.cmd = _cmd->text();
			_rule.enabled = _enabled->isChecked();
			_rule.background = !_foreground->isChecked();
			_applied = true;
			return true;
		}

		Rule& _rule;
		QLineEdit* _name;
		QLineEdit* _regex;
		QLineEdit* _cmd;
		QLabel* _nameError = nullptr;
		QLabel* _regexError = nullptr;
		QLabel* _cmdError = nullptr;
		QComboBox* _event;
		QCheckBox* _enabled;
		QCheckBox* _foreground;
		bool _applied = true;
	};

	// ---- the rules dialog (rules_dlg.c)
	std::string pluginDir()
	{
		Dl_info i {};
		dladdr(reinterpret_cast<void*>(&pluginDir), &i);
		std::string p = i.dli_fname ? i.dli_fname : "";
		return p.substr(0, p.find_last_of('/'));
	}

	QIcon toolbarIcon(const char* name)
	{
		const QLatin1String n(name);
		return nplx::icon(n == QLatin1String("add") ? QStringLiteral("plus") : n == QLatin1String("remove") ? QStringLiteral("trash")
			: n == QLatin1String("moveup") ? QStringLiteral("arrow_up") : n == QLatin1String("movedown") ? QStringLiteral("arrow_down") : QString(n));
	}

	class RulesDialog : public QDialog
	{
	public:
		explicit RulesDialog(QWidget* parent) : QDialog(parent), _rules(g_rules)
		{
			setObjectName(QStringLiteral("NppEventExecRules"));
			auto* toolbar = new QHBoxLayout;
			toolbar->setSpacing(2);
			_moveUp = addTool(toolbar, "moveUp", "moveup", "Move the selected rule one position up");
			_moveDown = addTool(toolbar, "moveDown", "movedown", "Move the selected rule one position down");
			_add = addTool(toolbar, "add", "add", "Add a new rule");
			_copy = addTool(toolbar, "copy", "copy", "Copy the selected rule");
			_remove = addTool(toolbar, "remove", "remove", "Remove the selected rule");
			_edit = addTool(toolbar, "edit", "edit", "Edit the selected rule");
			toolbar->addStretch();
			_list = new QTreeWidget(this);
			_list->setObjectName(QStringLiteral("rules"));
			_list->setRootIsDecorated(false);
			_list->setSelectionMode(QAbstractItemView::ExtendedSelection);
			_list->setHeaderLabels({ QStringLiteral("Enabled?"), QStringLiteral("Name"), QStringLiteral("Event"),
									 QStringLiteral("Regex"), QStringLiteral("Command"), QStringLiteral("Background?") });
			_list->header()->setSectionsClickable(false);
			_list->installEventFilter(this);
			_save = new QPushButton(QStringLiteral("&Save"), this);
			_save->setObjectName(QStringLiteral("save"));
			_reset = new QPushButton(QStringLiteral("&Reset"), this);
			_reset->setObjectName(QStringLiteral("reset"));
			auto* close = new QPushButton(QStringLiteral("&Close"), this);
			close->setObjectName(QStringLiteral("close"));
			for (QPushButton* b : { _save, _reset, close })
				b->setAutoDefault(false);
			auto* buttons = new QHBoxLayout;
			buttons->addWidget(_save);
			buttons->addWidget(_reset);
			buttons->addStretch();
			auto* closeRow = new QHBoxLayout;
			closeRow->addStretch();
			closeRow->addWidget(close);
			closeRow->addStretch();
			auto* lay = new QVBoxLayout(this);
			lay->addLayout(toolbar);
			lay->addWidget(_list);
			lay->addLayout(buttons);
			lay->addLayout(closeRow);
			resize(720, 340);

			connect(_moveUp, &QToolButton::clicked, this, [this] { move(-1); });
			connect(_moveDown, &QToolButton::clicked, this, [this] { move(1); });
			connect(_add, &QToolButton::clicked, this, [this] { onAdd(); });
			connect(_copy, &QToolButton::clicked, this, [this] { onCopy(); });
			connect(_remove, &QToolButton::clicked, this, [this] { onRemove(); });
			connect(_edit, &QToolButton::clicked, this, [this] { onEdit(); });
			connect(_list, &QTreeWidget::itemDoubleClicked, this, [this] { onEdit(); });
			connect(_list, &QTreeWidget::itemSelectionChanged, this, [this] { updateTools(); });
			connect(_save, &QPushButton::clicked, this, [this] {
				if (saveRules())
					setModified(false);
			});
			connect(_reset, &QPushButton::clicked, this, [this] {
				if (nplx::askYesNo("Reset", "Are you sure you want to revert all changes to the rules?"))
				{
					_rules = g_rules;
					refresh({});
					setModified(false);
				}
			});
			connect(close, &QPushButton::clicked, this, [this] { reject(); });
			refresh({});
			setModified(false);
		}

		void reject() override
		{
			if (!_modified)
			{
				QDialog::reject();
				return;
			}
			switch (QMessageBox::question(this, QStringLiteral("Unsaved changes"),
										  QStringLiteral("Do you wish to save the changes made to the rule list before closing?"),
										  QMessageBox::Yes | QMessageBox::No | QMessageBox::Cancel))
			{
				case QMessageBox::Yes:
					if (saveRules())
						QDialog::reject();
					break;
				case QMessageBox::No:
					QDialog::reject();
					break;
				default:
					break;
			}
		}

	protected:
		bool eventFilter(QObject* o, QEvent* e) override
		{
			if (o == _list && e->type() == QEvent::KeyPress)
			{
				const int key = static_cast<QKeyEvent*>(e)->key();
				if ((key == Qt::Key_Return || key == Qt::Key_Enter) && _edit->isEnabled())
				{
					onEdit();
					return true;
				}
				if (key == Qt::Key_Delete && _remove->isEnabled())
				{
					onRemove();
					return true;
				}
			}
			return QDialog::eventFilter(o, e);
		}

	private:
		QToolButton* addTool(QHBoxLayout* bar, const char* name, const char* icon, const char* tip)
		{
			auto* b = new QToolButton(this);
			b->setObjectName(QString::fromLatin1(name));
			b->setIcon(toolbarIcon(icon));
			b->setToolTip(QString::fromLatin1(tip));
			b->setAutoRaise(true);
			bar->addWidget(b);
			return b;
		}

		QList<int> selectedRows() const
		{
			QList<int> rows;
			for (QTreeWidgetItem* it : _list->selectedItems())
				rows << _list->indexOfTopLevelItem(it);
			std::sort(rows.begin(), rows.end());
			return rows;
		}

		void refresh(const QList<int>& select)
		{
			QSignalBlocker block(_list);
			_list->clear();
			for (const Rule& r : _rules)
				new QTreeWidgetItem(_list, { QString::fromLatin1(r.enabled ? "yes" : "no"), r.name, eventName(r.event), r.regex,
											 r.cmd, QString::fromLatin1(r.background ? "yes" : "no") });
			for (int row : select)
				if (QTreeWidgetItem* it = _list->topLevelItem(row))
				{
					it->setSelected(true);
					_list->setCurrentItem(it, 0, QItemSelectionModel::Select);
					_list->scrollToItem(it);
				}
			block.unblock();
			updateTools();
		}

		void updateTools()
		{
			const QList<int> rows = selectedRows();
			const bool single = rows.size() == 1;
			_moveUp->setEnabled(single && rows[0] > 0);
			_moveDown->setEnabled(single && rows[0] < _rules.size() - 1);
			_copy->setEnabled(single);
			_remove->setEnabled(!rows.isEmpty());
			_edit->setEnabled(single);
		}

		void setModified(bool modified)
		{
			_modified = modified;
			setWindowTitle(kDlgTitle + QStringLiteral(": Rules") + (modified ? QStringLiteral(" (modified)") : QString()));
			_reset->setEnabled(modified);
			_save->setEnabled(modified);
		}

		void move(int delta)
		{
			const QList<int> rows = selectedRows();
			if (rows.size() != 1)
				return;
			const int from = rows[0], to = from + delta;
			if (to < 0 || to >= _rules.size())
				return;
			_rules.swapItemsAt(from, to);
			refresh({ to });
			setModified(true);
			_list->setFocus();
		}

		void onAdd()
		{
			Rule rule;
			rule.name = QStringLiteral("New rule");
			rule.regex = QStringLiteral(".*");
			rule.cmd = QStringLiteral("Sample command");
			const QList<int> rows = selectedRows();
			const int pos = rows.isEmpty() ? int(_rules.size()) : rows[0] + 1;
			_rules.insert(pos, rule);
			refresh({ pos });
			setModified(true);
			_list->setFocus();
		}

		void onCopy()
		{
			const QList<int> rows = selectedRows();
			if (rows.size() != 1)
				return;
			_rules.insert(rows[0] + 1, _rules[rows[0]]);
			refresh({ rows[0] + 1 });
			setModified(true);
			_list->setFocus();
		}

		void onRemove()
		{
			const QList<int> rows = selectedRows();
			if (rows.isEmpty())
				return;
			const int focused = _list->currentItem() ? _list->indexOfTopLevelItem(_list->currentItem()) : -1;
			for (qsizetype i = rows.size() - 1; i >= 0; --i)
				_rules.removeAt(rows[i]);
			int next = focused < 0 || focused >= _rules.size() ? int(_rules.size()) - 1 : focused;
			refresh(next >= 0 ? QList<int> { next } : QList<int> {});
			setModified(true);
			_list->setFocus();
		}

		void onEdit()
		{
			const QList<int> rows = selectedRows();
			if (rows.size() != 1)
				return;
			Rule rule = _rules[rows[0]];
			EditDialog dlg(this, rule);
			if (dlg.exec() == QDialog::Accepted)
			{
				_rules[rows[0]] = rule;
				refresh({ rows[0] });
				setModified(true);
			}
			_list->setFocus();
		}

		bool saveRules()
		{
			// the queued rules finish (or are aborted) before the rule list changes
			if (!g_queue.empty() && !openQueueDlg(this, QueueReason::SavingChanges))
				return false;
			if (!writeRules(_rules))
			{
				errorBox(this, QStringLiteral("Failed to save the changes to the rule list."));
				return false;
			}
			g_rules = _rules;
			return true;
		}

		Rules _rules;
		QTreeWidget* _list;
		QToolButton* _moveUp;
		QToolButton* _moveDown;
		QToolButton* _add;
		QToolButton* _copy;
		QToolButton* _remove;
		QToolButton* _edit;
		QPushButton* _save;
		QPushButton* _reset;
		bool _modified = false;
	};

	// ---- the about dialog (about_dlg.c)
	void showAbout()
	{
		nplx::showAbout(NPLX_PORT_INFO, "Runs commands on Notepad++ events (rules).\n(C) 2016-2017 Mihail Ivanchev\nLicensed under the GNU General Public License, Version 3 (GNU GPLv3).\nUsing modified icons from the set 16x16 free application icons by Aha-Soft (http://www.aha-soft.com/), distributed under the license Creative Commons Attribution 3.0 United States (CC BY 3.0 US).", mainWindow());
	}

	// ---- the plugin (plugin.cpp)
	enum Menu { MENU_EDIT_RULES, MENU_QUEUE, MENU_SEPARATOR, MENU_ABOUT, nbFunc };
	FuncItem funcItem[nbFunc];

	void loadRules()
	{
		if (g_rulesRead)
			return;
		g_rulesRead = true;
		g_initFailed = !readRules(g_rules);
		if (g_initFailed)
			g_rules.clear();
	}

	bool checkInit()
	{
		loadRules();
		if (g_initFailed)
			errorBox(mainWindow(), QStringLiteral("Failed to read the rules list. The plugin will not function until the issues are resolved."));
		return !g_initFailed;
	}

	void onEditRules()
	{
		if (!checkInit())
			return;
		RulesDialog dlg(mainWindow());
		dlg.exec();
	}

	void onExecQueue()
	{
		if (!checkInit())
			return;
		openQueueDlg(mainWindow(), QueueReason::PluginMenu);
	}

	struct Init
	{
		Init()
		{
			nplx::setItemName(funcItem[MENU_EDIT_RULES], "Edit rules...");
			funcItem[MENU_EDIT_RULES]._pFunc = onEditRules;
			nplx::setItemName(funcItem[MENU_QUEUE], "Execution queue...");
			funcItem[MENU_QUEUE]._pFunc = onExecQueue;
			nplx::setItemName(funcItem[MENU_ABOUT], "About...");
			funcItem[MENU_ABOUT]._pFunc = showAbout;
		}
	} init;

	void notify(SCNotification* n)
	{
		if (n->nmhdr.hwndFrom != nplx::host().data()._nppHandle || !eventByCode(n->nmhdr.code))
			return;
		if (n->nmhdr.code == NPPN_READY)
		{
			loadRules();
			if (g_initFailed)
			{
				nplx::post([] { checkInit(); });
				return;
			}
			DWORD ver = 0;
			g_nppExecLoaded = sendNppExecMsg(NPEM_GETVERDWORD, &ver) == TRUE;
			if (!g_nppExecLoaded)
			{
				nplx::post([] {
					errorBox(mainWindow(), QStringLiteral("NppExec was not loaded. No scripts will be executed until the issues are resolved."));
				});
				return;
			}
		}
		else if (g_initFailed)
			return;
		if (g_nppExecLoaded)
			execRules(n->nmhdr.idFrom, n->nmhdr.code);
		if (n->nmhdr.code == NPPN_SHUTDOWN)
		{
			if (!g_queue.empty())
				openQueueDlg(mainWindow(), QueueReason::NppClosing);
			stopQueue();
			delete g_timer;
		}
	}

	LRESULT message(UINT, WPARAM, LPARAM) { return TRUE; }
}

NPLX_PLUGIN_ENTRY_POINTS(kPluginName, funcItem, nbFunc, notify, message)
