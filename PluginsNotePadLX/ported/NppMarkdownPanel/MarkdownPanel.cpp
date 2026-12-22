// NotePadLX rewrite of two Markdown preview panels of Notepad++ (C#, MIT), one source for both:
//  - Markdown Panel 0.9.3 by Moritz Hasse (mohzy83), https://github.com/mohzy83/NppMarkdownPanel (NppMarkdownPanel.so);
//  - AnotherMarkdown 0.1.12 by Evgeny Zyuzin, its fork, https://github.com/ezyuzin/NppAnotherMarkdown (AnotherMarkdown.so,
//    built with NPLX_ANOTHER_MARKDOWN).
//
// A docked panel with the current document rendered as Markdown, updated as it is typed (after half a second without
// typing) and when another document is shown; it can follow the editor's caret or first visible line; a click on a
// task list's checkbox ticks the task in the document; a toolbar to save the preview as HTML (also with the light
// style), copy it to the clipboard and (Markdown Panel) export it to PDF; a status bar with the link under the mouse;
// external pre- and post-processors run on the Markdown and on the exported HTML; (Markdown Panel) an outline of the
// headings beside the preview, the panel shown and hidden by itself for the supported file extensions, the HTML
// written to a file at every update.
//
// NPLX: the preview is Qt's Markdown renderer (nplx::MarkdownPreview: CommonMark and GitHub Flavored Markdown) in place
// of WebView2 with Markdig or markdown-it: the CSS files style the exported HTML only, and markdown-it's plugins
// (AnotherMarkdown's "Markdown Plugins": emoji, Mermaid, KaTeX, PlantUML, 360° panoramas...), code highlighting, radio
// button lists and the Internet Explorer engine are not part of the rewrite; the post-processor's HTML goes to the
// exports, not to the preview; the scroll sync is by the headings around a line; Markdown Panel's third toggle state
// (the panel over the whole window) is not taken over (the toggle shows and hides it).

#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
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
#include <QMimeData>
#include <QPointer>
#include <QProcess>
#include <QPushButton>
#include <QScrollBar>
#include <QSpinBox>
#include <QSplitter>
#include <QTemporaryDir>
#include <QTimer>
#include <QToolBar>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <dlfcn.h>

#include <string>

#include "MarkdownPreview.h"
#include "NplxPluginKit.h"
#include "PluginDockingQt.h"

using nplx::host;

namespace
{
#ifdef NPLX_ANOTHER_MARKDOWN
constexpr const char* kModule = "AnotherMarkdown";
constexpr const char* kTitle = "AnotherMarkdown";
constexpr const char* kVersion = "0.1.12";
constexpr bool kFull = false; // no outline, PDF export, automatic panel, extension list or HTML output file
#else
constexpr const char* kModule = "NppMarkdownPanel";
constexpr const char* kTitle = "Markdown Panel";
constexpr const char* kVersion = "0.9.3";
constexpr bool kFull = true;
#endif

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
	QString preExe, preArgs, postExe, postArgs;
	QString cssFile = QStringLiteral("style.css"), cssDarkFile = QStringLiteral("style-dark.css");
	int zoom = 130;
	QString htmlFile;
	bool showToolbar = false, showStatusbar = false;
	QString supportedExt = QStringLiteral("md,mkd,mdwn,mdown,mdtxt,markdown,txt");
	bool noExt = false, allExt = false, autoShow = false;
	bool showOutline = false;
	bool syncCaret = false, syncFirstLine = false;
	QString assetsPath, markdownPlugins = QStringLiteral("tasks-list;attrs;qrcode;pano360");

	static bool b(nplx::Settings& ini, const char* key, bool def = false)
	{
		const std::string v = ini.get("Options", key, def ? "True" : "False");
		const QString s = QString::fromStdString(v).trimmed().toLower();
		return s == QLatin1String("true") || s == QLatin1String("1");
	}
	static QString s(nplx::Settings& ini, const char* key, const QString& def = QString())
	{
		return QString::fromStdString(ini.get("Options", key, def.toStdString()));
	}

