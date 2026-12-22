// NotePadLX port of Markdown Features 1.0.1 (npp-markdown-features, 0langa). MIT License.
//
// An all-in-one Markdown plugin: a rendered view over the editor, a document outline panel, smart list and table
// editing, formatting commands, link tools, HTML export and copy, a table of contents, document cleanup and live
// statistics in the status bar.
//
// NPLX: upstream's core (src/core) and editing controllers (src/plugin/*Controller) are kept, sending to the editor
// through nmf_win.h; this file replaces upstream's Plugin.cpp and its Win32 UI:
//   - the rendered view is a Qt Markdown view (nplx::MarkdownPreview) laid over the editor view, in place of WebView2;
//     it keeps the reading position by the viewport ratio (no source positions in Qt's rendering), it has no print
//     command of its own (Print Rendered View prints the rendered document with Qt's print dialog)
//   - the outline panel and the settings dialog are Qt widgets; the menu is flat, its groups separated (upstream moved
//     them into submenus), and there is no toolbar button
//   - Tab in a table and Ctrl+V of a URL over a selection are taken from the editor views by an event filter (upstream
//     subclassed the Scintilla windows)

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QPointer>
#include <QPrintDialog>
#include <QPrinter>
#include <QPushButton>
#include <QScrollBar>
#include <QTextDocument>
#include <QTimer>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <memory>
#include <string>
#include <vector>

#include "MarkdownPreview.h"
#include "NplxPluginKit.h"
#include "PluginDockingQt.h"

#include "core/DocumentStats.h"
#include "core/MarkdownViewFeature.h"
#include "core/SettingsStore.h"
#include "core/Strings.h"
#include "core/TocGenerator.h"
#include "plugin/ExportController.h"
#include "plugin/FormattingController.h"
#include "plugin/LinkController.h"
#include "plugin/ListEditingController.h"
#include "plugin/TableEditingController.h"

namespace
{
using nplx::host;

const char* const kPluginName = "Markdown Features";

enum Command
{
	CmdToggle, CmdOutline, Sep1,
	CmdCheckbox, CmdRenumber, CmdSmartTyping, Sep2,
	CmdFormatTable, CmdInsertColumn, CmdDeleteColumn, CmdCycleAlignment, Sep3,
	CmdBold, CmdItalic, CmdStrikethrough, CmdInlineCode, CmdHeadingUp, CmdHeadingDown, CmdBlockquote, CmdCodeFence, Sep4,
	CmdInsertLink, CmdInsertImage, CmdFollowLink, CmdCheckLinks, Sep5,
	CmdExportHtml, CmdCopyHtml, CmdPrint, Sep6,
	CmdFormatDocument, CmdToc, Sep7,
	CmdSettings, CmdAbout,
	CommandCount
};

FuncItem g_items[CommandCount];
std::unique_ptr<nmf::SettingsStore> g_settingsStore;
nmf::AppSettings g_settings;
nmf::MarkdownViewFeature* g_markdownFeature = nullptr;
std::unique_ptr<nmf::MarkdownViewFeature> g_markdownFeatureOwner;
nmf::ListEditingController g_listEditing;
nmf::TableEditingController g_tableEditing;
nmf::FormattingController g_formatting;
nmf::LinkController g_links;
nmf::ExportController g_export;
bool g_initialized = false;
bool g_statusShowsStats = false;
QTimer* g_idleTimer = nullptr;

QWidget* widgetOf(void* handle) { return static_cast<QWidget*>(handle); }
QWidget* mainWindow()
{
	auto* npp = widgetOf(host().data()._nppHandle);
	return npp ? npp->window() : nullptr;
}

void setStatus(const std::wstring& text) { host().setStatus(nmf::WideToUtf8(text)); }

nmf::ActiveDocument activeDocument()
{
	void* scintilla = host().currentView();
	const bool utf8 = scintilla && host().sciOn(scintilla, SCI_GETCODEPAGE) == SC_CP_UTF8;
	return { scintilla, nmf::Utf8ToWide(host().currentPath()), utf8 };
}

std::string readDocumentText(const nmf::ActiveDocument& document)
{
	if (!document.scintilla)
		return {};
	const auto length = static_cast<size_t>(host().sciOn(document.scintilla, SCI_GETLENGTH));
	std::string bytes(length + 1, '\0');
	host().sciOn(document.scintilla, SCI_GETTEXT, bytes.size(), reinterpret_cast<LPARAM>(bytes.data()));
	bytes.resize(length);
	if (document.isUtf8)
		return bytes;
	return QString::fromLocal8Bit(bytes.data(), static_cast<qsizetype>(bytes.size())).toStdString();
}

bool isMarkdown(const nmf::ActiveDocument& document)
{
	return g_markdownFeature && nmf::EndsWithMarkdownExtension(document.path, g_markdownFeature->Settings().extensions);
}

std::string settingsPath()
{
	std::string root = host().pluginsConfigDir();
	if (root.empty())
		root = QDir::tempPath().toStdString();
	return root + "/NppMarkdownFeatures/settings.json";
}

// ---- the rendered view: a Markdown view over the editor view (upstream WebViewHost)
class RenderedView
{
public:
	void show(void* scintilla, const QString& markdown, const QString& baseDir, double ratio)
	{
		nplx::MarkdownPreview* preview = previewFor(scintilla);
		if (!preview)
			return;
		for (auto& p : _previews)
			if (p.preview && p.preview != preview)
				p.preview->hide();
		preview->setMarkdownText(markdown, baseDir);
		preview->setGeometry(widgetOf(scintilla)->rect());
		preview->show();
		preview->raise();
		const double target = ratio;
		QTimer::singleShot(0, preview, [preview, target] { preview->scrollToFraction(target); });
		_current = preview;
	}

