// MarkdownReader (https://github.com/rsalinger/NotepadPlusPlus-Markdown), Copyright (C) 2026 Ryan Salinger. GNU General
// Public License version 3 or later (LICENSE).
//
// NPLX: MarkdownReader 0.1.0, rewritten for NotePadLX (Linux). Upstream renders with a WebView2 page (markdown-it,
// highlight.js, Mermaid); NotePadLX has no browser engine, so the page is the Qt Markdown renderer of the plugin kit
// (CommonMark and GitHub Flavored Markdown) with upstream's menu and behaviour:
//  - the docked preview panel (opened by itself for a Markdown document unless closed by hand, Auto/Light/Dark),
//  - reading mode: the rendered page laid over the editor of that view, per document ("Open Markdown in Reading Mode"
//    for new documents; asking for it on any document renders that document),
//  - scroll sync both ways, rendering a moment after typing stops,
//  - Export to HTML / PDF, Print, Copy Rendered HTML (as HTML and as text) of a document shown in the panel or in
//    reading mode; the exported page carries custom.css and draws ```mermaid blocks in the browser when "mermaid" is on,
//  - Settings... opens <config>/MarkdownReader.ini (upstream's keys) in the editor; saving it applies it.
// Mermaid diagrams show as code inside NotePadLX; devTools and allowRemoteImages have no effect here (the Qt renderer
// shows local images only).

#include <QApplication>
#include <QClipboard>
#include <QDir>
#include <QEvent>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QMimeData>
#include <QPointer>
#include <QPrintDialog>
#include <QPrinter>
#include <QRegularExpression>
#include <QScrollBar>
#include <QTextDocument>
#include <QTimer>
#include <QVBoxLayout>

#include <map>
#include <string>

#include "MarkdownPreview.h"
#include "NplxPluginKit.h"
#include "PluginDockingQt.h"

namespace
{
	const char* const NAME = "MarkdownReader";
	const char* const MERMAID_CDN = "https://cdn.jsdelivr.net/npm/mermaid@11/dist/mermaid.min.js";

	enum
	{
		CmdPanel, CmdReading, CmdSep1, CmdSyncScroll, CmdReadingByDefault, CmdSep2, CmdExportHtml, CmdExportPdf, CmdPrint,
		CmdCopyHtml, CmdSep3, CmdSettings, CmdAbout, CmdCount
	};
	FuncItem funcItem[CmdCount];

	// ---- Settings.cpp
	enum class Theme { Auto, Light, Dark };
	struct Settings
	{
		QString extensions = QStringLiteral("md markdown mdown mkd mkdn mdwn mdx");
		bool autoOpenPanel = true;
		bool syncScroll = true;
		bool readingModeByDefault = false;
		Theme theme = Theme::Auto;
		bool allowRemoteImages = true;
		bool mermaid = true;
		bool devTools = false;
		QString customCss;
	} g_settings;

	QString iniPath() { return QString::fromStdString(nplx::host().pluginsConfigDir()) + QStringLiteral("/MarkdownReader.ini"); }

	nplx::Settings& ini()
	{
		static nplx::Settings s("MarkdownReader.ini");
		return s;
	}

	bool readBool(const char* key, bool def)
	{
		const QString v = QString::fromStdString(ini().get(NAME, key, def ? "1" : "0")).trimmed().toLower();
		if (v == QLatin1String("1") || v == QLatin1String("true") || v == QLatin1String("yes") || v == QLatin1String("on"))
			return true;
		if (v == QLatin1String("0") || v == QLatin1String("false") || v == QLatin1String("no") || v == QLatin1String("off"))
			return false;
		return def;
	}

	void saveSettings()
	{
		nplx::Settings& f = ini();
		f.set(NAME, "extensions", g_settings.extensions.toStdString());
		f.set(NAME, "autoOpenPanel", g_settings.autoOpenPanel ? "1" : "0");
		f.set(NAME, "syncScroll", g_settings.syncScroll ? "1" : "0");
		f.set(NAME, "readingModeByDefault", g_settings.readingModeByDefault ? "1" : "0");
		f.set(NAME, "theme", g_settings.theme == Theme::Light ? "light" : g_settings.theme == Theme::Dark ? "dark" : "auto");
		f.set(NAME, "allowRemoteImages", g_settings.allowRemoteImages ? "1" : "0");
		f.set(NAME, "mermaid", g_settings.mermaid ? "1" : "0");
		f.set(NAME, "devTools", g_settings.devTools ? "1" : "0");
		f.set(NAME, "customCss", g_settings.customCss.toStdString());
		f.save();
	}

