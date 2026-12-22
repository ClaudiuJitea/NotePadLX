// NotePadLX rewrite of Preview HTML 1.4.9.0 by Martijn Coppoolse and Robert Di Pardo (Free Pascal, GNU GPL v3).
//
// A docked live preview of the current HTML, XML or Markdown document, or of any file that a user-defined filter
// (Filters.ini: a command line run on the document, its output the HTML shown) turns into HTML; refreshed as the
// document changes.
//
// NPLX: a rewrite in Qt of upstream's U_Npp_PreviewHTML, U_CustomFilter and preview form. The preview is a
// QTextBrowser (as the other NotePadLX Markdown viewers): HTML 4 and CSS 2.1 subsets, no JavaScript; upstream's
// Settings.ini and Filters.ini kept in <plugins config>/PreviewHTML/ ([AutoRefresh] Interval, [Extensions] Markdown;
// the filters' Extension, Filename, Language and Command with %1 for the input file and %2 for the output file). Not
// taken over: the Internet Explorer and WebView2 options, Mermaid, PlantUML, KaTeX and Wireloom.

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QLabel>
#include <QPointer>
#include <QProcess>
#include <QRegularExpression>
#include <QScrollBar>
#include <QTemporaryDir>
#include <QTextBrowser>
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
enum Cmd { CMD_PREVIEW, CMD_SEP, CMD_SETTINGS, CMD_FILTERS, CMD_SEP2, CMD_ABOUT, CMD_COUNT };
FuncItem g_funcs[CMD_COUNT];
ShortcutKey g_keyPreview{ true, false, true, 'H' }; // Ctrl+Shift+H

QString settingsDir()
{
	return QString::fromStdString(host().pluginsConfigDir()) + QStringLiteral("/PreviewHTML");
}

QString pluginDir()
{
	Dl_info info{};
	if (!::dladdr(reinterpret_cast<void*>(&pluginDir), &info) || !info.dli_fname)
		return QString();
	return QFileInfo(QString::fromLocal8Bit(info.dli_fname)).absolutePath();
}

// <cfg>/PreviewHTML/<name>, from <name> made from the sample next to the plugin the first time (upstream: the same
// from its config folder)
QString configFile(const QString& name)
{
	QDir().mkpath(settingsDir());
	const QString path = settingsDir() + QLatin1Char('/') + name;
	if (!QFileInfo::exists(path))
		QFile::copy(pluginDir() + QLatin1Char('/') + name.toLower().replace(QLatin1String(".ini"), QLatin1String(".sample.ini")), path);
	return path;
}

int langType()
{
	int lang = -1;
	host().npp(NPPM_GETCURRENTLANGTYPE, 0, reinterpret_cast<LPARAM>(&lang));
	return lang;
}

QString langName(int lang)
{
	wchar_t buf[256] = {};
	if (host().npp(NPPM_GETLANGUAGENAME, static_cast<WPARAM>(lang), 0) < 255)
		host().npp(NPPM_GETLANGUAGENAME, static_cast<WPARAM>(lang), reinterpret_cast<LPARAM>(buf));
	return QString::fromWCharArray(buf);
}

struct Filter
{
	QString name;
	QString command;
};

