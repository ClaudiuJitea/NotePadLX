// NotePadLX rewrite of MarkLens 0.1.2 by Maarten Grassmid (C#, MIT), https://github.com/maarten-grassmid/marklens
//
// A Markdown preview panel (Ctrl+Shift+M) with a table of contents beside it (with a filter box, the section being
// read highlighted), two-way scroll sync between the editor and the preview, a find bar in the preview (every match
// highlighted, a match counter), a right-click menu in the preview (Copy, Copy as Markdown, Edit Selection in Source:
// the caret at the Markdown that produced the selection and those lines highlighted, Show in Source: highlighted
// without leaving the preview), Show in Preview from the editor (Ctrl+Alt+Shift+M: the preview at the caret's block),
// clickable task lists (a click again at once undoes it), export to HTML (the custom stylesheet) and PDF, printing,
// light and dark themes (following NotePadLX or chosen), the Markdown file extensions and the update delay of the
// settings (<plugins config>/MarkLens/MarkLens.ini, as upstream).
//
// NPLX: the preview is Qt's Markdown renderer (nplx::MarkdownPreview) in place of WebView2 with Markdig: the custom
// stylesheet styles the exported HTML only; the optional extras (code highlighting, Mermaid, KaTeX math, emoji) are
// not part of the rewrite (their settings are kept for the Windows version); the preview's blocks are matched to the
// source lines by their text (upstream: by Markdig's line numbers); the "Show in Preview" item of the editor's
// right-click menu is not taken over (the menu command and its shortcut are).

#include <QAbstractTextDocumentLayout>
#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QPointer>
#include <QPrintDialog>
#include <QPrinter>
#include <QPushButton>
#include <QRegularExpression>
#include <QScrollBar>
#include <QShortcut>
#include <QSpinBox>
#include <QSplitter>
#include <QTextBlock>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

#include <dlfcn.h>

#include <string>

#include "MarkdownPreview.h"
#include "NplxPluginKit.h"
#include "PluginDockingQt.h"

using nplx::host;

namespace
{
constexpr const char* kName = "MarkLens";
constexpr int kMaxPreviewBytes = 20 * 1024 * 1024;

std::string pluginDir()
{
	Dl_info info{};
	dladdr(reinterpret_cast<void*>(&pluginDir), &info);
	const std::string p = info.dli_fname ? info.dli_fname : "";
	return p.substr(0, p.find_last_of('/'));
}

QWidget* mainWindow() { return static_cast<QWidget*>(host().data()._nppHandle); }

// ------------------------------------------------------------------------------------------------------ settings

struct Settings
{
	bool showToc = true, syncScroll = true, renderNonMarkdown = false;
	QString theme = QStringLiteral("Auto"); // Auto, Light, Dark
	QString extensions = QStringLiteral(".md;.markdown;.mdown;.mkd;.mkdn;.mdwn;.mdtxt;.mdtext;.rmd;.mdx");
	int updateDelayMs = 250;
	QString customCssPath;
	double zoom = 1.0;
	int tocWidth = 240;
	bool syntaxHighlighting = false, mermaid = false, math = false, emoji = false, allowHtml = false;

	static constexpr const char* kSection = "Settings";

	void load()
	{
		nplx::Settings ini("MarkLens/MarkLens");
		ini.load();
		auto get = [&](const char* k, const QString& def) { return QString::fromStdString(ini.get(kSection, k, def.toStdString())); };
		auto getB = [&](const char* k, bool def) {
			const QString v = get(k, def ? QStringLiteral("1") : QStringLiteral("0")).trimmed();
			return v == QLatin1String("1") || v.compare(QLatin1String("true"), Qt::CaseInsensitive) == 0;
		};
		auto getI = [&](const char* k, int def, int mn, int mx) {
			bool ok = false;
			const int v = get(k, QString::number(def)).toInt(&ok);
			return ok ? std::clamp(v, mn, mx) : def;
		};
		showToc = getB("ShowToc", showToc);
		syncScroll = getB("SyncScroll", syncScroll);
		renderNonMarkdown = getB("RenderNonMarkdown", renderNonMarkdown);
		const QString t = get("Theme", theme);
		for (const char* name : { "Auto", "Light", "Dark" })
			if (t.compare(QLatin1String(name), Qt::CaseInsensitive) == 0)
				theme = QString::fromLatin1(name);
		extensions = get("Extensions", extensions);
		updateDelayMs = getI("UpdateDelayMs", updateDelayMs, 0, 5000);
		customCssPath = get("CustomCssPath", customCssPath);
		bool ok = false;
		const double z = get("Zoom", QStringLiteral("1")).toDouble(&ok);
		zoom = ok && z >= 0.25 && z <= 5 ? z : 1.0;
		tocWidth = getI("TocWidth", tocWidth, 120, 800);
		syntaxHighlighting = getB("SyntaxHighlighting", false);
		mermaid = getB("Mermaid", false);
		math = getB("Math", false);
		emoji = getB("Emoji", false);
		allowHtml = getB("AllowHtml", false);
	}