	void loadSettings()
	{
		ini().load();
		Settings s;
		s.extensions = QString::fromStdString(ini().get(NAME, "extensions", s.extensions.toStdString()));
		s.autoOpenPanel = readBool("autoOpenPanel", s.autoOpenPanel);
		s.syncScroll = readBool("syncScroll", s.syncScroll);
		s.readingModeByDefault = readBool("readingModeByDefault", s.readingModeByDefault);
		const QString theme = QString::fromStdString(ini().get(NAME, "theme", "auto")).trimmed().toLower();
		s.theme = theme == QLatin1String("light") ? Theme::Light : theme == QLatin1String("dark") ? Theme::Dark : Theme::Auto;
		s.allowRemoteImages = readBool("allowRemoteImages", s.allowRemoteImages);
		s.mermaid = readBool("mermaid", s.mermaid);
		s.devTools = readBool("devTools", s.devTools);
		s.customCss = QString::fromStdString(ini().get(NAME, "customCss"));
		g_settings = s;
	}

	QString customCssPath()
	{
		return g_settings.customCss.isEmpty() ? QString::fromStdString(nplx::host().pluginsConfigDir()) + QStringLiteral("/MarkdownReader/custom.css")
											  : g_settings.customCss;
	}

	bool dark()
	{
		if (g_settings.theme != Theme::Auto)
			return g_settings.theme == Theme::Dark;
		return nplx::host().npp(NPPM_ISDARKMODEENABLED) != 0;
	}

	// ---- documents
	const nplx::Host& host() { return nplx::host(); }
	UINT_PTR currentBuffer() { return static_cast<UINT_PTR>(host().npp(NPPM_GETCURRENTBUFFERID)); }
	int currentView() { return host().currentView() == host().data()._scintillaSecondHandle ? 1 : 0; }
	QWidget* viewWidget(int view) { return static_cast<QWidget*>(view ? host().data()._scintillaSecondHandle : host().data()._scintillaMainHandle); }
	UINT_PTR bufferInView(int view)
	{
		const LRESULT idx = host().npp(NPPM_GETCURRENTDOCINDEX, 0, view);
		return idx < 0 ? 0 : static_cast<UINT_PTR>(host().npp(NPPM_GETBUFFERIDFROMPOS, static_cast<WPARAM>(idx), view));
	}

	struct BufferState
	{
		bool seen = false, reading = false, forced = false;
	};
	std::map<UINT_PTR, BufferState> g_buffers;

	bool hasMarkdownExtension(const QString& path)
	{
		const QString suffix = QFileInfo(path).suffix().toLower();
		if (suffix.isEmpty())
			return false;
		const QStringList exts = g_settings.extensions.toLower().split(QRegularExpression(QStringLiteral("[\\s,;]+")), Qt::SkipEmptyParts);
		for (QString e : exts)
			if (e.remove(QLatin1Char('.')) == suffix)
				return true;
		return false;
	}

	bool isMarkdown(UINT_PTR buf)
	{
		if (!buf)
			return false;
		if (g_buffers[buf].forced)
			return true;
		return hasMarkdownExtension(QString::fromStdString(host().pathOfBuffer(buf)));
	}

	QString dirOf(UINT_PTR buf)
	{
		const QFileInfo fi(QString::fromStdString(host().pathOfBuffer(buf)));
		return fi.isAbsolute() ? fi.absolutePath() : QString();
	}

	QString textOfView(int view)
	{
		NppHandle v = view ? host().data()._scintillaSecondHandle : host().data()._scintillaMainHandle;
		std::string text(static_cast<size_t>(host().sciOn(v, SCI_GETLENGTH)) + 1, '\0');
		host().sciOn(v, SCI_GETTEXT, text.size(), reinterpret_cast<LPARAM>(text.data()));
		text.pop_back();
		return QString::fromStdString(text);
	}

