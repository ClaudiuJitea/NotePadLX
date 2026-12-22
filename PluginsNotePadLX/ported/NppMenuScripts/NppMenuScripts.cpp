// NotePadLX rewrite of NppMenuScripts 1.2.1 (NppMenuScripts contributors). MIT License.
//
// Your own menus and toolbar from a menu.json in a workspace folder: their items run JavaScript (Node.js), Python or
// Perl scripts, built-in actions, NotePadLX menu commands or external commands. A script talks to the editor through
// the Helper API modules (menu-helper.js, menu_helper.py, MenuHelper.pm), which send their requests as lines on the
// script's standard output and read the answers on its standard input; the rest of its output goes to the Output Pane.
//
// NPLX: upstream is a Win32 program (5900 lines of main.cpp, a 3500-line Win32 configuration editor); this is a
// rewrite with Qt for Linux that keeps menu.json, the workspace, the Helper API protocol and its modules unchanged:
//   - the interpreters are node, python3 and perl from the PATH; a script runs in its own process group, which Stop
//     Script ends as a whole (upstream: a job object)
//   - "run_in": "console" opens a terminal emulator ($TERMINAL, x-terminal-emulator, gnome-terminal, konsole, xterm),
//     "windows" starts the command detached; commands run with /bin/sh
//   - an HTML project opens its index.html in the web browser: NotePadLX has no embedded web view (upstream: WebView2),
//     so the page has no npp API and no permission settings
//   - the shortcuts are menu shortcuts of the window (upstream: RegisterHotKey); toolbar icons may be .ico, .png or .svg
//   - the configuration editor is a smaller Qt dialog: the same items and settings, without upstream's HTML permission
//     page; the interface is in English (upstream's i18n.json is not used)

#include <QAction>
#include <QApplication>
#include <QBoxLayout>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QDesktopServices>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QGroupBox>
#include <QInputDialog>
#include <QKeySequence>
#include <QLabel>
#include <QLineEdit>
#include <QMainWindow>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QMimeData>
#include <QPlainTextEdit>
#include <QPointer>
#include <QProcess>
#include <QPushButton>
#include <QRegularExpression>
#include <QScrollBar>
#include <QGridLayout>
#include <QStandardPaths>
#include <QStringDecoder>
#include <QTabWidget>
#include <QTextBlock>
#include <QTextCursor>
#include <QTimer>
#include <QToolBar>
#include <QTreeWidget>
#include <QUrl>

#include <dlfcn.h>
#include <signal.h>
#include <unistd.h>

#include <deque>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "json.hpp"

#include "NplxPluginKit.h"
#include "NplxIcons.h"

#include <QHash>
#include "PluginDockingQt.h"
#include "menuCmdID.h"

namespace
{
using nplx::host;
using json = nlohmann::ordered_json;

const char* const kPluginName = "NppMenuScripts";
const char* const kHelperApiId = "12"; // the Helper API modules' version this plugin speaks
const char* const kProtocolPrefix = "\x1eNPPMENUSCRIPTS_";

QWidget* widgetOf(void* handle) { return static_cast<QWidget*>(handle); }
QMainWindow* mainWindow()
{
	auto* npp = widgetOf(host().data()._nppHandle);
	return npp ? qobject_cast<QMainWindow*>(npp->window()) : nullptr;
}

QString pluginDir()
{
	Dl_info info;
	if (!::dladdr(reinterpret_cast<void*>(&pluginDir), &info) || !info.dli_fname)
		return QString();
	return QFileInfo(QString::fromUtf8(info.dli_fname)).absolutePath();
}

void warn(const QString& text) { nplx::messageBox(kPluginName, text.toStdString(), true); }

// ---- menu.json

enum class Kind { Separator, Script, Action, Execute, Html, Sub };

struct Item
{
	Kind kind = Kind::Separator;
	QString title;    // without the shortcut
	QString shortcut; // after the tab in upstream's title
	QString value;    // the script, the action or the HTML folder
	json execute;     // the execute object as it is in the file
	QString icon;     // toolbar items
	std::vector<Item> sub;
};

struct Config
{
	QString scriptFolder = QStringLiteral("./script");
	QString iconFolder = QStringLiteral("./icon");
	QStringList hiddenMenus;
	std::vector<std::pair<QString, std::vector<Item>>> menus; // in the file's order
	std::vector<Item> toolbar;
	json original; // the whole file, so that keys this port does not know are kept when it is saved
};

QString str(const json& value)
{
	return value.is_string() ? QString::fromStdString(value.get<std::string>()) : QString();
}

Item parseItem(const json& node)
{
	Item item;
	if (!node.is_object() || node.empty())
		return item;
	const QString full = str(node.value("title", json()));
	const qsizetype tab = full.indexOf(QLatin1Char('\t'));
	item.title = tab >= 0 ? full.left(tab) : full;
	item.shortcut = tab >= 0 ? full.mid(tab + 1).trimmed() : QString();
	item.icon = str(node.value("icon", json()));
	if (node.contains("sub") && node["sub"].is_array())
	{
		item.kind = Kind::Sub;
		for (const auto& child : node["sub"])
			item.sub.push_back(parseItem(child));
	}
	else if (node.contains("script"))
	{
		item.kind = Kind::Script;
		item.value = str(node["script"]);
	}
	else if (node.contains("action"))
	{
		item.kind = Kind::Action;
		item.value = str(node["action"]).trimmed();
	}
	else if (node.contains("execute") && node["execute"].is_object())
	{
		item.kind = Kind::Execute;
		item.execute = node["execute"];
	}
	else if (node.contains("html"))
	{
		item.kind = Kind::Html;
		item.value = str(node["html"]);
	}
	return item;
}

json itemJson(const Item& item, bool toolbar)
{
	json node = json::object();
	if (item.kind == Kind::Separator)
		return node;
	QString title = item.title;
	if (!item.shortcut.isEmpty() && !toolbar)
		title += QLatin1Char('\t') + item.shortcut;
	if (toolbar && !item.icon.isEmpty())
		node["icon"] = item.icon.toStdString();
	node["title"] = title.toStdString();
	switch (item.kind)
	{
		case Kind::Script: node["script"] = item.value.toStdString(); break;
		case Kind::Action: node["action"] = item.value.toStdString(); break;
		case Kind::Execute: node["execute"] = item.execute.is_object() ? item.execute : json::object(); break;
		case Kind::Html: node["html"] = item.value.toStdString(); break;
		case Kind::Sub:
		{
			json sub = json::array();
			for (const auto& child : item.sub)
				sub.push_back(itemJson(child, false));
			node["sub"] = sub;
			break;
		}
		default: break;
	}
	return node;
}

bool loadConfig(const QString& file, Config& config, QString& error)
{
	QFile in(file);
	if (!in.open(QIODevice::ReadOnly) || in.size() == 0)
	{
		error = QStringLiteral("menu.json was not found or is empty.");
		return false;
	}
	json root;
	try
	{
		root = json::parse(in.readAll().toStdString());
	}
	catch (const std::exception& e)
	{
		error = QStringLiteral("JSON parse error: %1").arg(QString::fromUtf8(e.what()));
		return false;
	}
	if (!root.is_object() || !root.contains("menu") || !root["menu"].is_object())
	{
		error = QStringLiteral("menu.json must contain the object 'menu'.");
		return false;
	}
	config = Config();
	config.original = root;
	if (root.contains("script_folder"))
		config.scriptFolder = str(root["script_folder"]);
	if (root.contains("icon_folder"))
		config.iconFolder = str(root["icon_folder"]);
	if (root.contains("hide_main_menus") && root["hide_main_menus"].is_array())
		for (const auto& id : root["hide_main_menus"])
			config.hiddenMenus << str(id);
	for (const auto& [name, items] : root["menu"].items())
	{
		std::vector<Item> list;
		if (items.is_array())
			for (const auto& node : items)
				list.push_back(parseItem(node));
		config.menus.emplace_back(QString::fromStdString(name), std::move(list));
	}
	if (root.contains("toolbar") && root["toolbar"].is_array())
		for (const auto& node : root["toolbar"])
		{
			config.toolbar.push_back(parseItem(node));
			if (config.toolbar.size() == 32)
				break; // upstream's limit
		}
	return true;
}

bool saveConfig(const QString& file, const Config& config)
{
	json root = config.original.is_object() ? config.original : json::object();
	root["script_folder"] = config.scriptFolder.toStdString();
	root["icon_folder"] = config.iconFolder.toStdString();
	json hidden = json::array();
	for (const auto& id : config.hiddenMenus)
		hidden.push_back(id.toStdString());
	root["hide_main_menus"] = hidden;
	json menu = json::object();
	for (const auto& [name, items] : config.menus)
	{
		json list = json::array();
		for (const auto& item : items)
			list.push_back(itemJson(item, false));
		menu[name.toStdString()] = list;
	}
	root["menu"] = menu;
	json toolbar = json::array();
	for (const auto& item : config.toolbar)
		toolbar.push_back(itemJson(item, true));
	root["toolbar"] = toolbar;
	QFile out(file);
	if (!out.open(QIODevice::WriteOnly | QIODevice::Truncate))
		return false;
	out.write(QByteArray::fromStdString(root.dump(2)));
	out.write("\n");
	return true;
}

// ---- the workspace

nplx::Settings& settings()
{
	static nplx::Settings s("NppMenuScripts");
	static bool loaded = false;
	if (!loaded)
	{
		loaded = true;
		s.load();
	}
	return s;
}

QString defaultWorkspace()
{
	return QString::fromStdString(host().pluginsConfigDir()) + QStringLiteral("/NppMenuScripts/workspace");
}

QString workspace()
{
	const QString chosen = QString::fromStdString(settings().get("Settings", "Workspace", ""));
	return chosen.isEmpty() ? defaultWorkspace() : chosen;
}

QString menuJson() { return workspace() + QStringLiteral("/menu.json"); }

QString resolve(const QString& base, const QString& path)
{
	if (path.isEmpty())
		return base;
	if (QDir::isAbsolutePath(path))
		return QDir::cleanPath(path);
	return QDir::cleanPath(base + QLatin1Char('/') + path);
}

Config g_config;
QString scriptFolder() { return resolve(workspace(), g_config.scriptFolder); }
QString iconFolder() { return resolve(workspace(), g_config.iconFolder); }

bool copyTree(const QString& from, const QString& to)
{
	QDir().mkpath(to);
	QDirIterator it(from, QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot | QDir::Hidden, QDirIterator::Subdirectories);
	bool ok = true;
	while (it.hasNext())
	{
		const QString source = it.next();
		const QString target = to + QLatin1Char('/') + QDir(from).relativeFilePath(source);
		if (it.fileInfo().isDir())
			ok = QDir().mkpath(target) && ok;
		else if (!QFileInfo::exists(target))
			ok = QFile::copy(source, target) && ok;
	}
	return ok;
}

// a new or empty workspace gets the examples, and the Node.js helper and its package.json for '#menu-helper'
bool initWorkspace(const QString& folder)
{
	QDir dir(folder);
	if (dir.exists() && !dir.isEmpty(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden))
		return QFileInfo::exists(folder + QStringLiteral("/menu.json"));
	const QString plugin = pluginDir();
	if (!copyTree(plugin + QStringLiteral("/workspace-template"), folder))
		return false;
	for (const char* helper : { "menu-helper.js", "package.json" })
		QFile::copy(plugin + QStringLiteral("/helpers/") + QLatin1String(helper), folder + QLatin1Char('/') + QLatin1String(helper));
	return QFileInfo::exists(folder + QStringLiteral("/menu.json"));
}

// ---- the Output Pane

class OutputPane : public QWidget
{
public:
	OutputPane()
	{
		setObjectName(QStringLiteral("NppMenuScriptsOutput"));
		auto* layout = new QVBoxLayout(this);
		layout->setContentsMargins(0, 0, 0, 0);
		_text = new QPlainTextEdit(this);
		_text->setObjectName(QStringLiteral("output"));
		_text->setReadOnly(true);
		_text->setMaximumBlockCount(20000);
		QFont mono(QStringLiteral("monospace"));
		mono.setStyleHint(QFont::Monospace);
		_text->setFont(mono);
		layout->addWidget(_text);
	}