	void load()
	{
		nplx::Settings ini(kModule);
		ini.load();
		preExe = s(ini, "PreProcessorExe");
		preArgs = s(ini, "PreProcessorArguments");
		postExe = s(ini, "PostProcessorExe");
		postArgs = s(ini, "PostProcessorArguments");
		cssFile = s(ini, "CssFileName", QStringLiteral("style.css"));
		cssDarkFile = s(ini, "CssDarkModeFileName", QStringLiteral("style-dark.css"));
		zoom = ini.getInt("Options", "ZoomLevel", 130);
		htmlFile = s(ini, "HtmlFileName");
		showToolbar = b(ini, "ShowToolbar");
		showStatusbar = b(ini, "ShowStatusbar");
		supportedExt = s(ini, "SupportedFileExt", supportedExt);
		noExt = b(ini, "SupportFilesWithNoExt");
		allExt = b(ini, "AllowAllExtensions");
		autoShow = b(ini, "AutoShowPanel");
		showOutline = b(ini, "ShowOutline");
		syncCaret = ini.getInt("Options", "SyncViewWithCaretPosition", 0) != 0;
		syncFirstLine = ini.getInt("Options", "SyncWithFirstVisibleLine", 0) != 0;
		assetsPath = s(ini, "AssetsPath");
		markdownPlugins = s(ini, "EnabledMarkdownPlugins", markdownPlugins);
	}

	void save() const
	{
		nplx::Settings ini(kModule);
		ini.load();
		auto put = [&](const char* k, const QString& v) { ini.set("Options", k, v.toStdString()); };
		auto putB = [&](const char* k, bool v) { ini.set("Options", k, v ? "True" : "False"); };
		put("PreProcessorExe", preExe);
		put("PreProcessorArguments", preArgs);
		put("PostProcessorExe", postExe);
		put("PostProcessorArguments", postArgs);
		put("CssFileName", cssFile);
		put("CssDarkModeFileName", cssDarkFile);
		ini.setInt("Options", "ZoomLevel", zoom);
		putB("ShowToolbar", showToolbar);
		putB("ShowStatusbar", showStatusbar);
		ini.setInt("Options", "SyncViewWithCaretPosition", syncCaret ? 1 : 0);
		ini.setInt("Options", "SyncWithFirstVisibleLine", syncFirstLine ? 1 : 0);
		if (kFull)
		{
			put("HtmlFileName", htmlFile);
			put("SupportedFileExt", supportedExt);
			putB("SupportFilesWithNoExt", noExt);
			putB("AllowAllExtensions", allExt);
			putB("AutoShowPanel", autoShow);
			putB("ShowOutline", showOutline);
		}
		else
		{
			put("AssetsPath", assetsPath);
			put("EnabledMarkdownPlugins", markdownPlugins);
		}
		ini.save();
	}
} g_settings;

bool isDarkMode() { return host().npp(NPPM_ISDARKMODEENABLED, 0, 0) != 0; }

QString cssContent(bool forceLight)
{
	const bool dark = isDarkMode() && !forceLight;
	const QString custom = dark ? g_settings.cssDarkFile : g_settings.cssFile;
	QFile f(QFileInfo(custom).isAbsolute() ? custom : QString());
	if (!f.exists())
		f.setFileName(QString::fromStdString(pluginDir()) + (dark ? QStringLiteral("/style-dark.css") : QStringLiteral("/style.css")));
	return f.open(QIODevice::ReadOnly) ? QString::fromUtf8(f.readAll()) : QString();
}

