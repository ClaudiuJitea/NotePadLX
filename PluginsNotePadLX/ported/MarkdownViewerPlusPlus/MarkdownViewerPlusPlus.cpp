// NotePadLX rewrite of MarkdownViewer++ 0.8.2 by Savas Ziplies (nea) (C#, MIT), https://github.com/nea/MarkdownViewerPlusPlus
//
// A dockable panel (Ctrl+Shift+M) with the current document rendered as Markdown, updated as it is edited and when
// another document is shown, for the file extensions of the options (all files when none are given; new documents as
// an option); the editor's scrolling followed by the preview (an option of the menu); the panel's menu bar: export as
// HTML (the plugin's style sheet and the options' custom CSS, @import statements first) or as PDF (page size,
// orientation and margins of the options), each opened after the export as an option; send as an e-mail, to the
// printer or as HTML to the clipboard; refresh; options and about.
//
// NPLX: the preview is Qt's Markdown renderer (nplx::MarkdownPreview) in place of Markdig with HTML Renderer, and the
// PDF is made by Qt (PdfSharp upstream); the e-mails open the desktop's mail program with a mailto: link (Outlook
// upstream): the text e-mail with the document as its body, the HTML e-mail with its subject and the HTML on the
// clipboard to paste. Options in <plugins config>/MarkdownViewerPlusPlus.ini, as upstream.

#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QDesktopServices>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMenuBar>
#include <QMimeData>
#include <QPlainTextEdit>
#include <QPointer>
#include <QPrintDialog>
#include <QPrinter>
#include <QRegularExpression>
#include <QScrollBar>
#include <QTabWidget>
#include <QTimer>
#include <QUrl>
#include <QUrlQuery>
#include <QVBoxLayout>

#include <dlfcn.h>

#include <string>

#include "MarkdownPreview.h"
#include "NplxPluginKit.h"
#include "PluginDockingQt.h"

using nplx::host;

namespace
{
constexpr const char* kName = "MarkdownViewer++";
constexpr const char* kSection = "MarkdownViewerPlusPlus";

std::string pluginDir()
{
	Dl_info info{};
	dladdr(reinterpret_cast<void*>(&pluginDir), &info);
	const std::string p = info.dli_fname ? info.dli_fname : "";
	return p.substr(0, p.find_last_of('/'));
}

QWidget* mainWindow() { return static_cast<QWidget*>(host().data()._nppHandle); }

// upstream Resources.MarkdownViewerHTML
const char* const kBaseCss = "/* Avoid page breaks inside the most common attributes, especially for exports (i.e. PDF) */\n"
							 "td, h1, h2, h3, h4, h5, p, ul, ol, li {\n    page-break-inside: avoid; \n}";

// PdfSharp's page sizes (the names in the options) and Qt's
struct PageSizeName
{
	const char* name;
	QPageSize::PageSizeId id;
};
const PageSizeName kPageSizes[] = { { "A0", QPageSize::A0 }, { "A1", QPageSize::A1 }, { "A2", QPageSize::A2 }, { "A3", QPageSize::A3 },
	{ "A4", QPageSize::A4 }, { "A5", QPageSize::A5 }, { "B0", QPageSize::B0 }, { "B1", QPageSize::B1 }, { "B2", QPageSize::B2 },
	{ "B3", QPageSize::B3 }, { "B4", QPageSize::B4 }, { "B5", QPageSize::B5 }, { "Letter", QPageSize::Letter }, { "Legal", QPageSize::Legal },
	{ "Ledger", QPageSize::Ledger }, { "Tabloid", QPageSize::Tabloid }, { "Executive", QPageSize::Executive } };

// ------------------------------------------------------------------------------------------------------- options

struct Options
{
	bool synchronizeScrolling = false;
	QString fileExtensions;
	bool inclNewFiles = true;
	QString htmlCssStyle;
	QString pdfOrientation = QStringLiteral("Portrait");
	QString pdfPageSize = QStringLiteral("A4");
	QString margins = QStringLiteral("5,5,5,5");
	bool pdfOpenExport = false, htmlOpenExport = false;