	void clear()
	{
		_text->clear();
		_format = QTextCharFormat();
	}

	// text with the basic ANSI colour codes (SGR 0, 1, 22, 30-37, 39, 90-97)
	void append(const QString& text, bool error)
	{
		static const QColor colours[] = { QColor(0, 0, 0), QColor(205, 49, 49), QColor(13, 188, 121), QColor(229, 229, 16),
			QColor(36, 114, 200), QColor(188, 63, 188), QColor(17, 168, 205), QColor(229, 229, 229) };
		static const QColor bright[] = { QColor(102, 102, 102), QColor(241, 76, 76), QColor(35, 209, 139), QColor(245, 245, 67),
			QColor(59, 142, 234), QColor(214, 112, 214), QColor(41, 184, 219), QColor(255, 255, 255) };
		QTextCursor cursor(_text->document());
		cursor.movePosition(QTextCursor::End);
		qsizetype at = 0;
		while (at < text.size())
		{
			const qsizetype esc = text.indexOf(QStringLiteral("\x1b["), at);
			const QString chunk = text.mid(at, esc < 0 ? -1 : esc - at);
			if (!chunk.isEmpty())
			{
				QTextCharFormat format = _format;
				if (error && !format.hasProperty(QTextFormat::ForegroundBrush))
					format.setForeground(QColor(205, 49, 49));
				cursor.insertText(chunk, format);
			}
			if (esc < 0)
				break;
			const qsizetype end = text.indexOf(QLatin1Char('m'), esc + 2);
			if (end < 0)
				break;
			for (const QString& code : text.mid(esc + 2, end - esc - 2).split(QLatin1Char(';')))
			{
				const int n = code.isEmpty() ? 0 : code.toInt();
				if (n == 0)
					_format = QTextCharFormat();
				else if (n == 1)
					_format.setFontWeight(QFont::Bold);
				else if (n == 22)
					_format.setFontWeight(QFont::Normal);
				else if (n >= 30 && n <= 37)
					_format.setForeground(colours[n - 30]);
				else if (n >= 90 && n <= 97)
					_format.setForeground(bright[n - 90]);
				else if (n == 39)
					_format.clearForeground();
			}
			at = end + 1;
		}
		_text->ensureCursorVisible();
		_text->verticalScrollBar()->setValue(_text->verticalScrollBar()->maximum());
	}

private:
	QPlainTextEdit* _text;
	QTextCharFormat _format;
};

enum Command { CmdConfigure, CmdOutput, CmdStop, CmdScriptsFolder, CmdMenuJson, CmdRebuild, CmdWorkspace, Sep1, CmdAbout, CommandCount };
FuncItem g_items[CommandCount];

QPointer<OutputPane> g_output;
DockedWidgetData g_outputDock;
QString g_outputTitle = QStringLiteral("Output Pane");

void showOutput(bool show)
{
	if (!g_output)
	{
		if (!show)
			return;
		g_output = new OutputPane;
		g_outputDock.hClient = g_output.data();
		g_outputDock.pszName = "NppMenuScripts";
		g_outputDock.dlgID = CmdOutput;
		g_outputDock.uMask = DWS_DF_CONT_BOTTOM;
		g_outputDock.pszModuleName = "NppMenuScripts.so";
		host().npp(NPPM_DMMREGASDCKDLG, 0, reinterpret_cast<LPARAM>(&g_outputDock));
		host().npp(NPPM_DMMUPDATEDISPINFO, 0, reinterpret_cast<LPARAM>(g_output.data()));
	}
	host().npp(show ? NPPM_DMMSHOW : NPPM_DMMHIDE, 0, reinterpret_cast<LPARAM>(g_output.data()));
	host().setMenuCheck(g_items[CmdOutput], show);
}

void setOutputTitle(const QString& title)
{
	g_outputTitle = title;
	if (g_output)
		g_output->setWindowTitle(title);
	if (QWidget* dock = g_output ? g_output->parentWidget() : nullptr)
		dock->setWindowTitle(title);
}

// ---- the editor, for the Helper API

void* view() { return host().currentView(); }

QString getRange(void* sci, Sci_Position start, Sci_Position end)
{
	if (end <= start)
		return QString();
	std::string bytes(static_cast<size_t>(end - start) + 1, '\0');
	Sci_TextRangeFull range{ { start, end }, bytes.data() };
	host().sciOn(sci, SCI_GETTEXTRANGEFULL, 0, reinterpret_cast<LPARAM>(&range));
	bytes.resize(static_cast<size_t>(end - start));
	return QString::fromStdString(bytes);
}

QString currentLineText()
{
	void* sci = view();
	const auto line = host().sciOn(sci, SCI_LINEFROMPOSITION, host().sciOn(sci, SCI_GETCURRENTPOS));
	return getRange(sci, host().sciOn(sci, SCI_POSITIONFROMLINE, line), host().sciOn(sci, SCI_GETLINEENDPOSITION, line));
}

void replaceRange(void* sci, Sci_Position start, Sci_Position end, const QString& text)
{
	const QByteArray bytes = text.toUtf8();
	host().sciOn(sci, SCI_SETTARGETRANGE, start, end);
	host().sciOn(sci, SCI_REPLACETARGET, bytes.size(), reinterpret_cast<LPARAM>(bytes.constData()));
}

QStringList openFiles()
{
	QStringList files;
	for (int view : { MAIN_VIEW, SUB_VIEW })
	{
		const int count = static_cast<int>(host().npp(NPPM_GETNBOPENFILES, 0, view == MAIN_VIEW ? PRIMARY_VIEW : SECOND_VIEW));
		for (int i = 0; i < count; ++i)
		{
			const auto id = host().npp(NPPM_GETBUFFERIDFROMPOS, i, view);
			if (!id)
				continue;
			const QString path = QString::fromStdString(host().pathOfBuffer(id));
			if (QFileInfo(path).isAbsolute() && !files.contains(path))
				files << path;
		}
	}
	return files;
}

// a menu command by its id, or by its path in the menu bar ("File/New")
bool runMenuCommand(const QString& target)
{
	bool isNumber = false;
	const int id = target.trimmed().toInt(&isNumber);
	if (isNumber)
	{
		host().npp(NPPM_MENUCOMMAND, 0, id);
		return true;
	}
	QMainWindow* window = mainWindow();
	if (!window)
		return false;
	auto plain = [](QString text) {
		const qsizetype tab = text.indexOf(QLatin1Char('\t'));
		if (tab >= 0)
			text.truncate(tab);
		text.remove(QRegularExpression(QStringLiteral("\\(&.\\)")));
		return text.remove(QLatin1Char('&')).remove(QStringLiteral("...")).trimmed();
	};
	const QStringList parts = target.split(QLatin1Char('/'), Qt::SkipEmptyParts);
	QList<QAction*> actions = window->menuBar()->actions();
	for (qsizetype i = 0; i < parts.size(); ++i)
	{
		QAction* found = nullptr;
		for (QAction* action : actions)
			if (!action->isSeparator() && plain(action->text()).compare(plain(parts[i]), Qt::CaseInsensitive) == 0)
			{
				found = action;
				break;
			}
		if (!found)
			return false;
		if (i + 1 == parts.size())
		{
			if (found->menu() || !found->isEnabled())
				return false;
			found->trigger();
			return true;
		}
		if (!found->menu())
			return false;
		emit found->menu()->aboutToShow(); // menus filled when they open
		actions = found->menu()->actions();
	}
	return false;
}

QString b64(const QString& text) { return QString::fromLatin1(text.toUtf8().toBase64()); }
QString unb64(const QString& text) { return QString::fromUtf8(QByteArray::fromBase64(text.toLatin1())); }

QMessageBox::Icon iconOf(const QString& name, QPixmap& custom)
{
	const QString n = name.trimmed().toLower();
	if (n == QLatin1String("error") || n == QLatin1String("x"))
		return QMessageBox::Critical;
	if (n == QLatin1String("warning") || n == QLatin1String("!"))
		return QMessageBox::Warning;
	if (n == QLatin1String("info") || n == QLatin1String("i"))
		return QMessageBox::Information;
	if (n == QLatin1String("question") || n == QLatin1String("?"))
		return QMessageBox::Question;
	if (!n.isEmpty())
	{
		const QString file = resolve(iconFolder(), name.trimmed());
		if (QFileInfo::exists(file))
			custom = QIcon(file).pixmap(32, 32);
	}
	return QMessageBox::NoIcon;
}

// ---- the running script or command

class Runner : public QObject
{
public:
	bool busy() const { return _process && _process->state() != QProcess::NotRunning; }