// upstream MarkdownService.executeExternalProcessor: the text through a program, by temporary files named in its
// arguments (%inputfile%, %outputfile%)
QString runProcessor(const QString& exe, const QString& args, const QString& input)
{
	if (exe.isEmpty() || args.isEmpty())
		return input;
	QTemporaryDir dir;
	const QString in = dir.filePath(QStringLiteral("input.tmp")), out = dir.filePath(QStringLiteral("output.tmp"));
	QFile fi(in);
	if (!fi.open(QIODevice::WriteOnly))
		return input;
	fi.write(input.toUtf8());
	fi.close();
	QString resolved = args;
	resolved.replace(QStringLiteral("%inputfile%"), QLatin1Char('"') + in + QLatin1Char('"'));
	resolved.replace(QStringLiteral("%outputfile%"), QLatin1Char('"') + out + QLatin1Char('"'));
	QProcess p;
	p.setProgram(exe);
	p.setArguments(QProcess::splitCommand(resolved));
	p.start();
	if (!p.waitForStarted(5000))
		return QStringLiteral("Error executing Pre/Postprocessor [%1] with arguments [%2] %3").arg(exe, args, p.errorString());
	p.waitForFinished(30000);
	QFile fo(out);
	return fo.open(QIODevice::ReadOnly) ? QString::fromUtf8(fo.readAll()) : input;
}

// ------------------------------------------------------------------------------------------------------- the panel

FuncItem g_funcs[11];
enum : int
{
	kToggle = 0,
	kSyncCaret = 2,
	kSyncFirst = 3,
	kOutline = kFull ? 4 : -1,
};
constexpr int kCount = kFull ? 11 : 8;

class Panel;
QPointer<Panel> g_panel;
bool g_visible = false;
bool g_ready = false;

class Panel : public QWidget
{
public:
	nplx::MarkdownPreview* preview;
	QTreeWidget* outline;
	QToolBar* toolbar;
	QLabel* status;
	QTimer renderTimer;
	QString path;

	Panel()
	{
		setObjectName(QString::fromLatin1(kModule));
		auto* layout = new QVBoxLayout(this);
		layout->setContentsMargins(0, 0, 0, 0);
		layout->setSpacing(0);
		toolbar = new QToolBar(this);
		toolbar->setObjectName(QStringLiteral("toolbar"));
		toolbar->setToolButtonStyle(Qt::ToolButtonTextOnly);
		auto add = [&](const char* text, const char* name, auto fn) {
			QAction* a = toolbar->addAction(QString::fromUtf8(text), this, fn);
			a->setObjectName(QString::fromLatin1(name));
		};
		add("Save As...", "saveHtml", [this] { saveAs(false); });
		add("Save As (with Light Theme)", "saveLight", [this] { saveAs(true); });
		add("Copy To Clipboard", "copy", [this] { copyToClipboard(); });
		if (kFull)
			add("Export to PDF", "exportPdf", [this] { exportPdf(); });
		layout->addWidget(toolbar);
		auto* split = new QSplitter(this);
		outline = new QTreeWidget(split);
		outline->setObjectName(QStringLiteral("outline"));
		outline->setHeaderHidden(true);
		preview = new nplx::MarkdownPreview(split);
		split->setStretchFactor(1, 3);
		split->setSizes({ 120, 360 });
		layout->addWidget(split, 1);
		status = new QLabel(this);
		status->setObjectName(QStringLiteral("status"));
		status->setContentsMargins(4, 2, 4, 2);
		layout->addWidget(status);
		connect(preview, qOverload<const QUrl&>(&QTextBrowser::highlighted), status, [this](const QUrl& u) { status->setText(u.toString()); });
		connect(outline, &QTreeWidget::itemClicked, this, [this](QTreeWidgetItem* item) { preview->scrollToHeading(item->data(0, Qt::UserRole).toInt()); });
		preview->taskToggled = [this](int index) {
			if (nplx::toggleTaskInDocument(index))
				renderNow();
		};
		renderTimer.setSingleShot(true);
		renderTimer.setInterval(500);
		connect(&renderTimer, &QTimer::timeout, this, [this] { renderNow(); });
		applySettings();
	}

	void applySettings()
	{
		toolbar->setVisible(g_settings.showToolbar);
		status->setVisible(g_settings.showStatusbar);
		outline->setVisible(kFull && g_settings.showOutline);
		QFont f = QApplication::font();
		f.setPointSizeF(f.pointSizeF() * std::clamp(g_settings.zoom, 20, 400) / 100.0);
		preview->document()->setDefaultFont(f);
	}