	void load()
	{
		nplx::Settings ini(kSection);
		ini.load();
		if (!ini.hasSection(kSection))
			return; // the defaults
		auto str = [&](const char* k, const QString& def) { return QString::fromStdString(ini.get(kSection, k, def.toStdString())); };
		synchronizeScrolling = ini.getInt(kSection, "synchronizeScrolling", 0) != 0;
		fileExtensions = str("fileExtensions", QString());
		inclNewFiles = ini.getInt(kSection, "inclNewFiles", 0) != 0;
		htmlCssStyle = str("htmlCssStyle", QString()).replace(QStringLiteral(" \\n "), QStringLiteral("\n"));
		pdfOrientation = str("pdfOrientation", pdfOrientation);
		pdfPageSize = str("pdfPageSize", pdfPageSize);
		margins = str("margins", margins);
		pdfOpenExport = ini.getInt(kSection, "pdfOpenExport", 0) != 0;
		htmlOpenExport = ini.getInt(kSection, "htmlOpenExport", 0) != 0;
	}

	void save() const
	{
		nplx::Settings ini(kSection);
		ini.load();
		ini.setInt(kSection, "synchronizeScrolling", synchronizeScrolling);
		ini.set(kSection, "fileExtensions", fileExtensions.toStdString());
		ini.setInt(kSection, "inclNewFiles", inclNewFiles);
		QString css = htmlCssStyle;
		ini.set(kSection, "htmlCssStyle", css.replace(QLatin1Char('\n'), QStringLiteral(" \\n ")).toStdString());
		ini.set(kSection, "pdfOrientation", pdfOrientation.toStdString());
		ini.set(kSection, "pdfPageSize", pdfPageSize.toStdString());
		ini.set(kSection, "margins", margins.toStdString());
		ini.setInt(kSection, "pdfOpenExport", pdfOpenExport);
		ini.setInt(kSection, "htmlOpenExport", htmlOpenExport);
		ini.save();
	}

	// left, top, right, bottom in millimetres (5 each if not valid)
	QMarginsF marginsMm() const
	{
		const QStringList parts = margins.split(QLatin1Char(','));
		int v[4];
		bool ok = parts.size() == 4;
		for (int i = 0; ok && i < 4; ++i)
			v[i] = parts[i].trimmed().toInt(&ok);
		return ok ? QMarginsF(v[0], v[1], v[2], v[3]) : QMarginsF(5, 5, 5, 5);
	}

	QPageSize::PageSizeId pageSize() const
	{
		for (const auto& p : kPageSizes)
			if (pdfPageSize.compare(QLatin1String(p.name), Qt::CaseInsensitive) == 0)
				return p.id;
		return QPageSize::A4;
	}

	// upstream ValidateFileExtension
	bool validFile(const QString& path) const
	{
		if (fileExtensions.isEmpty())
			return true;
		const QFileInfo fi(path);
		const QString ext = fi.suffix();
		if (ext.isEmpty())
			return inclNewFiles && fi.fileName().startsWith(QLatin1String("new "));
		return fileExtensions.toLower().contains(ext.toLower());
	}

	// upstream getCSS: the custom CSS's @import statements, the plugin's CSS, the rest of the custom CSS
	QString css() const
	{
		static const QRegularExpression imports(QStringLiteral("(@import\\s.+;)"));
		QString importStatements;
		for (auto it = imports.globalMatch(htmlCssStyle); it.hasNext();)
			importStatements += it.next().captured(1) + QLatin1Char('\n');
		QString rest = htmlCssStyle;
		rest.remove(imports);
		return importStatements + QLatin1Char('\n') + QString::fromLatin1(kBaseCss) + QLatin1Char('\n') + rest.trimmed();
	}
} g_options;

// ------------------------------------------------------------------------------------------------------- the panel

FuncItem g_funcs[6];
constexpr int kToggleItem = 0, kSyncItem = 2;
ShortcutKey g_key{ true, false, true, 'M' };

class Panel;
QPointer<Panel> g_panel;
bool g_visible = false;

class Panel : public QWidget
{
public:
	nplx::MarkdownPreview* preview;
	QTimer renderTimer;
	QString path, rawText;