	void applyTheme(nplx::MarkdownPreview* p)
	{
		QPalette pal = QApplication::palette();
		if (dark())
		{
			pal.setColor(QPalette::Base, QColor(0x1e, 0x1e, 0x1e));
			pal.setColor(QPalette::Text, QColor(0xd4, 0xd4, 0xd4));
			pal.setColor(QPalette::Link, QColor(0x4d, 0xaa, 0xfc));
		}
		p->setPalette(pal);
	}

	bool g_syncing = false;

	// editor -> page: the same fraction of the document at the top
	void syncPageFromEditor(nplx::MarkdownPreview* page, int view)
	{
		if (!g_settings.syncScroll || g_syncing || !page || !page->isVisible())
			return;
		NppHandle v = view ? host().data()._scintillaSecondHandle : host().data()._scintillaMainHandle;
		const double lines = static_cast<double>(host().sciOn(v, SCI_VISIBLEFROMDOCLINE, static_cast<WPARAM>(host().sciOn(v, SCI_GETLINECOUNT))));
		const double range = lines - static_cast<double>(host().sciOn(v, SCI_LINESONSCREEN));
		g_syncing = true;
		page->scrollToFraction(range > 0 ? static_cast<double>(host().sciOn(v, SCI_GETFIRSTVISIBLELINE)) / range : 0.0);
		g_syncing = false;
	}

	void syncEditorFromPage(nplx::MarkdownPreview* page, int view, int value)
	{
		if (!g_settings.syncScroll || g_syncing)
			return;
		QScrollBar* bar = page->verticalScrollBar();
		if (bar->maximum() <= 0)
			return;
		NppHandle v = view ? host().data()._scintillaSecondHandle : host().data()._scintillaMainHandle;
		const double lines = static_cast<double>(host().sciOn(v, SCI_VISIBLEFROMDOCLINE, static_cast<WPARAM>(host().sciOn(v, SCI_GETLINECOUNT))));
		const double range = lines - static_cast<double>(host().sciOn(v, SCI_LINESONSCREEN));
		if (range <= 0)
			return;
		g_syncing = true;
		host().sciOn(v, SCI_SETFIRSTVISIBLELINE, static_cast<WPARAM>(static_cast<double>(value) / bar->maximum() * range + 0.5));
		g_syncing = false;
	}

	// ---- reading mode: the page over the editor of a view (ReadingOverlay.cpp)
	class ReadingOverlay : public QObject
	{
	public:
		explicit ReadingOverlay(int view) : _view(view)
		{
			QWidget* editor = viewWidget(view);
			_page = new nplx::MarkdownPreview(editor);
			_page->setObjectName(QStringLiteral("MarkdownReaderReading"));
			_page->hide();
			editor->installEventFilter(this);
			QObject::connect(_page->verticalScrollBar(), &QScrollBar::valueChanged, _page, [this](int v) { syncEditorFromPage(_page, _view, v); });
		}
		~ReadingOverlay() override
		{
			if (_page)
				delete _page.data();
		}

		void setActive(UINT_PTR buf, bool active)
		{
			if (!_page)
				return;
			const bool changed = buf != bufferId || active != _page->isVisible();
			bufferId = active ? buf : 0;
			if (!active)
			{
				_page->hide();
				return;
			}
			_page->setGeometry(viewWidget(_view)->rect());
			_page->show();
			_page->raise();
			if (changed)
				render(true);
		}

		bool active() const { return _page && _page->isVisible(); }

		void render(bool reset)
		{
			if (!active())
				return;
			applyTheme(_page);
			if (reset)
				_page->setMarkdownText(QString(), dirOf(bufferId));
			_page->setMarkdownText(textOfView(_view), dirOf(bufferId));
			if (reset)
				syncPageFromEditor(_page, _view);
		}

		nplx::MarkdownPreview* page() const { return _page; }
		UINT_PTR bufferId = 0;

	protected:
		bool eventFilter(QObject* o, QEvent* e) override
		{
			if (_page && o == viewWidget(_view) && (e->type() == QEvent::Resize || e->type() == QEvent::Show))
				_page->setGeometry(viewWidget(_view)->rect());
			return false;
		}

	private:
		int _view;
		QPointer<nplx::MarkdownPreview> _page;
	};

