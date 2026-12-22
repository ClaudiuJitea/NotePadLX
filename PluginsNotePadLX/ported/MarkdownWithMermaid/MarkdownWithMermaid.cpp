// Markdown with Mermaid (https://github.com/rhyots/Markdown_with_Mermaid), Copyright (c) 2026 Artyom Nikiforov (rhyots).
// MIT License (LICENSE).
//
// NPLX: Markdown with Mermaid 1.4.1, rewritten for NotePadLX (Linux). Upstream is a WebView2 page (markdown-it, the
// VS Code preview style, Mermaid 11.16.1, its own PDF and DOCX writers); NotePadLX has no browser engine, so:
//  - the docked preview is the Qt Markdown renderer of the plugin kit (CommonMark and GitHub Flavored Markdown), with
//    upstream's menu: show/hide (Ctrl+Alt+M), refresh, scroll sync, auto-show for Markdown files, outline, light/dark;
//  - Mermaid blocks show as code in the preview; "Export rendered HTML..." and "Open in browser" write a page whose
//    Mermaid blocks the browser draws (with the mermaid.min.js put in the plugin's config folder, offline, or else
//    Mermaid 11.16.1 from the jsDelivr CDN);
//  - PDF is printed by Qt, and the editable document is OpenDocument (.odt, opened by Word and LibreOffice) in place
//    of DOCX.
// A selection in the editor exports only the selection, as upstream.

#include <QApplication>
#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QListWidget>
#include <QPageSize>
#include <QPointer>
#include <QPrinter>
#include <QRegularExpression>
#include <QScrollBar>
#include <QSplitter>
#include <QStandardPaths>
#include <QTextBlock>
#include <QTextDocument>
#include <QTextDocumentWriter>
#include <QTimer>
#include <QUrl>

#include <string>

#include "MarkdownPreview.h"
#include "NplxPluginKit.h"
#include "PluginDockingQt.h"

namespace
{
	enum Cmd { CmdToggle, CmdRefresh, CmdSync, CmdAuto, CmdOutline, CmdTheme, CmdHtml, CmdBrowser, CmdPdf, CmdOdt, CmdSep, CmdAbout, CmdCount };
	FuncItem funcItem[CmdCount];
	ShortcutKey toggleShortcut{ true, true, false, 'M' };
	const char mermaidCdn[] = "https://cdn.jsdelivr.net/npm/mermaid@11.16.1/dist/mermaid.min.js";

	bool syncScroll = true;
	bool automatic = true;
	bool dark = false;
	bool g_syncing = false;

	nplx::Settings& settings()
	{
		static nplx::Settings s("Markdown_with_Mermaid");
		return s;
	}

	QString currentDir()
	{
		const std::string path = nplx::host().currentPath();
		const size_t slash = path.find_last_of('/');
		return slash == std::string::npos ? QString() : QString::fromStdString(path.substr(0, slash));
	}

	// ---- Markdown to a page, the Mermaid blocks kept for the browser
	struct Fenced
	{
		QString markdown; // with a placeholder paragraph per Mermaid block
		QStringList diagrams;
	};

	Fenced takeMermaid(const QString& markdown)
	{
		Fenced out;
		static const QRegularExpression fence(QStringLiteral("(^|\\n)([ ]{0,3})(```|~~~)[ \\t]*mermaid[^\\n]*\\n(.*?)\\n[ ]{0,3}\\3[ \\t]*(?=\\n|$)"),
			QRegularExpression::DotMatchesEverythingOption);
		qsizetype last = 0;
		auto it = fence.globalMatch(markdown);
		while (it.hasNext())
		{
			const QRegularExpressionMatch m = it.next();
			out.markdown += markdown.mid(last, m.capturedStart() - last);
			out.markdown += m.captured(1) + QStringLiteral("\nNPLXMERMAID%1\n").arg(out.diagrams.size());
			out.diagrams << m.captured(4);
			last = m.capturedEnd();
		}
		out.markdown += markdown.mid(last);
		return out;
	}