	Panel()
	{
		setObjectName(QStringLiteral("MarkdownViewerPlusPlus"));
		auto* layout = new QVBoxLayout(this);
		layout->setContentsMargins(0, 0, 0, 0);
		layout->setSpacing(0);
		auto* bar = new QMenuBar(this);
		bar->setObjectName(QStringLiteral("menuBar"));
		bar->setNativeMenuBar(false);
		QMenu* exportAs = bar->addMenu(QStringLiteral("Export as"));
		exportAs->addAction(QStringLiteral("HTML"), this, [this] { exportHtml(); })->setObjectName(QStringLiteral("exportHtml"));
		exportAs->addAction(QStringLiteral("PDF"), this, [this] { exportPdf(); })->setObjectName(QStringLiteral("exportPdf"));
		QMenu* send = bar->addMenu(QStringLiteral("Send"));
		send->addAction(QStringLiteral("as HTML E-mail"), this, [this] { mail(true); });
		send->addAction(QStringLiteral("as Text E-mail"), this, [this] { mail(false); });
		send->addAction(QStringLiteral("to Printer"), this, [this] { print(); });
		send->addAction(QStringLiteral("HTML to Clipboard"), this, [this] { toClipboard(); })->setObjectName(QStringLiteral("toClipboard"));
		QMenu* view = bar->addMenu(QStringLiteral("View"));
		view->addAction(QStringLiteral("Refresh"), this, [this] { renderNow(); });
		QMenu* help = bar->addMenu(QStringLiteral("?"));
		help->addAction(QStringLiteral("Options"), this, [] { g_funcs[4]._pFunc(); });
		help->addAction(QStringLiteral("About"), this, [] { g_funcs[5]._pFunc(); });
		layout->setMenuBar(bar);
		preview = new nplx::MarkdownPreview(this);
		layout->addWidget(preview, 1);
		renderTimer.setSingleShot(true);
		renderTimer.setInterval(300);
		connect(&renderTimer, &QTimer::timeout, this, [this] { renderNow(); });
	}

	void renderNow()
	{
		renderTimer.stop();
		path = QString::fromStdString(host().currentPath());
		const QString dir = QFileInfo(path).isAbsolute() ? QFileInfo(path).absolutePath() : QString();
		if (g_options.validFile(path))
		{
			const std::string t = host().text();
			rawText = QString::fromUtf8(t.data(), static_cast<qsizetype>(t.size()));
			preview->setMarkdownText(rawText, dir);
			if (g_options.synchronizeScrolling)
				syncScroll();
		}
		else
		{
			rawText.clear();
			preview->setMarkdownText(QStringLiteral("Your configuration settings do not include the currently selected file extension.\n\n"
													"The rendered file extensions are **'%1'**.\n\nThe current file is **'%2'**.")
										 .arg(g_options.fileExtensions, QFileInfo(path).fileName()),
				dir);
		}
	}

	// upstream ScrollByRatioVertically: the editor's scroll position as a ratio
	void syncScroll()
	{
		const double lines = static_cast<double>(host().sci(SCI_VISIBLEFROMDOCLINE, static_cast<WPARAM>(host().sci(SCI_GETLINECOUNT))));
		const double onScreen = static_cast<double>(host().sci(SCI_LINESONSCREEN));
		const double first = static_cast<double>(host().sci(SCI_GETFIRSTVISIBLELINE));
		preview->scrollToFraction(lines > onScreen ? std::min(1.0, first / (lines - onScreen)) : 0.0);
	}