	void renderNow()
	{
		renderTimer.stop();
		path = QString::fromStdString(host().currentPath());
		const std::string t = host().text();
		QString markdown = QString::fromUtf8(t.data(), static_cast<qsizetype>(t.size()));
		markdown = runProcessor(g_settings.preExe, g_settings.preArgs, markdown);
		const QString dir = QFileInfo(path).isAbsolute() ? QFileInfo(path).absolutePath() : QDir::homePath();
		preview->setMarkdownText(markdown, dir);
		if (kFull)
		{
			outline->clear();
			int i = 0;
			std::vector<QTreeWidgetItem*> parents(7, nullptr);
			for (const auto& h : nplx::markdownHeadings(markdown))
			{
				QTreeWidgetItem* parent = nullptr;
				for (int l = h.level - 1; l >= 1 && !parent; --l)
					parent = parents[static_cast<size_t>(l)];
				auto* item = parent ? new QTreeWidgetItem(parent, { h.text }) : new QTreeWidgetItem(outline, { h.text });
				item->setData(0, Qt::UserRole, i++);
				parents[static_cast<size_t>(h.level)] = item;
				for (int l = h.level + 1; l <= 6; ++l)
					parents[static_cast<size_t>(l)] = nullptr;
			}
			outline->expandAll();
			if (!g_settings.htmlFile.isEmpty())
				writeHtml(g_settings.htmlFile, false);
		}
	}

	QString exportedHtml(bool forceLight) const
	{
		return runProcessor(g_settings.postExe, g_settings.postArgs, preview->exportHtml(QFileInfo(path).fileName(), cssContent(forceLight)));
	}

	bool writeHtml(const QString& file, bool forceLight) const
	{
		QFile f(file);
		if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate))
			return false;
		f.write(exportedHtml(forceLight).toUtf8());
		return true;
	}

	QString defaultName(const char* ext) const
	{
		const QFileInfo fi(path);
		return (fi.isAbsolute() ? fi.absolutePath() + QLatin1Char('/') + fi.completeBaseName() : QDir::homePath() + QStringLiteral("/") + fi.completeBaseName()) + QLatin1String(ext);
	}

	void saveAs(bool forceLight)
	{
		const QString file = QFileDialog::getSaveFileName(mainWindow(), QStringLiteral("Save As"), defaultName(".html"),
			QStringLiteral("html files (*.html *.htm);;All files (*)"));
		if (!file.isEmpty() && !writeHtml(file, forceLight))
			nplx::messageBox(kTitle, ("Could not write " + file).toStdString(), true);
	}

	void copyToClipboard()
	{
		auto* mime = new QMimeData;
		const QString html = exportedHtml(false);
		mime->setHtml(html);
		mime->setText(html);
		QApplication::clipboard()->setMimeData(mime);
	}

	void exportPdf()
	{
		const QString file = QFileDialog::getSaveFileName(mainWindow(), QStringLiteral("Export to PDF"), defaultName(".pdf"), QStringLiteral("pdf files (*.pdf)"));
		if (!file.isEmpty() && !preview->exportPdf(file))
			nplx::messageBox(kTitle, ("Could not write " + file).toStdString(), true);
	}
};

void syncNow()
{
	if (!g_panel || !g_visible)
		return;
	if (g_settings.syncCaret)
		g_panel->preview->scrollToSourceLine(static_cast<int>(host().sci(SCI_LINEFROMPOSITION, static_cast<WPARAM>(host().sci(SCI_GETCURRENTPOS)))));
	else if (g_settings.syncFirstLine)
		g_panel->preview->scrollToSourceLine(static_cast<int>(host().sci(SCI_DOCLINEFROMVISIBLE, static_cast<WPARAM>(host().sci(SCI_GETFIRSTVISIBLELINE)))));
}