	void save() const
	{
		nplx::Settings ini("MarkLens/MarkLens");
		ini.load();
		auto set = [&](const char* k, const QString& v) { ini.set(kSection, k, v.toStdString()); };
		auto setB = [&](const char* k, bool v) { ini.set(kSection, k, v ? "1" : "0"); };
		setB("ShowToc", showToc);
		setB("SyncScroll", syncScroll);
		setB("RenderNonMarkdown", renderNonMarkdown);
		set("Theme", theme);
		set("Extensions", extensions);
		set("UpdateDelayMs", QString::number(updateDelayMs));
		set("CustomCssPath", customCssPath);
		set("Zoom", QString::number(zoom, 'g', 4));
		set("TocWidth", QString::number(tocWidth));
		setB("SyntaxHighlighting", syntaxHighlighting);
		setB("Mermaid", mermaid);
		setB("Math", math);
		setB("Emoji", emoji);
		setB("AllowHtml", allowHtml);
		ini.save();
	}

	bool isMarkdownExtension(const QString& ext) const
	{
		if (ext.isEmpty())
			return false;
		static const QRegularExpression sep(QStringLiteral("[;, ]"));
		for (QString e : extensions.split(sep, Qt::SkipEmptyParts))
		{
			if (!e.startsWith(QLatin1Char('.')))
				e.prepend(QLatin1Char('.'));
			if (e.compare(ext, Qt::CaseInsensitive) == 0)
				return true;
		}
		return false;
	}
} g_settings;

// ------------------------------------------------------------------------------------- source <-> preview blocks

// a source line reduced to its words (no Markdown markers), to match the preview's blocks
QString plainOf(const QString& line)
{
	static const QRegularExpression lead(QStringLiteral("^\\s*(?:>\\s*)*(?:#{1,6}\\s+|[-*+]\\s+(?:\\[[ xX]\\]\\s+)?|\\d+[.)]\\s+(?:\\[[ xX]\\]\\s+)?)?"));
	static const QRegularExpression link(QStringLiteral("!?\\[([^\\]]*)\\]\\([^)]*\\)"));
	static const QRegularExpression marks(QStringLiteral("[*_`~|\\\\]"));
	QString s = line;
	s.remove(lead);
	s.replace(link, QStringLiteral("\\1"));
	s.remove(marks);
	return s.simplified();
}

QString plainBlock(const QTextBlock& b)
{
	QString t = b.text();
	t.replace(QChar::LineSeparator, QLatin1Char(' ')).replace(QChar::Nbsp, QLatin1Char(' '));
	t.remove(QLatin1Char('|'));
	return t.simplified();
}

// the source line of a preview block: the line whose words start the block's text, the same occurrence as the
// block's among the blocks of that text; -1 if none
int sourceLineOfBlock(const QTextDocument* doc, const QTextBlock& block, const QStringList& lines)
{
	const QString key = plainBlock(block).left(40);
	if (key.isEmpty())
		return -1;
	int occurrence = 0;
	for (QTextBlock b = doc->begin(); b.isValid() && b != block; b = b.next())
		if (plainBlock(b).left(40) == key)
			++occurrence;
	int found = -1;
	for (int i = 0; i < lines.size(); ++i)
	{
		const QString p = plainOf(lines[i]);
		if (!p.isEmpty() && (p.startsWith(key) || key.startsWith(p.left(40))) && p.size() >= std::min<qsizetype>(key.size(), 3))
		{
			if (occurrence-- == 0)
				return i;
			found = i;
		}
	}
	return found;
}

// the last source line of a block that starts at `first`: up to the next blank line (a block of several lines)
int blockEndLine(const QStringList& lines, int first, const QTextBlock& block)
{
	if (block.blockFormat().headingLevel() > 0 || block.textList())
		return first;
	int end = first;
	while (end + 1 < lines.size() && !lines[end + 1].trimmed().isEmpty() && plainOf(lines[end + 1]).size() > 0
		&& !lines[end + 1].trimmed().startsWith(QLatin1Char('#')))
		++end;
	return end;
}

// the preview block that a source line belongs to (its own line or the nearest before it)
QTextBlock blockOfSourceLine(const QTextDocument* doc, const QStringList& lines, int line)
{
	for (int l = std::min(line, static_cast<int>(lines.size()) - 1); l >= 0; --l)
	{
		const QString p = plainOf(lines[l]).left(40);
		if (p.isEmpty())
			continue;
		int occurrence = 0;
		for (int i = 0; i < l; ++i)
			if (plainOf(lines[i]).left(40) == p)
				++occurrence;
		for (QTextBlock b = doc->begin(); b.isValid(); b = b.next())
		{
			const QString t = plainBlock(b).left(40);
			if (!t.isEmpty() && (t.startsWith(p) || p.startsWith(t)) && occurrence-- == 0)
				return b;
		}
	}
	return QTextBlock();
}

// --------------------------------------------------------------------------------------- the source highlight

int g_indicator = -1;

int indicator()
{
	if (g_indicator < 0)
	{
		int slot = 0;
		g_indicator = host().npp(NPPM_ALLOCATEINDICATOR, 1, reinterpret_cast<LPARAM>(&slot)) ? slot : 9;
	}
	return g_indicator;
}

void clearSourceMark()
{
	if (g_indicator < 0)
		return;
	host().sci(SCI_SETINDICATORCURRENT, static_cast<WPARAM>(g_indicator));
	host().sci(SCI_INDICATORCLEARRANGE, 0, host().sci(SCI_GETLENGTH));
}

// upstream SourceHighlight.Mark / Show: the lines highlighted (and scrolled to); with the caret placed there
void markSource(int start, int end, bool moveCaret)
{
	clearSourceMark();
	const int ind = indicator();
	host().sci(SCI_INDICSETSTYLE, static_cast<WPARAM>(ind), INDIC_FULLBOX);
	host().sci(SCI_INDICSETFORE, static_cast<WPARAM>(ind), 0x80F0FF);
	host().sci(SCI_INDICSETALPHA, static_cast<WPARAM>(ind), 90);
	host().sci(SCI_INDICSETOUTLINEALPHA, static_cast<WPARAM>(ind), 140);
	host().sci(SCI_INDICSETUNDER, static_cast<WPARAM>(ind), 1);
	const LRESULT a = host().sci(SCI_POSITIONFROMLINE, static_cast<WPARAM>(start));
	const LRESULT b = host().sci(SCI_GETLINEENDPOSITION, static_cast<WPARAM>(end));
	host().sci(SCI_SETINDICATORCURRENT, static_cast<WPARAM>(ind));
	host().sci(SCI_INDICATORFILLRANGE, static_cast<WPARAM>(a), std::max<LRESULT>(1, b - a));
	host().sci(SCI_ENSUREVISIBLE, static_cast<WPARAM>(start));
	const LRESULT top = host().sci(SCI_DOCLINEFROMVISIBLE, static_cast<WPARAM>(host().sci(SCI_GETFIRSTVISIBLELINE)));
	const LRESULT onScreen = std::max<LRESULT>(1, host().sci(SCI_LINESONSCREEN));
	if (start < top || end > top + onScreen - 1)
		host().sci(SCI_SETFIRSTVISIBLELINE, static_cast<WPARAM>(std::max<LRESULT>(0, host().sci(SCI_VISIBLEFROMDOCLINE, static_cast<WPARAM>(start)) - 3)));
	if (moveCaret)
	{
		host().sci(SCI_GOTOPOS, static_cast<WPARAM>(a));
		host().sci(SCI_GRABFOCUS);
	}
}

// ------------------------------------------------------------------------------------------------------- the panel

FuncItem g_funcs[12];
enum
{
	kToggle = 0,
	kToc = 1,
	kSync = 2,
	kShowInPreview = 3
};
ShortcutKey g_keyToggle{ true, false, true, 'M' };
ShortcutKey g_keyReveal{ true, true, true, 'M' };

class Panel;
QPointer<Panel> g_panel;
bool g_visible = false;

class Panel : public QWidget
{
public:
	nplx::MarkdownPreview* preview;
	QWidget* tocBox;
	QLineEdit* tocFilter;
	QListWidget* toc;
	QWidget* findBar;
	QLineEdit* findEdit;
	QLabel* findCount;
	QSplitter* split;
	QTimer renderTimer;
	QStringList lines; // the source last rendered
	QString path;
	bool isMarkdown = false;
	bool syncing = false;
	int lastSyncedLine = -1;
	QList<QTextEdit::ExtraSelection> findMarks, revealMark;
	int findIndex = -1;
	// the last task toggled (a second click at once undoes it)
	int lastToggleLine = -1;

