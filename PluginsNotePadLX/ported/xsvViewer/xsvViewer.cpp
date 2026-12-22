// xsvViewer++ for NotePadLX
// Copyright (C) 2026 Markus Galhuber. GNU General Public License v3 (LICENSE).
// https://github.com/mgalhu/xsvViewer
//
// NPLX: xsvViewer++ 1.0.1. The core (upstream/core: the parser, dialect detection, filters, sorting, statistics,
// export, the options and layouts files) is upstream's, unchanged but for the line end of Export.cpp. Document.cpp
// is upstream's with the text read from a pointer and QString for the encodings. The Win32 grid, its host, the
// dialogs and the Notepad++ glue are rewritten on Qt with upstream's behaviour: a table over the editor of a view
// (Ctrl+Alt+T), or in a docked panel (Ctrl+Alt+Shift+T), the text under a table locked, refreshed as the text
// changes, layouts remembered per file in xsvViewer.layouts.ini and the options in xsvViewer.ini (the plugins config
// folder, upstream's keys).
// Differences: layouts are keyed by the exact path (Linux paths are case-sensitive); the User Guide opens in the
// editor from the plugin folder; 8-bit documents are read as Latin-1; copies and exports end lines with LF.

#include <QApplication>
#include <QCheckBox>
#include <QColorDialog>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFontDialog>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QLineEdit>
#include <QListWidget>
#include <QPointer>
#include <QPushButton>
#include <QScrollArea>
#include <QSpinBox>
#include <QTabWidget>
#include <QTimer>
#include <QVBoxLayout>

#include <dlfcn.h>

#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <sstream>

#include "Document.h"
#include "Ini.h"
#include "NplxPluginKit.h"
#include "Options.h"
#include "Plugin.h"
#include "PluginDockingQt.h"
#include "TableView.h"

using namespace xsv;
using nplx::host;

namespace
{
	constexpr const char* kPluginName = "xsvViewer++";
	constexpr size_t kMaxRememberedFiles = 500;
	constexpr int kRefreshDelayMs = 300;
	constexpr int kRefreshDelayLargeMs = 2000;
	constexpr size_t kLargeDocument = 32 * 1024 * 1024;

	enum CommandIndex
	{
		CmdToggle,
		CmdPanel,
		CmdSeparator1,
		CmdColumns,
		CmdOptions,
		CmdSeparator2,
		CmdExportCsv,
		CmdExportTsv,
		CmdExportMarkdown,
		CmdSeparator3,
		CmdReset,
		CmdGuide,
		CmdAbout,
		CmdCount
	};

	struct EditorView
	{
		NppHandle scintilla = nullptr;
		QPointer<TableHost> host;
		bool covered = false;
	};

	FuncItem g_items[CmdCount];
	ShortcutKey g_toggleKey{ true, true, false, 'T' };
	ShortcutKey g_panelKey{ true, true, true, 'T' };
	Options g_options;
	Ini g_layouts;
	std::string g_parsingKey;
	std::string g_configDir;
	bool g_dark = false;
	bool g_ready = false;
	bool g_initialized = false;
	bool g_shuttingDown = false;
	std::map<uintptr_t, std::unique_ptr<Document>> g_documents;
	EditorView g_views[2];
	QPointer<TableHost> g_panel;
	QTimer* g_refreshTimer = nullptr;

	QWidget* widgetOf(NppHandle h) { return static_cast<QWidget*>(h); }
	LRESULT npp(UINT message, WPARAM wParam = 0, LPARAM lParam = 0) { return host().npp(message, wParam, lParam); }
	LRESULT sci(NppHandle view, UINT message, WPARAM wParam = 0, LPARAM lParam = 0) { return host().sciOn(view, message, wParam, lParam); }
	int activeView() { return static_cast<int>(npp(NPPM_GETCURRENTVIEW)) == SUB_VIEW ? SUB_VIEW : MAIN_VIEW; }
	bool panelVisible() { return g_panel && g_panel->isVisible(); }

	std::string pathOf(uintptr_t buffer)
	{
		char path[4096] = {};
		npp(NPPM_GETFULLPATHFROMBUFFERID_UTF8, buffer, reinterpret_cast<LPARAM>(path));
		return path;
	}

	bool readDocument(Document& document, NppHandle scintilla)
	{
		const size_t length = static_cast<size_t>(sci(scintilla, SCI_GETLENGTH));
		const char* text = reinterpret_cast<const char*>(sci(scintilla, SCI_GETCHARACTERPOINTER));
		return document.readFrom(text, length, static_cast<unsigned>(sci(scintilla, SCI_GETCODEPAGE)));
	}

	// ---- settings on disk
	std::string readFile(const std::string& path)
	{
		std::ifstream file(path, std::ios::binary);
		std::stringstream content;
		content << file.rdbuf();
		return content.str();
	}
	void writeFile(const std::string& path, const std::string& content)
	{
		std::ofstream file(path, std::ios::binary | std::ios::trunc);
		file.write(content.data(), static_cast<std::streamsize>(content.size()));
	}
	std::string optionsPath() { return g_configDir + "/xsvViewer.ini"; }
	std::string layoutsPath() { return g_configDir + "/xsvViewer.layouts.ini"; }
	std::string sectionFor(const Document& document) { return document.path(); }
	bool isFileOnDisk(const Document& document) { return document.path().find('/') != std::string::npos; }

	void rememberLayout(Document& document)
	{
		if (!g_options.rememberLayout || !document.layoutDirty() || !isFileOnDisk(document) || !document.loaded())
			return;
		const std::string section = sectionFor(document);
		g_layouts.removeSection(section); // re-adding moves it to the end, the most recent place
		saveLayout(document.layout(), g_layouts, section);
		document.markLayoutSaved();
		const std::vector<std::string> sections = g_layouts.sections();
		for (size_t i = 0; i + kMaxRememberedFiles < sections.size(); ++i)
			g_layouts.removeSection(sections[i]);
	}