	ReadingOverlay* g_reading[2] = { nullptr, nullptr };

	ReadingOverlay* reading(int view)
	{
		if (!g_reading[view])
			g_reading[view] = new ReadingOverlay(view);
		return g_reading[view];
	}

	// ---- the panel (PreviewPanel.cpp)
	class Panel : public QWidget
	{
	public:
		Panel()
		{
			setObjectName(QStringLiteral("MarkdownReaderPanel"));
			auto* layout = new QVBoxLayout(this);
			layout->setContentsMargins(0, 0, 0, 0);
			preview = new nplx::MarkdownPreview(this);
			preview->setObjectName(QStringLiteral("preview"));
			layout->addWidget(preview);
			connect(preview->verticalScrollBar(), &QScrollBar::valueChanged, this, [this](int v) {
				if (bufferId && bufferId == currentBuffer())
					syncEditorFromPage(preview, currentView(), v);
			});
		}

		void render(bool reset)
		{
			const UINT_PTR id = currentBuffer();
			applyTheme(preview);
			if (!isMarkdown(id))
			{
				bufferId = 0;
				preview->setMarkdownText(QStringLiteral("*This document is not Markdown.*\n\nUse **Toggle Reading Mode** to render it anyway."), QString());
				return;
			}
			if (reset || id != bufferId)
				preview->setMarkdownText(QString(), dirOf(id));
			const bool fresh = reset || id != bufferId;
			bufferId = id;
			g_syncing = true;
			preview->setMarkdownText(textOfView(currentView()), dirOf(id));
			g_syncing = false;
			if (fresh)
				syncPageFromEditor(preview, currentView());
		}

		nplx::MarkdownPreview* preview;
		UINT_PTR bufferId = 0;
		bool dismissed = false; // closed by hand: not opened again by itself

	protected:
		void showEvent(QShowEvent* e) override
		{
			QWidget::showEvent(e);
			host().setMenuCheck(funcItem[CmdPanel], true);
			render(true);
		}
		void hideEvent(QHideEvent* e) override
		{
			QWidget::hideEvent(e);
			host().setMenuCheck(funcItem[CmdPanel], false);
		}
	};

	QPointer<Panel> g_panel;
	bool g_ready = false;

	bool panelOpen() { return g_panel && g_panel->isVisible(); }

	void showPanel(bool show)
	{
		if (show)
		{
			if (!g_panel)
			{
				g_panel = new Panel;
				static DockedWidgetData data;
				data.hClient = g_panel;
				data.pszName = "MarkdownReader";
				data.dlgID = CmdPanel;
				data.uMask = DWS_DF_CONT_RIGHT;
				data.pszModuleName = "MarkdownReader.so";
				host().npp(NPPM_DMMREGASDCKDLG, 0, reinterpret_cast<LPARAM>(&data));
			}
			g_panel->dismissed = false;
			host().npp(NPPM_DMMSHOW, 0, reinterpret_cast<LPARAM>(g_panel.data()));
		}
		else if (g_panel)
		{
			g_panel->dismissed = true;
			host().npp(NPPM_DMMHIDE, 0, reinterpret_cast<LPARAM>(g_panel.data()));
		}
	}

	void updateMenuChecks()
	{
		const auto it = g_buffers.find(currentBuffer());
		host().setMenuCheck(funcItem[CmdReading], it != g_buffers.end() && it->second.reading);
		host().setMenuCheck(funcItem[CmdSyncScroll], g_settings.syncScroll);
		host().setMenuCheck(funcItem[CmdReadingByDefault], g_settings.readingModeByDefault);
		host().setMenuCheck(funcItem[CmdPanel], panelOpen());
	}

	void onActiveBufferChanged()
	{
		if (!g_ready)
			return;
		const int view = currentView();
		const UINT_PTR current = currentBuffer();
		const bool md = isMarkdown(current);
		BufferState& state = g_buffers[current];
		if (!state.seen)
		{
			state.seen = true;
			state.reading = md && g_settings.readingModeByDefault;
		}
		if (!md)
			state.reading = false;
		// both views: moving a document between views changes the other one too
		for (int v = 0; v < 2; ++v)
		{
			const UINT_PTR id = v == view ? current : bufferInView(v);
			const auto found = g_buffers.find(id);
			const bool active = id && found != g_buffers.end() && found->second.reading && viewWidget(v)->isVisible();
			if (active || g_reading[v])
				reading(v)->setActive(id, active);
		}
		if (md && !state.reading && g_settings.autoOpenPanel && !(g_panel && g_panel->dismissed) && !panelOpen())
			showPanel(true);
		if (panelOpen())
			g_panel->render(false);
		updateMenuChecks();
	}