	QString title() const { return QFileInfo(path).fileName().isEmpty() ? QString::fromLatin1(kName) : QFileInfo(path).fileName(); }

	QString buildHtml() const { return preview->exportHtml(title(), g_options.css()); }

	QString suggested(const char* ext) const
	{
		const QFileInfo fi(path);
		return (fi.isAbsolute() ? fi.absolutePath() + QLatin1Char('/') : QString()) + fi.completeBaseName() + QLatin1String(ext);
	}

	bool writeHtml(const QString& file) const
	{
		QFile f(file);
		if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate))
			return false;
		f.write(buildHtml().toUtf8());
		return true;
	}

	bool writePdf(const QString& file) const
	{
		return preview->exportPdf(file, g_options.pdfOrientation.compare(QLatin1String("Landscape"), Qt::CaseInsensitive) == 0 ? QPageLayout::Landscape : QPageLayout::Portrait,
			g_options.pageSize(), g_options.marginsMm());
	}

	void exportHtml()
	{
		const QString file = QFileDialog::getSaveFileName(mainWindow(), QStringLiteral("Export as HTML"), suggested(".html"), QStringLiteral("HTML files (*.html);;All files (*)"));
		if (file.isEmpty())
			return;
		if (!writeHtml(file))
			return nplx::messageBox(kName, ("Could not write " + file).toStdString(), true);
		if (g_options.htmlOpenExport)
			QDesktopServices::openUrl(QUrl::fromLocalFile(file));
	}

	void exportPdf()
	{
		const QString file = QFileDialog::getSaveFileName(mainWindow(), QStringLiteral("Export as PDF"), suggested(".pdf"), QStringLiteral("PDF files (*.pdf);;All files (*)"));
		if (file.isEmpty())
			return;
		if (!writePdf(file))
			return nplx::messageBox(kName, ("Could not write " + file).toStdString(), true);
		if (g_options.pdfOpenExport)
			QDesktopServices::openUrl(QUrl::fromLocalFile(file));
	}

	void mail(bool html)
	{
		QUrl url(QStringLiteral("mailto:"));
		QUrlQuery q;
		q.addQueryItem(QStringLiteral("subject"), title());
		if (html)
			toClipboard();
		else
			q.addQueryItem(QStringLiteral("body"), rawText);
		url.setQuery(q);
		QDesktopServices::openUrl(url);
	}

	void print()
	{
		QPrinter printer(QPrinter::HighResolution);
		printer.setDocName(title());
		printer.setPageMargins(g_options.marginsMm(), QPageLayout::Millimeter);
		QPrintDialog dlg(&printer, mainWindow());
		if (dlg.exec() == QDialog::Accepted)
			preview->document()->print(&printer);
	}

	void toClipboard() const
	{
		auto* mime = new QMimeData;
		mime->setHtml(buildHtml());
		mime->setText(rawText);
		QApplication::clipboard()->setMimeData(mime);
	}
};

void setVisible(bool show)
{
	if (show)
	{
		if (!g_panel)
		{
			g_panel = new Panel;
			static DockedWidgetData dock;
			static const std::string icon = pluginDir() + "/markdown.png";
			dock.hClient = g_panel;
			dock.pszName = kName;
			dock.dlgID = kToggleItem;
			dock.uMask = DWS_DF_CONT_RIGHT | DWS_ICONTAB;
			dock.pszIconTab = icon.c_str();
			dock.pszModuleName = "MarkdownViewerPlusPlus.so";
			host().npp(NPPM_DMMREGASDCKDLG, 0, reinterpret_cast<LPARAM>(&dock));
		}
		host().npp(NPPM_DMMSHOW, 0, reinterpret_cast<LPARAM>(g_panel.data()));
		g_visible = true;
		g_panel->renderNow();
	}
	else if (g_panel)
	{
		host().npp(NPPM_DMMHIDE, 0, reinterpret_cast<LPARAM>(g_panel.data()));
		g_visible = false;
	}
	host().setMenuCheck(g_funcs[kToggleItem], g_visible);
}