	Panel()
	{
		setObjectName(QStringLiteral("MarkLens"));
		auto* layout = new QVBoxLayout(this);
		layout->setContentsMargins(0, 0, 0, 0);
		layout->setSpacing(0);
		split = new QSplitter(this);
		tocBox = new QWidget(split);
		auto* tocLayout = new QVBoxLayout(tocBox);
		tocLayout->setContentsMargins(2, 2, 2, 2);
		tocFilter = new QLineEdit(tocBox);
		tocFilter->setObjectName(QStringLiteral("tocFilter"));
		tocFilter->setPlaceholderText(QStringLiteral("Filter"));
		tocFilter->setClearButtonEnabled(true);
		toc = new QListWidget(tocBox);
		toc->setObjectName(QStringLiteral("toc"));
		tocLayout->addWidget(tocFilter);
		tocLayout->addWidget(toc, 1);
		auto* right = new QWidget(split);
		auto* rightLayout = new QVBoxLayout(right);
		rightLayout->setContentsMargins(0, 0, 0, 0);
		rightLayout->setSpacing(0);
		findBar = new QWidget(right);
		auto* findLayout = new QHBoxLayout(findBar);
		findLayout->setContentsMargins(2, 2, 2, 2);
		findEdit = new QLineEdit(findBar);
		findEdit->setObjectName(QStringLiteral("find"));
		findEdit->setPlaceholderText(QStringLiteral("Find in preview"));
		findCount = new QLabel(findBar);
		findCount->setObjectName(QStringLiteral("findCount"));
		auto* prev = new QToolButton(findBar);
		prev->setText(QStringLiteral("▲"));
		auto* next = new QToolButton(findBar);
		next->setText(QStringLiteral("▼"));
		auto* close = new QToolButton(findBar);
		close->setText(QStringLiteral("✕"));
		findLayout->addWidget(findEdit, 1);
		findLayout->addWidget(findCount);
		findLayout->addWidget(prev);
		findLayout->addWidget(next);
		findLayout->addWidget(close);
		findBar->hide();
		preview = new nplx::MarkdownPreview(right);
		preview->setContextMenuPolicy(Qt::CustomContextMenu);
		rightLayout->addWidget(findBar);
		rightLayout->addWidget(preview, 1);
		layout->addWidget(split, 1);
		split->setStretchFactor(1, 1);

		renderTimer.setSingleShot(true);
		connect(&renderTimer, &QTimer::timeout, this, [this] { renderNow(); });
		connect(tocFilter, &QLineEdit::textChanged, this, [this] { filterToc(); });
		connect(toc, &QListWidget::itemClicked, this, [this](QListWidgetItem* item) {
			preview->scrollToHeading(item->data(Qt::UserRole).toInt());
			syncEditorFromPreview();
		});
		connect(preview->verticalScrollBar(), &QScrollBar::valueChanged, this, [this] {
			highlightTocSection();
			if (!syncing)
				syncEditorFromPreview();
		});
		connect(preview, &QWidget::customContextMenuRequested, this, [this](const QPoint& p) { contextMenu(p); });
		connect(findEdit, &QLineEdit::textChanged, this, [this] { find(0); });
		connect(findEdit, &QLineEdit::returnPressed, this, [this] { find(1); });
		connect(next, &QToolButton::clicked, this, [this] { find(1); });
		connect(prev, &QToolButton::clicked, this, [this] { find(-1); });
		connect(close, &QToolButton::clicked, this, [this] {
			findEdit->clear();
			findBar->hide();
		});
		auto* findKey = new QShortcut(QKeySequence::Find, preview, nullptr, nullptr, Qt::WidgetWithChildrenShortcut);
		connect(findKey, &QShortcut::activated, this, [this] {
			findBar->show();
			findEdit->setFocus();
			findEdit->selectAll();
		});
		preview->taskToggled = [this](int index) { toggleTask(index); };
		applySettings();
	}