	// interpreter, arguments, environment additions; captured: output to the pane and the Helper API
	void start(const QString& name, const QString& program, const QStringList& args, const QMap<QString, QString>& env,
		QStringDecoder::Encoding encoding, const QString& encodingName, bool helper)
	{
		_name = name;
		_helper = helper;
		_helperOk = false;
		_failed = false;
		_stopped = false;
		_stdoutLine.clear();
		_queue.clear();
		_decoderOut = encodingName.isEmpty() ? QStringDecoder(encoding) : QStringDecoder(encodingName.toLatin1().constData());
		_decoderErr = encodingName.isEmpty() ? QStringDecoder(encoding) : QStringDecoder(encodingName.toLatin1().constData());
		if (!_decoderOut.isValid())
		{
			_decoderOut = QStringDecoder(QStringDecoder::Utf8);
			_decoderErr = QStringDecoder(QStringDecoder::Utf8);
		}
		delete _process;
		_process = new QProcess(this);
		_process->setObjectName(QStringLiteral("NppMenuScriptsProcess"));
		QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
		for (auto it = env.begin(); it != env.end(); ++it)
			environment.insert(it.key(), it.value());
		_process->setProcessEnvironment(environment);
		_process->setChildProcessModifier([] { ::setpgid(0, 0); }); // its own process group, ended as a whole
		_process->setWorkingDirectory(scriptFolder());
		connect(_process, &QProcess::readyReadStandardOutput, this, [this] { readOut(); });
		connect(_process, &QProcess::readyReadStandardError, this, [this] {
			const QString text = _decoderErr.decode(_process->readAllStandardError());
			if (g_output && !text.isEmpty())
				g_output->append(text, true);
		});
		connect(_process, &QProcess::errorOccurred, this, [this, program](QProcess::ProcessError error) {
			if (error == QProcess::FailedToStart)
			{
				_failed = true;
				if (g_output)
					g_output->append(QStringLiteral("[NppMenuScripts] Unable to start %1: %2\n").arg(program, _process->errorString()), true);
				finished();
			}
		});
		connect(_process, &QProcess::finished, this, [this](int code, QProcess::ExitStatus status) {
			readOut();
			if (!_stdoutLine.isEmpty())
			{
				handleLine(_stdoutLine);
				_stdoutLine.clear();
			}
			_failed = _failed || code != 0 || status != QProcess::NormalExit;
			finished();
		});
		showOutput(true);
		g_output->clear();
		setOutputTitle(QStringLiteral("Output Pane"));
		host().setStatus(QStringLiteral("Running - %1").arg(name).toStdString());
		host().setMenuCheck(g_items[CmdStop], false);
		_process->start(program, args);
	}

	void stop()
	{
		if (!busy())
			return;
		_stopped = true;
		const qint64 pid = _process->processId();
		if (pid > 0)
			::kill(-static_cast<pid_t>(pid), SIGKILL);
		_process->kill();
		_process->waitForFinished(2000);
	}

	QProcess* process() const { return _process; }

private:
	void finished()
	{
		const QString status = _stopped ? (_helper ? QStringLiteral("Script stopped") : QStringLiteral("External command stopped"))
			: _failed ? (_helper ? QStringLiteral("Script failed") : QStringLiteral("External command failed"))
			: (_helper ? QStringLiteral("Script completed") : QStringLiteral("External command completed"));
		host().setStatus(status.toStdString());
		if (g_output)
			g_output->append(QStringLiteral("\n[%1]\n").arg(status), false);
	}

	void readOut()
	{
		if (!_process)
			return;
		_stdoutLine += _decoderOut.decode(_process->readAllStandardOutput());
		qsizetype newline;
		while ((newline = _stdoutLine.indexOf(QLatin1Char('\n'))) >= 0)
		{
			QString line = _stdoutLine.left(newline);
			_stdoutLine.remove(0, newline + 1);
			if (line.endsWith(QLatin1Char('\r')))
				line.chop(1);
			handleLine(line);
		}
		// output without its new line yet: shown at once, unless it may be the start of a request
		if (!_stdoutLine.isEmpty() && !_stdoutLine.startsWith(QLatin1Char('\x1e')))
		{
			if (g_output)
				g_output->append(_stdoutLine, false);
			_stdoutLine.clear();
		}
	}

	void handleLine(const QString& line)
	{
		if (!line.startsWith(QLatin1String(kProtocolPrefix)))
		{
			if (g_output)
				g_output->append(line + QLatin1Char('\n'), false);
			return;
		}
		// a request can open a dialog, during which more output arrives: one request at a time, in order
		_queue.push_back(line);
		if (_handling)
			return;
		_handling = true;
		while (!_queue.empty())
		{
			const QString request = _queue.front();
			_queue.pop_front();
			const QString reply = answer(request);
			if (!reply.isNull() && busy())
			{
				_process->write((reply + QLatin1Char('\n')).toUtf8());
			}
		}
		_handling = false;
	}