void toggle()
{
	if (g_panel && g_visible && !g_panel->isVisible()) // closed by its title bar
		g_visible = false;
	setVisible(!g_visible);
}

void synchronizeScrolling()
{
	g_options.synchronizeScrolling = !g_options.synchronizeScrolling;
	host().setMenuCheck(g_funcs[kSyncItem], g_options.synchronizeScrolling);
	g_options.save();
	if (g_panel && g_visible && g_options.synchronizeScrolling)
		g_panel->syncScroll();
}

void options()
{
	QDialog dlg(mainWindow());
	dlg.setObjectName(QStringLiteral("MarkdownViewerOptions"));
	dlg.setWindowTitle(QStringLiteral("MarkdownViewer++ Options"));
	dlg.resize(460, 360);
	auto* layout = new QVBoxLayout(&dlg);
	auto* tabs = new QTabWidget(&dlg);
	layout->addWidget(tabs);
	// General
	auto* general = new QWidget;
	auto* gForm = new QFormLayout(general);
	auto* extensions = new QLineEdit(g_options.fileExtensions);
	extensions->setObjectName(QStringLiteral("fileExtensions"));
	extensions->setPlaceholderText(QStringLiteral("e.g. md,markdown,txt (empty: all files)"));
	auto* newFiles = new QCheckBox(QStringLiteral("Include new files?"));
	newFiles->setObjectName(QStringLiteral("inclNewFiles"));
	newFiles->setChecked(g_options.inclNewFiles);
	gForm->addRow(QStringLiteral("File extensions"), extensions);
	gForm->addRow(newFiles);
	tabs->addTab(general, QStringLiteral("General"));
	// HTML
	auto* html = new QWidget;
	auto* hLayout = new QVBoxLayout(html);
	hLayout->addWidget(new QLabel(QStringLiteral("Custom CSS")));
	auto* css = new QPlainTextEdit(g_options.htmlCssStyle);
	css->setObjectName(QStringLiteral("htmlCssStyle"));
	hLayout->addWidget(css, 1);
	auto* htmlOpen = new QCheckBox(QStringLiteral("Open the exported HTML file"));
	htmlOpen->setObjectName(QStringLiteral("htmlOpenExport"));
	htmlOpen->setChecked(g_options.htmlOpenExport);
	hLayout->addWidget(htmlOpen);
	tabs->addTab(html, QStringLiteral("HTML"));
	// PDF
	auto* pdf = new QWidget;
	auto* pForm = new QFormLayout(pdf);
	auto* orientation = new QComboBox;
	orientation->setObjectName(QStringLiteral("pdfOrientation"));
	orientation->addItems({ QStringLiteral("Portrait"), QStringLiteral("Landscape") });
	orientation->setCurrentText(g_options.pdfOrientation);
	auto* size = new QComboBox;
	size->setObjectName(QStringLiteral("pdfPageSize"));
	for (const auto& p : kPageSizes)
		size->addItem(QString::fromLatin1(p.name));
	size->setCurrentText(g_options.pdfPageSize);
	auto* margins = new QLineEdit(g_options.margins);
	margins->setObjectName(QStringLiteral("margins"));
	margins->setToolTip(QStringLiteral("Left, top, right, bottom in millimetres"));
	auto* pdfOpen = new QCheckBox(QStringLiteral("Open the exported PDF file"));
	pdfOpen->setObjectName(QStringLiteral("pdfOpenExport"));
	pdfOpen->setChecked(g_options.pdfOpenExport);
	pForm->addRow(QStringLiteral("Orientation"), orientation);
	pForm->addRow(QStringLiteral("Page size"), size);
	pForm->addRow(QStringLiteral("Margins (mm: left,top,right,bottom)"), margins);
	pForm->addRow(pdfOpen);
	tabs->addTab(pdf, QStringLiteral("PDF"));
	auto* buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel, &dlg);
	layout->addWidget(buttons);
	QObject::connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
	QObject::connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
	if (dlg.exec() != QDialog::Accepted)
		return;
	g_options.fileExtensions = extensions->text().trimmed();
	g_options.inclNewFiles = newFiles->isChecked();
	g_options.htmlCssStyle = css->toPlainText();
	g_options.htmlOpenExport = htmlOpen->isChecked();
	g_options.pdfOrientation = orientation->currentText();
	g_options.pdfPageSize = size->currentText();
	g_options.margins = margins->text().trimmed();
	g_options.pdfOpenExport = pdfOpen->isChecked();
	g_options.save();
	if (g_panel && g_visible)
		g_panel->renderNow();
}