	void applySettings()
	{
		tocBox->setVisible(g_settings.showToc);
		split->setSizes({ g_settings.tocWidth, std::max(200, width() - g_settings.tocWidth) });
		QFont f = QApplication::font();
		f.setPointSizeF(f.pointSizeF() * g_settings.zoom);
		preview->document()->setDefaultFont(f);
		applyTheme();
	}

	void applyTheme()
	{
		const bool dark = g_settings.theme == QLatin1String("Dark") || (g_settings.theme == QLatin1String("Auto") && host().npp(NPPM_ISDARKMODEENABLED, 0, 0));
		QPalette p = QApplication::palette();
		if (g_settings.theme != QLatin1String("Auto") || dark)
		{
			p.setColor(QPalette::Base, dark ? QColor(0x1e, 0x1e, 0x1e) : QColor(Qt::white));
			p.setColor(QPalette::Text, dark ? QColor(0xdd, 0xdd, 0xdd) : QColor(0x24, 0x29, 0x2f));
			p.setColor(QPalette::Link, dark ? QColor(0x58, 0xa6, 0xff) : QColor(0x09, 0x69, 0xda));
		}
		preview->setPalette(p);
	}

	bool currentIsMarkdown() const
	{
		return g_settings.renderNonMarkdown || g_settings.isMarkdownExtension(QFileInfo(QString::fromStdString(host().currentPath())).suffix().prepend(QLatin1Char('.')));
	}

	void schedule(bool immediate)
	{
		int delay = g_settings.updateDelayMs;
		const LRESULT length = host().sci(SCI_GETLENGTH);
		if (length > 1000000)
			delay = std::max(delay, 600);
		else if (length > 250000)
			delay = std::max(delay, 350);
		renderTimer.start(immediate ? 1 : std::max(1, delay));
	}

	void renderNow()
	{
		renderTimer.stop();
		path = QString::fromStdString(host().currentPath());
		const QString dir = QFileInfo(path).isAbsolute() ? QFileInfo(path).absolutePath() : QString();
		isMarkdown = currentIsMarkdown();
		const LRESULT length = host().sci(SCI_GETLENGTH);
		if (!isMarkdown || length > kMaxPreviewBytes)
		{
			lines.clear();
			toc->clear();
			preview->setMarkdownText(!isMarkdown ? QStringLiteral("*\"%1\" is not a Markdown file.*\n\nMarkdown extensions can be configured in Plugins › MarkLens › Settings.")
														 .arg(QFileInfo(path).fileName())
												 : QStringLiteral("*\"%1\" is too large to preview (%2 MB).*\n\nFiles up to %3 MB are rendered.")
														 .arg(QFileInfo(path).fileName())
														 .arg(length / (1024 * 1024))
														 .arg(kMaxPreviewBytes / (1024 * 1024)),
				dir);
			return;
		}
		const std::string t = host().text();
		const QString markdown = QString::fromUtf8(t.data(), static_cast<qsizetype>(t.size()));
		lines = markdown.split(QLatin1Char('\n'));
		for (QString& l : lines)
			if (l.endsWith(QLatin1Char('\r')))
				l.chop(1);
		syncing = true;
		preview->setMarkdownText(markdown, dir);
		syncing = false;
		toc->clear();
		int i = 0;
		for (const auto& h : nplx::markdownHeadings(markdown))
		{
			auto* item = new QListWidgetItem(QString(static_cast<qsizetype>((h.level - 1) * 3), QLatin1Char(' ')) + h.text, toc);
			item->setData(Qt::UserRole, i++);
		}
		filterToc();
		if (!findEdit->text().isEmpty())
			find(0);
		if (g_settings.syncScroll)
		{
			lastSyncedLine = -1;
			onEditorScrolled();
		}
		highlightTocSection();
	}