void setVisible(bool show)
{
	if (show)
	{
		if (!g_panel)
		{
			g_panel = new Panel;
			static DockedWidgetData dock;
			static const std::string module = std::string(kModule) + ".so";
			static const std::string icon = pluginDir() + "/markdown.png";
			dock.hClient = g_panel;
			dock.pszName = kTitle;
			dock.dlgID = kToggle;
			dock.uMask = DWS_DF_CONT_RIGHT | DWS_ICONTAB;
			dock.pszIconTab = icon.c_str();
			dock.pszModuleName = module.c_str();
			host().npp(NPPM_DMMREGASDCKDLG, 0, reinterpret_cast<LPARAM>(&dock));
		}
		host().npp(NPPM_DMMSHOW, 0, reinterpret_cast<LPARAM>(g_panel.data()));
		g_visible = true;
		g_panel->renderNow();
		syncNow();
	}
	else if (g_panel)
	{
		host().npp(NPPM_DMMHIDE, 0, reinterpret_cast<LPARAM>(g_panel.data()));
		g_visible = false;
	}
	host().setMenuCheck(g_funcs[kToggle], g_visible);
}

void togglePanel()
{
	if (g_panel && g_visible && !g_panel->isVisible()) // closed by its title bar
		g_visible = false;
	setVisible(!g_visible);
}

// upstream IsValidFileExtension
bool isValidFile(const QString& path)
{
	if (g_settings.allExt)
		return true;
	const QString ext = QFileInfo(path).suffix().toLower();
	if (ext.isEmpty())
		return g_settings.noExt;
	for (const QString& e : g_settings.supportedExt.split(QLatin1Char(',')))
		if (e.trimmed().toLower() == ext)
			return true;
	return false;
}

void autoShowOrHide()
{
	if (!kFull || !g_ready || !g_settings.autoShow)
		return;
	const bool valid = isValidFile(QString::fromStdString(host().currentPath()));
	if (g_visible && g_panel && !g_panel->isVisible())
		g_visible = false;
	if (valid != g_visible)
		setVisible(valid);
}

void syncCaret()
{
	g_settings.syncCaret = !g_settings.syncCaret;
	if (g_settings.syncCaret)
		g_settings.syncFirstLine = false;
	host().setMenuCheck(g_funcs[kSyncCaret], g_settings.syncCaret);
	host().setMenuCheck(g_funcs[kSyncFirst], g_settings.syncFirstLine);
	g_settings.save();
	syncNow();
}

void syncFirstLine()
{
	g_settings.syncFirstLine = !g_settings.syncFirstLine;
	if (g_settings.syncFirstLine)
		g_settings.syncCaret = false;
	host().setMenuCheck(g_funcs[kSyncCaret], g_settings.syncCaret);
	host().setMenuCheck(g_funcs[kSyncFirst], g_settings.syncFirstLine);
	g_settings.save();
	syncNow();
}

void toggleOutline()
{
	g_settings.showOutline = !g_settings.showOutline;
	host().setMenuCheck(g_funcs[kOutline], g_settings.showOutline);
	g_settings.save();
	if (g_panel)
	{
		g_panel->applySettings();
		g_panel->renderNow();
	}
}