void about()
{
	nplx::showAbout(NPLX_PORT_INFO, "Copyright © Savas Ziplies 2017-2018. MIT License.\nViews a Markdown file rendered on-the-fly.");
}

FuncItem* menuItems()
{
	static bool built = false;
	if (built)
		return g_funcs;
	built = true;
	g_options.load();
	nplx::setItemName(g_funcs[0], kName);
	g_funcs[0]._pFunc = toggle;
	g_funcs[0]._pShKey = &g_key;
	nplx::setItemName(g_funcs[2], "Synchronize scrolling (Editor -> Viewer)");
	g_funcs[2]._pFunc = synchronizeScrolling;
	g_funcs[2]._init2Check = g_options.synchronizeScrolling;
	nplx::setItemName(g_funcs[4], "Options");
	g_funcs[4]._pFunc = options;
	nplx::setItemName(g_funcs[5], "About");
	g_funcs[5]._pFunc = about;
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
			host().npp(NPPM_ADDTOOLBARICON_FORDARKMODE, static_cast<WPARAM>(g_funcs[kToggleItem]._cmdID), reinterpret_cast<LPARAM>(&tb));
			break;
		}
		case NPPN_BUFFERACTIVATED:
		case NPPN_FILESAVED:
		case NPPN_FILERENAMED:
			if (g_visible && g_panel)
				g_panel->renderNow();
			break;
		case SCN_MODIFIED:
			if (g_visible && g_panel && (n->modificationType & (SC_MOD_INSERTTEXT | SC_MOD_DELETETEXT)) && n->nmhdr.hwndFrom == host().currentView())
				g_panel->renderTimer.start();
			break;
		case SCN_UPDATEUI:
			if (g_visible && g_panel && g_options.synchronizeScrolling && (n->updated & SC_UPDATE_V_SCROLL) && n->nmhdr.hwndFrom == host().currentView())
				g_panel->syncScroll();
			break;
		case NPPN_SHUTDOWN:
			g_panel = nullptr; // NotePadLX owns the docked widget
			g_visible = false;
			break;
		default:
			break;
	}
}

LRESULT onMessage(UINT, WPARAM, LPARAM) { return TRUE; }
} // namespace

NPLX_PLUGIN_ENTRY_POINTS(kName, menuItems(), 6, onNotify, onMessage)

// NPLX: for the tests: the panel (rendered now); the exports without their file dialogs
NPLX_PLUGIN_EXPORT void* nplxMarkdownViewerWidget()
{
	if (g_panel)
		g_panel->renderNow();
	return static_cast<QWidget*>(g_panel.data());
}
NPLX_PLUGIN_EXPORT int nplxMarkdownViewerExport(const char* path, int pdf)
{
	if (!g_panel)
		return 0;
	return pdf ? g_panel->writePdf(QString::fromUtf8(path)) : g_panel->writeHtml(QString::fromUtf8(path));
}