	void filterToc()
	{
		const QString f = tocFilter->text().trimmed();
		for (int i = 0; i < toc->count(); ++i)
			toc->item(i)->setHidden(!f.isEmpty() && !toc->item(i)->text().contains(f, Qt::CaseInsensitive));
	}

	void highlightTocSection()
	{
		const int index = preview->headingIndexAtTop();
		for (int i = 0; i < toc->count(); ++i)
			if (toc->item(i)->data(Qt::UserRole).toInt() == index)
			{
				toc->setCurrentRow(i);
				return;
			}
		toc->setCurrentRow(-1);
	}

	void onEditorScrolled()
	{
		if (!g_settings.syncScroll || !isMarkdown || syncing)
			return;
		const int first = static_cast<int>(host().sci(SCI_DOCLINEFROMVISIBLE, static_cast<WPARAM>(host().sci(SCI_GETFIRSTVISIBLELINE))));
		if (first == lastSyncedLine)
			return;
		lastSyncedLine = first;
		syncing = true;
		preview->scrollToSourceLine(first);
		syncing = false;
	}

	void syncEditorFromPreview()
	{
		if (!g_settings.syncScroll || !isMarkdown || lines.isEmpty())
			return;
		const int line = preview->sourceLineAtTop();
		lastSyncedLine = line;
		syncing = true;
		host().sci(SCI_SETFIRSTVISIBLELINE, static_cast<WPARAM>(host().sci(SCI_VISIBLEFROMDOCLINE, static_cast<WPARAM>(line))));
		syncing = false;
	}

	// the source lines of the preview's selection (or of the block under the cursor)
	std::pair<int, int> selectionLines(QTextCursor c) const
	{
		QTextCursor a(preview->document()), b(preview->document());
		a.setPosition(c.selectionStart());
		b.setPosition(c.selectionEnd());
		int start = -1, end = -1;
		for (QTextBlock blk = a.block(); blk.isValid(); blk = blk.next())
		{
			const int l = sourceLineOfBlock(preview->document(), blk, lines);
			if (l >= 0)
			{
				if (start < 0)
					start = l;
				end = std::max(end, blockEndLine(lines, l, blk));
			}
			if (blk == b.block())
				break;
		}
		return { start, end };
	}

	void editInSource(const QTextCursor& c, bool moveCaret)
	{
		const auto [start, end] = selectionLines(c);
		if (start < 0)
			return;
		markSource(start, end, moveCaret);
		lastSyncedLine = static_cast<int>(host().sci(SCI_DOCLINEFROMVISIBLE, static_cast<WPARAM>(host().sci(SCI_GETFIRSTVISIBLELINE))));
	}

	void copyAsMarkdown(const QTextCursor& c)
	{
		const auto [start, end] = selectionLines(c);
		if (start >= 0)
			QApplication::clipboard()->setText(lines.mid(start, end - start + 1).join(QLatin1Char('\n')));
	}

	void contextMenu(const QPoint& p)
	{
		QTextCursor c = preview->textCursor();
		if (!c.hasSelection())
			c = preview->cursorForPosition(p);
		QMenu menu(preview);
		QAction* copy = menu.addAction(QStringLiteral("Copy"), preview, &QTextEdit::copy);
		copy->setEnabled(preview->textCursor().hasSelection());
		menu.addAction(QStringLiteral("Copy as Markdown"), this, [this, c] { copyAsMarkdown(c); });
		menu.addSeparator();
		menu.addAction(QStringLiteral("Edit Selection in Source"), this, [this, c] { editInSource(c, true); });
		menu.addAction(QStringLiteral("Show in Source"), this, [this, c] { editInSource(c, false); });
		menu.addSeparator();
		menu.addAction(QStringLiteral("Find..."), this, [this] {
			findBar->show();
			findEdit->setFocus();
		});
		menu.addAction(QStringLiteral("Select All"), preview, &QTextEdit::selectAll);
		menu.exec(preview->mapToGlobal(p));
	}

	// upstream RevealLines: the preview at the source lines' block, highlighted
	void revealLines(int start)
	{
		const QTextBlock b = blockOfSourceLine(preview->document(), lines, start);
		revealMark.clear();
		if (b.isValid())
		{
			QTextEdit::ExtraSelection sel;
			sel.cursor = QTextCursor(b);
			sel.cursor.movePosition(QTextCursor::EndOfBlock, QTextCursor::KeepAnchor);
			sel.format.setBackground(QColor(0xff, 0xf0, 0x80, 140));
			revealMark << sel;
			syncing = true;
			preview->verticalScrollBar()->setValue(static_cast<int>(preview->document()->documentLayout()->blockBoundingRect(b).top()) - 20);
			syncing = false;
		}
		else
			preview->scrollToSourceLine(start);
		preview->setExtraSelections(findMarks + revealMark);
	}