	nmf::ScrollTarget hide()
	{
		nmf::ScrollTarget target = lastTarget();
		for (auto& p : _previews)
			if (p.preview)
				p.preview->hide();
		_current = nullptr;
		return target;
	}

	nmf::ScrollTarget lastTarget() const
	{
		nmf::ScrollTarget target;
		if (_current)
		{
			QScrollBar* bar = _current->verticalScrollBar();
			target.ratio = bar->maximum() > 0 ? double(bar->value()) / bar->maximum() : 0.0;
		}
		return target;
	}

	nplx::MarkdownPreview* current() const { return _current; }

	nplx::MarkdownPreview* previewOf(void* scintilla) const
	{
		for (const auto& p : _previews)
			if (p.scintilla == scintilla)
				return p.preview;
		return nullptr;
	}

private:
	// keeps the view the size of the editor view
	class Follower : public QObject
	{
	public:
		Follower(QWidget* editor, QWidget* preview) : QObject(preview), _editor(editor), _preview(preview) {}
	protected:
		bool eventFilter(QObject* watched, QEvent* event) override
		{
			if (watched == _editor && (event->type() == QEvent::Resize || event->type() == QEvent::Show))
				_preview->setGeometry(_editor->rect());
			return false;
		}
	private:
		QWidget* _editor;
		QWidget* _preview;
	};

	nplx::MarkdownPreview* previewFor(void* scintilla)
	{
		if (nplx::MarkdownPreview* existing = previewOf(scintilla))
			return existing;
		QWidget* editor = widgetOf(scintilla);
		if (!editor)
			return nullptr;
		auto* preview = new nplx::MarkdownPreview(editor);
		preview->setObjectName(QStringLiteral("MarkdownFeaturesView"));
		preview->openFile = [](const QString& path) {
			const std::wstring wide = path.toStdWString();
			host().npp(NPPM_DOOPEN, 0, reinterpret_cast<LPARAM>(wide.c_str()));
		};
		preview->hide();
		editor->installEventFilter(new Follower(editor, preview));
		_previews.push_back({ scintilla, preview });
		return preview;
	}

	struct Entry
	{
		void* scintilla;
		QPointer<nplx::MarkdownPreview> preview;
	};
	std::vector<Entry> _previews;
	QPointer<nplx::MarkdownPreview> _current;
};

RenderedView g_view;

void updateToggleCheck()
{
	if (g_markdownFeature)
		host().setMenuCheck(g_items[CmdToggle], g_markdownFeature->IsRenderedMode());
}

void saveSettings()
{
	if (g_settingsStore && g_markdownFeature)
	{
		g_markdownFeature->SaveSettings(g_settings);
		g_settingsStore->Save(g_settings);
	}
}

void syncExportRendererSettings()
{
	g_export.Renderer().SetTheme(nmf::WideToUtf8(g_settings.markdownView.theme));
	std::string css;
	QFile file(QString::fromStdWString(g_settings.markdownView.customCssPath));
	if (!g_settings.markdownView.customCssPath.empty() && file.open(QIODevice::ReadOnly))
		css = file.readAll().toStdString();
	g_export.Renderer().SetCustomCss(css);
}

// ---- the outline panel (upstream OutlinePanel)
class OutlinePanel : public QWidget
{
public:
	OutlinePanel() : QWidget(nullptr)
	{
		setObjectName(QStringLiteral("MarkdownFeaturesOutline"));
		auto* layout = new QVBoxLayout(this);
		layout->setContentsMargins(4, 4, 4, 4);
		_title = new QLabel(this);
		_title->setObjectName(QStringLiteral("document"));
		_filter = new QLineEdit(this);
		_filter->setObjectName(QStringLiteral("filter"));
		_filter->setPlaceholderText(QStringLiteral("Filter headings"));
		_filter->setClearButtonEnabled(true);
		_tree = new QTreeWidget(this);
		_tree->setObjectName(QStringLiteral("headings"));
		_tree->setHeaderHidden(true);
		_tree->setUniformRowHeights(true);
		layout->addWidget(_title);
		layout->addWidget(_filter);
		layout->addWidget(_tree, 1);
		connect(_filter, &QLineEdit::textChanged, this, [this] { rebuild(); });
		connect(_tree, &QTreeWidget::itemClicked, this, [this](QTreeWidgetItem* item) { jump(item); });
		connect(_tree, &QTreeWidget::itemActivated, this, [this](QTreeWidgetItem* item) { jump(item); });
	}