	// the answer line of a Helper API request (a null string: no answer)
	QString answer(const QString& line)
	{
		const qsizetype colon = line.indexOf(QLatin1Char(':'));
		const QString method = line.mid(int(strlen(kProtocolPrefix)), colon - int(strlen(kProtocolPrefix)));
		const QString payload = colon >= 0 ? line.mid(colon + 1) : QString();
		const QString ok = QStringLiteral("OK"), error = QStringLiteral("ERROR");
		const QStringList parts = payload.split(QLatin1Char('|'));
		auto part = [&](int i) { return i < parts.size() ? unb64(parts[i]) : QString(); };
		void* sci = view();

		if (method == QLatin1String("HELPER_API"))
		{
			if (payload != QLatin1String(kHelperApiId))
				warn(QStringLiteral("The NppMenuScripts helper module is incompatible with the loaded NppMenuScripts.so.\n\n"
					"Copy the matching helper module from the plugin folder into the parent folder of script_folder, then run the script again."));
			else
				_helperOk = true;
			return QString();
		}
		if (method == QLatin1String("ALERT") || method == QLatin1String("CONFIRM") || method == QLatin1String("PROMPT"))
		{
			const bool prompt = method == QLatin1String("PROMPT");
			const QString message = part(0);
			const QString defaultValue = prompt ? part(1) : QString();
			const QString title = part(prompt ? 2 : 1);
			const QString icon = part(prompt ? 3 : 2);
			if (prompt)
			{
				QInputDialog dialog(widgetOf(host().data()._nppHandle));
				dialog.setObjectName(QStringLiteral("NppMenuScriptsPrompt"));
				dialog.setWindowTitle(title);
				dialog.setLabelText(message);
				dialog.setTextValue(defaultValue);
				if (dialog.exec() != QDialog::Accepted)
					return QStringLiteral("CANCEL");
				return QStringLiteral("OK:") + b64(dialog.textValue());
			}
			QPixmap custom;
			QMessageBox box(iconOf(icon, custom), title, message,
				method == QLatin1String("CONFIRM") ? QMessageBox::Ok | QMessageBox::Cancel : QMessageBox::Ok,
				widgetOf(host().data()._nppHandle));
			if (!custom.isNull())
				box.setIconPixmap(custom);
			box.setObjectName(QStringLiteral("NppMenuScriptsMessage"));
			const int result = box.exec();
			if (method == QLatin1String("ALERT"))
				return ok;
			return result == QMessageBox::Ok ? ok : QStringLiteral("CANCEL");
		}
		if (method == QLatin1String("GETFILE"))
			return QStringLiteral("OK:") + b64(QString::fromStdString(host().currentPath()));
		if (method == QLatin1String("SAVEFILE"))
		{
			if (!QFileInfo(QString::fromStdString(host().currentPath())).isAbsolute())
				return error;
			return host().npp(NPPM_SAVECURRENTFILE) ? ok : error;
		}
		if (method == QLatin1String("GETOPENFILES"))
		{
			QStringList encoded;
			for (const QString& file : openFiles())
				encoded << b64(file);
			return QStringLiteral("OK:") + encoded.join(QLatin1Char('|'));
		}
		if (method == QLatin1String("OPENFILE") || method == QLatin1String("OPENFILEINBACKGROUND"))
		{
			const QString file = QDir::fromNativeSeparators(part(0));
			if (!QFileInfo(file).isFile())
				return error;
			const auto before = host().npp(NPPM_GETCURRENTBUFFERID);
			const std::wstring wide = file.toStdWString();
			if (!host().npp(NPPM_DOOPEN, 0, reinterpret_cast<LPARAM>(wide.c_str())))
				return error;
			if (method == QLatin1String("OPENFILEINBACKGROUND") && before)
				host().npp(NPPM_ACTIVATEDOC, host().npp(NPPM_GETPOSFROMBUFFERID, before) >> 30,
					host().npp(NPPM_GETPOSFROMBUFFERID, before) & 0x3FFFFFFF);
			return ok;
		}
		if (method == QLatin1String("CLOSEFILE"))
		{
			const QString file = QDir::fromNativeSeparators(part(0));
			const std::wstring wide = file.toStdWString();
			if (!host().npp(NPPM_SWITCHTOFILE, 0, reinterpret_cast<LPARAM>(wide.c_str())))
				return error;
			host().npp(NPPM_MENUCOMMAND, 0, IDM_FILE_CLOSE);
			return openFiles().contains(file) ? error : ok;
		}
		if (method == QLatin1String("GETCURSOR"))
		{
			const auto pos = host().sciOn(sci, SCI_GETCURRENTPOS);
			return QStringLiteral("OK:%1,%2").arg(host().sciOn(sci, SCI_LINEFROMPOSITION, pos)).arg(host().sciOn(sci, SCI_GETCOLUMN, pos));
		}
		if (method == QLatin1String("SETCURSOR"))
		{
			const QStringList xy = payload.split(QLatin1Char(','));
			bool okLine = false, okColumn = false;
			const int lineNumber = xy.value(0).toInt(&okLine);
			const int column = xy.value(1).toInt(&okColumn);
			if (!okLine || !okColumn || lineNumber < 0 || column < 0 || lineNumber >= host().sciOn(sci, SCI_GETLINECOUNT))
				return error;
			host().sciOn(sci, SCI_GOTOPOS, host().sciOn(sci, SCI_FINDCOLUMN, lineNumber, column));
			return ok;
		}
		if (method == QLatin1String("GETSCROLLLINE"))
			return QStringLiteral("OK:%1").arg(host().sciOn(sci, SCI_DOCLINEFROMVISIBLE, host().sciOn(sci, SCI_GETFIRSTVISIBLELINE)));
		if (method == QLatin1String("SETSCROLLLINE"))
		{
			bool okLine = false;
			const int lineNumber = payload.toInt(&okLine);
			if (!okLine || lineNumber < 0 || lineNumber >= host().sciOn(sci, SCI_GETLINECOUNT))
				return error;
			host().sciOn(sci, SCI_ENSUREVISIBLE, lineNumber);
			if (!host().sciOn(sci, SCI_GETLINEVISIBLE, lineNumber))
				return error;
			host().sciOn(sci, SCI_SETFIRSTVISIBLELINE, host().sciOn(sci, SCI_VISIBLEFROMDOCLINE, lineNumber));
			return ok;
		}
		if (method == QLatin1String("GETLINE"))
			return QStringLiteral("OK:") + b64(currentLineText());
		if (method == QLatin1String("SETLINE"))
		{
			const auto line = host().sciOn(sci, SCI_LINEFROMPOSITION, host().sciOn(sci, SCI_GETCURRENTPOS));
			const auto start = host().sciOn(sci, SCI_POSITIONFROMLINE, line);
			replaceRange(sci, start, host().sciOn(sci, SCI_GETLINEENDPOSITION, line), part(0));
			host().sciOn(sci, SCI_GOTOPOS, host().sciOn(sci, SCI_GETLINEENDPOSITION, line));
			return ok;
		}
		if (method == QLatin1String("GETSELECTION"))
			return QStringLiteral("OK:") + b64(getRange(sci, host().sciOn(sci, SCI_GETSELECTIONSTART), host().sciOn(sci, SCI_GETSELECTIONEND)));
		if (method == QLatin1String("SETSELECTION"))
		{
			const QByteArray bytes = part(0).toUtf8();
			host().sciOn(sci, SCI_REPLACESEL, 0, reinterpret_cast<LPARAM>(bytes.constData()));
			return ok;
		}
		if (method == QLatin1String("HASSELECTION"))
			return host().sciOn(sci, SCI_GETSELECTIONEMPTY) ? QStringLiteral("OK:0") : QStringLiteral("OK:1");
		if (method == QLatin1String("GETTEXT"))
			return QStringLiteral("OK:") + b64(QString::fromStdString(host().text()));
		if (method == QLatin1String("SETTEXT"))
		{
			const QByteArray bytes = part(0).toUtf8();
			host().sciOn(sci, SCI_SETTEXT, 0, reinterpret_cast<LPARAM>(bytes.constData()));
			return ok;
		}
		if (method == QLatin1String("GETCLIPBOARD"))
		{
			const QMimeData* data = QApplication::clipboard()->mimeData();
			if (payload == QLatin1String("HTML"))
				return QStringLiteral("OK:") + b64(data && data->hasHtml() ? data->html() : QString());
			return QStringLiteral("OK:") + b64(QApplication::clipboard()->text());
		}
		if (method == QLatin1String("SETCLIPBOARD"))
		{
			QApplication::clipboard()->setText(part(0));
			return ok;
		}
		if (method == QLatin1String("RUNMENUCOMMAND"))
		{
			if (payload == QLatin1String("INVALID"))
				return error;
			const QString target = payload.startsWith(QLatin1String("PATH:")) ? unb64(payload.mid(5)) : payload;
			return runMenuCommand(target) ? ok : error;
		}
		if (method == QLatin1String("SETSTATUSBARTEXT"))
		{
			host().setStatus(part(0).toStdString());
			return ok;
		}
		if (method == QLatin1String("SETOUTPUTPANETITLE"))
		{
			setOutputTitle(part(0));
			return ok;
		}
		return error;
	}