	void find(int step)
	{
		findMarks.clear();
		const QString needle = findEdit->text();
		QList<QTextCursor> found;
		if (!needle.isEmpty())
			for (QTextCursor c = preview->document()->find(needle); !c.isNull(); c = preview->document()->find(needle, c))
				found << c;
		if (found.isEmpty())
		{
			findIndex = -1;
			findCount->setText(needle.isEmpty() ? QString() : QStringLiteral("0 of 0"));
			preview->setExtraSelections(revealMark);
			return;
		}
		findIndex = step == 0 ? std::clamp(findIndex, 0, static_cast<int>(found.size()) - 1) : (findIndex + step + static_cast<int>(found.size())) % static_cast<int>(found.size());
		for (int i = 0; i < found.size(); ++i)
		{
			QTextEdit::ExtraSelection sel;
			sel.cursor = found[i];
			sel.format.setBackground(i == findIndex ? QColor(0xff, 0x96, 0x32) : QColor(0xff, 0xe0, 0x66));
			findMarks << sel;
		}
		preview->setExtraSelections(findMarks + revealMark);
		QTextCursor cur = found[findIndex];
		cur.clearSelection();
		preview->setTextCursor(cur);
		preview->ensureCursorVisible();
		findCount->setText(QStringLiteral("%1 of %2").arg(findIndex + 1).arg(found.size()));
	}

	// upstream ToggleTask: " " <-> "x"; the same task clicked again before any other change: undone
	void toggleTask(int index)
	{
		const QList<int> tasks = nplx::markdownTaskLines(lines.join(QLatin1Char('\n')));
		if (index < 0 || index >= tasks.size() || host().sci(SCI_GETREADONLY))
			return;
		const int line = tasks[index];
		const LRESULT buffer = host().npp(NPPM_GETCURRENTBUFFERID);
		if (line == lastToggleLine && buffer == lastToggleBuffer && host().sci(SCI_CANUNDO) && host().text() == textAfterToggle)
		{
			lastToggleLine = -1;
			const LRESULT first = host().sci(SCI_GETFIRSTVISIBLELINE);
			host().sci(SCI_UNDO);
			host().sci(SCI_SETFIRSTVISIBLELINE, static_cast<WPARAM>(first));
		}
		else if (nplx::toggleTaskInDocument(index))
		{
			lastToggleLine = line;
			lastToggleBuffer = buffer;
			textAfterToggle = host().text();
		}
		renderNow();
	}
	LRESULT lastToggleBuffer = 0;
	std::string textAfterToggle;

	QString title() const { return QFileInfo(path).fileName(); }

	QString css() const
	{
		QFile f(g_settings.customCssPath);
		return !g_settings.customCssPath.isEmpty() && f.open(QIODevice::ReadOnly) ? QString::fromUtf8(f.readAll()) : QString();
	}

	bool writeHtml(const QString& file) const
	{
		QFile f(file);
		if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate))
			return false;
		f.write(preview->exportHtml(title(), css()).toUtf8());
		return true;
	}

	QString suggested(const char* ext) const
	{
		const QFileInfo fi(path);
		return (fi.isAbsolute() ? fi.absolutePath() + QLatin1Char('/') : QDir::homePath() + QLatin1Char('/')) + fi.completeBaseName() + QLatin1String(ext);
	}
};

bool withPanel()
{
	if (!g_panel || !g_visible || !g_panel->isVisible())
	{
		nplx::messageBox(kName, "Open the Markdown Viewer first.");
		return false;
	}
	return true;
}

void togglePanel()
{
	if (g_panel && g_visible && !g_panel->isVisible())
		g_visible = false;
	if (!g_visible)
	{
		if (!g_panel)
		{
			g_panel = new Panel;
			static DockedWidgetData dock;
			static const std::string icon = pluginDir() + "/markdown.png";
			dock.hClient = g_panel;
			dock.pszName = "Markdown Viewer";
			dock.dlgID = kToggle;
			dock.uMask = DWS_DF_CONT_RIGHT | DWS_ICONTAB;
			dock.pszIconTab = icon.c_str();
			dock.pszModuleName = "MarkLens.so";
			host().npp(NPPM_DMMREGASDCKDLG, 0, reinterpret_cast<LPARAM>(&dock));
		}
		host().npp(NPPM_DMMSHOW, 0, reinterpret_cast<LPARAM>(g_panel.data()));
		g_visible = true;
		g_panel->renderNow();
	}
	else
	{
		host().npp(NPPM_DMMHIDE, 0, reinterpret_cast<LPARAM>(g_panel.data()));
		g_visible = false;
	}
	host().setMenuCheck(g_funcs[kToggle], g_visible);
}

void toggleToc()
{
	g_settings.showToc = !g_settings.showToc;
	host().setMenuCheck(g_funcs[kToc], g_settings.showToc);
	g_settings.save();
	if (g_panel)
		g_panel->applySettings();
}

void toggleSync()
{
	g_settings.syncScroll = !g_settings.syncScroll;
	host().setMenuCheck(g_funcs[kSync], g_settings.syncScroll);
	g_settings.save();
	if (g_panel && g_settings.syncScroll)
	{
		g_panel->lastSyncedLine = -1;
		g_panel->onEditorScrolled();
	}
}