	QTimer* renderTimer()
	{
		static QTimer* t = nullptr;
		if (!t)
		{
			t = new QTimer(qApp);
			t->setSingleShot(true);
			QObject::connect(t, &QTimer::timeout, t, [] {
				const UINT_PTR id = currentBuffer();
				if (!isMarkdown(id))
					return;
				if (panelOpen() && g_panel->bufferId == id)
					g_panel->render(false);
				ReadingOverlay* r = g_reading[currentView()];
				if (r && r->active() && r->bufferId == id)
					r->render(false);
			});
		}
		return t;
	}

	void scheduleRender()
	{
		const LRESULT length = host().sci(SCI_GETLENGTH);
		renderTimer()->start(length < 100000 ? 150 : length < 1000000 ? 400 : 1000);
	}

	// ---- commands
	void cmdTogglePanel() { showPanel(!panelOpen()); }

	void cmdToggleReading()
	{
		if (!g_ready)
			return;
		const int view = currentView();
		const UINT_PTR id = currentBuffer();
		BufferState& state = g_buffers[id];
		const bool enable = !state.reading;
		if (enable && !isMarkdown(id))
			state.forced = true; // an explicit request renders any document
		state.reading = enable;
		reading(view)->setActive(id, enable);
		if (!enable)
			viewWidget(view)->setFocus();
		if (panelOpen())
			g_panel->render(false);
		updateMenuChecks();
	}

	void cmdToggleSync()
	{
		g_settings.syncScroll = !g_settings.syncScroll;
		saveSettings();
		updateMenuChecks();
	}

	void cmdToggleReadingByDefault()
	{
		g_settings.readingModeByDefault = !g_settings.readingModeByDefault;
		saveSettings();
		updateMenuChecks();
	}

	// the page showing the current document, or null
	nplx::MarkdownPreview* pageShowingActive()
	{
		const UINT_PTR id = currentBuffer();
		ReadingOverlay* r = g_reading[currentView()];
		if (r && r->active() && r->bufferId == id)
			return r->page();
		if (panelOpen() && g_panel->bufferId == id && id)
			return g_panel->preview;
		return nullptr;
	}

	bool needPage()
	{
		if (pageShowingActive())
			return true;
		nplx::messageBox(NAME, "Open the preview panel or reading mode for this document first.", false);
		return false;
	}

	QString fileStem()
	{
		const QString name = QFileInfo(QString::fromStdString(host().pathOfBuffer(currentBuffer()))).completeBaseName();
		return name.isEmpty() ? QStringLiteral("document") : name;
	}
	QString suggestedPath(const char* ext)
	{
		const QString dir = dirOf(currentBuffer());
		return (dir.isEmpty() ? QDir::homePath() : dir) + QLatin1Char('/') + fileStem() + QLatin1Char('.') + QLatin1String(ext);
	}