	QPointer<QProcess> _process;
	QString _name;
	QString _stdoutLine;
	QStringDecoder _decoderOut{ QStringDecoder::Utf8 };
	QStringDecoder _decoderErr{ QStringDecoder::Utf8 };
	std::deque<QString> _queue;
	bool _handling = false;
	bool _helper = false;
	bool _helperOk = false;
	bool _failed = false;
	bool _stopped = false;
};

Runner* g_runner = nullptr;
Runner& runner()
{
	if (!g_runner)
		g_runner = new Runner;
	return *g_runner;
}

bool isScript(const QString& path)
{
	const QString ext = QFileInfo(path).suffix().toLower();
	return ext == QLatin1String("js") || ext == QLatin1String("mjs") || ext == QLatin1String("py") || ext == QLatin1String("pl");
}

void runScript(const QString& path, const QString& menuTitle)
{
	if (runner().busy())
	{
		warn(QStringLiteral("A script is already running."));
		return;
	}
	const QString ext = QFileInfo(path).suffix().toLower();
	const QString helpers = pluginDir() + QStringLiteral("/helpers");
	const QString title = menuTitle.isEmpty() ? QStringLiteral("NppMenuScripts") : menuTitle;
	QMap<QString, QString> env{
		{ QStringLiteral("NPPMENUSCRIPTS_HELPER_API_ID"), QString::fromLatin1(kHelperApiId) },
		{ QStringLiteral("NPPMENUSCRIPTS_MENU_TITLE"), title },
		{ QStringLiteral("NPPMENUSCRIPTS_MENU_TITLE_B64"), b64(title) },
	};
	QString program;
	QStringList args;
	if (ext == QLatin1String("py"))
	{
		program = QStringLiteral("python3");
		args = { QStringLiteral("-u"), QStringLiteral("-X"), QStringLiteral("utf8"), path };
		const QString existing = qEnvironmentVariable("PYTHONPATH");
		env.insert(QStringLiteral("PYTHONPATH"), existing.isEmpty() ? helpers : helpers + QLatin1Char(':') + existing);
	}
	else if (ext == QLatin1String("pl"))
	{
		program = QStringLiteral("perl");
		args = { QStringLiteral("-I"), QFileInfo(scriptFolder()).absolutePath(), QStringLiteral("-I"), helpers,
			QStringLiteral("-e"), QStringLiteral("$|=1; $0=shift @ARGV; do $0; die $@ if $@;"), path };
	}
	else
	{
		program = QStringLiteral("node");
		args = { path, QStringLiteral("--nppmenuscripts-menu-title-b64"), b64(title),
			QStringLiteral("--nppmenuscripts-helper-api-id"), QString::fromLatin1(kHelperApiId) };
	}
	runner().start(QFileInfo(path).fileName(), program, args, env, QStringDecoder::Utf8, QString(), true);
}

// ---- external commands

QString expand(QString text, bool forEnv)
{
	const QFileInfo file(QString::fromStdString(host().currentPath()));
	text.replace(QStringLiteral("{FILE_PATH}"), file.absoluteFilePath());
	text.replace(QStringLiteral("{FILE_NAME}"), file.fileName());
	text.replace(QStringLiteral("{FILE_DIR}"), file.absolutePath());
	text.replace(QStringLiteral("{FILE_EXT}"), file.suffix().isEmpty() ? QString() : QLatin1Char('.') + file.suffix());
	text.replace(QStringLiteral("{SCRIPT_FOLDER}"), scriptFolder());
	if (forEnv)
	{
		void* sci = view();
		text.replace(QStringLiteral("{LINE_TEXT}"), currentLineText());
		text.replace(QStringLiteral("{SELECT_TEXT}"),
			getRange(sci, host().sciOn(sci, SCI_GETSELECTIONSTART), host().sciOn(sci, SCI_GETSELECTIONEND)));
	}
	return text;
}

QString terminalCommand(const QString& command)
{
	const QString shellLine = command + QStringLiteral("; echo; printf 'Press Enter to close this window.'; read _");
	QStringList candidates;
	if (!qEnvironmentVariable("TERMINAL").isEmpty())
		candidates << qEnvironmentVariable("TERMINAL");
	candidates << QStringLiteral("x-terminal-emulator") << QStringLiteral("gnome-terminal") << QStringLiteral("konsole")
		<< QStringLiteral("xfce4-terminal") << QStringLiteral("xterm");
	for (const QString& terminal : candidates)
	{
		const QString found = QStandardPaths::findExecutable(terminal);
		if (found.isEmpty())
			continue;
		const QString quoted = QStringLiteral("'") + QString(shellLine).replace(QStringLiteral("'"), QStringLiteral("'\\''")) + QStringLiteral("'");
		if (terminal == QLatin1String("gnome-terminal"))
			return found + QStringLiteral(" -- sh -c ") + quoted;
		return found + QStringLiteral(" -e sh -c ") + quoted;
	}
	return QString();
}

void runExecute(const Item& item)
{
	const json& exec = item.execute;
	const QString command = expand(str(exec.value("command", json())), false).trimmed();
	const QString runIn = str(exec.value("run_in", json("output_pane")));
	if (command.isEmpty())
	{
		warn(QStringLiteral("The command of \"%1\" is empty.").arg(item.title));
		return;
	}
	if (exec.value("save_before_run", false) && QFileInfo(QString::fromStdString(host().currentPath())).isAbsolute())
		host().npp(NPPM_SAVECURRENTFILE);
	QMap<QString, QString> env;
	if (exec.contains("env") && exec["env"].is_object())
		for (const auto& [key, value] : exec["env"].items())
			env.insert(QString::fromStdString(key), expand(str(value), true));

	if (runIn == QLatin1String("output_pane"))
	{
		if (runner().busy())
		{
			warn(QStringLiteral("Please wait until the current script has finished."));
			return;
		}
		// the code page of the output: UTF-8, ANSI (the locale's, UTF-8 on current systems) or a named encoding
		const json page = exec.value("code_page", json("UTF-8"));
		QString encoding = page.is_number() ? QStringLiteral("CP%1").arg(page.get<int>()) : str(page).trimmed();
		if (encoding.isEmpty() || encoding.compare(QLatin1String("ANSI"), Qt::CaseInsensitive) == 0
			|| encoding.compare(QLatin1String("UTF-8"), Qt::CaseInsensitive) == 0 || encoding == QLatin1String("CP65001"))
			encoding.clear();
		else if (encoding.compare(QLatin1String("UTF-16LE"), Qt::CaseInsensitive) == 0 || encoding == QLatin1String("CP1200"))
			encoding = QStringLiteral("UTF-16LE");
		else if (encoding.startsWith(QLatin1String("CP")))
			encoding = QStringLiteral("windows-") + encoding.mid(2);
		runner().start(item.title, QStringLiteral("/bin/sh"), { QStringLiteral("-c"), command }, env, QStringDecoder::Utf8, encoding, false);
		return;
	}
	QProcess process;
	QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
	for (auto it = env.begin(); it != env.end(); ++it)
		environment.insert(it.key(), it.value());
	process.setProcessEnvironment(environment);
	process.setWorkingDirectory(scriptFolder());
	if (runIn == QLatin1String("console"))
	{
		const QString terminal = terminalCommand(command);
		if (terminal.isEmpty())
		{
			warn(QStringLiteral("No terminal emulator was found. Set TERMINAL to one."));
			return;
		}
		process.setProgram(QStringLiteral("/bin/sh"));
		process.setArguments({ QStringLiteral("-c"), terminal });
	}
	else
	{
		process.setProgram(QStringLiteral("/bin/sh"));
		process.setArguments({ QStringLiteral("-c"), command });
	}
	if (!process.startDetached())
		warn(QStringLiteral("Unable to start the command."));
	else
		host().setStatus("External command started");
}

// ---- built-in actions

void configure();
void rebuild(bool quiet);

void openOrCreateScript(const QString& path)
{
	if (QFileInfo(path).isFile())
	{
		const std::wstring wide = path.toStdWString();
		host().npp(NPPM_DOOPEN, 0, reinterpret_cast<LPARAM>(wide.c_str()));
		return;
	}
	if (!nplx::askYesNo(kPluginName, QStringLiteral("%1 does not exist. Create it?").arg(QFileInfo(path).fileName()).toStdString()))
		return;
	QDir().mkpath(QFileInfo(path).absolutePath());
	QFile file(path);
	if (!file.open(QIODevice::WriteOnly))
	{
		warn(QStringLiteral("Unable to create the script file."));
		return;
	}
	const QString ext = QFileInfo(path).suffix().toLower();
	if (ext == QLatin1String("py"))
		file.write("import menu_helper as npp\n\nnpp.alert(\"Hello from Python\")\n");
	else if (ext == QLatin1String("pl"))
		file.write("use strict;\nuse warnings;\nuse MenuHelper ();\n\nmy $npp = MenuHelper->new();\n$npp->alert('Hello from Perl');\n");
	else if (ext == QLatin1String("mjs"))
		file.write("import npp from '#menu-helper';\n\nnpp.alert('Hello from JavaScript');\n");
	else
		file.write("const npp = require('#menu-helper');\n\nnpp.alert('Hello from JavaScript');\n");
	file.close();
	const std::wstring wide = path.toStdWString();
	host().npp(NPPM_DOOPEN, 0, reinterpret_cast<LPARAM>(wide.c_str()));
}

void runCurrentFile()
{
	const QString path = QString::fromStdString(host().currentPath());
	if (!QFileInfo(path).isAbsolute())
	{
		warn(QStringLiteral("Save the current file before running it."));
		return;
	}
	if (!isScript(path))
	{
		warn(QStringLiteral("Unsupported current file type: .%1. Supported types are .js, .mjs, .pl, and .py.").arg(QFileInfo(path).suffix()));
		return;
	}
	if (host().sci(SCI_GETMODIFY))
	{
		if (!nplx::askYesNo(kPluginName, "The current file has unsaved changes. Save it before running?"))
			return;
		if (!host().npp(NPPM_SAVECURRENTFILE))
		{
			warn(QStringLiteral("The current file could not be saved. The script was not run."));
			return;
		}
	}
	runScript(path, QFileInfo(path).fileName());
}

void stopScript()
{
	if (runner().busy())
		runner().stop();
}

void runItem(const Item& item)
{
	const bool ctrl = QGuiApplication::queryKeyboardModifiers() & Qt::ControlModifier; // the keys held now, not those of the last key event
	switch (item.kind)
	{
		case Kind::Script:
		{
			const QString path = resolve(scriptFolder(), item.value);
			if (ctrl || !QFileInfo(path).isFile())
			{
				openOrCreateScript(path); // Ctrl+click edits the script
				return;
			}
			runScript(path, item.title);
			return;
		}
		case Kind::Action:
		{
			const QString action = item.value;
			if (action == QLatin1String("RUN_CURRENT_FILE"))
				runCurrentFile();
			else if (action == QLatin1String("STOP_SCRIPT"))
				stopScript();
			else if (action == QLatin1String("CONFIGURE_MENU"))
				configure();
			else if (action.startsWith(QLatin1String("MENU:"), Qt::CaseInsensitive))
			{
				if (!runMenuCommand(action.mid(5).trimmed()))
					warn(QStringLiteral("The requested menu command could not be found or is unavailable."));
			}
			else
				warn(QStringLiteral("Unknown action: %1").arg(action));
			return;
		}
		case Kind::Execute:
			runExecute(item);
			return;
		case Kind::Html:
		{
			const QString index = resolve(workspace(), item.value) + QStringLiteral("/index.html");
			if (!QFileInfo(index).isFile())
			{
				warn(QStringLiteral("index.html was not found in the HTML folder."));
				return;
			}
			if (ctrl)
			{
				const std::wstring wide = index.toStdWString();
				host().npp(NPPM_DOOPEN, 0, reinterpret_cast<LPARAM>(wide.c_str()));
				return;
			}
			// NPLX: in the web browser (no embedded web view in NotePadLX)
			nplx::openUrl(QUrl::fromLocalFile(index).toString().toStdString());
			return;
		}
		default:
			return;
	}
}

// ---- the menus and the toolbar built from menu.json

std::vector<std::shared_ptr<Item>> g_items_owned; // the items behind the actions
std::vector<QPointer<QMenu>> g_menus;
QPointer<QToolBar> g_toolbar;
bool g_ready = false;
bool g_hiddenApplied = false;

QString shortcutText(QString text)
{
	text.replace(QStringLiteral("Control+"), QStringLiteral("Ctrl+"), Qt::CaseInsensitive);
	return text;
}

QAction* makeAction(const Item& item, QObject* parent)
{
	auto owned = std::make_shared<Item>(item);
	g_items_owned.push_back(owned);
	auto* action = new QAction(item.title, parent);
	action->setObjectName(QStringLiteral("NppMenuScripts:") + item.title);
	if (!item.shortcut.isEmpty())
	{
		const QKeySequence key(shortcutText(item.shortcut), QKeySequence::PortableText);
		// at least one modifier, as upstream
		if (!key.isEmpty() && (key[0].keyboardModifiers() & (Qt::ControlModifier | Qt::AltModifier | Qt::ShiftModifier)))
			action->setShortcut(key);
	}
	std::weak_ptr<Item> weak = owned;
	QObject::connect(action, &QAction::triggered, action, [weak] {
		if (auto it = weak.lock())
		{
			const Item copy = *it; // the menus may be rebuilt by the action
			runItem(copy);
		}
	});
	return action;
}

void fillMenu(QMenu* menu, const std::vector<Item>& items, int depth)
{
	for (const Item& item : items)
	{
		if (item.kind == Kind::Separator)
			menu->addSeparator();
		else if (item.kind == Kind::Sub)
		{
			if (depth >= 16)
				continue; // upstream's limit
			QMenu* sub = menu->addMenu(item.title);
			fillMenu(sub, item.sub, depth + 1);
		}
		else
		{
			QAction* action = makeAction(item, menu);
			menu->addAction(action);
		}
	}
}

void removeMenus()
{
	for (auto& menu : g_menus)
		if (menu)
		{
			if (QMainWindow* window = mainWindow())
				window->menuBar()->removeAction(menu->menuAction());
			delete menu;
		}
	g_menus.clear();
	if (g_toolbar)
	{
		if (QMainWindow* window = mainWindow())
			window->removeToolBar(g_toolbar);
		delete g_toolbar;
	}
	g_items_owned.clear();
}

QAction* helpMenuAction(QMenuBar* bar)
{
	const QList<QAction*> actions = bar->actions();
	for (QAction* action : actions)
		if (action->menu() && (action->text().remove(QLatin1Char('&')) == QLatin1String("?") || action->text().remove(QLatin1Char('&')) == QLatin1String("Help")))
			return action;
	return nullptr;
}

void hideMainMenus()
{
	if (g_hiddenApplied)
		return;
	QMainWindow* window = mainWindow();
	if (!window)
		return;
	g_hiddenApplied = true; // as upstream, at start only
	static const char* const ids[] = { "file", "edit", "search", "view", "encoding", "language", "settings", "tools", "macro", "run", "Plugins", "Window" };
	const QList<QAction*> actions = window->menuBar()->actions();
	for (const QString& id : g_config.hiddenMenus)
		for (int i = 0; i < int(std::size(ids)); ++i)
			if (id.compare(QLatin1String(ids[i]), Qt::CaseInsensitive) == 0 && i < actions.size())
				actions[i]->setVisible(false);
}

void rebuild(bool quiet)
{
	if (!g_ready)
		return;
	QMainWindow* window = mainWindow();
	if (!window)
		return;
	if (runner().busy() && !quiet)
	{
		warn(QStringLiteral("Please wait until the current script has finished before rebuilding the menu."));
		return;
	}
	const QString file = menuJson();
	if (!QFileInfo::exists(file) && !initWorkspace(workspace()))
	{
		if (!quiet)
			warn(QStringLiteral("Unable to initialize the workspace. It must be empty or contain menu.json."));
		return;
	}
	Config config;
	QString error;
	if (!loadConfig(file, config, error))
	{
		warn(error);
		return;
	}
	const QStringList hiddenBefore = g_config.hiddenMenus;
	g_config = config;
	removeMenus();

	QMenuBar* bar = window->menuBar();
	QAction* before = helpMenuAction(bar);
	for (const auto& [name, items] : g_config.menus)
	{
		QString title = name;
		const qsizetype tab = title.indexOf(QLatin1Char('\t'));
		if (tab >= 0)
			title.truncate(tab);
		auto* menu = new QMenu(title, bar);
		menu->setObjectName(QStringLiteral("NppMenuScriptsMenu"));
		fillMenu(menu, items, 0);
		if (before)
			bar->insertMenu(before, menu);
		else
			bar->addMenu(menu);
		// the shortcuts also when the menu bar is hidden
		for (QAction* action : menu->findChildren<QAction*>())
			if (!action->shortcut().isEmpty())
				window->addAction(action);
		g_menus.push_back(menu);
	}
	if (!g_config.toolbar.empty())
	{
		g_toolbar = new QToolBar(QStringLiteral("NppMenuScripts"), window);
		g_toolbar->setObjectName(QStringLiteral("NppMenuScriptsToolbar"));
		for (const Item& item : g_config.toolbar)
		{
			if (item.kind == Kind::Separator)
			{
				g_toolbar->addSeparator();
				continue;
			}
			QAction* action = makeAction(item, g_toolbar);
			action->setShortcut(QKeySequence());
			action->setToolTip(item.title);
			if (!item.icon.isEmpty())
			{
				// the icons of the workspace template are drawn as line icons in the colors of the theme
				static const QHash<QString, QString> samples = { { QStringLiteral("run.ico"), QStringLiteral("play") }, { QStringLiteral("stop.ico"), QStringLiteral("stop") },
					{ QStringLiteral("config.ico"), QStringLiteral("gear") }, { QStringLiteral("calc.ico"), QStringLiteral("calculator") }, { QStringLiteral("hello.ico"), QStringLiteral("hand") } };
				const QString sample = samples.value(item.icon);
				const QIcon icon = sample.isEmpty() ? QIcon(resolve(iconFolder(), item.icon)) : nplx::icon(sample);
				if (!icon.availableSizes().isEmpty() || !icon.pixmap(16, 16).isNull())
					action->setIcon(icon);
			}
			g_toolbar->addAction(action);
		}
		window->addToolBar(Qt::TopToolBarArea, g_toolbar);
	}
	if (!g_hiddenApplied)
		hideMainMenus();
	else if (!quiet)
	{
		QString message = QStringLiteral("Menu updated.");
		if (hiddenBefore != g_config.hiddenMenus)
			message += QStringLiteral("\n\nSome settings require restarting NotePadLX to take effect.");
		host().setStatus(message.section(QLatin1Char('\n'), 0, 0).toStdString());
		if (hiddenBefore != g_config.hiddenMenus)
			nplx::messageBox(kPluginName, message.toStdString());
	}
}

// ---- the configuration editor (upstream MenuConfigEditor)

enum Role { RoleKind = Qt::UserRole, RoleValue, RoleShortcut, RoleExecute, RoleIcon, RoleRoot };

class ConfigDialog : public QDialog
{
public:
	explicit ConfigDialog(QWidget* parent) : QDialog(parent)
	{
		setObjectName(QStringLiteral("NppMenuScriptsConfig"));
		setWindowTitle(QStringLiteral("NppMenuScripts - Menu Configuration"));
		resize(820, 560);
		auto* tabs = new QTabWidget(this);

		// the menus and the toolbar
		auto* itemsPage = new QWidget;
		auto* itemsLayout = new QHBoxLayout(itemsPage);
		auto* left = new QVBoxLayout;
		_tree = new QTreeWidget;
		_tree->setObjectName(QStringLiteral("items"));
		_tree->setHeaderHidden(true);
		left->addWidget(_tree, 1);
		auto* buttons = new QHBoxLayout;
		_newButton = new QPushButton(QStringLiteral("New"));
		_newButton->setObjectName(QStringLiteral("new"));
		auto* newMenu = new QMenu(_newButton);
		for (auto [label, kind] : { std::pair{ "Script", Kind::Script }, { "Action", Kind::Action }, { "Command", Kind::Execute },
				 { "HTML", Kind::Html }, { "Submenu", Kind::Sub }, { "Separator", Kind::Separator } })
		{
			QAction* a = newMenu->addAction(QString::fromLatin1(label));
			a->setObjectName(QStringLiteral("new") + QString::fromLatin1(label));
			const Kind k = kind;
			connect(a, &QAction::triggered, this, [this, k] { addItem(k); });
		}
		_newButton->setMenu(newMenu);
		auto* newMenuButton = new QPushButton(QStringLiteral("New Menu"));
		newMenuButton->setObjectName(QStringLiteral("newMenu"));
		auto* remove = new QPushButton(QStringLiteral("Delete"));
		remove->setObjectName(QStringLiteral("delete"));
		auto* up = new QPushButton(QStringLiteral("Up"));
		up->setObjectName(QStringLiteral("up"));
		auto* down = new QPushButton(QStringLiteral("Down"));
		down->setObjectName(QStringLiteral("down"));
		for (QPushButton* b : { _newButton, newMenuButton, remove, up, down })
			buttons->addWidget(b);
		left->addLayout(buttons);
		itemsLayout->addLayout(left, 1);

		auto* formBox = new QGroupBox(QStringLiteral("Item"));
		_form = new QFormLayout(formBox);
		_title = new QLineEdit;
		_title->setObjectName(QStringLiteral("title"));
		_shortcut = new QLineEdit;
		_shortcut->setObjectName(QStringLiteral("shortcut"));
		_shortcut->setPlaceholderText(QStringLiteral("Ctrl+Shift+R"));
		_kindLabel = new QLabel;
		_value = new QLineEdit;
		_value->setObjectName(QStringLiteral("value"));
		_command = new QLineEdit;
		_command->setObjectName(QStringLiteral("command"));
		_runIn = new QComboBox;
		_runIn->setObjectName(QStringLiteral("runIn"));
		_runIn->addItems({ QStringLiteral("output_pane"), QStringLiteral("console"), QStringLiteral("windows") });
		_save = new QCheckBox(QStringLiteral("Save the document before running"));
		_save->setObjectName(QStringLiteral("saveBeforeRun"));
		_codePage = new QLineEdit;
		_codePage->setObjectName(QStringLiteral("codePage"));
		_codePage->setPlaceholderText(QStringLiteral("UTF-8"));
		_env = new QPlainTextEdit;
		_env->setObjectName(QStringLiteral("env"));
		_env->setPlaceholderText(QStringLiteral("NAME=value, one per line ({FILE_PATH}, {LINE_TEXT}, {SELECT_TEXT}...)"));
		_icon = new QLineEdit;
		_icon->setObjectName(QStringLiteral("icon"));
		_form->addRow(QStringLiteral("Type"), _kindLabel);
		_form->addRow(QStringLiteral("Title"), _title);
		_form->addRow(QStringLiteral("Shortcut"), _shortcut);
		_form->addRow(QStringLiteral("Script / action / folder"), _value);
		_form->addRow(QStringLiteral("Command"), _command);
		_form->addRow(QStringLiteral("Run in"), _runIn);
		_form->addRow(QString(), _save);
		_form->addRow(QStringLiteral("Code page"), _codePage);
		_form->addRow(QStringLiteral("Environment"), _env);
		_form->addRow(QStringLiteral("Icon"), _icon);
		itemsLayout->addWidget(formBox, 1);
		tabs->addTab(itemsPage, QStringLiteral("Menus / Toolbar"));

		// the settings
		auto* settingsPage = new QWidget;
		auto* settingsForm = new QFormLayout(settingsPage);
		auto* workspaceRow = new QHBoxLayout;
		_workspace = new QLineEdit(workspace());
		_workspace->setObjectName(QStringLiteral("workspace"));
		auto* browse = new QPushButton(QStringLiteral("..."));
		connect(browse, &QPushButton::clicked, this, [this] {
			const QString folder = QFileDialog::getExistingDirectory(this, QStringLiteral("Select NppMenuScripts workspace folder"), _workspace->text());
			if (!folder.isEmpty())
				_workspace->setText(folder);
		});
		workspaceRow->addWidget(_workspace, 1);
		workspaceRow->addWidget(browse);
		settingsForm->addRow(QStringLiteral("Workspace folder"), workspaceRow);
		_scriptFolder = new QLineEdit(g_config.scriptFolder);
		_scriptFolder->setObjectName(QStringLiteral("scriptFolder"));
		settingsForm->addRow(QStringLiteral("Script folder"), _scriptFolder);
		_iconFolder = new QLineEdit(g_config.iconFolder);
		_iconFolder->setObjectName(QStringLiteral("iconFolder"));
		settingsForm->addRow(QStringLiteral("Icon folder"), _iconFolder);
		auto* hiddenBox = new QGroupBox(QStringLiteral("Hide these NotePadLX menus at start"));
		auto* hiddenLayout = new QGridLayout(hiddenBox);
		int n = 0;
		for (const char* id : { "file", "edit", "search", "view", "encoding", "language", "settings", "tools", "macro", "run", "Plugins", "Window" })
		{
			auto* box = new QCheckBox(QString::fromLatin1(id));
			box->setObjectName(QStringLiteral("hide_") + QString::fromLatin1(id));
			box->setChecked(g_config.hiddenMenus.contains(QString::fromLatin1(id), Qt::CaseInsensitive));
			_hidden.push_back(box);
			hiddenLayout->addWidget(box, n / 4, n % 4);
			++n;
		}
		settingsForm->addRow(hiddenBox);
		tabs->addTab(settingsPage, QStringLiteral("Settings"));

		auto* box = new QDialogButtonBox;
		auto* saveButton = box->addButton(QStringLiteral("Save && Rebuild"), QDialogButtonBox::AcceptRole);
		saveButton->setObjectName(QStringLiteral("save"));
		box->addButton(QDialogButtonBox::Cancel);
		connect(box, &QDialogButtonBox::accepted, this, &QDialog::accept);
		connect(box, &QDialogButtonBox::rejected, this, &QDialog::reject);
		auto* layout = new QVBoxLayout(this);
		layout->addWidget(tabs, 1);
		layout->addWidget(box);

		_menuRoot = new QTreeWidgetItem(_tree, { QStringLiteral("Menu") });
		_menuRoot->setData(0, RoleRoot, 1);
		_toolbarRoot = new QTreeWidgetItem(_tree, { QStringLiteral("Toolbar") });
		_toolbarRoot->setData(0, RoleRoot, 2);
		for (const auto& [name, items] : g_config.menus)
		{
			auto* top = new QTreeWidgetItem(_menuRoot, { name });
			setItemData(top, Kind::Sub, name, {}, {}, {}, {});
			top->setData(0, RoleRoot, 3); // a menu of the menu bar
			for (const Item& item : items)
				addTree(top, item);
		}
		for (const Item& item : g_config.toolbar)
			addTree(_toolbarRoot, item);
		_tree->expandAll();

		connect(_tree, &QTreeWidget::currentItemChanged, this, [this](QTreeWidgetItem* now, QTreeWidgetItem* before) {
			store(before);
			load(now);
		});
		connect(newMenuButton, &QPushButton::clicked, this, [this] {
			store(_tree->currentItem());
			auto* top = new QTreeWidgetItem(_menuRoot, { QStringLiteral("New Menu") });
			setItemData(top, Kind::Sub, QStringLiteral("New Menu"), {}, {}, {}, {});
			top->setData(0, RoleRoot, 3);
			_tree->setCurrentItem(top);
		});
		connect(remove, &QPushButton::clicked, this, [this] {
			QTreeWidgetItem* item = _tree->currentItem();
			if (!item || item->data(0, RoleRoot).toInt() == 1 || item->data(0, RoleRoot).toInt() == 2)
				return;
			_loaded = nullptr;
			delete item;
		});
		connect(up, &QPushButton::clicked, this, [this] { move(-1); });
		connect(down, &QPushButton::clicked, this, [this] { move(1); });
		load(nullptr);
	}