void showInPreview()
{
	if (!withPanel())
		return;
	if (g_panel->renderTimer.isActive())
		g_panel->renderNow();
	const LRESULT pos = host().sci(SCI_GETSELECTIONSTART);
	g_panel->revealLines(static_cast<int>(host().sci(SCI_LINEFROMPOSITION, static_cast<WPARAM>(pos))));
}

void exportHtml()
{
	if (!withPanel())
		return;
	const QString file = QFileDialog::getSaveFileName(mainWindow(), QStringLiteral("Export as HTML"), g_panel->suggested(".html"), QStringLiteral("HTML file (*.html)"));
	if (!file.isEmpty() && !g_panel->writeHtml(file))
		nplx::messageBox(kName, ("Could not write " + file).toStdString(), true);
}

void exportPdf()
{
	if (!withPanel())
		return;
	const QString file = QFileDialog::getSaveFileName(mainWindow(), QStringLiteral("Export as PDF"), g_panel->suggested(".pdf"), QStringLiteral("PDF document (*.pdf)"));
	if (!file.isEmpty() && !g_panel->preview->exportPdf(file))
		nplx::messageBox(kName, ("Could not write " + file).toStdString(), true);
}

void print()
{
	if (!withPanel())
		return;
	QPrinter printer(QPrinter::HighResolution);
	printer.setDocName(g_panel->title());
	QPrintDialog dlg(&printer, mainWindow());
	if (dlg.exec() == QDialog::Accepted)
		g_panel->preview->document()->print(&printer);
}

void showSettings()
{
	QDialog dlg(mainWindow());
	dlg.setObjectName(QStringLiteral("MarkLensSettings"));
	dlg.setWindowTitle(QStringLiteral("MarkLens Settings"));
	auto* layout = new QVBoxLayout(&dlg);
	auto* form = new QFormLayout;
	auto check = [&](bool v, const char* text, const char* name) {
		auto* c = new QCheckBox(QString::fromUtf8(text), &dlg);
		c->setObjectName(QString::fromLatin1(name));
		c->setChecked(v);
		form->addRow(c);
		return c;
	};
	QCheckBox* tocBox = check(g_settings.showToc, "Show the table of contents", "showToc");
	QCheckBox* sync = check(g_settings.syncScroll, "Synchronize scrolling", "syncScroll");
	QCheckBox* nonMd = check(g_settings.renderNonMarkdown, "Also preview files that are not Markdown", "renderNonMarkdown");
	auto* theme = new QComboBox(&dlg);
	theme->setObjectName(QStringLiteral("theme"));
	theme->addItems({ QStringLiteral("Follow NotePadLX"), QStringLiteral("Light"), QStringLiteral("Dark") });
	theme->setCurrentIndex(g_settings.theme == QLatin1String("Light") ? 1 : g_settings.theme == QLatin1String("Dark") ? 2 : 0);
	form->addRow(QStringLiteral("Theme:"), theme);
	auto* ext = new QLineEdit(g_settings.extensions, &dlg);
	ext->setObjectName(QStringLiteral("extensions"));
	form->addRow(QStringLiteral("Markdown file extensions (separated by ;):"), ext);
	auto* delay = new QSpinBox(&dlg);
	delay->setObjectName(QStringLiteral("updateDelayMs"));
	delay->setRange(0, 5000);
	delay->setValue(g_settings.updateDelayMs);
	form->addRow(QStringLiteral("Live update delay (ms):"), delay);
	auto* zoom = new QSpinBox(&dlg);
	zoom->setObjectName(QStringLiteral("zoom"));
	zoom->setRange(25, 500);
	zoom->setSuffix(QStringLiteral("%"));
	zoom->setValue(qRound(g_settings.zoom * 100));
	form->addRow(QStringLiteral("Zoom:"), zoom);
	auto* cssRow = new QHBoxLayout;
	auto* css = new QLineEdit(g_settings.customCssPath, &dlg);
	css->setObjectName(QStringLiteral("customCssPath"));
	auto* browse = new QPushButton(QStringLiteral("Browse..."), &dlg);
	QObject::connect(browse, &QPushButton::clicked, &dlg, [&dlg, css] {
		const QString f = QFileDialog::getOpenFileName(&dlg, QString(), css->text(), QStringLiteral("Stylesheet (*.css)"));
		if (!f.isEmpty())
			css->setText(f);
	});
	cssRow->addWidget(css, 1);
	cssRow->addWidget(browse);
	form->addRow(QStringLiteral("Custom stylesheet (exports):"), cssRow);
	auto* note = new QLabel(QStringLiteral("Code highlighting, Mermaid, math and emoji need a browser engine: not available on NotePadLX."), &dlg);
	note->setWordWrap(true);
	form->addRow(note);
	QCheckBox* html = check(g_settings.allowHtml, "Allow raw HTML in Markdown (exports)", "allowHtml");
	layout->addLayout(form);
	auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
	layout->addWidget(buttons);
	QObject::connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
	QObject::connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
	if (dlg.exec() != QDialog::Accepted)
		return;
	g_settings.showToc = tocBox->isChecked();
	g_settings.syncScroll = sync->isChecked();
	g_settings.renderNonMarkdown = nonMd->isChecked();
	g_settings.theme = theme->currentIndex() == 1 ? QStringLiteral("Light") : theme->currentIndex() == 2 ? QStringLiteral("Dark") : QStringLiteral("Auto");
	g_settings.extensions = ext->text();
	g_settings.updateDelayMs = delay->value();
	g_settings.zoom = zoom->value() / 100.0;
	g_settings.customCssPath = css->text();
	g_settings.allowHtml = html->isChecked();
	g_settings.save();
	host().setMenuCheck(g_funcs[kToc], g_settings.showToc);
	host().setMenuCheck(g_funcs[kSync], g_settings.syncScroll);
	if (g_panel)
	{
		g_panel->applySettings();
		if (g_visible)
			g_panel->renderNow();
	}
}