	// ---- which documents exist
	bool matchesAutoOpen(const Document& document)
	{
		if (!g_options.autoOpen || !isFileOnDisk(document))
			return false;
		const std::string extension = document.extension();
		if (extension.empty())
			return false;
		std::string_view list = g_options.extensions;
		while (!list.empty())
		{
			const size_t split = list.find(';');
			std::string entry(list.substr(0, split));
			std::transform(entry.begin(), entry.end(), entry.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
			if (entry == extension)
				return true;
			if (split == std::string_view::npos)
				break;
			list.remove_prefix(split + 1);
		}
		return false;
	}

	// create == false still creates the entry for a file that opens as a table by itself
	Document* documentFor(uintptr_t buffer, bool create)
	{
		const auto found = g_documents.find(buffer);
		if (found != g_documents.end())
			return found->second.get();
		auto document = std::make_unique<Document>(buffer);
		document->setPath(pathOf(buffer));
		const bool automatic = matchesAutoOpen(*document);
		if (!automatic && !create)
			return nullptr;
		document->tableMode = automatic;
		DocLayout layout;
		if (g_options.rememberLayout && isFileOnDisk(*document) && loadLayout(g_layouts, sectionFor(*document), layout))
			document->layout() = std::move(layout);
		return g_documents.emplace(buffer, std::move(document)).first->second.get();
	}

	uintptr_t bufferInView(int view)
	{
		const int index = static_cast<int>(npp(NPPM_GETCURRENTDOCINDEX, 0, view));
		return index < 0 ? 0 : static_cast<uintptr_t>(npp(NPPM_GETBUFFERIDFROMPOS, static_cast<WPARAM>(index), view));
	}

	// ---- keeping the editor and the overlays together
	class ViewWatcher : public QObject
	{
	public:
		explicit ViewWatcher(int index) : index_(index) {}

	protected:
		bool eventFilter(QObject* o, QEvent* e) override
		{
			EditorView& view = g_views[index_];
			if (!view.host || o != widgetOf(view.scintilla))
				return false;
			if (e->type() == QEvent::Resize || e->type() == QEvent::Show)
				view.host->setGeometry(widgetOf(view.scintilla)->rect());
			else if (e->type() == QEvent::FocusIn && view.covered)
				QTimer::singleShot(0, view.host, [h = view.host] {
					if (h && h->isVisible())
						h->grid()->setFocus();
				});
			return false;
		}

	private:
		int index_;
	};

	void lockDocument(Document& document, NppHandle scintilla)
	{
		if (!document.readOnlyApplied)
		{
			document.wasReadOnly = sci(scintilla, SCI_GETREADONLY) != 0;
			document.readOnlyApplied = true;
		}
		sci(scintilla, SCI_SETREADONLY, 1);
	}

	void unlockDocument(Document& document, NppHandle scintilla)
	{
		if (!document.readOnlyApplied)
			return;
		sci(scintilla, SCI_SETREADONLY, document.wasReadOnly ? 1 : 0);
		document.readOnlyApplied = false;
	}

	void cover(EditorView& view, Document& document)
	{
		QApplication::setOverrideCursor(Qt::WaitCursor);
		readDocument(document, view.scintilla);
		QApplication::restoreOverrideCursor();
		lockDocument(document, view.scintilla);
		view.host->attach(&document);
		view.covered = true;
		QWidget* editor = widgetOf(view.scintilla);
		view.host->setGeometry(editor->rect());
		view.host->show();
		view.host->raise();
		if (editor->hasFocus())
			view.host->grid()->setFocus();
	}

	void uncover(EditorView& view)
	{
		if (!view.covered)
			return;
		view.covered = false;
		QWidget* focus = QApplication::focusWidget();
		const bool hadFocus = focus && (focus == view.host || view.host->isAncestorOf(focus));
		view.host->hide();
		view.host->attach(nullptr);
		if (hadFocus)
			widgetOf(view.scintilla)->setFocus();
	}

	void syncView(int index)
	{
		EditorView& view = g_views[index];
		if (!view.host)
			return;
		const uintptr_t buffer = widgetOf(view.scintilla)->isVisible() ? bufferInView(index) : 0;
		Document* document = buffer ? documentFor(buffer, false) : nullptr;
		if (document && document->tableMode)
			cover(view, *document);
		else
			uncover(view);
	}

	void syncPanel()
	{
		if (!panelVisible())
			return;
		const int view = activeView();
		const uintptr_t buffer = bufferInView(view);
		Document* document = buffer ? documentFor(buffer, true) : nullptr;
		if (document)
			readDocument(*document, g_views[view].scintilla);
		g_panel->attach(document);
	}

	void updateMenuChecks()
	{
		const uintptr_t buffer = bufferInView(activeView());
		const auto found = g_documents.find(buffer);
		host().setMenuCheck(g_items[CmdToggle], found != g_documents.end() && found->second->tableMode);
		host().setMenuCheck(g_items[CmdPanel], panelVisible());
	}

	void syncAll()
	{
		if (!g_ready || g_shuttingDown)
			return;
		syncView(MAIN_VIEW);
		syncView(SUB_VIEW);
		syncPanel();
		updateMenuChecks();
	}

	void moveCaretTo(NppHandle scintilla, size_t offset)
	{
		sci(scintilla, SCI_GOTOPOS, offset);
		sci(scintilla, SCI_SCROLLCARET);
	}

	size_t offsetOfCell(const Document& document, size_t row, size_t column)
	{
		const Table& table = document.table();
		if (row >= table.rowCount())
			return 0;
		std::vector<Cell> cells;
		table.readRow(row, cells);
		return column < cells.size() ? cells[column].offset : table.rowOffset(row);
	}

	void selectCaretCell(Document& document, NppHandle scintilla)
	{
		size_t row = 0, column = 0;
		const size_t caret = static_cast<size_t>(sci(scintilla, SCI_GETCURRENTPOS));
		if (document.table().locate(caret, row, column) && document.revealRow(row))
			document.requestRevealColumn(column);
	}

	void leaveTable(Document& document, int index, bool keepCursorCell)
	{
		EditorView& view = g_views[index];
		size_t offset = SIZE_MAX;
		if (keepCursorCell && document.viewRows() && document.visibleColumns())
			offset = offsetOfCell(document, document.sourceRow(document.selection.cursorRow), document.fileColumn(document.selection.cursorColumn));
		document.tableMode = false;
		unlockDocument(document, view.scintilla);
		uncover(view);
		if (offset != SIZE_MAX)
			moveCaretTo(view.scintilla, offset);
		widgetOf(view.scintilla)->setFocus();
	}

	void applyTheme() { g_dark = g_options.theme == Theme::Dark || (g_options.theme == Theme::FollowNotepad && npp(NPPM_ISDARKMODEENABLED) != 0); }

	void initialize()
	{
		if (g_initialized)
			return;
		g_initialized = true;
		g_configDir = host().pluginsConfigDir();
		std::filesystem::create_directories(g_configDir);
		Ini ini;
		ini.parse(readFile(optionsPath()));
		loadOptions(ini, g_options);
		g_layouts.parse(readFile(layoutsPath()));
		applyTheme();
		g_views[MAIN_VIEW].scintilla = host().data()._scintillaMainHandle;
		g_views[SUB_VIEW].scintilla = host().data()._scintillaSecondHandle;
		for (int i : { MAIN_VIEW, SUB_VIEW })
		{
			EditorView& view = g_views[i];
			QWidget* editor = widgetOf(view.scintilla);
			view.host = new TableHost(TableHost::Mode::InTab, editor);
			view.host->hide();
			view.host->optionsChanged();
			editor->installEventFilter(new ViewWatcher(i));
		}
		g_refreshTimer = new QTimer(qApp);
		g_refreshTimer->setSingleShot(true);
		QObject::connect(g_refreshTimer, &QTimer::timeout, g_refreshTimer, [] {
			if (g_shuttingDown)
				return;
			for (EditorView& view : g_views)
			{
				Document* document = view.covered && view.host ? view.host->document() : nullptr;
				if (!document)
					continue;
				if (g_options.autoRefresh)
					readDocument(*document, view.scintilla);
				lockDocument(*document, view.scintilla); // a reload from disk clears the flag
			}
			if (g_options.autoRefresh)
				syncPanel();
		});
	}

	void shutdown()
	{
		g_shuttingDown = true;
		if (g_refreshTimer)
			g_refreshTimer->stop();
		for (auto& [buffer, document] : g_documents)
			rememberLayout(*document);
		plugin::saveOptions();
		if (g_initialized)
			writeFile(layoutsPath(), g_layouts.serialize());
		for (EditorView& view : g_views)
			if (view.host)
				view.host->attach(nullptr);
		if (g_panel)
			g_panel->attach(nullptr);
	}

	void scheduleRefresh(NppHandle scintilla)
	{
		if (!g_refreshTimer)
			return;
		const size_t length = static_cast<size_t>(sci(scintilla, SCI_GETLENGTH));
		g_refreshTimer->start(length > kLargeDocument ? kRefreshDelayLargeMs : kRefreshDelayMs);
	}

	EditorView* viewOf(void* scintilla)
	{
		for (EditorView& view : g_views)
			if (view.scintilla == scintilla)
				return &view;
		return nullptr;
	}

	void forgetDocument(uintptr_t buffer)
	{
		const auto found = g_documents.find(buffer);
		if (found == g_documents.end())
			return;
		rememberLayout(*found->second);
		writeFile(layoutsPath(), g_layouts.serialize());
		for (EditorView& view : g_views)
		{
			if (view.host && view.host->document() == found->second.get())
			{
				// a clone may live on in the other view, and the lock is on the shared text
				unlockDocument(*found->second, view.scintilla);
				uncover(view);
			}
		}
		if (g_panel && g_panel->document() == found->second.get())
			g_panel->attach(nullptr);
		g_documents.erase(found);
	}

	Document* activeDocument()
	{
		const int view = activeView();
		const uintptr_t buffer = bufferInView(view);
		Document* document = buffer ? documentFor(buffer, true) : nullptr;
		if (document)
			readDocument(*document, g_views[view].scintilla);
		return document;
	}

	QWidget* mainWindow() { return widgetOf(host().data()._nppHandle)->window(); }

	// ---- menu commands
	void commandToggle() { plugin::toggleTable(); }

	void commandPanel()
	{
		initialize();
		static DockedWidgetData data;
		if (!g_panel)
		{
			g_panel = new TableHost(TableHost::Mode::Panel, nullptr);
			g_panel->optionsChanged();
			data.hClient = g_panel.data();
			data.pszName = kPluginName;
			data.dlgID = CmdPanel;
			data.uMask = DWS_DF_CONT_BOTTOM;
			data.pszModuleName = "xsvViewer.so";
			npp(NPPM_DMMREGASDCKDLG, 0, reinterpret_cast<LPARAM>(&data));
			npp(NPPM_DMMSHOW, 0, reinterpret_cast<LPARAM>(g_panel.data()));
		}
		else
		{
			const bool show = !panelVisible();
			npp(show ? NPPM_DMMSHOW : NPPM_DMMHIDE, 0, reinterpret_cast<LPARAM>(g_panel.data()));
			if (!show)
				g_panel->attach(nullptr);
		}
		syncPanel();
		updateMenuChecks();
		// the panel accompanies the text, so typing carries on where it was
		EditorView& view = g_views[activeView()];
		if (g_ready && !view.covered)
			widgetOf(view.scintilla)->setFocus();
	}

	void commandColumns()
	{
		initialize();
		if (Document* document = activeDocument())
			plugin::showColumnsDialog(*document, mainWindow());
	}
	void commandOptions()
	{
		initialize();
		plugin::showOptionsDialog(mainWindow());
	}
	void commandExport(ExportFormat format)
	{
		initialize();
		if (Document* document = activeDocument())
			plugin::exportView(*document, format);
	}
	void commandExportCsv() { commandExport(ExportFormat::Csv); }
	void commandExportTsv() { commandExport(ExportFormat::Tsv); }
	void commandExportMarkdown() { commandExport(ExportFormat::Markdown); }
	void commandReset() { plugin::resetLayout(); }

	std::string pluginDir()
	{
		Dl_info info{};
		if (!::dladdr(reinterpret_cast<void*>(&pluginDir), &info) || !info.dli_fname)
			return {};
		return std::filesystem::path(info.dli_fname).parent_path().string();
	}

	void commandGuide()
	{
		const std::string guide = pluginDir() + "/docs/USER_GUIDE.md";
		if (std::filesystem::exists(guide))
			npp(NPPM_DOOPEN_UTF8, 0, reinterpret_cast<LPARAM>(guide.c_str()));
		else
			nplx::openUrl("https://github.com/mgalhu/xsvViewer/blob/main/docs/USER_GUIDE.md");
	}

	void commandAbout()
	{
		nplx::showAbout(NPLX_PORT_INFO, "Shows delimited text files as an adjustable table.\nCtrl+Alt+T\ttable / text\nCtrl+Alt+Shift+T\tdocked panel\nCtrl+F\tfilter rows\nCtrl+Shift+L\tcolumn filters\nEnter\tshow the cell in the text\nCtrl+C\tcopy,  Ctrl+Shift+C  with header\nCtrl+wheel\tzoom\nRight-click a column header for its settings.\nPlugins > xsvViewer++ > User Guide has everything else.\nCopyright (C) 2026 Markus Galhuber. GPL-3.0.");
	}

	FuncItem* menuItems()
	{
		static bool done = false;
		if (!done)
		{
			done = true;
			auto add = [](CommandIndex index, const char* name, PFUNCPLUGINCMD fn, ShortcutKey* key = nullptr) {
				nplx::setItemName(g_items[index], name);
				g_items[index]._pFunc = fn;
				g_items[index]._pShKey = key;
			};
			add(CmdToggle, "Table / Text", commandToggle, &g_toggleKey);
			add(CmdPanel, "Table Panel", commandPanel, &g_panelKey);
			add(CmdSeparator1, "-", nullptr);
			add(CmdColumns, "Columns...", commandColumns);
			add(CmdOptions, "Options...", commandOptions);
			add(CmdSeparator2, "-", nullptr);
			add(CmdExportCsv, "Export View as CSV", commandExportCsv);
			add(CmdExportTsv, "Export View as TSV", commandExportTsv);
			add(CmdExportMarkdown, "Export View as Markdown", commandExportMarkdown);
			add(CmdSeparator3, "-", nullptr);
			add(CmdReset, "Reset Layout of This File", commandReset);
			add(CmdGuide, "User Guide", commandGuide);
			add(CmdAbout, "About", commandAbout);
		}
		return g_items;
	}

	void onNotify(SCNotification* notification)
	{
		const auto& header = notification->nmhdr;
		switch (header.code)
		{
			case NPPN_READY:
				initialize();
				g_ready = true;
				syncAll();
				break;
			case NPPN_BUFFERACTIVATED: syncAll(); break;
			case NPPN_FILERENAMED:
			case NPPN_FILESAVED:
			{ // Save As changes the path too
				const auto found = g_documents.find(header.idFrom);
				if (found != g_documents.end())
					found->second->setPath(pathOf(header.idFrom));
				break;
			}
			case NPPN_FILEBEFORECLOSE: forgetDocument(header.idFrom); break;
			case NPPN_READONLYCHANGED:
			{
				const auto found = g_documents.find(reinterpret_cast<uintptr_t>(header.hwndFrom)); // a buffer, not a window
				if (found == g_documents.end() || !found->second->tableMode)
					break;
				// the host just rewrote the flag; remember the user's choice and keep the table locked
				found->second->wasReadOnly = (header.idFrom & DOCSTATUS_READONLY) != 0;
				for (EditorView& view : g_views)
					if (view.covered && view.host && view.host->document() == found->second.get())
						sci(view.scintilla, SCI_SETREADONLY, 1);
				break;
			}
			case NPPN_DARKMODECHANGED:
				if (g_initialized)
					plugin::optionsChanged();
				break;
			case NPPN_SHUTDOWN: shutdown(); break;
			case NPPN_GLOBALMODIFIED: // Replace All, which sends no SCN_MODIFIED
				if (g_ready)
					scheduleRefresh(g_views[activeView()].scintilla);
				break;
			case SCN_MODIFIED:
				if (g_ready && (notification->modificationType & (SC_MOD_INSERTTEXT | SC_MOD_DELETETEXT)) && viewOf(header.hwndFrom))
					scheduleRefresh(header.hwndFrom);
				break;
			case SCN_UPDATEUI:
				if (g_ready && panelVisible() && g_options.followCaret && (notification->updated & SC_UPDATE_SELECTION))
				{
					EditorView* view = viewOf(header.hwndFrom);
					Document* document = g_panel->document();
					if (view && document && !document->tableMode && bufferInView(activeView()) == document->buffer())
						selectCaretCell(*document, view->scintilla);
				}
				break;
			default: break;
		}
	}

	LRESULT onMessage(UINT, WPARAM, LPARAM) { return TRUE; }

	// ---- the dialogs (upstream OptionsDialog.cpp, Columns.cpp)
	QColor toQColor(Color c) { return QColor(static_cast<int>(c & 0xFF), static_cast<int>((c >> 8) & 0xFF), static_cast<int>((c >> 16) & 0xFF)); }
	Color fromQColor(const QColor& c) { return rgb(c.red(), c.green(), c.blue()); }

	class ColorButton : public QPushButton
	{
	public:
		ColorButton() { connect(this, &QPushButton::clicked, this, [this] {
			const QColor c = QColorDialog::getColor(toQColor(value), this);
			if (c.isValid())
				setValue(fromQColor(c));
		}); }
		void setValue(Color c)
		{
			value = c;
			setStyleSheet(QStringLiteral("background-color: %1; min-width: 40px;").arg(toQColor(c).name()));
		}
		Color value = 0;
	};

	enum Page
	{
		Opening,
		Parsing,
		TablePage,
		Values,
		Colours,
		PageCount
	};

	struct Field
	{
		Page page;
		QString label;
		QString key; // an object name, for the tests
		std::function<QWidget*()> make;
		std::function<void(QWidget*, const Options&)> load;
		std::function<void(QWidget*, Options&)> store;
		QWidget* control = nullptr;
	};

	QString keyOf(const QString& label)
	{
		QString k;
		for (const QChar c : label)
			if (c.isLetterOrNumber())
				k += c;
		return k;
	}

	std::vector<Field> buildFields()
	{
		std::vector<Field> f;
		auto flag = [&](Page page, const char* label, bool Options::*member) {
			f.push_back({ page, QString::fromUtf8(label), keyOf(QString::fromUtf8(label)), [] { return new QCheckBox; },
				[member](QWidget* w, const Options& o) { static_cast<QCheckBox*>(w)->setChecked(o.*member); },
				[member](QWidget* w, Options& o) { o.*member = static_cast<QCheckBox*>(w)->isChecked(); } });
		};
		auto text = [&](Page page, const char* label, std::function<std::string&(Options&)> ref) {
			f.push_back({ page, QString::fromUtf8(label), keyOf(QString::fromUtf8(label)), [] { return new QLineEdit; },
				[ref](QWidget* w, const Options& o) { static_cast<QLineEdit*>(w)->setText(QString::fromStdString(ref(const_cast<Options&>(o)))); },
				[ref](QWidget* w, Options& o) { ref(o) = static_cast<QLineEdit*>(w)->text().toStdString(); } });
		};
		auto number = [&](Page page, const char* label, int Options::*member, int low, int high) {
			f.push_back({ page, QString::fromUtf8(label), keyOf(QString::fromUtf8(label)),
				[low, high] {
					auto* s = new QSpinBox;
					s->setRange(low, high);
					return s;
				},
				[member](QWidget* w, const Options& o) { static_cast<QSpinBox*>(w)->setValue(o.*member); },
				[member](QWidget* w, Options& o) { o.*member = static_cast<QSpinBox*>(w)->value(); } });
		};
		auto choice = [&](Page page, const char* label, QStringList items, std::function<int(const Options&)> get, std::function<void(Options&, int)> set) {
			f.push_back({ page, QString::fromUtf8(label), keyOf(QString::fromUtf8(label)),
				[items] {
					auto* c = new QComboBox;
					c->addItems(items);
					return c;
				},
				[get](QWidget* w, const Options& o) { static_cast<QComboBox*>(w)->setCurrentIndex(get(o)); },
				[set](QWidget* w, Options& o) { set(o, static_cast<QComboBox*>(w)->currentIndex()); } });
		};
		auto tri = [&](Page page, const char* label, Tri ParseOptions::*member) {
			choice(page, label, { QStringLiteral("Detect"), QStringLiteral("Yes"), QStringLiteral("No") },
				[member](const Options& o) { return static_cast<int>(o.parse.*member); }, [member](Options& o, int i) { o.parse.*member = static_cast<Tri>(i); });
		};
		auto parseFlag = [&](const char* label, bool ParseOptions::*member) {
			f.push_back({ Parsing, QString::fromUtf8(label), keyOf(QString::fromUtf8(label)), [] { return new QCheckBox; },
				[member](QWidget* w, const Options& o) { static_cast<QCheckBox*>(w)->setChecked(o.parse.*member); },
				[member](QWidget* w, Options& o) { o.parse.*member = static_cast<QCheckBox*>(w)->isChecked(); } });
		};

		flag(Opening, "Open these files as a table automatically", &Options::autoOpen);
		text(Opening, "File extensions (separated by ;)", [](Options& o) -> std::string& { return o.extensions; });
		flag(Opening, "Update the table when the text changes", &Options::autoRefresh);
		flag(Opening, "Remember columns and parsing for each file", &Options::rememberLayout);
		flag(Opening, "Panel selects the cell at the text caret", &Options::followCaret);

		static const char* const delimiters[] = { "", "\t", ",", ";", "|", " " };
		choice(Parsing, "Delimiter", { "Detect", "Tab", "Comma", "Semicolon", "Pipe", "Space" },
			[](const Options& o) {
				for (int i = 0; i < 6; ++i)
					if (o.parse.delimiter == delimiters[i])
						return i;
				return 0;
			},
			[](Options& o, int i) { o.parse.delimiter = delimiters[i]; });
		choice(Parsing, "Quote character", { "Double quote", "Single quote", "None" },
			[](const Options& o) { return o.parse.quote == '"' ? 0 : (o.parse.quote == '\'' ? 1 : 2); },
			[](Options& o, int i) { o.parse.quote = i == 0 ? '"' : (i == 1 ? '\'' : '\0'); });
		choice(Parsing, "Escape character", { "None", "Backslash" }, [](const Options& o) { return o.parse.escape ? 1 : 0; },
			[](Options& o, int i) { o.parse.escape = i ? '\\' : '\0'; });
		parseFlag("Doubled quotes stand for one quote", &ParseOptions::doubleQuote);
		tri(Parsing, "First row is a header", &ParseOptions::header);
		tri(Parsing, "Header one field short (R row names)", &ParseOptions::rowNames);
		tri(Parsing, "Decimal comma", &ParseOptions::decimalComma);
		parseFlag("Detect # comment lines", &ParseOptions::commentAuto);
		text(Parsing, "Comment prefix (when not detected)", [](Options& o) -> std::string& { return o.parse.comment; });
		f.push_back({ Parsing, QStringLiteral("Lines to skip at the start"), QStringLiteral("skipLines"),
			[] {
				auto* s = new QSpinBox;
				s->setRange(0, 1000000);
				return s;
			},
			[](QWidget* w, const Options& o) { static_cast<QSpinBox*>(w)->setValue(static_cast<int>(o.parse.skipLines)); },
			[](QWidget* w, Options& o) { o.parse.skipLines = static_cast<size_t>(std::max(static_cast<QSpinBox*>(w)->value(), 0)); } });
		parseFlag("Trim spaces around cells", &ParseOptions::trimCells);
		parseFlag("Skip blank lines", &ParseOptions::skipBlankLines);
		text(Parsing, "Missing values (separated by ;)", [](Options& o) -> std::string& { return o.missingTokens; });

		f.push_back({ TablePage, QStringLiteral("Font"), QStringLiteral("font"), [] { return new QPushButton; },
			[](QWidget* w, const Options& o) {
				auto* b = static_cast<QPushButton*>(w);
				b->setProperty("face", QString::fromStdString(o.fontFace));
				b->setProperty("size", o.fontSize);
				b->setText(QStringLiteral("%1, %2 pt").arg(QString::fromStdString(o.fontFace)).arg(o.fontSize));
				QObject::disconnect(b, &QPushButton::clicked, nullptr, nullptr);
				QObject::connect(b, &QPushButton::clicked, b, [b] {
					bool ok = false;
					QFont initial(b->property("face").toString());
					initial.setPointSize(b->property("size").toInt());
					const QFont font = QFontDialog::getFont(&ok, initial, b);
					if (!ok)
						return;
					b->setProperty("face", font.family());
					b->setProperty("size", std::max(font.pointSize(), 1));
					b->setText(QStringLiteral("%1, %2 pt").arg(font.family()).arg(std::max(font.pointSize(), 1)));
				});
			},
			[](QWidget* w, Options& o) {
				o.fontFace = w->property("face").toString().toStdString();
				o.fontSize = w->property("size").toInt();
			} });
		flag(TablePage, "Bold column headers", &Options::headerBold);
		number(TablePage, "Lines per row (wraps long text)", &Options::linesPerRow, 1, 20);
		number(TablePage, "Row padding", &Options::rowPadding, 0, 40);
		number(TablePage, "Cell padding", &Options::cellPadding, 0, 40);
		number(TablePage, "Smallest column width", &Options::minColumnWidth, 10, 400);
		number(TablePage, "Largest automatic column width", &Options::maxAutoColumnWidth, 40, 4000);
		number(TablePage, "Rows measured for column widths", &Options::autoFitRows, 1, 1000000);
		flag(TablePage, "Toolbar", &Options::showToolbar);
		flag(TablePage, "Status bar", &Options::showStatusBar);
		flag(TablePage, "Column filter row", &Options::showFilterRow);
		flag(TablePage, "Row numbers", &Options::showRowNumbers);
		flag(TablePage, "Horizontal grid lines", &Options::showGridH);
		flag(TablePage, "Vertical grid lines", &Options::showGridV);
		flag(TablePage, "Alternating row colours", &Options::zebra);
		flag(TablePage, "Show cut-off text when hovering", &Options::tooltips);

		flag(Values, "Right-align number columns", &Options::rightAlignNumbers);
		choice(Values, "Decimals shown", { "As in the file", "0", "1", "2", "3", "4", "5", "6", "7", "8" },
			[](const Options& o) { return o.decimals + 1; }, [](Options& o, int i) { o.decimals = i - 1; });
		flag(Values, "Thousands separators", &Options::thousands);
		flag(Values, "Dim missing values", &Options::dimMissing);
		choice(Values, "Colour numbers by value", { "Off", "Per column", "Whole table" }, [](const Options& o) { return static_cast<int>(o.colorScale); },
			[](Options& o, int i) { o.colorScale = static_cast<ColorScale>(i); });
		auto color = [&](Page page, const char* label, std::function<Color&(Options&)> ref) {
			f.push_back({ page, QString::fromUtf8(label), keyOf(QString::fromUtf8(label)), [] { return new ColorButton; },
				[ref](QWidget* w, const Options& o) { static_cast<ColorButton*>(w)->setValue(ref(const_cast<Options&>(o))); },
				[ref](QWidget* w, Options& o) { ref(o) = static_cast<ColorButton*>(w)->value; } });
		};
		color(Values, "Colour for low values", [](Options& o) -> Color& { return o.scaleLow; });
		color(Values, "Colour for middle values", [](Options& o) -> Color& { return o.scaleMid; });
		color(Values, "Colour for high values", [](Options& o) -> Color& { return o.scaleHigh; });
		flag(Values, "Natural sort (s2 before s10)", &Options::naturalSort);
		flag(Values, "Case-sensitive filters", &Options::caseSensitiveFilter);

		choice(Colours, "Theme", { "Follow NotePadLX", "Light", "Dark" }, [](const Options& o) { return static_cast<int>(o.theme); },
			[](Options& o, int i) { o.theme = static_cast<Theme>(i); });
		const struct
		{
			const char* label;
			Color Palette::*member;
		} colors[] = { { "Background", &Palette::background }, { "Text", &Palette::text }, { "Header background", &Palette::headerBackground },
			{ "Header text", &Palette::headerText }, { "Grid lines", &Palette::grid }, { "Alternate rows", &Palette::zebra },
			{ "Selection", &Palette::selection }, { "Selected text", &Palette::selectionText }, { "Cell cursor", &Palette::cursor },
			{ "Row number background", &Palette::gutterBackground }, { "Row number text", &Palette::gutterText },
			{ "Frozen column line", &Palette::frozenLine }, { "Missing values", &Palette::missingText }, { "Accent", &Palette::accent } };
		for (const auto& entry : colors)
		{
			const auto member = entry.member;
			f.push_back({ Colours, QString::fromUtf8(entry.label) + QStringLiteral(" (light, dark)"), keyOf(QString::fromUtf8(entry.label)),
				[] {
					auto* w = new QWidget;
					auto* h = new QHBoxLayout(w);
					h->setContentsMargins(0, 0, 0, 0);
					auto* light = new ColorButton;
					light->setObjectName(QStringLiteral("light"));
					auto* dark = new ColorButton;
					dark->setObjectName(QStringLiteral("dark"));
					h->addWidget(light);
					h->addWidget(dark);
					h->addStretch(1);
					return w;
				},
				[member](QWidget* w, const Options& o) {
					static_cast<ColorButton*>(w->findChild<QPushButton*>(QStringLiteral("light")))->setValue(o.light.*member);
					static_cast<ColorButton*>(w->findChild<QPushButton*>(QStringLiteral("dark")))->setValue(o.dark.*member);
				},
				[member](QWidget* w, Options& o) {
					o.light.*member = static_cast<ColorButton*>(w->findChild<QPushButton*>(QStringLiteral("light")))->value;
					o.dark.*member = static_cast<ColorButton*>(w->findChild<QPushButton*>(QStringLiteral("dark")))->value;
				} });
		}
		return f;
	}
}

// ---- plugin:: API ----------------------------------------------------------------------------

namespace plugin {

Options& options() { return g_options; }
const Palette& palette() { return g_dark ? g_options.dark : g_options.light; }
bool darkMode() { return g_dark; }

void optionsChanged()
{
	applyTheme();
	// most options only change how things are drawn; zooming must not re-read every open file
	Ini parsing;
	xsv::Options comparable;
	comparable.parse = g_options.parse;
	comparable.missingTokens = g_options.missingTokens;
	comparable.naturalSort = g_options.naturalSort;
	comparable.caseSensitiveFilter = g_options.caseSensitiveFilter;
	xsv::saveOptions(comparable, parsing);
	std::string key = parsing.serialize();
	if (key != g_parsingKey)
	{
		g_parsingKey = std::move(key);
		for (auto& [buffer, document] : g_documents)
			document->refreshForOptions();
	}
	for (EditorView& view : g_views)
		if (view.host)
			view.host->optionsChanged();
	if (g_panel)
		g_panel->optionsChanged();
}

void saveOptions()
{
	if (g_configDir.empty())
		return;
	Ini ini;
	xsv::saveOptions(g_options, ini);
	writeFile(optionsPath(), ini.serialize());
}

void toggleTable()
{
	initialize();
	const int index = activeView();
	const uintptr_t buffer = bufferInView(index);
	if (!buffer)
		return;
	Document* document = documentFor(buffer, true);
	NppHandle scintilla = g_views[index].scintilla;
	if (document->tableMode)
		leaveTable(*document, index, true);
	else
	{
		document->tableMode = true;
		readDocument(*document, scintilla);
		cover(g_views[index], *document);
		selectCaretCell(*document, scintilla);
		g_views[index].host->grid()->setFocus();
	}
	g_ready = true; // NPLX: the command works before NPPN_READY too
	syncAll();      // a clone of this document in the other view changes with it
}

void showCellInText(Document& document, size_t row, size_t column)
{
	const size_t offset = offsetOfCell(document, row, column);
	for (int index : { MAIN_VIEW, SUB_VIEW })
	{
		if (bufferInView(index) != document.buffer())
			continue;
		if (document.tableMode)
		{
			document.tableMode = false;
			unlockDocument(document, g_views[index].scintilla);
			uncover(g_views[index]);
		}
		moveCaretTo(g_views[index].scintilla, offset);
		widgetOf(g_views[index].scintilla)->setFocus();
		break;
	}
	syncAll();
}

void exportView(Document& document, ExportFormat format)
{
	const size_t rows = document.viewRows();
	const std::string text = exportTable(document.table(), document.viewOrNull(), 0, rows ? rows - 1 : 0, document.visibleList(), format, true);
	const QString wide = document.decode(text);
	npp(NPPM_MENUCOMMAND, 0, IDM_FILE_NEW);
	NppHandle scintilla = g_views[activeView()].scintilla;
	// the new tab has the encoding set for new documents; the text is written in that
	const QByteArray converted = sci(scintilla, SCI_GETCODEPAGE) == 65001 ? wide.toUtf8() : wide.toLatin1();
	sci(scintilla, SCI_ADDTEXT, static_cast<WPARAM>(converted.size()), reinterpret_cast<LPARAM>(converted.constData()));
	sci(scintilla, SCI_GOTOPOS, 0);
}

void resetLayout()
{
	initialize();
	Document* document = activeDocument();
	if (!document)
		return;
	g_layouts.removeSection(sectionFor(*document));
	document->resetLayout();
	document->markLayoutSaved();
}

void activateViewOf(QWidget* grid)
{
	for (int index : { MAIN_VIEW, SUB_VIEW })
	{
		const EditorView& view = g_views[index];
		if (view.host && view.host->grid() == grid && activeView() != index)
		{
			npp(NPPM_ACTIVATEDOC, static_cast<WPARAM>(index), npp(NPPM_GETCURRENTDOCINDEX, 0, index));
			return;
		}
	}
}

void showOptionsDialog(QWidget* owner)
{
	QDialog dlg(owner ? owner->window() : mainWindow());
	dlg.setObjectName(QStringLiteral("xsvViewerOptions"));
	dlg.setWindowTitle(QStringLiteral("xsvViewer++ Options"));
	auto* v = new QVBoxLayout(&dlg);
	auto* tabs = new QTabWidget;
	v->addWidget(tabs);
	std::vector<Field> fields = buildFields();
	const char* pages[] = { "Opening", "Parsing", "Table", "Values", "Colours" };
	QFormLayout* forms[PageCount];
	for (int i = 0; i < PageCount; ++i)
	{
		auto* scroll = new QScrollArea;
		scroll->setWidgetResizable(true);
		scroll->setFrameShape(QFrame::NoFrame);
		auto* page = new QWidget;
		forms[i] = new QFormLayout(page);
		scroll->setWidget(page);
		tabs->addTab(scroll, QString::fromLatin1(pages[i]));
	}
	for (Field& field : fields)
	{
		field.control = field.make();
		field.control->setObjectName(field.key);
		forms[field.page]->addRow(field.label, field.control);
	}
	auto load = [&fields](const Options& o) {
		for (Field& field : fields)
			field.load(field.control, o);
	};
	load(g_options);
	auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
	QPushButton* reset = buttons->addButton(QStringLiteral("Reset to defaults"), QDialogButtonBox::ResetRole);
	reset->setObjectName(QStringLiteral("reset"));
	v->addWidget(buttons);
	QObject::connect(reset, &QPushButton::clicked, &dlg, [&load] { load(Options{}); });
	QObject::connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
	QObject::connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
	dlg.resize(560, 520);
	if (dlg.exec() != QDialog::Accepted)
		return;
	Options updated = g_options;
	for (Field& field : fields)
		field.store(field.control, updated);
	g_options = updated;
	optionsChanged();
	saveOptions();
}

void showColumnsDialog(Document& document, QWidget* owner)
{
	QDialog dlg(owner ? owner->window() : mainWindow());
	dlg.setObjectName(QStringLiteral("xsvViewerColumns"));
	dlg.setWindowTitle(QStringLiteral("Columns"));
	auto* h = new QHBoxLayout(&dlg);
	auto* left = new QVBoxLayout;
	auto* search = new QLineEdit;
	search->setObjectName(QStringLiteral("search"));
	search->setPlaceholderText(QStringLiteral("Search columns"));
	auto* list = new QListWidget;
	list->setObjectName(QStringLiteral("columns"));
	left->addWidget(search);
	left->addWidget(list, 1);
	h->addLayout(left, 1);
	auto* right = new QVBoxLayout;
	auto button = [&](const char* name, const QString& text) {
		auto* b = new QPushButton(text);
		b->setObjectName(QString::fromLatin1(name));
		right->addWidget(b);
		return b;
	};
	auto* showAll = button("showAll", QStringLiteral("Show all"));
	auto* hideAll = button("hideAll", QStringLiteral("Hide all"));
	right->addSpacing(12);
	auto* up = button("up", QStringLiteral("Move up"));
	auto* down = button("down", QStringLiteral("Move down"));
	right->addStretch(1);
	auto* close = button("close", QStringLiteral("Close"));
	h->addLayout(right);
	bool filling = false;
	auto fill = [&](int selectIndex) {
		filling = true;
		list->clear();
		const DocLayout& layout = document.layout();
		const QString needle = search->text();
		for (size_t i = 0; i < layout.order.size(); ++i)
		{
			const size_t column = static_cast<size_t>(layout.order[i]);
			const QString name = document.decode(document.table().columnNames()[column]);
			auto* item = new QListWidgetItem(name);
			item->setData(Qt::UserRole, static_cast<int>(i));
			item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
			item->setCheckState(layout.columns[column].hidden ? Qt::Unchecked : Qt::Checked);
			list->addItem(item);
			item->setHidden(!needle.isEmpty() && !name.contains(needle, Qt::CaseInsensitive));
			if (static_cast<int>(i) == selectIndex)
				list->setCurrentItem(item);
		}
		filling = false;
	};
	fill(0);
	QObject::connect(list, &QListWidget::itemChanged, &dlg, [&](QListWidgetItem* item) {
		if (filling)
			return;
		const size_t column = static_cast<size_t>(document.layout().order[static_cast<size_t>(item->data(Qt::UserRole).toInt())]);
		document.setHidden(column, item->checkState() != Qt::Checked);
	});
	QObject::connect(search, &QLineEdit::textChanged, &dlg, [&] { fill(list->currentItem() ? list->currentItem()->data(Qt::UserRole).toInt() : 0); });
	QObject::connect(showAll, &QPushButton::clicked, &dlg, [&] {
		document.setAllHidden(false);
		fill(list->currentRow());
	});
	QObject::connect(hideAll, &QPushButton::clicked, &dlg, [&] {
		document.setAllHidden(true);
		fill(list->currentRow());
	});
	auto move = [&](int delta) {
		if (!list->currentItem())
			return;
		const int from = list->currentItem()->data(Qt::UserRole).toInt();
		const int to = from + delta;
		if (to < 0 || to >= static_cast<int>(document.layout().order.size()))
			return;
		document.moveInOrder(static_cast<size_t>(from), static_cast<size_t>(to));
		fill(to);
	};
	QObject::connect(up, &QPushButton::clicked, &dlg, [&] { move(-1); });
	QObject::connect(down, &QPushButton::clicked, &dlg, [&] { move(1); });
	QObject::connect(close, &QPushButton::clicked, &dlg, &QDialog::accept);
	close->setDefault(true);
	dlg.resize(380, 420);
	dlg.exec();
}

bool promptNumber(QWidget* owner, const QString& label, int& value)
{
	bool ok = false;
	const int v = QInputDialog::getInt(owner, QString::fromLatin1(kPluginName), label, value, 1, 100000, 1, &ok);
	if (ok)
		value = v;
	return ok;
}

}  // namespace plugin

NPLX_PLUGIN_ENTRY_POINTS("xsvViewer++", menuItems(), CmdCount, onNotify, onMessage)

// for the tests: the table over a view (0 main, 1 second), if shown
NPLX_PLUGIN_EXPORT QWidget* nplxXsvViewerTable(int view)
{
	if (view < 0 || view > 1 || !g_views[view].host || !g_views[view].covered)
		return nullptr;
	return g_views[view].host.data();
}

// for the tests: the middle of a column's header in the grid over a view, -1 if there is none
NPLX_PLUGIN_EXPORT int nplxXsvViewerColumnX(int view, int position)
{
	if (view < 0 || view > 1 || !g_views[view].host || !g_views[view].covered)
		return -1;
	Grid* grid = g_views[view].host->grid();
	Document* doc = grid->document();
	if (!doc || position < 0 || static_cast<size_t>(position) >= doc->visibleColumns())
		return -1;
	return grid->columnScreenX(static_cast<size_t>(position)) + grid->columnWidth(doc->fileColumn(static_cast<size_t>(position))) / 2;
}