	void accept() override
	{
		store(_tree->currentItem());
		Config config = g_config;
		config.scriptFolder = _scriptFolder->text().trimmed().isEmpty() ? QStringLiteral("./script") : _scriptFolder->text().trimmed();
		config.iconFolder = _iconFolder->text().trimmed().isEmpty() ? QStringLiteral("./icon") : _iconFolder->text().trimmed();
		config.hiddenMenus.clear();
		for (QCheckBox* box : _hidden)
			if (box->isChecked())
				config.hiddenMenus << box->text();
		config.menus.clear();
		for (int i = 0; i < _menuRoot->childCount(); ++i)
		{
			QTreeWidgetItem* top = _menuRoot->child(i);
			std::vector<Item> items;
			for (int j = 0; j < top->childCount(); ++j)
				items.push_back(fromTree(top->child(j)));
			config.menus.emplace_back(top->data(0, RoleValue).toString(), std::move(items));
		}
		config.toolbar.clear();
		for (int i = 0; i < _toolbarRoot->childCount() && i < 32; ++i)
			config.toolbar.push_back(fromTree(_toolbarRoot->child(i)));

		const QString folder = QDir::cleanPath(_workspace->text().trimmed());
		if (folder != QDir::cleanPath(workspace()))
		{
			if (folder.startsWith(pluginDir()))
			{
				warn(QStringLiteral("Choose a workspace outside the NppMenuScripts plugin folder so that plugin updates cannot replace your files."));
				return;
			}
			if (!initWorkspace(folder))
			{
				warn(QStringLiteral("Unable to initialize the workspace. It must be empty or contain menu.json."));
				return;
			}
			settings().set("Settings", "Workspace", folder == QDir::cleanPath(defaultWorkspace()) ? "" : folder.toStdString());
			settings().save();
			// a workspace of its own: its menu.json, not the edited one
			QDialog::accept();
			rebuild(false);
			return;
		}
		if (!saveConfig(menuJson(), config))
		{
			warn(QStringLiteral("menu.json could not be written."));
			return;
		}
		QDialog::accept();
		rebuild(false);
	}

private:
	static QString kindName(Kind kind)
	{
		switch (kind)
		{
			case Kind::Script: return QStringLiteral("Script");
			case Kind::Action: return QStringLiteral("Action");
			case Kind::Execute: return QStringLiteral("Command");
			case Kind::Html: return QStringLiteral("HTML");
			case Kind::Sub: return QStringLiteral("Submenu");
			default: return QStringLiteral("Separator");
		}
	}