// upstream DetermineCustomFilter: the first filter whose file name mask, extension or language matches; filters
// starting with '-' are off
bool findFilter(const QString& path, Filter& out)
{
	QFile f(configFile(QStringLiteral("Filters.ini")));
	nplx::Settings filters("PreviewHTML/Filters");
	if (!f.open(QIODevice::ReadOnly))
		return false;
	QStringList sections;
	for (const QByteArray& raw : f.readAll().split('\n'))
	{
		const QString line = QString::fromUtf8(raw).trimmed();
		if (line.startsWith(QLatin1Char('[')) && line.endsWith(QLatin1Char(']')))
			sections << line.mid(1, line.size() - 2);
	}
	const QFileInfo fi(path);
	const QString ext = fi.suffix().isEmpty() ? QString() : QLatin1Char('.') + fi.suffix();
	int lang = -2;
	for (const QString& name : sections)
	{
		if (name.isEmpty() || name.startsWith(QLatin1Char('-')) || name.startsWith(QLatin1String("---")))
			continue;
		const std::string section = name.toStdString();
		bool match = false;
		const QString mask = QString::fromStdString(filters.get(section, "Filename")).trimmed();
		if (!mask.isEmpty())
			match = QRegularExpression(QRegularExpression::wildcardToRegularExpression(mask), QRegularExpression::CaseInsensitiveOption).match(fi.fileName()).hasMatch();
		const QString exts = QString::fromStdString(filters.get(section, "Extension")).trimmed();
		if (!match && !exts.isEmpty() && !ext.isEmpty())
			for (const QString& e : exts.split(QLatin1Char(','), Qt::SkipEmptyParts))
				if (e.trimmed().compare(ext, Qt::CaseInsensitive) == 0)
					match = true;
		const QString language = QString::fromStdString(filters.get(section, "Language")).trimmed();
		if (!match && !language.isEmpty())
		{
			if (lang == -2)
				lang = langType();
			bool numeric = false;
			const int n = language.toInt(&numeric);
			match = lang >= 0 && (numeric ? n == lang : language.compare(langName(lang), Qt::CaseInsensitive) == 0);
		}
		if (match)
		{
			out.name = name;
			out.command = QString::fromStdString(filters.get(section, "Command")).trimmed();
			return true;
		}
	}
	return false;
}

QString escaped(const QString& s) { return s.toHtmlEscaped(); }

// upstream TCustomFilterThread.Execute: the document given on standard input, or as the file %1 (the saved file, or
// a copy when modified); the HTML read from standard output, or from the file %2
QString runFilter(const Filter& filter, const QString& path, const QByteArray& text, bool modified)
{
	if (filter.command.isEmpty())
		return QString::fromUtf8(text);
	QTemporaryDir tmp;
	QString command = filter.command;
	QString inFile, outFile;
	QByteArray input;
	if (command.contains(QLatin1String("%1")))
	{
		if (modified || path.isEmpty() || !QFileInfo::exists(path))
		{
			inFile = tmp.filePath(QStringLiteral("input.") + (QFileInfo(path).suffix().isEmpty() ? QStringLiteral("txt") : QFileInfo(path).suffix()));
			QFile f(inFile);
			if (f.open(QIODevice::WriteOnly))
				f.write(text);
		}
		else
			inFile = path;
		command.replace(QLatin1String("%1"), inFile);
	}
	else
		input = text;
	if (command.contains(QLatin1String("%2")))
	{
		outFile = tmp.filePath(QStringLiteral("output.html"));
		command.replace(QLatin1String("%2"), outFile);
	}
	QProcess p;
	p.setWorkingDirectory(inFile.isEmpty() ? QFileInfo(path).absolutePath() : QFileInfo(inFile).absolutePath());
	QStringList args = QProcess::splitCommand(command);
	if (args.isEmpty())
		return QString::fromUtf8(text);
	const QString program = args.takeFirst();
	p.start(program, args);
	if (!p.waitForStarted(5000))
		return QStringLiteral("<pre style=\"color: darkred\">%1: %2</pre>").arg(escaped(filter.name), escaped(p.errorString()));
	if (inFile.isEmpty())
		p.write(input);
	p.closeWriteChannel();
	if (!p.waitForFinished(30000))
	{
		p.kill();
		p.waitForFinished(1000);
		return QStringLiteral("<pre style=\"color: darkred\">%1: no answer within 30 s</pre>").arg(escaped(filter.name));
	}
	QByteArray html;
	if (!outFile.isEmpty())
	{
		QFile f(outFile);
		if (f.open(QIODevice::ReadOnly))
			html = f.readAll();
	}
	else
		html = p.readAllStandardOutput();
	if (html.startsWith("\xEF\xBB\xBF"))
		html.remove(0, 3);
	if (html.isEmpty())
		return QStringLiteral("<pre style=\"color: darkred\">%1</pre>").arg(escaped(QString::fromLocal8Bit(p.readAllStandardError())));
	return QString::fromUtf8(html);
}