void editSettings()
{
	QDialog dlg(mainWindow());
	dlg.setObjectName(QString::fromLatin1(kModule) + QStringLiteral("Settings"));
	dlg.setWindowTitle(QStringLiteral("Settings"));
	auto* layout = new QVBoxLayout(&dlg);
	auto* form = new QFormLayout;
	auto line = [&](const QString& value, const char* name) {
		auto* e = new QLineEdit(value, &dlg);
		e->setObjectName(QString::fromLatin1(name));
		return e;
	};
	auto check = [&](bool value, const char* text, const char* name) {
		auto* c = new QCheckBox(QString::fromUtf8(text), &dlg);
		c->setObjectName(QString::fromLatin1(name));
		c->setChecked(value);
		return c;
	};
	auto withBrowse = [&](QLineEdit* e, bool folder, const QString& filter, bool save) {
		auto* row = new QHBoxLayout;
		row->addWidget(e, 1);
		auto* b = new QPushButton(QStringLiteral("..."), &dlg);
		row->addWidget(b);
		QObject::connect(b, &QPushButton::clicked, &dlg, [&dlg, e, folder, filter, save] {
			const QString f = folder ? QFileDialog::getExistingDirectory(&dlg, QString(), e->text())
				: save			   ? QFileDialog::getSaveFileName(&dlg, QString(), e->text(), filter)
								   : QFileDialog::getOpenFileName(&dlg, QString(), e->text(), filter);
			if (!f.isEmpty())
				e->setText(f);
		});
		return row;
	};
	const QString cssFilter = QStringLiteral("css files (*.css);;All files (*)");
	QLineEdit* css = line(g_settings.cssFile, "cssFile");
	QLineEdit* cssDark = line(g_settings.cssDarkFile, "cssDarkFile");
	auto* zoom = new QSpinBox(&dlg);
	zoom->setObjectName(QStringLiteral("zoom"));
	zoom->setRange(20, 400);
	zoom->setSuffix(QStringLiteral("%"));
	zoom->setValue(g_settings.zoom);
	QLineEdit* html = line(g_settings.htmlFile, "htmlFile");
	QLineEdit* ext = line(g_settings.supportedExt, "supportedExt");
	QLineEdit* assets = line(g_settings.assetsPath, "assetsPath");
	QLineEdit* plugins = line(g_settings.markdownPlugins, "markdownPlugins");
	QLineEdit* preExe = line(g_settings.preExe, "preExe");
	QLineEdit* preArgs = line(g_settings.preArgs, "preArgs");
	QLineEdit* postExe = line(g_settings.postExe, "postExe");
	QLineEdit* postArgs = line(g_settings.postArgs, "postArgs");
	QCheckBox* toolbar = check(g_settings.showToolbar, "Show Toolbar in Preview Window", "showToolbar");
	QCheckBox* statusbar = check(g_settings.showStatusbar, "Show Statusbar in Preview Window (Preview Links)", "showStatusbar");
	QCheckBox* noExt = check(g_settings.noExt, "Support files with no extension", "noExt");
	QCheckBox* allExt = check(g_settings.allExt, "Allow all file extensions", "allExt");
	QCheckBox* autoShow = check(g_settings.autoShow, "Show the panel by itself for the supported file extensions", "autoShow");
	form->addRow(QStringLiteral("CSS File:"), withBrowse(css, false, cssFilter, false));
	form->addRow(QStringLiteral("Darkmode CSS File:"), withBrowse(cssDark, false, cssFilter, false));
	form->addRow(QStringLiteral("Zoom Level:"), zoom);
	if (kFull)
	{
		form->addRow(QStringLiteral("HTML Output File:"), withBrowse(html, false, QStringLiteral("html files (*.html *.htm)"), true));
		form->addRow(QStringLiteral("Supported File Extensions:"), ext);
		form->addRow(noExt);
		form->addRow(allExt);
		form->addRow(autoShow);
	}
	else
	{
		form->addRow(QStringLiteral("Assets Directory:"), withBrowse(assets, true, QString(), false));
		form->addRow(QStringLiteral("Markdown Plugins:"), plugins);
		plugins->setToolTip(QStringLiteral("markdown-it plugins: kept for the Windows version, not used by the NotePadLX preview"));
	}
	form->addRow(toolbar);
	form->addRow(statusbar);
	form->addRow(QStringLiteral("Pre-processor:"), withBrowse(preExe, false, QString(), false));
	form->addRow(QStringLiteral("Pre-processor arguments:"), preArgs);
	form->addRow(QStringLiteral("Post-processor:"), withBrowse(postExe, false, QString(), false));
	form->addRow(QStringLiteral("Post-processor arguments:"), postArgs);
	auto* hint = new QLabel(QStringLiteral("Arguments: %inputfile% and %outputfile% are the temporary files."), &dlg);
	form->addRow(hint);
	layout->addLayout(form);
	auto* buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel, &dlg);
	layout->addWidget(buttons);
	QObject::connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
	QObject::connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
	if (dlg.exec() != QDialog::Accepted)
		return;
	g_settings.cssFile = css->text();
	g_settings.cssDarkFile = cssDark->text();
	g_settings.zoom = zoom->value();
	g_settings.htmlFile = html->text();
	g_settings.supportedExt = ext->text();
	g_settings.assetsPath = assets->text();
	g_settings.markdownPlugins = plugins->text();
	g_settings.preExe = preExe->text();
	g_settings.preArgs = preArgs->text();
	g_settings.postExe = postExe->text();
	g_settings.postArgs = postArgs->text();
	g_settings.showToolbar = toolbar->isChecked();
	g_settings.showStatusbar = statusbar->isChecked();
	g_settings.noExt = noExt->isChecked();
	g_settings.allExt = allExt->isChecked();
	g_settings.autoShow = autoShow->isChecked();
	g_settings.save();
	if (g_panel)
	{
		g_panel->applySettings();
		if (g_visible)
			g_panel->renderNow();
	}
}