	// the standalone page: the rendered body, custom.css, and the Mermaid blocks drawn by the browser
	QString renderedHtml(bool forClipboard)
	{
		const QString markdown = nplx::frontMatterAsTable(textOfView(currentView()));
		QString md = markdown;
		QStringList diagrams;
		if (g_settings.mermaid && !forClipboard)
		{
			static const QRegularExpression fence(QStringLiteral("(^|\\n)([ ]{0,3})(```|~~~)[ \\t]*mermaid[^\\n]*\\n(.*?)\\n[ ]{0,3}\\3[ \\t]*(?=\\n|$)"),
				QRegularExpression::DotMatchesEverythingOption);
			md.clear();
			qsizetype last = 0;
			auto it = fence.globalMatch(markdown);
			while (it.hasNext())
			{
				const QRegularExpressionMatch m = it.next();
				md += markdown.mid(last, m.capturedStart() - last) + m.captured(1) + QStringLiteral("\nNPLXMERMAID%1\n").arg(diagrams.size());
				diagrams << m.captured(4);
				last = m.capturedEnd();
			}
			md += markdown.mid(last);
		}
		QTextDocument doc;
		doc.setBaseUrl(QUrl::fromLocalFile(dirOf(currentBuffer()) + QLatin1Char('/')));
		doc.setMarkdown(md, QTextDocument::MarkdownDialectGitHub);
		QString html = doc.toHtml();
		for (int i = 0; i < diagrams.size(); i++)
			html.replace(QRegularExpression(QStringLiteral("<p[^>]*>NPLXMERMAID%1</p>").arg(i)),
				QStringLiteral("<pre class=\"mermaid\">") + diagrams[i].toHtmlEscaped() + QStringLiteral("</pre>"));
		if (forClipboard)
			return html;
		QString head = QStringLiteral("<meta charset=\"utf-8\"/>\n<title>") + fileStem().toHtmlEscaped() + QStringLiteral("</title>\n<style>")
			+ (dark() ? QStringLiteral("body{background:#1e1e1e;color:#d4d4d4}a{color:#4daafc}pre,code{background:#2d2d2d}")
					  : QStringLiteral("pre,code{background:#f3f3f3}"))
			+ QStringLiteral("body{max-width:980px;margin:2em auto;padding:0 1em;font-family:sans-serif;line-height:1.5}pre.mermaid{background:none;text-align:center}"
							 "table{border-collapse:collapse}td,th{border:1px solid #888;padding:4px 8px}</style>\n");
		QFile css(customCssPath());
		if (css.open(QIODevice::ReadOnly))
			head += QStringLiteral("<style>") + QString::fromUtf8(css.readAll()) + QStringLiteral("</style>\n");
		if (!diagrams.isEmpty())
			head += QStringLiteral("<script src=\"%1\"></script>\n<script>mermaid.initialize({startOnLoad:true%2});</script>\n")
						.arg(QLatin1String(MERMAID_CDN), dark() ? QStringLiteral(",theme:'dark'") : QString());
		html.replace(QRegularExpression(QStringLiteral("<head>.*?</head>"), QRegularExpression::DotMatchesEverythingOption),
			QStringLiteral("<head>") + head + QStringLiteral("</head>"));
		return html;
	}