	QString mermaidScript()
	{
		QFile local(QString::fromStdString(nplx::host().pluginsConfigDir()) + QStringLiteral("/Markdown_with_Mermaid/mermaid.min.js"));
		if (local.open(QIODevice::ReadOnly))
			return QStringLiteral("<script>") + QString::fromUtf8(local.readAll()) + QStringLiteral("</script>\n");
		return QStringLiteral("<script src=\"%1\"></script>\n").arg(QLatin1String(mermaidCdn));
	}

	QString renderedHtml(const QString& markdown, const QString& baseDir, const QString& title)
	{
		const Fenced fenced = takeMermaid(nplx::frontMatterAsTable(markdown));
		QTextDocument doc;
		doc.setBaseUrl(QUrl::fromLocalFile(baseDir + QLatin1Char('/')));
		doc.setMarkdown(fenced.markdown, QTextDocument::MarkdownDialectGitHub);
		QString html = doc.toHtml();
		for (int i = 0; i < fenced.diagrams.size(); i++)
		{
			const QRegularExpression para(QStringLiteral("<p[^>]*>NPLXMERMAID%1</p>").arg(i));
			html.replace(para, QStringLiteral("<pre class=\"mermaid\">") + fenced.diagrams[i].toHtmlEscaped() + QStringLiteral("</pre>"));
		}
		QString head = QStringLiteral("<meta charset=\"utf-8\"/>\n<title>") + title.toHtmlEscaped() + QStringLiteral("</title>\n")
			+ QStringLiteral("<style>body{max-width:980px;margin:2em auto;padding:0 1em;font-family:sans-serif;line-height:1.5}"
							 "pre,code{background:#f3f3f3}pre.mermaid{background:none;text-align:center}"
							 "table{border-collapse:collapse}td,th{border:1px solid #ccc;padding:4px 8px}</style>\n");
		if (!fenced.diagrams.isEmpty())
			head += mermaidScript() + (dark ? QStringLiteral("<script>mermaid.initialize({startOnLoad:true,theme:'dark'});</script>\n")
											: QStringLiteral("<script>mermaid.initialize({startOnLoad:true});</script>\n"));
		html.replace(QRegularExpression(QStringLiteral("<head>.*?</head>"), QRegularExpression::DotMatchesEverythingOption),
			QStringLiteral("<head>") + head + QStringLiteral("</head>"));
		return html;
	}

	// what is exported: the selection, or the whole document
	QString exportSource()
	{
		const std::string selected = nplx::host().selectedText();
		return QString::fromStdString(selected.empty() ? nplx::host().text() : selected);
	}

	QString suggestedPath(const char* ext)
	{
		const QString path = QString::fromStdString(nplx::host().currentPath());
		const QFileInfo fi(path);
		const QString dir = fi.isAbsolute() && fi.dir().exists() ? fi.absolutePath() : QDir::homePath();
		return dir + QLatin1Char('/') + (fi.completeBaseName().isEmpty() ? QStringLiteral("document") : fi.completeBaseName()) + QLatin1Char('.') + QLatin1String(ext);
	}

	// ---- the panel: the preview and its outline
	class Panel : public QWidget
	{
	public:
		Panel()
		{
			setObjectName(QStringLiteral("MarkdownWithMermaidPanel"));
			auto* layout = new QHBoxLayout(this);
			layout->setContentsMargins(0, 0, 0, 0);
			auto* split = new QSplitter(this);
			outline = new QListWidget(split);
			outline->setObjectName(QStringLiteral("outline"));
			outline->hide();
			preview = new nplx::MarkdownPreview(split);
			preview->setObjectName(QStringLiteral("preview"));
			split->setStretchFactor(1, 4);
			layout->addWidget(split);
			connect(preview->verticalScrollBar(), &QScrollBar::valueChanged, this, [](int v) { syncFromPreview(v); });
			connect(outline, &QListWidget::itemActivated, this, [this](QListWidgetItem* item) { gotoHeading(item); });
			connect(outline, &QListWidget::itemClicked, this, [this](QListWidgetItem* item) { gotoHeading(item); });
		}

		void render()
		{
			g_syncing = true;
			preview->setMarkdownText(QString::fromStdString(nplx::host().text()), currentDir());
			g_syncing = false;
			fillOutline();
			syncFromEditor();
		}