void about()
{
	nplx::showAbout(NPLX_PORT_INFO, "A fast Markdown viewer with selectable text, table of contents,\nedit and show in source, show in preview and scroll sync.\nBy Maarten Grassmid. MIT License.");
}

FuncItem* menuItems()
{
	static bool built = false;
	if (built)
		return g_funcs;
	built = true;
	g_settings.load();
	struct Item
	{
		const char* name;
		PFUNCPLUGINCMD f;
		ShortcutKey* k;
		bool check;
	};
	const Item items[] = { { "Markdown Viewer", togglePanel, &g_keyToggle, false }, { "Table of Contents", toggleToc, nullptr, g_settings.showToc },
		{ "Synchronize Scrolling", toggleSync, nullptr, g_settings.syncScroll }, { "Show in Preview", showInPreview, &g_keyReveal, false },
		{ nullptr, nullptr, nullptr, false }, { "Export as HTML...", exportHtml, nullptr, false }, { "Export as PDF...", exportPdf, nullptr, false },
		{ "Print...", print, nullptr, false }, { nullptr, nullptr, nullptr, false }, { "Settings...", showSettings, nullptr, false },
		{ "About", about, nullptr, false } };
	for (int i = 0; i < 11; ++i)
		if (items[i].name)
		{
			nplx::setItemName(g_funcs[i], items[i].name);
			g_funcs[i]._pFunc = items[i].f;
			g_funcs[i]._pShKey = items[i].k;
			g_funcs[i]._init2Check = items[i].check;
		}
	return g_funcs;
}

void onNotify(SCNotification* n)
{
	switch (n->nmhdr.code)
	{
		case NPPN_TBMODIFICATION:
		{
			static const std::string icon = pluginDir() + "/markdown.png";
			toolbarIconsWithDarkMode tb{ nullptr, icon.c_str(), icon.c_str() };
			host().npp(NPPM_ADDTOOLBARICON_FORDARKMODE, static_cast<WPARAM>(g_funcs[kToggle]._cmdID), reinterpret_cast<LPARAM>(&tb));
			break;
		}
		case NPPN_BUFFERACTIVATED:
			clearSourceMark();
			[[fallthrough]];
		case NPPN_LANGCHANGED:
		case NPPN_FILERENAMED:
		case NPPN_FILESAVED:
			if (g_visible && g_panel)
				g_panel->schedule(true);
			break;
		case NPPN_DARKMODECHANGED:
			if (g_panel)
				g_panel->applyTheme();
			break;
		case SCN_MODIFIED:
			if (g_visible && g_panel && (n->modificationType & (SC_MOD_INSERTTEXT | SC_MOD_DELETETEXT)) && n->nmhdr.hwndFrom == host().currentView())
				g_panel->schedule(false);
			break;
		case SCN_UPDATEUI:
			if (g_visible && g_panel && n->nmhdr.hwndFrom == host().currentView())
				g_panel->onEditorScrolled();
			break;
		case NPPN_SHUTDOWN:
			g_settings.save();
			g_panel = nullptr; // NotePadLX owns the docked widget
			g_visible = false;
			break;
		default:
			break;
	}
}

LRESULT onMessage(UINT, WPARAM, LPARAM) { return TRUE; }
} // namespace

NPLX_PLUGIN_ENTRY_POINTS(kName, menuItems(), 11, onNotify, onMessage)

// NPLX: for the tests: the panel (rendered now); the source lines of a preview selection (the text `needle`) and
// Edit Selection in Source / Copy as Markdown on it; the HTML export
NPLX_PLUGIN_EXPORT void* nplxMarkLensWidget()
{
	if (g_panel)
		g_panel->renderNow();
	return static_cast<QWidget*>(g_panel.data());
}
NPLX_PLUGIN_EXPORT int nplxMarkLensSelect(const char* needle, int action, int* start, int* end)
{
	if (!g_panel)
		return 0;
	const QTextCursor c = g_panel->preview->document()->find(QString::fromUtf8(needle));
	if (c.isNull())
		return 0;
	const auto lines = g_panel->selectionLines(c);
	*start = lines.first;
	*end = lines.second;
	if (action == 1)
		g_panel->editInSource(c, true);
	else if (action == 2)
		g_panel->copyAsMarkdown(c);
	return 1;
}
NPLX_PLUGIN_EXPORT int nplxMarkLensToggleTask(int index)
{
	if (!g_panel)
		return 0;
	g_panel->toggleTask(index);
	return 1;
}
NPLX_PLUGIN_EXPORT int nplxMarkLensExportHtml(const char* path) { return g_panel && g_panel->writeHtml(QString::fromUtf8(path)); }