class Panel : public QWidget
{
public:
	nplx::MarkdownPreview* browser;
	QLabel* status;
	QTimer timer;
	QString lastKey;
	bool visible = false;

	Panel()
	{
		setObjectName(QStringLiteral("PreviewHTMLPanel"));
		auto* layout = new QVBoxLayout(this);
		layout->setContentsMargins(0, 0, 0, 0);
		auto* bar = new QHBoxLayout;
		auto* refresh = new QToolButton(this);
		refresh->setObjectName(QStringLiteral("refresh"));
		refresh->setText(QStringLiteral("Refresh"));
		status = new QLabel(this);
		status->setObjectName(QStringLiteral("status"));
		bar->addWidget(refresh);
		bar->addWidget(status, 1);
		layout->addLayout(bar);
		browser = new nplx::MarkdownPreview(this);
		browser->setObjectName(QStringLiteral("browser"));
		layout->addWidget(browser, 1);
		connect(refresh, &QToolButton::clicked, this, [this] { update(true); });
		timer.setSingleShot(true);
		connect(&timer, &QTimer::timeout, this, [this] { update(false); });
	}

	int interval() const
	{
		nplx::Settings s("PreviewHTML/Settings");
		return s.getInt("AutoRefresh", "Interval", 1000);
	}

	void schedule()
	{
		if (!visible)
			return;
		const int ms = interval();
		if (ms > 0)
			timer.start(ms);
	}

	// upstream TfrmHTMLPreview.btnRefreshClick
	void update(bool force)
	{
		if (!visible)
			return;
		const QString path = QString::fromStdString(host().currentPath());
		const QByteArray text = QByteArray::fromStdString(host().textRange(0, static_cast<intptr_t>(host().sci(SCI_GETLENGTH))));
		const bool modified = host().sci(SCI_GETMODIFY) != 0;
		const QString key = path + QChar(0) + QString::number(qHash(text));
		if (!force && key == lastKey)
			return;
		lastKey = key;
		const int scroll = browser->verticalScrollBar()->value();
		const QString baseDir = QFileInfo(path).absolutePath();
		const int lang = langType();
		Filter filter;
		nplx::Settings settings("PreviewHTML/Settings");
		if (findFilter(path, filter))
		{
			status->setText(filter.name);
			browser->document()->setBaseUrl(QUrl::fromLocalFile(baseDir + QLatin1Char('/')));
			browser->setHtml(runFilter(filter, path, text, modified));
		}
		else if (settings.getBool("Extensions", "Markdown", true) && nplx::isMarkdownPath(path.toStdString()))
		{
			status->setText(QStringLiteral("Markdown"));
			browser->setMarkdownText(QString::fromUtf8(text), baseDir);
		}
		else if (lang == L_HTML || lang == L_PHP || lang == L_ASP || lang == L_JSP || lang == L_XML)
		{
			status->setText(lang == L_XML ? QStringLiteral("XML") : QStringLiteral("HTML"));
			browser->document()->setBaseUrl(QUrl::fromLocalFile(baseDir + QLatin1Char('/')));
			browser->setHtml(QString::fromUtf8(text));
		}
		else
		{
			status->setText(QString());
			browser->setHtml(QStringLiteral("<p style=\"color: gray\">No preview for this file. HTML, XML and Markdown files are shown, "
											"and the files that a filter (Plugins > Preview HTML > Edit filter definitions) turns into HTML.</p>"));
		}
		browser->verticalScrollBar()->setValue(scroll);
	}
};