		void applyTheme()
		{
			QPalette p = QApplication::palette();
			if (dark)
			{
				p.setColor(QPalette::Base, QColor(0x1e, 0x1e, 0x1e));
				p.setColor(QPalette::Text, QColor(0xd4, 0xd4, 0xd4));
				p.setColor(QPalette::Link, QColor(0x4d, 0xaa, 0xfc));
			}
			preview->setPalette(p);
			const QString md = QString::fromStdString(nplx::host().text());
			preview->setMarkdownText(QString(), currentDir()); // restyle the code blocks with the new colours
			preview->setMarkdownText(md, currentDir());
		}

		void syncFromEditor()
		{
			if (!syncScroll || g_syncing || !isVisible())
				return;
			const nplx::Host& h = nplx::host();
			const double lines = static_cast<double>(h.sci(SCI_VISIBLEFROMDOCLINE, static_cast<WPARAM>(h.sci(SCI_GETLINECOUNT))));
			const double range = lines - static_cast<double>(h.sci(SCI_LINESONSCREEN));
			g_syncing = true;
			preview->scrollToFraction(range > 0 ? static_cast<double>(h.sci(SCI_GETFIRSTVISIBLELINE)) / range : 0.0);
			g_syncing = false;
		}

		nplx::MarkdownPreview* preview;
		QListWidget* outline;

	protected:
		void showEvent(QShowEvent* e) override
		{
			QWidget::showEvent(e);
			nplx::host().setMenuCheck(funcItem[CmdToggle], true);
			render();
		}
		void hideEvent(QHideEvent* e) override
		{
			QWidget::hideEvent(e);
			nplx::host().setMenuCheck(funcItem[CmdToggle], false);
		}

	private:
		static void syncFromPreview(int value);

		void fillOutline()
		{
			outline->clear();
			for (QTextBlock b = preview->document()->begin(); b.isValid(); b = b.next())
			{
				const int level = b.blockFormat().headingLevel();
				if (level <= 0)
					continue;
				auto* item = new QListWidgetItem(QString(2 * (level - 1), QLatin1Char(' ')) + b.text(), outline);
				item->setData(Qt::UserRole, b.position());
			}
		}

		void gotoHeading(QListWidgetItem* item)
		{
			QTextCursor c(preview->document());
			c.setPosition(item->data(Qt::UserRole).toInt());
			const QRect r = preview->cursorRect(c);
			preview->verticalScrollBar()->setValue(preview->verticalScrollBar()->value() + r.top());
		}
	};

	QPointer<Panel> g_panel;

	void Panel::syncFromPreview(int value)
	{
		if (!syncScroll || g_syncing || !g_panel)
			return;
		QScrollBar* bar = g_panel->preview->verticalScrollBar();
		if (bar->maximum() <= 0)
			return;
		const nplx::Host& h = nplx::host();
		const double lines = static_cast<double>(h.sci(SCI_VISIBLEFROMDOCLINE, static_cast<WPARAM>(h.sci(SCI_GETLINECOUNT))));
		const double range = lines - static_cast<double>(h.sci(SCI_LINESONSCREEN));
		if (range <= 0)
			return;
		g_syncing = true;
		h.sci(SCI_SETFIRSTVISIBLELINE, static_cast<WPARAM>(static_cast<double>(value) / bar->maximum() * range + 0.5));
		g_syncing = false;
	}

	bool visible() { return g_panel && g_panel->isVisible(); }

	QTimer* renderTimer()
	{
		static QTimer* t = nullptr;
		if (!t)
		{
			t = new QTimer(qApp);
			t->setSingleShot(true);
			QObject::connect(t, &QTimer::timeout, t, [] {
				if (visible())
					g_panel->render();
			});
		}
		return t;
	}

	void showPanel()
	{
		if (!g_panel)
		{
			g_panel = new Panel;
			static DockedWidgetData data;
			data.hClient = g_panel;
			data.pszName = "Markdown_with_Mermaid";
			data.dlgID = CmdToggle;
			data.uMask = DWS_DF_CONT_RIGHT;
			data.pszModuleName = "MarkdownWithMermaid.so";
			nplx::host().npp(NPPM_DMMREGASDCKDLG, 0, reinterpret_cast<LPARAM>(&data));
			if (dark)
				g_panel->applyTheme();
		}
		nplx::host().npp(NPPM_DMMSHOW, 0, reinterpret_cast<LPARAM>(g_panel.data()));
	}