	void setOutline(const nmf::MarkdownOutline& outline, const QString& documentName, bool markdown)
	{
		if (markdown && outline.Headings() == _headings && documentName == _name && markdown == _markdown)
			return;
		_headings = outline.Headings();
		_name = documentName;
		_markdown = markdown;
		rebuild();
	}

protected:
	void showEvent(QShowEvent* event) override
	{
		QWidget::showEvent(event);
		visibilityChanged(true);
	}
	void hideEvent(QHideEvent* event) override
	{
		QWidget::hideEvent(event);
		visibilityChanged(false);
	}

private:
	static void visibilityChanged(bool visible)
	{
		if (!g_initialized)
			return;
		g_settings.outline.visible = visible;
		host().setMenuCheck(g_items[CmdOutline], visible);
		saveSettings();
	}

	void rebuild()
	{
		_tree->clear();
		if (!_markdown)
		{
			_title->setText(QStringLiteral("(not a Markdown document)"));
			return;
		}
		_title->setText(_name);
		const QString filter = _filter->text().trimmed();
		std::vector<std::pair<int, QTreeWidgetItem*>> stack; // level, item
		for (const auto& heading : _headings)
		{
			const QString text = QString::fromStdString(heading.text);
			auto* item = new QTreeWidgetItem(QStringList(text));
			item->setData(0, Qt::UserRole, heading.line);
			if (!filter.isEmpty())
			{
				if (!text.contains(filter, Qt::CaseInsensitive))
				{
					delete item;
					continue;
				}
				_tree->addTopLevelItem(item); // a flat list of the matches
				continue;
			}
			while (!stack.empty() && stack.back().first >= heading.level)
				stack.pop_back();
			if (stack.empty())
				_tree->addTopLevelItem(item);
			else
				stack.back().second->addChild(item);
			stack.emplace_back(heading.level, item);
		}
		_tree->expandAll();
	}

	static void jump(QTreeWidgetItem* item)
	{
		if (!item)
			return;
		const int line = item->data(0, Qt::UserRole).toInt();
		const auto document = activeDocument();
		if (!document.scintilla)
			return;
		host().sciOn(document.scintilla, SCI_ENSUREVISIBLE, line);
		host().sciOn(document.scintilla, SCI_GOTOLINE, line);
		const auto displayLine = host().sciOn(document.scintilla, SCI_VISIBLEFROMDOCLINE, line);
		host().sciOn(document.scintilla, SCI_SETFIRSTVISIBLELINE, displayLine);
		if (g_markdownFeature && g_markdownFeature->IsRenderedMode() && isMarkdown(document) && g_view.current())
		{
			const auto lines = host().sciOn(document.scintilla, SCI_GETLINECOUNT);
			g_view.current()->scrollToFraction(lines > 1 ? double(line) / double(lines - 1) : 0.0);
		}
		else
		{
			widgetOf(document.scintilla)->setFocus();
		}
	}