QPointer<Panel> g_panel;

void setVisible(bool show)
{
	if (!g_panel)
	{
		if (!show)
			return;
		g_panel = new Panel;
		static DockedWidgetData dock;
		dock.hClient = g_panel;
		dock.pszName = "Preview HTML";
		dock.dlgID = CMD_PREVIEW;
		dock.uMask = DWS_DF_CONT_RIGHT;
		dock.pszModuleName = "PreviewHTML.so";
		host().npp(NPPM_DMMREGASDCKDLG, 0, reinterpret_cast<LPARAM>(&dock));
	}
	g_panel->visible = show;
	host().npp(show ? NPPM_DMMSHOW : NPPM_DMMHIDE, 0, reinterpret_cast<LPARAM>(g_panel.data()));
	host().setMenuCheck(g_funcs[CMD_PREVIEW], show);
	if (show)
		g_panel->update(true);
	else
		g_panel->timer.stop();
}

void togglePreview() { setVisible(!g_panel || !g_panel->visible); }

void openInEditor(const QString& path)
{
	const std::wstring w = nplx::widen(path.toStdString());
	host().npp(NPPM_DOOPEN, 0, reinterpret_cast<LPARAM>(w.c_str()));
}

void editSettings() { openInEditor(configFile(QStringLiteral("Settings.ini"))); }
void editFilters() { openInEditor(configFile(QStringLiteral("Filters.ini"))); }

void about()
{
	nplx::showAbout(NPLX_PORT_INFO, "By Martijn Coppoolse and Robert Di Pardo. GNU GPL v3.\nA live preview of HTML, XML and Markdown documents, and of what filters turn into HTML. The preview shows HTML 4 and CSS 2.1 subsets, without JavaScript.");
}

FuncItem* menuItems()
{
	nplx::setItemName(g_funcs[CMD_PREVIEW], "&Preview HTML");
	g_funcs[CMD_PREVIEW]._pFunc = togglePreview;
	g_funcs[CMD_PREVIEW]._pShKey = &g_keyPreview;
	nplx::setItemName(g_funcs[CMD_SETTINGS], "Edit &settings");
	g_funcs[CMD_SETTINGS]._pFunc = editSettings;
	nplx::setItemName(g_funcs[CMD_FILTERS], "Edit &filter definitions");
	g_funcs[CMD_FILTERS]._pFunc = editFilters;
	nplx::setItemName(g_funcs[CMD_ABOUT], "&About");
	g_funcs[CMD_ABOUT]._pFunc = about;
	return g_funcs;
}

void onNotify(SCNotification* n)
{
	if (!g_panel || !g_panel->visible)
		return;
	if (n->nmhdr.hwndFrom == host().data()._nppHandle)
	{
		if (n->nmhdr.code == NPPN_BUFFERACTIVATED || n->nmhdr.code == NPPN_FILESAVED || n->nmhdr.code == NPPN_LANGCHANGED)
			g_panel->update(n->nmhdr.code != NPPN_BUFFERACTIVATED);
		else if (n->nmhdr.code == NPPN_SHUTDOWN)
			g_panel->timer.stop();
	}
	else if (n->nmhdr.code == SCN_MODIFIED && (n->modificationType & (SC_MOD_INSERTTEXT | SC_MOD_DELETETEXT)))
		g_panel->schedule();
}

LRESULT onMessage(UINT, WPARAM, LPARAM) { return TRUE; }
} // namespace

// NPLX: for the tests: refreshes the preview now and gives its plain text
NPLX_PLUGIN_EXPORT const char* nplxPreviewHTMLText()
{
	static std::string out;
	out.clear();
	if (g_panel)
	{
		g_panel->update(true);
		out = g_panel->browser->toPlainText().toStdString();
	}
	return out.c_str();
}

NPLX_PLUGIN_ENTRY_POINTS("Preview HTML", menuItems(), CMD_COUNT, onNotify, onMessage)