	void hidePanel()
	{
		if (g_panel)
			nplx::host().npp(NPPM_DMMHIDE, 0, reinterpret_cast<LPARAM>(g_panel.data()));
	}

	void togglePanel() { visible() ? hidePanel() : showPanel(); }

	void refresh()
	{
		if (!visible())
			showPanel();
		else
		{
			g_panel->preview->setMarkdownText(QString(), currentDir()); // forget the cached text: a full render
			g_panel->render();
		}
	}

	void saveOptions()
	{
		settings().setInt("Options", "SyncScroll", syncScroll ? 1 : 0);
		settings().setInt("Options", "AutoShow", automatic ? 1 : 0);
		settings().setInt("Options", "Dark", dark ? 1 : 0);
		settings().save();
	}

	void toggleSync()
	{
		syncScroll = !syncScroll;
		nplx::host().setMenuCheck(funcItem[CmdSync], syncScroll);
		saveOptions();
		if (visible())
			g_panel->syncFromEditor();
	}

	void toggleAutomatic()
	{
		automatic = !automatic;
		nplx::host().setMenuCheck(funcItem[CmdAuto], automatic);
		saveOptions();
	}

	void outline()
	{
		if (!visible())
			showPanel();
		g_panel->outline->setVisible(!g_panel->outline->isVisible());
	}

	void theme()
	{
		if (!visible())
			showPanel();
		dark = !dark;
		saveOptions();
		g_panel->applyTheme();
	}