	QLabel* _title;
	QLineEdit* _filter;
	QTreeWidget* _tree;
	std::vector<nmf::MarkdownHeading> _headings;
	QString _name;
	bool _markdown = false;
};

QPointer<OutlinePanel> g_outline;
bool g_outlineRegistered = false;

bool outlineVisible() { return g_outline && g_outline->isVisible(); }

void updateOutlineNow()
{
	if (!outlineVisible())
		return;
	const auto document = activeDocument();
	const bool markdown = isMarkdown(document) && document.scintilla;
	nmf::MarkdownOutline outline;
	if (markdown)
		outline = nmf::MarkdownOutline::Parse(readDocumentText(document));
	g_outline->setOutline(outline, QFileInfo(QString::fromStdWString(document.path)).fileName(), markdown);
}

void showOutline(bool show)
{
	static DockedWidgetData data;
	if (!g_outline)
	{
		if (!show)
			return;
		g_outline = new OutlinePanel;
		data.hClient = g_outline.data();
		data.pszName = "Document Outline";
		data.dlgID = CmdOutline;
		data.uMask = DWS_DF_CONT_LEFT;
		data.pszModuleName = "MarkdownFeatures.so";
		host().npp(NPPM_DMMREGASDCKDLG, 0, reinterpret_cast<LPARAM>(&data));
		g_outlineRegistered = true;
	}
	host().npp(show ? NPPM_DMMSHOW : NPPM_DMMHIDE, 0, reinterpret_cast<LPARAM>(g_outline.data()));
	host().setMenuCheck(g_items[CmdOutline], show);
	if (show)
		updateOutlineNow();
}

// ---- live statistics and breadcrumb in the status bar
void updateStatsNow()
{
	const auto document = activeDocument();
	if (!isMarkdown(document) || !document.scintilla)
	{
		if (g_statusShowsStats)
		{
			setStatus(L"");
			g_statusShowsStats = false;
		}
		return;
	}
	const auto length = host().sciOn(document.scintilla, SCI_GETLENGTH);
	if (length > 4 * 1024 * 1024)
		return; // skip live stats for very large documents

	const auto text = readDocumentText(document);
	const auto lines = nmf::SplitLines(text);
	bool selection = false;
	nmf::DocumentStatistics stats;
	const auto selStart = static_cast<ptrdiff_t>(host().sciOn(document.scintilla, SCI_GETSELECTIONSTART));
	const auto selEnd = static_cast<ptrdiff_t>(host().sciOn(document.scintilla, SCI_GETSELECTIONEND));
	if (selEnd > selStart && static_cast<size_t>(selEnd) <= text.size())
	{
		selection = true;
		stats = nmf::ComputeStats(nmf::SplitLines(text.substr(static_cast<size_t>(selStart), static_cast<size_t>(selEnd - selStart))));
	}
	else
	{
		stats = nmf::ComputeStats(lines);
	}
	const auto caret = host().sciOn(document.scintilla, SCI_GETCURRENTPOS);
	const int caretLine = static_cast<int>(host().sciOn(document.scintilla, SCI_LINEFROMPOSITION, caret));
	const auto outline = nmf::MarkdownOutline::Parse(text);
	const auto chain = nmf::BreadcrumbChain(outline.Headings(), caretLine);

	std::wstring status;
	if (selection)
		status += L"Selection: ";
	status += std::to_wstring(stats.words) + L" words \u00B7 " + std::to_wstring(stats.characters) + L" chars";
	if (stats.readingMinutes > 0)
		status += L" \u00B7 ~" + std::to_wstring(stats.readingMinutes) + L" min";
	if (!chain.empty())
	{
		status += L" \u00B7 ";
		for (size_t index = 0; index < chain.size(); ++index)
		{
			if (index > 0)
				status += L" \u203A ";
			status += nmf::Utf8ToWide(chain[index]);
		}
	}
	setStatus(status);
	g_statusShowsStats = true;
}

void scheduleIdleUpdate()
{
	if (!g_idleTimer)
	{
		g_idleTimer = new QTimer;
		g_idleTimer->setSingleShot(true);
		g_idleTimer->setInterval(350);
		QObject::connect(g_idleTimer, &QTimer::timeout, [] {
			updateOutlineNow();
			updateStatsNow();
		});
	}
	g_idleTimer->start();
}

// ---- keys taken from the editor views (upstream ScintillaSubclassProc): Tab and Shift+Tab move between the cells of
// a table, Ctrl+V of a URL over a selection makes a link
class KeyFilter : public QObject
{
protected:
	bool eventFilter(QObject* watched, QEvent* event) override
	{
		if (!g_initialized || (event->type() != QEvent::KeyPress && event->type() != QEvent::ShortcutOverride))
			return false;
		auto* ke = static_cast<QKeyEvent*>(event);
		const auto mods = ke->modifiers() & (Qt::ShiftModifier | Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier);
		const auto document = activeDocument();
		if (watched != widgetOf(document.scintilla) || !isMarkdown(document))
			return false;
		if ((ke->key() == Qt::Key_Tab || ke->key() == Qt::Key_Backtab) && !(mods & (Qt::ControlModifier | Qt::AltModifier)))
		{
			if (event->type() == QEvent::ShortcutOverride || !g_tableEditing.SmartTabEnabled())
				return false;
			const bool backward = ke->key() == Qt::Key_Backtab || (mods & Qt::ShiftModifier);
			return g_tableEditing.NavigateCell(document.scintilla, !backward);
		}
		if (ke->key() == Qt::Key_V && mods == Qt::ControlModifier)
		{
			// the paste is a window shortcut of NotePadLX: the link is made when the shortcut is asked for, and the
			// key then kept from it
			if (event->type() == QEvent::ShortcutOverride)
			{
				if (g_links.HandlePaste(document.scintilla))
				{
					_swallowPaste = true;
					event->accept();
				}
				return false;
			}
			if (_swallowPaste)
			{
				_swallowPaste = false;
				return true;
			}
		}
		return false;
	}
private:
	bool _swallowPaste = false;
};

void installKeyFilter()
{
	static KeyFilter* filter = nullptr;
	if (filter)
		return;
	filter = new KeyFilter;
	for (void* view : { host().data()._scintillaMainHandle, host().data()._scintillaSecondHandle })
		if (QWidget* w = widgetOf(view))
			w->installEventFilter(filter);
}

void ensureInitialized()
{
	if (g_initialized || !host().data()._nppHandle)
		return;
	g_settingsStore = std::make_unique<nmf::SettingsStore>(std::filesystem::path(settingsPath()));
	g_settings = g_settingsStore->Load();

	g_markdownFeatureOwner = std::make_unique<nmf::MarkdownViewFeature>(
		readDocumentText,
		[](const nmf::ActiveDocument& document) {
			if (!document.scintilla)
				return 0.0;
			const double first = double(host().sciOn(document.scintilla, SCI_GETFIRSTVISIBLELINE));
			const double lines = double(host().sciOn(document.scintilla, SCI_GETLINECOUNT));
			const double onScreen = double(host().sciOn(document.scintilla, SCI_LINESONSCREEN));
			return std::clamp(first / std::max(1.0, lines - onScreen), 0.0, 1.0);
		},
		[](const nmf::ActiveDocument&) { return g_view.lastTarget(); },
		[](const nmf::ActiveDocument& document) {
			const auto display = host().sciOn(document.scintilla, SCI_GETFIRSTVISIBLELINE);
			return static_cast<int>(host().sciOn(document.scintilla, SCI_DOCLINEFROMVISIBLE, display));
		},
		[](HWND scintilla, const std::string&, const std::wstring& sourcePath, const nmf::ScrollTarget& target) {
			const auto document = activeDocument();
			const QString dir = QFileInfo(QString::fromStdWString(sourcePath)).absolutePath();
			g_view.show(scintilla, QString::fromStdString(readDocumentText(document)), dir, target.ratio);
		},
		[]() { return g_view.hide(); },
		[](const nmf::ActiveDocument& document, const nmf::ScrollTarget& target, const nmf::MarkdownOutline&) {
			// NPLX: by the viewport ratio
			if (!document.scintilla)
				return;
			const double lines = double(host().sciOn(document.scintilla, SCI_GETLINECOUNT));
			const double onScreen = double(host().sciOn(document.scintilla, SCI_LINESONSCREEN));
			const int first = static_cast<int>(std::max(0.0, lines - onScreen) * std::clamp(target.ratio, 0.0, 1.0));
			host().sciOn(document.scintilla, SCI_SETFIRSTVISIBLELINE, first);
		},
		[](const std::wstring& status) { setStatus(status); });
	g_markdownFeature = g_markdownFeatureOwner.get();
	g_markdownFeature->LoadSettings(g_settings);

	installKeyFilter();
	g_listEditing.SetSmartEnterEnabled(g_settings.listEditing.smartEnter);
	g_tableEditing.SetSmartTabEnabled(g_settings.tableEditing.smartTab);
	g_links.SetPasteUrlEnabled(g_settings.linkTools.pasteUrlAsLink);
	syncExportRendererSettings();
	host().setMenuCheck(g_items[CmdSmartTyping], g_settings.listEditing.smartEnter);
	g_initialized = true;
	g_markdownFeature->OnDocumentChanged(activeDocument());
	updateToggleCheck();
	if (g_settings.outline.visible)
		showOutline(true);
}

// ---- commands
void withMarkdown(void (*action)(void*))
{
	ensureInitialized();
	const auto document = activeDocument();
	if (isMarkdown(document) && document.scintilla)
		action(document.scintilla);
}

void toggleRenderedView()
{
	ensureInitialized();
	if (!g_markdownFeature)
		return;
	g_markdownFeature->OnCommand(nmf::PluginCommand::ToggleRenderedView, activeDocument());
	updateToggleCheck();
	saveSettings();
}

void toggleOutline()
{
	ensureInitialized();
	showOutline(!outlineVisible());
}

void toggleSmartTyping()
{
	ensureInitialized();
	const bool enabled = !g_listEditing.SmartEnterEnabled();
	g_listEditing.SetSmartEnterEnabled(enabled);
	g_tableEditing.SetSmartTabEnabled(enabled);
	g_links.SetPasteUrlEnabled(enabled);
	g_settings.listEditing.smartEnter = enabled;
	g_settings.tableEditing.smartTab = enabled;
	g_settings.linkTools.pasteUrlAsLink = enabled;
	host().setMenuCheck(g_items[CmdSmartTyping], enabled);
	saveSettings();
}

std::vector<std::string> readAllLines(void* scintilla)
{
	std::vector<std::string> lines;
	const int count = static_cast<int>(host().sciOn(scintilla, SCI_GETLINECOUNT));
	lines.reserve(static_cast<size_t>(count));
	for (int line = 0; line < count; ++line)
	{
		const auto length = static_cast<size_t>(host().sciOn(scintilla, SCI_LINELENGTH, line));
		std::string buffer(length + 1, '\0');
		host().sciOn(scintilla, SCI_GETLINE, line, reinterpret_cast<LPARAM>(buffer.data()));
		buffer.resize(length);
		while (!buffer.empty() && (buffer.back() == '\n' || buffer.back() == '\r'))
			buffer.pop_back();
		lines.push_back(buffer);
	}
	return lines;
}

void replaceWholeDocument(void* scintilla, const std::vector<std::string>& lines)
{
	const char* eol = "\n";
	switch (host().sciOn(scintilla, SCI_GETEOLMODE))
	{
		case SC_EOL_CRLF: eol = "\r\n"; break;
		case SC_EOL_CR: eol = "\r"; break;
		default: break;
	}
	std::string text;
	for (const auto& line : lines)
	{
		text += line;
		text += eol;
	}
	const auto caret = host().sciOn(scintilla, SCI_GETCURRENTPOS);
	const int caretLine = static_cast<int>(host().sciOn(scintilla, SCI_LINEFROMPOSITION, caret));
	host().sciOn(scintilla, SCI_BEGINUNDOACTION);
	host().sciOn(scintilla, SCI_SETTARGETRANGE, 0, host().sciOn(scintilla, SCI_GETLENGTH));
	host().sciOn(scintilla, SCI_REPLACETARGET, text.size(), reinterpret_cast<LPARAM>(text.data()));
	host().sciOn(scintilla, SCI_ENDUNDOACTION);
	const int newCount = static_cast<int>(host().sciOn(scintilla, SCI_GETLINECOUNT));
	host().sciOn(scintilla, SCI_GOTOLINE, std::min(caretLine, newCount - 1));
}

void insertUpdateToc()
{
	ensureInitialized();
	const auto document = activeDocument();
	if (!isMarkdown(document) || !document.scintilla)
		return;
	const auto lines = readAllLines(document.scintilla);
	const auto caret = host().sciOn(document.scintilla, SCI_GETCURRENTPOS);
	const int caretLine = static_cast<int>(host().sciOn(document.scintilla, SCI_LINEFROMPOSITION, caret));
	bool changed = false;
	const auto updated = nmf::UpdateToc(lines, caretLine, changed);
	if (changed)
	{
		replaceWholeDocument(document.scintilla, updated);
		setStatus(L"Markdown Features: table of contents updated");
	}
	else
	{
		setStatus(L"Markdown Features: table of contents already up to date");
	}
}

void formatDocument()
{
	ensureInitialized();
	const auto document = activeDocument();
	if (!isMarkdown(document) || !document.scintilla)
		return;
	const auto lines = readAllLines(document.scintilla);
	const auto cleaned = nmf::CleanupDocumentLines(lines, nmf::CleanupOptions{});
	auto normalizedInput = lines;
	while (!normalizedInput.empty() && normalizedInput.back().empty())
		normalizedInput.pop_back();
	if (cleaned == normalizedInput)
	{
		setStatus(L"Markdown Features: document already clean");
		return;
	}
	replaceWholeDocument(document.scintilla, cleaned);
	setStatus(L"Markdown Features: document formatted");
}

void followLink()
{
	ensureInitialized();
	const auto document = activeDocument();
	if (isMarkdown(document) && document.scintilla)
		setStatus(g_links.FollowLink(document.scintilla, host().data()._nppHandle, document.path));
}

void checkLinks()
{
	ensureInitialized();
	const auto document = activeDocument();
	if (!isMarkdown(document) || !document.scintilla)
		return;
	const auto result = g_links.CheckLinks(document.scintilla, document.path);
	if (!result.reportUtf8.empty())
	{
		host().npp(NPPM_MENUCOMMAND, 0, IDM_FILE_NEW);
		host().sci(SCI_SETTEXT, 0, reinterpret_cast<LPARAM>(result.reportUtf8.c_str()));
	}
	setStatus(result.status);
}

void exportHtml()
{
	ensureInitialized();
	const auto document = activeDocument();
	if (isMarkdown(document) && document.scintilla)
		setStatus(g_export.ExportHtml(document.scintilla, host().data()._nppHandle, document.path, readDocumentText(document)));
}

void copyAsHtml()
{
	ensureInitialized();
	const auto document = activeDocument();
	if (isMarkdown(document) && document.scintilla)
		setStatus(g_export.CopyAsHtml(document.scintilla, document.path, readDocumentText(document)));
}

// NPLX: the rendered document printed with Qt's print dialog (upstream: WebView2's)
void printRendered()
{
	ensureInitialized();
	const auto document = activeDocument();
	if (!isMarkdown(document) || !document.scintilla)
		return;
	const auto rendered = g_export.Renderer().Render(readDocumentText(document), document.path);
	QTextDocument printed;
	printed.setHtml(QString::fromStdString(rendered.documentHtml));
	QPrinter printer;
	QPrintDialog dialog(&printer, mainWindow());
	dialog.setObjectName(QStringLiteral("MarkdownFeaturesPrint"));
	if (dialog.exec() == QDialog::Accepted)
	{
		printed.print(&printer);
		setStatus(L"Markdown Features: printed");
	}
}

void openSettings()
{
	ensureInitialized();
	if (!g_markdownFeature || !g_settingsStore)
		return;
	auto settings = g_markdownFeature->Settings();

	QDialog dialog(mainWindow());
	dialog.setObjectName(QStringLiteral("MarkdownFeaturesSettings"));
	dialog.setWindowTitle(QStringLiteral("Markdown Features Settings"));
	auto* form = new QFormLayout;
	auto* mode = new QComboBox(&dialog);
	mode->setObjectName(QStringLiteral("defaultMode"));
	mode->addItems({ QStringLiteral("raw"), QStringLiteral("rendered") });
	mode->setCurrentIndex(settings.defaultMode == nmf::DisplayMode::Rendered ? 1 : 0);
	form->addRow(QStringLiteral("Default Markdown display"), mode);
	auto* extensions = new QLineEdit(&dialog);
	extensions->setObjectName(QStringLiteral("extensions"));
	QStringList list;
	for (const auto& ext : settings.extensions)
		list << QString::fromStdWString(ext);
	extensions->setText(list.join(QStringLiteral(", ")));
	form->addRow(QStringLiteral("Markdown extensions"), extensions);
	auto* theme = new QComboBox(&dialog);
	theme->setObjectName(QStringLiteral("theme"));
	theme->addItems({ QStringLiteral("auto (follow system)"), QStringLiteral("light"), QStringLiteral("dark") });
	theme->setCurrentIndex(settings.theme == L"light" ? 1 : settings.theme == L"dark" ? 2 : 0);
	form->addRow(QStringLiteral("Preview theme (export)"), theme);
	auto* cssRow = new QHBoxLayout;
	auto* css = new QLineEdit(QString::fromStdWString(settings.customCssPath), &dialog);
	css->setObjectName(QStringLiteral("customCss"));
	auto* browse = new QPushButton(QStringLiteral("..."), &dialog);
	QObject::connect(browse, &QPushButton::clicked, &dialog, [&] {
		const QString file = QFileDialog::getOpenFileName(&dialog, QStringLiteral("Custom CSS file"), css->text(),
			QStringLiteral("CSS files (*.css);;All files (*)"));
		if (!file.isEmpty())
			css->setText(file);
	});
	cssRow->addWidget(css, 1);
	cssRow->addWidget(browse);
	form->addRow(QStringLiteral("Custom CSS file (optional)"), cssRow);
	form->addRow(new QLabel(QStringLiteral("Toggle scope: global \u00B7 Refresh: on save"), &dialog));
	auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
	QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
	QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
	auto* layout = new QVBoxLayout(&dialog);
	layout->addLayout(form);
	layout->addWidget(buttons);
	if (dialog.exec() != QDialog::Accepted)
		return;

	settings.defaultMode = mode->currentIndex() == 1 ? nmf::DisplayMode::Rendered : nmf::DisplayMode::Raw;
	settings.extensions.clear();
	for (QString ext : extensions->text().split(QLatin1Char(','), Qt::SkipEmptyParts))
	{
		ext = ext.trimmed().toLower();
		if (ext.isEmpty())
			continue;
		if (!ext.startsWith(QLatin1Char('.')))
			ext.prepend(QLatin1Char('.'));
		settings.extensions.push_back(ext.toStdWString());
	}
	if (settings.extensions.empty())
		settings.extensions = { L".md", L".markdown" };
	settings.theme = theme->currentIndex() == 1 ? L"light" : theme->currentIndex() == 2 ? L"dark" : L"auto";
	settings.customCssPath = css->text().trimmed().toStdWString();
	settings.toggleScope = L"global";
	settings.refreshMode = L"onSave";

	g_markdownFeature->UpdateSettings(settings);
	g_settings.markdownView = settings;
	syncExportRendererSettings();
	g_markdownFeature->OnCommand(nmf::PluginCommand::RefreshRenderedView, activeDocument());
	updateToggleCheck();
	saveSettings();
}

void about()
{
	nplx::showAbout(NPLX_PORT_INFO, "Rendering, navigation, editing assistance, tables, links, export and cleanup for Markdown, in one plugin.\nMIT License.");
}

void setItem(int index, const char* name, PFUNCPLUGINCMD fn, ShortcutKey* key = nullptr, bool checked = false)
{
	nplx::setItemName(g_items[index], name);
	g_items[index]._pFunc = fn;
	g_items[index]._pShKey = key;
	g_items[index]._init2Check = checked;
}

FuncItem* menuItems()
{
	static bool done = false;
	if (done)
		return g_items;
	done = true;
	static ShortcutKey toggleKey{ true, false, true, 'M' };
	static ShortcutKey outlineKey{ true, false, true, 'O' };
	static ShortcutKey checkboxKey{ true, false, true, 'X' };
	static ShortcutKey formatTableKey{ true, false, true, 'T' };
	static ShortcutKey boldKey{ true, true, false, 'B' };
	static ShortcutKey italicKey{ true, true, false, 'I' };
	static ShortcutKey strikeKey{ true, true, false, 'U' };
	static ShortcutKey codeKey{ true, true, false, 'C' };
	static ShortcutKey quoteKey{ true, true, false, 'Q' };
	static ShortcutKey fenceKey{ true, true, false, 'F' };
	static ShortcutKey linkKey{ true, true, false, 'L' };
	static ShortcutKey followKey{ true, true, false, 'G' };
	setItem(CmdToggle, "Toggle Rendered View", toggleRenderedView, &toggleKey);
	setItem(CmdOutline, "Document Outline", toggleOutline, &outlineKey);
	setItem(CmdCheckbox, "Toggle Task Checkbox", [] { withMarkdown([](void* s) { g_listEditing.ToggleCheckbox(s); }); }, &checkboxKey);
	setItem(CmdRenumber, "Renumber List", [] { withMarkdown([](void* s) { g_listEditing.RenumberAtCaret(s); }); });
	setItem(CmdSmartTyping, "Smart Typing (Lists, Tables)", toggleSmartTyping, nullptr, true);
	setItem(CmdFormatTable, "Format Table", [] { withMarkdown([](void* s) { g_tableEditing.FormatTableAtCaret(s); }); }, &formatTableKey);
	setItem(CmdInsertColumn, "Table: Insert Column", [] { withMarkdown([](void* s) { g_tableEditing.InsertColumn(s); }); });
	setItem(CmdDeleteColumn, "Table: Delete Column", [] { withMarkdown([](void* s) { g_tableEditing.DeleteColumn(s); }); });
	setItem(CmdCycleAlignment, "Table: Cycle Column Alignment", [] { withMarkdown([](void* s) { g_tableEditing.CycleColumnAlignment(s); }); });
	setItem(CmdBold, "Bold", [] { withMarkdown([](void* s) { g_formatting.ToggleInlineMarker(s, "**"); }); }, &boldKey);
	setItem(CmdItalic, "Italic", [] { withMarkdown([](void* s) { g_formatting.ToggleInlineMarker(s, "*"); }); }, &italicKey);
	setItem(CmdStrikethrough, "Strikethrough", [] { withMarkdown([](void* s) { g_formatting.ToggleInlineMarker(s, "~~"); }); }, &strikeKey);
	setItem(CmdInlineCode, "Inline Code", [] { withMarkdown([](void* s) { g_formatting.ToggleInlineMarker(s, "`"); }); }, &codeKey);
	setItem(CmdHeadingUp, "Heading Level Up", [] { withMarkdown([](void* s) { g_formatting.ChangeHeading(s, 1); }); });
	setItem(CmdHeadingDown, "Heading Level Down", [] { withMarkdown([](void* s) { g_formatting.ChangeHeading(s, -1); }); });
	setItem(CmdBlockquote, "Toggle Blockquote", [] { withMarkdown([](void* s) { g_formatting.ToggleBlockquote(s); }); }, &quoteKey);
	setItem(CmdCodeFence, "Insert Code Fence", [] { withMarkdown([](void* s) { g_formatting.InsertCodeFence(s); }); }, &fenceKey);
	setItem(CmdInsertLink, "Insert Link", [] { withMarkdown([](void* s) { g_links.InsertLink(s, false); }); }, &linkKey);
	setItem(CmdInsertImage, "Insert Image", [] { withMarkdown([](void* s) { g_links.InsertLink(s, true); }); });
	setItem(CmdFollowLink, "Follow Link", followLink, &followKey);
	setItem(CmdCheckLinks, "Check Links", checkLinks);
	setItem(CmdExportHtml, "Export HTML...", exportHtml);
	setItem(CmdCopyHtml, "Copy as HTML", copyAsHtml);
	setItem(CmdPrint, "Print Rendered View...", printRendered);
	setItem(CmdFormatDocument, "Format Document", formatDocument);
	setItem(CmdToc, "Insert/Update TOC", insertUpdateToc);
	setItem(CmdSettings, "Settings...", openSettings);
	setItem(CmdAbout, "About", about);
	return g_items;
}

void notifyDocumentChanged()
{
	ensureInitialized();
	if (!g_markdownFeature)
		return;
	g_markdownFeature->OnDocumentChanged(activeDocument());
	updateToggleCheck();
	updateOutlineNow();
	updateStatsNow();
}

bool fromEditor(const SCNotification* n)
{
	const NppData& d = host().data();
	return n->nmhdr.hwndFrom == d._scintillaMainHandle || n->nmhdr.hwndFrom == d._scintillaSecondHandle;
}

void onNotify(SCNotification* n)
{
	switch (n->nmhdr.code)
	{
		case NPPN_READY:
			ensureInitialized();
			break;
		case NPPN_BUFFERACTIVATED:
		case NPPN_LANGCHANGED:
		case NPPN_FILEOPENED:
		case NPPN_FILECLOSED:
			if (n->nmhdr.hwndFrom == host().data()._nppHandle)
				notifyDocumentChanged();
			break;
		case NPPN_FILESAVED:
			if (n->nmhdr.hwndFrom == host().data()._nppHandle && g_markdownFeature)
			{
				g_markdownFeature->OnFileSaved(activeDocument());
				saveSettings();
			}
			break;
		case NPPN_SHUTDOWN:
			if (n->nmhdr.hwndFrom == host().data()._nppHandle)
			{
				saveSettings();
				delete g_idleTimer;
				g_idleTimer = nullptr;
			}
			break;
		case SCN_MODIFIED:
			if (g_initialized && fromEditor(n) && (n->modificationType & (SC_MOD_INSERTTEXT | SC_MOD_DELETETEXT)))
				scheduleIdleUpdate();
			break;
		case SCN_UPDATEUI:
			if (g_initialized && fromEditor(n))
				scheduleIdleUpdate();
			break;
		case SCN_CHARADDED:
			if (g_initialized && fromEditor(n))
			{
				const auto document = activeDocument();
				if (isMarkdown(document) && document.scintilla == n->nmhdr.hwndFrom)
					g_listEditing.OnCharAdded(document.scintilla, n->ch);
			}
			break;
		default:
			break;
	}
}

LRESULT onMessage(UINT, WPARAM, LPARAM) { return TRUE; }
}

// NPLX: for the tests, the rendered view over an editor view and the outline panel
NPLX_PLUGIN_EXPORT QWidget* nplxMarkdownFeaturesView(int view)
{
	return g_view.previewOf(view == 1 ? host().data()._scintillaSecondHandle : host().data()._scintillaMainHandle);
}

NPLX_PLUGIN_EXPORT QWidget* nplxMarkdownFeaturesOutline() { return g_outline.data(); }

NPLX_PLUGIN_ENTRY_POINTS(kPluginName, menuItems(), CommandCount, onNotify, onMessage)