	static void setItemData(QTreeWidgetItem* node, Kind kind, const QString& title, const QString& value, const QString& shortcut,
		const json& execute, const QString& icon)
	{
		node->setData(0, RoleKind, int(kind));
		node->setData(0, RoleValue, kind == Kind::Sub ? title : value);
		node->setData(0, Qt::UserRole + 20, title);
		node->setData(0, RoleShortcut, shortcut);
		node->setData(0, RoleExecute, QString::fromStdString(execute.is_object() ? execute.dump() : std::string("{}")));
		node->setData(0, RoleIcon, icon);
		node->setText(0, kind == Kind::Separator ? QStringLiteral("────────") : title);
	}

	void addTree(QTreeWidgetItem* parent, const Item& item)
	{
		auto* node = new QTreeWidgetItem(parent);
		setItemData(node, item.kind, item.title, item.value, item.shortcut, item.execute, item.icon);
		for (const Item& child : item.sub)
			addTree(node, child);
	}

	Item fromTree(QTreeWidgetItem* node) const
	{
		Item item;
		item.kind = Kind(node->data(0, RoleKind).toInt());
		item.title = node->data(0, Qt::UserRole + 20).toString();
		item.value = node->data(0, RoleValue).toString();
		item.shortcut = node->data(0, RoleShortcut).toString();
		item.icon = node->data(0, RoleIcon).toString();
		try
		{
			item.execute = json::parse(node->data(0, RoleExecute).toString().toStdString());
		}
		catch (...)
		{
			item.execute = json::object();
		}
		for (int i = 0; i < node->childCount(); ++i)
			item.sub.push_back(fromTree(node->child(i)));
		return item;
	}

	bool inToolbar(QTreeWidgetItem* node) const
	{
		while (node && node->parent())
			node = node->parent();
		return node == _toolbarRoot;
	}

	void load(QTreeWidgetItem* node)
	{
		_loaded = nullptr;
		const int root = node ? node->data(0, RoleRoot).toInt() : 1;
		const bool editable = node && root != 1 && root != 2;
		const Kind kind = editable ? Kind(node->data(0, RoleKind).toInt()) : Kind::Separator;
		const bool topMenu = root == 3;
		_kindLabel->setText(!editable ? QString() : topMenu ? QStringLiteral("Menu") : kindName(kind));
		_title->setText(editable ? node->data(0, Qt::UserRole + 20).toString() : QString());
		_shortcut->setText(editable ? node->data(0, RoleShortcut).toString() : QString());
		_value->setText(editable && kind != Kind::Sub ? node->data(0, RoleValue).toString() : QString());
		_icon->setText(editable ? node->data(0, RoleIcon).toString() : QString());
		json exec = json::object();
		if (editable && kind == Kind::Execute)
		{
			try
			{
				exec = json::parse(node->data(0, RoleExecute).toString().toStdString());
			}
			catch (...)
			{
			}
		}
		_command->setText(str(exec.value("command", json())));
		_runIn->setCurrentText(exec.contains("run_in") ? str(exec["run_in"]) : QStringLiteral("output_pane"));
		_save->setChecked(exec.value("save_before_run", false));
		const json page = exec.value("code_page", json());
		_codePage->setText(page.is_number() ? QString::number(page.get<int>()) : str(page));
		QStringList env;
		if (exec.contains("env") && exec["env"].is_object())
			for (const auto& [key, value] : exec["env"].items())
				env << QString::fromStdString(key) + QLatin1Char('=') + str(value);
		_env->setPlainText(env.join(QLatin1Char('\n')));

		const bool named = editable && kind != Kind::Separator;
		_title->setEnabled(named);
		_shortcut->setEnabled(named && !topMenu && kind != Kind::Sub && !inToolbar(node));
		_value->setEnabled(named && (kind == Kind::Script || kind == Kind::Action || kind == Kind::Html));
		for (QWidget* w : std::initializer_list<QWidget*>{ _command, _runIn, _save, _codePage, _env })
			w->setEnabled(named && kind == Kind::Execute);
		_icon->setEnabled(named && inToolbar(node));
		_newButton->setEnabled(node != nullptr && root != 1);
		_loaded = editable ? node : nullptr;
	}