	bool writeFile(const QString& path, const QByteArray& bytes)
	{
		QFile f(path);
		if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate) || f.write(bytes) != bytes.size())
			return false;
		return true;
	}

	QString pageTitle()
	{
		const QString name = QFileInfo(QString::fromStdString(nplx::host().currentPath())).completeBaseName();
		return name.isEmpty() ? QStringLiteral("Markdown") : name;
	}

	void exportHtml()
	{
		const QString path = QFileDialog::getSaveFileName(static_cast<QWidget*>(nplx::host().data()._nppHandle),
			QStringLiteral("Export rendered HTML"), suggestedPath("html"), QStringLiteral("HTML document (*.html)"));
		if (path.isEmpty())
			return;
		if (!writeFile(path, renderedHtml(exportSource(), currentDir(), pageTitle()).toUtf8()))
			nplx::messageBox("Markdown_with_Mermaid", "Could not save HTML document.", true);
	}

	void openInBrowser()
	{
		const QString dir = QStandardPaths::writableLocation(QStandardPaths::TempLocation) + QStringLiteral("/Markdown_with_Mermaid");
		QDir().mkpath(dir);
		const QString path = dir + QLatin1Char('/') + pageTitle() + QStringLiteral(".html");
		// relative images and links are found from the document's folder
		QString html = renderedHtml(exportSource(), currentDir(), pageTitle());
		html.replace(QStringLiteral("<head>"), QStringLiteral("<head><base href=\"") + QUrl::fromLocalFile(currentDir() + QLatin1Char('/')).toString() + QStringLiteral("\"/>"));
		if (!writeFile(path, html.toUtf8()))
		{
			nplx::messageBox("Markdown_with_Mermaid", "Cannot create a temporary preview file.", true);
			return;
		}
		QDesktopServices::openUrl(QUrl::fromLocalFile(path));
	}

	// the document as Qt renders it (Mermaid as code), for PDF and ODT
	void renderDocument(QTextDocument& doc)
	{
		doc.setBaseUrl(QUrl::fromLocalFile(currentDir() + QLatin1Char('/')));
		doc.setMarkdown(nplx::frontMatterAsTable(exportSource()), QTextDocument::MarkdownDialectGitHub);
	}

	void exportPdf()
	{
		const QString path = QFileDialog::getSaveFileName(static_cast<QWidget*>(nplx::host().data()._nppHandle),
			QStringLiteral("Export PDF"), suggestedPath("pdf"), QStringLiteral("PDF document (*.pdf)"));
		if (path.isEmpty())
			return;
		QTextDocument doc;
		renderDocument(doc);
		QPrinter printer(QPrinter::HighResolution);
		printer.setOutputFormat(QPrinter::PdfFormat);
		printer.setOutputFileName(path);
		printer.setPageSize(QPageSize(QPageSize::A4));
		printer.setDocName(pageTitle());
		doc.print(&printer);
		if (!QFileInfo(path).exists())
			nplx::messageBox("Markdown_with_Mermaid", "Could not save PDF document.", true);
	}

	void exportOdt()
	{
		const QString path = QFileDialog::getSaveFileName(static_cast<QWidget*>(nplx::host().data()._nppHandle),
			QStringLiteral("Export document"), suggestedPath("odt"), QStringLiteral("OpenDocument text (*.odt)"));
		if (path.isEmpty())
			return;
		QTextDocument doc;
		renderDocument(doc);
		QTextDocumentWriter writer(path, "odf");
		if (!writer.write(&doc))
			nplx::messageBox("Markdown_with_Mermaid", "Could not save the document.", true);
	}

	void about()
	{
		nplx::showAbout(NPLX_PORT_INFO, "Markdown preview and Mermaid diagram rendering.\nMermaid diagrams are drawn in the exported HTML and by \"Open in browser\".\nCtrl+Alt+M: show/hide preview.");
	}

	struct Init
	{
		Init()
		{
			const char* names[CmdCount] = { "Markdown_with_Mermaid: show/hide preview", "Refresh preview", "Synchronize with editor scrolling",
				"Auto-show for Markdown files", "Toggle outline", "Toggle light/dark theme", "Export rendered HTML...", "Open in browser",
				"Export PDF...", "Export document (ODT)...", "", "About Markdown_with_Mermaid" };
			PFUNCPLUGINCMD actions[CmdCount] = { togglePanel, refresh, toggleSync, toggleAutomatic, outline, theme, exportHtml, openInBrowser,
				exportPdf, exportOdt, nullptr, about };
			for (int i = 0; i < CmdCount; ++i)
			{
				nplx::setItemName(funcItem[i], names[i]);
				funcItem[i]._pFunc = actions[i];
			}
			funcItem[CmdToggle]._pShKey = &toggleShortcut;
		}
	} init;

	void autoShow()
	{
		if (!automatic)
			return;
		if (nplx::isMarkdownPath(nplx::host().currentPath()))
			showPanel();
		else
			hidePanel();
	}

	void notify(SCNotification* n)
	{
		switch (n->nmhdr.code)
		{
			case NPPN_READY:
				syncScroll = settings().getInt("Options", "SyncScroll", 1) != 0;
				automatic = settings().getInt("Options", "AutoShow", 1) != 0;
				dark = settings().getInt("Options", "Dark", 0) != 0;
				nplx::host().setMenuCheck(funcItem[CmdSync], syncScroll);
				nplx::host().setMenuCheck(funcItem[CmdAuto], automatic);
				autoShow();
				break;
			case NPPN_BUFFERACTIVATED:
			case NPPN_FILESAVED:
			case NPPN_FILERENAMED:
				autoShow();
				if (visible())
					renderTimer()->start(80);
				break;
			case SCN_MODIFIED:
				if (visible() && (n->modificationType & (SC_MOD_INSERTTEXT | SC_MOD_DELETETEXT)) && n->nmhdr.hwndFrom == nplx::host().currentView())
					renderTimer()->start(400);
				break;
			case SCN_UPDATEUI:
				if (visible() && (n->updated & SC_UPDATE_V_SCROLL))
					g_panel->syncFromEditor();
				break;
			case NPPN_SHUTDOWN:
				g_panel = nullptr; // NotePadLX owns the docked widget
				break;
			default:
				break;
		}
	}

	LRESULT message(UINT, WPARAM, LPARAM) { return TRUE; }
}

NPLX_PLUGIN_ENTRY_POINTS("Markdown_with_Mermaid", funcItem, CmdCount, notify, message)

// for the tests: the page "Export rendered HTML" writes
NPLX_PLUGIN_EXPORT void nplxMermaidHtml(const char* markdown, std::string* html)
{
	*html = renderedHtml(QString::fromUtf8(markdown), QDir::homePath(), QStringLiteral("test")).toStdString();
}