	void cmdExportHtml()
	{
		if (!needPage())
			return;
		const QString path = QFileDialog::getSaveFileName(static_cast<QWidget*>(host().data()._nppHandle), QStringLiteral("Export to HTML"),
			suggestedPath("html"), QStringLiteral("HTML document (*.html *.htm)"));
		if (path.isEmpty())
			return;
		QFile f(path);
		if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate) || f.write(renderedHtml(false).toUtf8()) < 0)
			nplx::messageBox(NAME, ("Could not write " + path).toStdString(), true);
	}

	void printPage(QPrinter& printer)
	{
		QTextDocument* doc = pageShowingActive()->document()->clone();
		doc->print(&printer);
		delete doc;
	}

	void cmdExportPdf()
	{
		if (!needPage())
			return;
		const QString path = QFileDialog::getSaveFileName(static_cast<QWidget*>(host().data()._nppHandle), QStringLiteral("Export to PDF"),
			suggestedPath("pdf"), QStringLiteral("PDF document (*.pdf)"));
		if (path.isEmpty())
			return;
		QPrinter printer(QPrinter::HighResolution);
		printer.setOutputFormat(QPrinter::PdfFormat);
		printer.setOutputFileName(path);
		printer.setDocName(fileStem());
		printPage(printer);
		if (!QFileInfo(path).isFile())
			nplx::messageBox(NAME, ("Could not export " + path).toStdString(), true);
	}

	void cmdPrint()
	{
		if (!needPage())
			return;
		QPrinter printer(QPrinter::HighResolution);
		printer.setDocName(fileStem());
		QPrintDialog dlg(&printer, static_cast<QWidget*>(host().data()._nppHandle));
		if (dlg.exec() == QDialog::Accepted)
			printPage(printer);
	}

	void cmdCopyHtml()
	{
		if (!needPage())
			return;
		auto* mime = new QMimeData;
		mime->setHtml(renderedHtml(true));
		mime->setText(pageShowingActive()->toPlainText());
		QApplication::clipboard()->setMimeData(mime);
	}

	void cmdSettings()
	{
		const QString path = iniPath();
		if (!QFileInfo(path).isFile())
			saveSettings(); // every key, with its value, to edit
		const std::string p = path.toStdString();
		host().npp(NPPM_DOOPEN_UTF8, 0, reinterpret_cast<LPARAM>(p.c_str()));
	}

	void cmdAbout()
	{
		nplx::showAbout(NPLX_PORT_INFO, ("Markdown preview and reading mode.\nRenderer: Qt Markdown (CommonMark and GitHub Flavored Markdown)\nSettings: " + iniPath() + "\nLicense: GPL-3.0-or-later").toStdString());
	}

	void onThemeChanged()
	{
		if (panelOpen())
			g_panel->render(true);
		for (ReadingOverlay* r : g_reading)
			if (r && r->active())
				r->render(true);
	}

	void onFileSaved(UINT_PTR buf)
	{
		const QString path = QFileInfo(QString::fromStdString(host().pathOfBuffer(buf))).absoluteFilePath();
		if (path == QFileInfo(iniPath()).absoluteFilePath())
		{
			loadSettings();
			updateMenuChecks();
			onThemeChanged();
		}
	}

	struct Init
	{
		Init()
		{
			const char* names[CmdCount] = { "Toggle Preview Panel", "Toggle Reading Mode", "", "Sync Scrolling", "Open Markdown in Reading Mode", "",
				"Export to HTML...", "Export to PDF...", "Print...", "Copy Rendered HTML", "", "Settings...", "About MarkdownReader" };
			PFUNCPLUGINCMD actions[CmdCount] = { cmdTogglePanel, cmdToggleReading, nullptr, cmdToggleSync, cmdToggleReadingByDefault, nullptr,
				cmdExportHtml, cmdExportPdf, cmdPrint, cmdCopyHtml, nullptr, cmdSettings, cmdAbout };
			for (int i = 0; i < CmdCount; i++)
			{
				nplx::setItemName(funcItem[i], names[i]);
				funcItem[i]._pFunc = actions[i];
			}
			funcItem[CmdSyncScroll]._init2Check = true;
		}
	} init;

	void notify(SCNotification* n)
	{
		switch (n->nmhdr.code)
		{
			case NPPN_READY:
				loadSettings();
				g_ready = true;
				onActiveBufferChanged();
				break;
			case NPPN_BUFFERACTIVATED:
			case NPPN_LANGCHANGED:
			case NPPN_FILERENAMED:
				onActiveBufferChanged();
				break;
			case NPPN_FILESAVED:
				onFileSaved(static_cast<UINT_PTR>(n->nmhdr.idFrom));
				break;
			case NPPN_FILECLOSED:
				g_buffers.erase(static_cast<UINT_PTR>(n->nmhdr.idFrom));
				break;
			case NPPN_DARKMODECHANGED:
				onThemeChanged();
				break;
			case NPPN_GLOBALMODIFIED:
				if (g_ready)
					scheduleRender();
				break;
			case NPPN_SHUTDOWN:
				g_ready = false;
				for (ReadingOverlay*& r : g_reading)
				{
					delete r;
					r = nullptr;
				}
				break;
			case SCN_MODIFIED:
				if (g_ready && (n->modificationType & (SC_MOD_INSERTTEXT | SC_MOD_DELETETEXT)) && n->nmhdr.hwndFrom == host().currentView())
					scheduleRender();
				break;
			case SCN_UPDATEUI:
				if (g_ready && (n->updated & SC_UPDATE_V_SCROLL))
				{
					const int view = n->nmhdr.hwndFrom == host().data()._scintillaSecondHandle ? 1 : 0;
					if (g_reading[view] && g_reading[view]->active())
						syncPageFromEditor(g_reading[view]->page(), view);
					if (panelOpen() && view == currentView() && g_panel->bufferId == currentBuffer())
						syncPageFromEditor(g_panel->preview, view);
				}
				break;
			default:
				break;
		}
	}

	LRESULT message(UINT, WPARAM, LPARAM) { return TRUE; }
}

NPLX_PLUGIN_ENTRY_POINTS("MarkdownReader", funcItem, CmdCount, notify, message)