	void store(QTreeWidgetItem* node)
	{
		if (!node || node != _loaded)
			return;
		const Kind kind = Kind(node->data(0, RoleKind).toInt());
		const bool topMenu = node->data(0, RoleRoot).toInt() == 3;
		if (kind == Kind::Separator)
			return;
		const QString title = _title->text();
		node->setData(0, Qt::UserRole + 20, title);
		node->setText(0, title);
		if (topMenu || kind == Kind::Sub)
		{
			node->setData(0, RoleValue, title);
			return;
		}
		node->setData(0, RoleShortcut, _shortcut->text().trimmed());
		node->setData(0, RoleValue, _value->text().trimmed());
		node->setData(0, RoleIcon, _icon->text().trimmed());
		if (kind == Kind::Execute)
		{
			json exec;
			try
			{
				exec = json::parse(node->data(0, RoleExecute).toString().toStdString());
			}
			catch (...)
			{
				exec = json::object();
			}
			if (!exec.is_object())
				exec = json::object();
			exec["command"] = _command->text().toStdString();
			exec["run_in"] = _runIn->currentText().toStdString();
			exec["save_before_run"] = _save->isChecked();
			if (!_codePage->text().trimmed().isEmpty())
			{
				bool number = false;
				const int page = _codePage->text().trimmed().toInt(&number);
				exec["code_page"] = number ? json(page) : json(_codePage->text().trimmed().toStdString());
			}
			else
				exec.erase("code_page");
			json env = json::object();
			for (const QString& line : _env->toPlainText().split(QLatin1Char('\n'), Qt::SkipEmptyParts))
			{
				const qsizetype eq = line.indexOf(QLatin1Char('='));
				if (eq > 0)
					env[line.left(eq).trimmed().toStdString()] = line.mid(eq + 1).toStdString();
			}
			if (env.empty())
				exec.erase("env");
			else
				exec["env"] = env;
			node->setData(0, RoleExecute, QString::fromStdString(exec.dump()));
		}
	}

	void addItem(Kind kind)
	{
		QTreeWidgetItem* current = _tree->currentItem();
		if (!current)
			return;
		store(current);
		const int root = current->data(0, RoleRoot).toInt();
		QTreeWidgetItem* parent;
		int index;
		if (root == 2 || root == 3 || (Kind(current->data(0, RoleKind).toInt()) == Kind::Sub && root != 1))
		{
			parent = current; // into a menu, a submenu or the toolbar
			index = current->childCount();
		}
		else if (root == 0 && current->parent())
		{
			parent = current->parent();
			index = parent->indexOfChild(current) + 1;
		}
		else
			return;
		if (parent == _toolbarRoot && kind == Kind::Sub)
			return; // no submenus in the toolbar
		auto* node = new QTreeWidgetItem;
		const QString title = kind == Kind::Separator ? QString() : QStringLiteral("New ") + kindName(kind);
		json exec = json::object();
		if (kind == Kind::Execute)
			exec = json{ { "command", "" }, { "run_in", "output_pane" } };
		setItemData(node, kind, title, kind == Kind::Action ? QStringLiteral("RUN_CURRENT_FILE") : QString(), {}, exec, {});
		parent->insertChild(index, node);
		parent->setExpanded(true);
		_tree->setCurrentItem(node);
	}

	void move(int delta)
	{
		QTreeWidgetItem* node = _tree->currentItem();
		if (!node || !node->parent() || node->data(0, RoleRoot).toInt() == 1 || node->data(0, RoleRoot).toInt() == 2)
			return;
		store(node);
		QTreeWidgetItem* parent = node->parent();
		const int index = parent->indexOfChild(node);
		const int target = index + delta;
		if (target < 0 || target >= parent->childCount())
			return;
		_loaded = nullptr;
		const bool expanded = node->isExpanded();
		parent->takeChild(index);
		parent->insertChild(target, node);
		node->setExpanded(expanded);
		_tree->setCurrentItem(node);
	}

	QTreeWidget* _tree;
	QTreeWidgetItem* _menuRoot;
	QTreeWidgetItem* _toolbarRoot;
	QTreeWidgetItem* _loaded = nullptr;
	QPushButton* _newButton;
	QFormLayout* _form;
	QLabel* _kindLabel;
	QLineEdit* _title;
	QLineEdit* _shortcut;
	QLineEdit* _value;
	QLineEdit* _command;
	QComboBox* _runIn;
	QCheckBox* _save;
	QLineEdit* _codePage;
	QPlainTextEdit* _env;
	QLineEdit* _icon;
	QLineEdit* _workspace;
	QLineEdit* _scriptFolder;
	QLineEdit* _iconFolder;
	std::vector<QCheckBox*> _hidden;
};

void configure()
{
	if (!g_ready)
		return;
	if (runner().busy())
	{
		warn(QStringLiteral("Please wait until the current script has finished."));
		return;
	}
	ConfigDialog dialog(widgetOf(host().data()._nppHandle));
	dialog.exec();
}

// ---- the plugin's own menu

void toggleOutput() { showOutput(!(g_output && g_output->isVisible())); }

void openScriptsFolder()
{
	const QString folder = scriptFolder();
	if (!QFileInfo(folder).isDir())
	{
		if (!nplx::askYesNo(kPluginName, "The scripts folder does not exist. Create it?"))
			return;
		if (!QDir().mkpath(folder))
		{
			warn(QStringLiteral("Unable to create the scripts folder."));
			return;
		}
	}
	nplx::openUrl(QUrl::fromLocalFile(folder).toString().toStdString());
}

void openMenuJson()
{
	const QString file = menuJson();
	if (!QFileInfo(file).isFile())
	{
		warn(QStringLiteral("The current menu.json file does not exist."));
		return;
	}
	const std::wstring wide = file.toStdWString();
	host().npp(NPPM_DOOPEN, 0, reinterpret_cast<LPARAM>(wide.c_str()));
}

void setWorkspaceFolder()
{
	if (runner().busy())
	{
		warn(QStringLiteral("Please wait until the current script has finished before changing the workspace folder."));
		return;
	}
	const QString folder = QFileDialog::getExistingDirectory(widgetOf(host().data()._nppHandle),
		QStringLiteral("Select NppMenuScripts workspace folder"), workspace());
	if (folder.isEmpty())
		return;
	if (QDir::cleanPath(folder).startsWith(pluginDir()))
	{
		warn(QStringLiteral("Choose a workspace outside the NppMenuScripts plugin folder so that plugin updates cannot replace your files."));
		return;
	}
	if (!initWorkspace(folder))
	{
		warn(QStringLiteral("Unable to initialize the workspace. It must be empty or contain menu.json."));
		return;
	}
	settings().set("Settings", "Workspace", folder.toStdString());
	settings().save();
	rebuild(false);
}

void about()
{
	nplx::showAbout(NPLX_PORT_INFO, "Your own menus and toolbar from menu.json: JavaScript, Python and Perl scripts with a Helper API, menu commands and external commands.\nMIT License.");
}

void setItem(int index, const char* name, PFUNCPLUGINCMD fn)
{
	nplx::setItemName(g_items[index], name);
	g_items[index]._pFunc = fn;
}

FuncItem* menuItems()
{
	static bool done = false;
	if (!done)
	{
		done = true;
		setItem(CmdConfigure, "Configure Menu...", configure);
		setItem(CmdOutput, "Output Pane", toggleOutput);
		setItem(CmdStop, "Stop Script", stopScript);
		setItem(CmdScriptsFolder, "Open Scripts Folder", openScriptsFolder);
		setItem(CmdMenuJson, "Open menu.json", openMenuJson);
		setItem(CmdRebuild, "Rebuild Menu && Toolbar", [] { rebuild(false); });
		setItem(CmdWorkspace, "Set Workspace Folder...", setWorkspaceFolder);
		setItem(CmdAbout, "About NppMenuScripts", about);
	}
	return g_items;
}

void onNotify(SCNotification* n)
{
	if (n->nmhdr.hwndFrom != host().data()._nppHandle)
		return;
	switch (n->nmhdr.code)
	{
		case NPPN_READY:
			if (host().pluginsConfigDir().empty())
				return; // no configuration folder for the workspace
			g_ready = true;
			rebuild(true);
			break;
		case NPPN_SHUTDOWN:
			if (g_runner && g_runner->busy())
				g_runner->stop(); // upstream: the running scripts are ended with NotePadLX
			break;
		default:
			break;
	}
}

LRESULT onMessage(UINT, WPARAM, LPARAM) { return TRUE; }
}

// NPLX: for the tests
NPLX_PLUGIN_EXPORT QWidget* nplxMenuScriptsOutput() { return g_output.data(); }
NPLX_PLUGIN_EXPORT bool nplxMenuScriptsBusy() { return g_runner && g_runner->busy(); }
NPLX_PLUGIN_EXPORT void nplxMenuScriptsRun(const char* path) { runScript(QString::fromUtf8(path), QStringLiteral("Test")); }

NPLX_PLUGIN_ENTRY_POINTS(kPluginName, menuItems(), CommandCount, onNotify, onMessage)