void showHelp()
{
	const std::string help = pluginDir() + "/README.md";
	host().npp(NPPM_DOOPEN_UTF8, 0, reinterpret_cast<LPARAM>(help.c_str()));
	if (!g_visible)
		setVisible(true);
	else if (g_panel)
		g_panel->renderNow();
}

void about()
{
	nplx::showAbout(NPLX_PORT_INFO, "Preview Markdown files. MIT License.");
}

void exportPdf()
{
	if (!g_visible)
		setVisible(true);
	if (g_panel)
		g_panel->exportPdf();
}

FuncItem* menuItems()
{
	static bool built = false;
	if (built)
		return g_funcs;
	built = true;
	g_settings.load();
	auto set = [](int i, const char* name, PFUNCPLUGINCMD f, bool check = false) {
		nplx::setItemName(g_funcs[i], name);
		g_funcs[i]._pFunc = f;
		g_funcs[i]._init2Check = check;
	};
	set(0, "Toggle &Markdown Panel", togglePanel);
	set(2, "Synchronize with &caret position", syncCaret, g_settings.syncCaret);
	set(3, "Synchronize with &first visible line in editor", syncFirstLine, g_settings.syncFirstLine);
	if (kFull)
	{
		set(4, "Show &outline", toggleOutline, g_settings.showOutline);
		set(6, "&Settings", editSettings);
		set(7, "&Help", showHelp);
		set(8, "&About", about);
		set(10, "Export to &PDF", exportPdf);
	}
	else
	{
		set(5, "&Settings", editSettings);
		set(6, "&Help", showHelp);
		set(7, "&About", about);
	}
	return g_funcs;
}
int menuCount()
{
	menuItems();
	return kCount;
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
		case NPPN_READY:
			g_ready = true;
			autoShowOrHide();
			break;
		case NPPN_BUFFERACTIVATED:
			if (g_visible && g_panel)
				g_panel->renderNow();
			autoShowOrHide();
			break;
		case NPPN_FILERENAMED:
		case NPPN_FILESAVED:
			if (g_visible && g_panel)
				g_panel->renderTimer.start();
			autoShowOrHide();
			break;
		case SCN_MODIFIED:
			if (g_visible && g_panel && (n->modificationType & (SC_MOD_INSERTTEXT | SC_MOD_DELETETEXT)) && n->nmhdr.hwndFrom == host().currentView())
				g_panel->renderTimer.start();
			break;
		case SCN_UPDATEUI:
			if (n->nmhdr.hwndFrom == host().currentView() && (n->updated & (SC_UPDATE_SELECTION | SC_UPDATE_V_SCROLL)))
				syncNow();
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

NPLX_PLUGIN_ENTRY_POINTS(kTitle, menuItems(), menuCount(), onNotify, onMessage)

// NPLX: for the tests: the panel, rendered now
NPLX_PLUGIN_EXPORT void* nplxMarkdownPanelWidget()
{
	if (g_panel)
		g_panel->renderNow();
	return static_cast<QWidget*>(g_panel.data());
}
// the task of that index ticked or unticked as a click on its checkbox does
NPLX_PLUGIN_EXPORT int nplxMarkdownPanelToggleTask(int index)
{
	return g_panel && g_panel->preview->taskToggled ? (g_panel->preview->taskToggled(index), 1) : 0;
}
// the preview written as HTML (with the light style sheet) or PDF
NPLX_PLUGIN_EXPORT int nplxMarkdownPanelExport(const char* path, int pdf)
{
	if (!g_panel)
		return 0;
	return pdf ? g_panel->preview->exportPdf(QString::fromUtf8(path)) : g_panel->writeHtml(QString::fromUtf8(path), true);
}
