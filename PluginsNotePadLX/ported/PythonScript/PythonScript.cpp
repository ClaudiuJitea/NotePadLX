// Python Script for NotePadLX: scripts in Python that work with the documents and the application, from the menu, the
// toolbar and a console. GPL v2 or later (LICENSE).
// Port of Python Script for Notepad++ 3.0.27 by Dave Brotherstone and Jocelyn Legault and the PythonScript team
// (https://github.com/bruderstein/PythonScript): the C++ side is rewritten with Qt, the Npp module is Python code
// (python/, its methods and help texts generated from upstream's sources by generate.py) with the same objects.
//
// NPLX: differences from the Windows plugin
// NPLX: - No Python comes with the plugin: it uses the newest libpython3 of the system (3.8 or later), or the one named
// NPLX:   by "SETTING/PYTHONLIB/<path>" in PythonScriptStartup.cnf. "Prefer installed Python libraries" only decides
// NPLX:   whether the folders of the scripts come first or last in sys.path.
// NPLX: - Strings are str: text that is not UTF-8 is kept with surrogateescape, bytes are taken wherever text is.
// NPLX: - console.run() uses /bin/sh. notepad.getPluginMenuHandle(), getMenuHandle() and the hwnd properties are pointers
// NPLX:   to Qt widgets; getEnableThemeTextureFunc() is False (Windows theming).
// NPLX: - exit() ends the script, not the application.
// NPLX: - Scripts of the toolbar that are not menu items are in the Scripts submenu only. New menu items get a place in the
// NPLX:   shortcut mapper after a restart.
// NPLX: - Context-Help opens the documentation that comes with the plugin in the editor.
// NPLX: - Not among the samples: ReplaceDefaultReplaceDialog, StartWithLocalPython and ConfigUpdater (Win32, Notepad++'s folders).
// NPLX: - Other plugins (PYSCR_EXECSCRIPT, PYSCR_EXECSTATEMENT): completedEvent is a function "void (*)()", called on the
// NPLX:   script's thread; there are no event handles.
#include "Config.h"
#include "Console.h"
#include "NplxPluginKit.h"
#include "NplxIcons.h"
#include "Python.h"

#include <QAction>
#include <QApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFileDialog>
#include <QFileInfo>
#include <QMenu>
#include <QPointer>

#include <algorithm>
#include <array>
#include <dlfcn.h>
#include <filesystem>
#include <fstream>
#include <utility>

using nplx::host;
using namespace pyscr;

// include/PythonScript/NppPythonScript.h: messages for NPPM_MSGTOPLUGIN
#define PYSCR_EXECSCRIPT (WM_USER + 3500)
#define PYSCR_EXECSTATEMENT (WM_USER + 3501)
#define PYSCR_SHOWCONSOLE (WM_USER + 3502)
#define PYSCRF_SYNC 0x0001
struct PythonScript_Exec
{
	int structVersion; // 1
	const wchar_t* script;
	void (*completedEvent)();
	int flags;
	BOOL deliverySuccess;
};

namespace
{
constexpr const char* kName = "Python Script";
constexpr int kMaxScripts = 60; // menu items and toolbar icons with a command of their own

enum Command { cNew, cConsole, cSep1, cStop, cSep2, cPrevious, cSep3, cFirstScript };

FuncItem g_items[kMaxScripts + 16];
int g_itemCount = 0;
std::vector<std::string> g_commands; // the scripts of the commands from cFirstScript on
size_t g_menuCommands = 0;           // that many of them are menu items, the rest are on the toolbar only
int g_configure = 0;
QPointer<QMenu> g_menu;
QPointer<QMenu> g_scripts;
std::vector<QPointer<QAction>> g_added; // menu items made after the start
std::string g_previous;
Console* g_console = nullptr;

QWidget* mainWindow() { return static_cast<QWidget*>(host().data()._nppHandle); }

std::string pluginDir()
{
	Dl_info i {};
	dladdr(reinterpret_cast<void*>(&pluginDir), &i);
	const std::string p = i.dli_fname ? i.dli_fname : "";
	return p.substr(0, p.find_last_of('/'));
}

void openFile(const std::string& path)
{
	if (!host().npp(NPPM_SWITCHTOFILE_UTF8, 0, reinterpret_cast<LPARAM>(path.c_str())))
		host().npp(NPPM_DOOPEN_UTF8, 0, reinterpret_cast<LPARAM>(path.c_str()));
}

QAction* action(int command)
{
	if (g_menu)
		for (QAction* a : g_menu->actions())
			if (a->text().section(QLatin1Char('\t'), 0, 0) == QString::fromUtf8(g_items[command]._itemName))
				return a;
	return nullptr;
}

void showBusy()
{
	if (QAction* a = action(cStop))
		a->setEnabled(python().busy());
}

// ---- Python

Console* console()
{
	if (!g_console)
	{
		g_console = new Console(mainWindow());
		g_console->visibleChanged = [](bool on) { host().setMenuCheck(g_items[cConsole], on); };
		g_console->stop = [] { python().interrupt(Kind::ConsoleLine); };
		g_console->run = [](const std::string& line) {
			const auto done = [](int more) {
				QMetaObject::invokeMethod(g_console, [more] {
					g_console->flush();
					g_console->setRunning(false);
					g_console->setPrompt(more == 1);
				}, Qt::QueuedConnection);
			};
			if (!python().runLater(Kind::ConsoleLine, line, done, false))
				done(0);
		};
	}
	return g_console;
}

bool start()
{
	if (python().running())
		return true;
	Config& c = config();
	QElapsedTimer timer;
	timer.start();
	std::error_code ec;
	std::filesystem::create_directories(c.userScripts, ec);
	Setup s;
	s.library = c.get("PYTHONLIB");
	s.moduleDir = c.pluginDir + "/python";
	s.version = NPLX_PORT_VERSION;
	for (const QString& a : QCoreApplication::arguments())
		s.arguments.push_back(a.toStdString());
	s.folders = { c.pluginDir + "/lib", c.dir + "/lib", c.machineScripts, c.userScripts };
	s.foldersFirst = !c.flag("PREFERINSTALLEDPYTHON");
	const std::string error = python().start(s, console());
	if (!error.empty())
	{
		nplx::messageBox(kName, error, true);
		return false;
	}
	for (const std::string& dir : { c.machineScripts, c.userScripts })
		if (const std::string f = dir + "/startup.py"; std::filesystem::exists(f, ec))
			python().runNow(Kind::File, f);
	console()->write("Python " + python().version() + "\nInitialisation took " + std::to_string(timer.elapsed()) + " ms\nReady.\n", false);
	return true;
}

void busyWarning()
{
	if (!config().flag("DISABLEPOPUPWARNING"))
		nplx::messageBox(kName, "Another script is currently running.  Running two scripts at the same time could produce unpredicable results, "
			"and is therefore disabled.");
}

// queue: wait for the running script; completed: on the script's thread
bool runKind(Kind kind, const std::string& what, bool synchronous, bool queue, void (*completed)() = nullptr)
{
	if (!start())
		return false;
	if (synchronous)
	{
		python().runNow(kind, what);
		return true;
	}
	const bool ok = python().runLater(kind, what, [completed](int) {
		if (completed)
			completed();
		QMetaObject::invokeMethod(mainWindow(), showBusy, Qt::QueuedConnection);
	}, queue);
	showBusy();
	if (!ok)
		busyWarning();
	return ok;
}

void runScript(const std::string& path, bool fromMenu)
{
	if (path.empty())
		return;
	const auto keys = QApplication::keyboardModifiers() & (Qt::ControlModifier | Qt::ShiftModifier | Qt::AltModifier);
	if (fromMenu && keys == Qt::ControlModifier) // Ctrl + click: edit it
	{
		openFile(path);
		return;
	}
	if (!start())
		return;
	g_previous = path;
	if (QAction* a = action(cPrevious))
	{
		const QString keep = a->text().section(QLatin1Char('\t'), 1);
		a->setText(QStringLiteral("Run Previous Script (%1)").arg(QFileInfo(QString::fromStdString(path)).completeBaseName())
			+ (keep.isEmpty() ? QString() : QLatin1Char('\t') + keep));
		nplx::setItemName(g_items[cPrevious], a->text().section(QLatin1Char('\t'), 0, 0).toUtf8().constData());
		a->setEnabled(true);
	}
	runKind(Kind::File, path, false, false);
}

// ---- the menu

void addScripts(QMenu* menu, const QString& path, bool user)
{
	const QDir dir(path);
	for (const QFileInfo& f : dir.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name | QDir::IgnoreCase))
	{
		if (f.fileName() == QLatin1String("__pycache__"))
			continue;
		QMenu* sub = nullptr;
		for (QAction* a : menu->actions())
			if (a->menu() && a->text() == f.fileName())
				sub = a->menu();
		addScripts(sub ? sub : menu->addMenu(f.fileName()), f.filePath(), user);
	}
	const QList<QAction*> before = menu->actions();
	for (const QFileInfo& f : dir.entryInfoList({ QStringLiteral("*.py") }, QDir::Files, QDir::Name | QDir::IgnoreCase))
	{
		QString name = f.completeBaseName();
		for (QAction* a : before)
			if (user && !a->menu() && a->text() == name)
			{
				name += QStringLiteral(" (User)");
				break;
			}
		menu->addAction(name.replace(QLatin1Char('&'), QStringLiteral("&&")), menu,
			[p = f.filePath().toStdString()] { runScript(p, true); });
	}
}

void refreshScripts()
{
	if (!g_scripts)
		return;
	g_scripts->clear(); // the submenus are its children
	for (QMenu* m : g_scripts->findChildren<QMenu*>(Qt::FindDirectChildrenOnly))
		m->deleteLater();
	addScripts(g_scripts, QString::fromStdString(config().machineScripts), false);
	addScripts(g_scripts, QString::fromStdString(config().userScripts), true);
}

QString scriptName(const std::string& path) { return QFileInfo(QString::fromStdString(path)).completeBaseName(); }

// the scripts of the configuration in the menu: those of the start have a command, new ones only a menu item
void refreshItems()
{
	if (!g_menu)
		return;
	for (auto& a : g_added)
		delete a;
	g_added.clear();
	const auto& wanted = config().menuItems;
	QAction* before = action(g_configure);
	for (size_t i = 0; i < g_menuCommands; ++i)
		if (QAction* a = action(cFirstScript + static_cast<int>(i)))
			a->setVisible(std::find(wanted.begin(), wanted.end(), g_commands[i]) != wanted.end());
	const auto end = g_commands.begin() + static_cast<ptrdiff_t>(g_menuCommands);
	for (const std::string& s : wanted)
		if (std::find(g_commands.begin(), end, s) == end)
		{
			auto* a = new QAction(scriptName(s), g_menu);
			QObject::connect(a, &QAction::triggered, a, [s] { runScript(s, true); });
			g_menu->insertAction(before, a);
			g_added.emplace_back(a);
		}
}

void setUpMenu()
{
	auto* plugins = reinterpret_cast<QMenu*>(host().npp(NPPM_GETMENUHANDLE, 0));
	for (QAction* a : plugins ? plugins->actions() : QList<QAction*>())
		if (a->menu() && a->text() == QString::fromUtf8(kName))
			g_menu = a->menu();
	if (!g_menu)
		return;
	g_scripts = new QMenu(QStringLiteral("Scripts"), g_menu);
	g_scripts->setObjectName(QStringLiteral("PythonScriptScripts"));
	QAction* first = action(g_menuCommands ? cFirstScript : g_configure);
	g_menu->insertMenu(first, g_scripts);
	if (g_menuCommands)
		g_menu->insertSeparator(first);
	for (size_t i = g_menuCommands; i < g_commands.size(); ++i) // only on the toolbar
		if (QAction* a = action(cFirstScript + static_cast<int>(i)))
			g_menu->removeAction(a);
	QObject::connect(g_menu, &QMenu::aboutToShow, g_menu, showBusy);
	refreshScripts();
	showBusy();
	if (QAction* a = action(cPrevious))
		a->setEnabled(false);
}

template <int I> void runCommand()
{
	if (I < static_cast<int>(g_commands.size()))
		runScript(g_commands[I], true);
}

template <int... I> constexpr auto commandTable(std::integer_sequence<int, I...>)
{
	return std::array<PFUNCPLUGINCMD, sizeof...(I)> { runCommand<I>... };
}
constexpr auto kCommands = commandTable(std::make_integer_sequence<int, kMaxScripts>());

// ---- commands

void newScript()
{
	const Config& c = config();
	std::error_code ec;
	std::filesystem::create_directories(c.userScripts, ec);
	QFileDialog d(mainWindow(), QStringLiteral("New Script"), QString::fromStdString(c.userScripts),
		QStringLiteral("Python Source Files (*.py);;All Files (*)"));
	d.setObjectName(QStringLiteral("PythonScriptNew"));
	d.setAcceptMode(QFileDialog::AcceptSave);
	d.setDefaultSuffix(QStringLiteral("py"));
	if (d.exec() != QDialog::Accepted || d.selectedFiles().isEmpty())
		return;
	const std::string path = d.selectedFiles().constFirst().toStdString();
	if (!std::filesystem::exists(path, ec))
		std::ofstream(path).flush(); // an existing script is opened as it is, not emptied
	openFile(path);
	host().npp(NPPM_SETCURRENTLANGTYPE, 0, L_PYTHON);
	refreshScripts();
}

void toggleConsole()
{
	if (g_console && g_console->shown())
		g_console->hide();
	else if (start())
		console()->show();
}

void stopScript() { python().interrupt(Kind::File); }

void runPrevious()
{
	runScript(g_previous, true);
}

void configure()
{
	if (!showConfiguration(QApplication::activeWindow()))
		return;
	refreshItems();
	if (g_console)
		g_console->setColours();
}

// the documentation at the word under the caret, if it is a member of one of the objects
void contextHelp()
{
	const LRESULT at = host().sci(SCI_GETCURRENTPOS);
	const LRESULT from = host().sci(SCI_WORDSTARTPOSITION, static_cast<WPARAM>(at), 1), to = host().sci(SCI_WORDENDPOSITION, static_cast<WPARAM>(at), 1);
	const std::string word = host().textRange(from, to);
	const std::string object = from > 1 && host().textRange(from - 1, from) == "."
		? host().textRange(host().sci(SCI_WORDSTARTPOSITION, static_cast<WPARAM>(from - 1), 1), from - 1) : word;
	std::string page = "index.rst", name;
	for (const auto& [o, file, prefix] : { std::tuple { "notepad", "notepad.rst", "notepad." }, { "console", "console.rst", "console." },
		{ "editor", "scintilla.rst", "editor." }, { "editor1", "scintilla.rst", "editor." }, { "editor2", "scintilla.rst", "editor." } })
		if (object == o)
		{
			page = file;
			name = object == word ? "" : prefix + word;
		}
	openFile(config().pluginDir + "/docs/" + page);
	if (name.empty())
		return;
	const std::string text = host().text();
	QString lower = QString::fromStdString(text);
	const auto found = lower.indexOf(QStringLiteral(":: ") + QString::fromStdString(name) + QLatin1Char('('), 0, Qt::CaseInsensitive);
	if (found < 0)
		return;
	const auto line = host().sci(SCI_LINEFROMPOSITION, static_cast<WPARAM>(lower.left(found).toUtf8().size()));
	host().sci(SCI_GOTOLINE, static_cast<WPARAM>(line));
	host().sci(SCI_SETFIRSTVISIBLELINE, static_cast<WPARAM>(host().sci(SCI_VISIBLEFROMDOCLINE, static_cast<WPARAM>(line))));
}

void about()
{
	nplx::showAbout(NPLX_PORT_INFO, python().running() ? "Python " + python().version()
		: std::string("Uses the Python library (libpython3) of the system."));
}

// ---- the plugin interface

FuncItem* items(int* count)
{
	if (g_itemCount == 0)
	{
		Config& c = config();
		c.pluginDir = pluginDir();
		c.dir = host().pluginsConfigDir() + "/PythonScript";
		c.userScripts = c.dir + "/scripts";
		c.machineScripts = c.pluginDir + "/scripts";
		c.load();
		const auto add = [](const char* name, PFUNCPLUGINCMD f) {
			FuncItem& i = g_items[g_itemCount];
			nplx::setItemName(i, name);
			i._pFunc = f;
			return g_itemCount++;
		};
		add("New Script", newScript);
		add("Show Console", toggleConsole);
		add("", nullptr);
		add("Stop Script", stopScript);
		add("", nullptr);
		add("Run Previous Script", runPrevious);
		add("", nullptr);
		const auto script = [&](const std::string& s) {
			if (static_cast<int>(g_commands.size()) >= kMaxScripts || std::find(g_commands.begin(), g_commands.end(), s) != g_commands.end())
				return;
			add(scriptName(s).toUtf8().constData(), kCommands[g_commands.size()]);
			g_commands.push_back(s);
		};
		for (const auto& s : c.menuItems)
			script(s);
		g_menuCommands = g_commands.size();
		for (const auto& t : c.toolbarItems)
			script(t.script);
		if (g_menuCommands)
			add("", nullptr);
		g_configure = add("Configuration...", configure);
		add("", nullptr);
		add("Context-Help", contextHelp);
		add("About", about);
	}
	*count = g_itemCount;
	return g_items;
}

void addToolbarIcons()
{
	static std::vector<std::string> icons; // kept: the host reads the paths
	icons.reserve(config().toolbarItems.size());
	for (const auto& t : config().toolbarItems)
	{
		const auto it = std::find(g_commands.begin(), g_commands.end(), t.script);
		if (it == g_commands.end())
			continue;
		const int cmdID = g_items[cFirstScript + (it - g_commands.begin())]._cmdID;
		if (t.icon.empty())
		{
			nplx::addToolbarIcon(cmdID, QStringLiteral("script"));
			continue;
		}
		icons.push_back(t.icon);
		toolbarIconsWithDarkMode icon {};
		icon.hToolbarBmp = icon.hToolbarIcon = icon.hToolbarIconDarkMode = icons.back().c_str();
		host().npp(NPPM_ADDTOOLBARICON_FORDARKMODE, static_cast<WPARAM>(cmdID), reinterpret_cast<LPARAM>(&icon));
	}
}

void notified(SCNotification* n)
{
	const void* from = n->nmhdr.hwndFrom;
	if (from && (from == host().data()._scintillaMainHandle || from == host().data()._scintillaSecondHandle))
	{
		python().notify(from == host().data()._scintillaMainHandle ? 1 : 2, n);
		return;
	}
	const unsigned code = n->nmhdr.code;
	if (code < NPPN_FIRST)
		return; // another view
	switch (code)
	{
		case NPPN_READY:
			setUpMenu();
			if (config().get("STARTUP") == "ATSTARTUP")
				start();
			break;
		case NPPN_TBMODIFICATION:
			addToolbarIcons();
			break;
		case NPPN_FILESAVED:
		{
			const std::string f = host().pathOfBuffer(n->nmhdr.idFrom);
			if (f.starts_with(config().userScripts + "/") || f.starts_with(config().machineScripts + "/"))
				refreshScripts();
			break;
		}
		case NPPN_WORDSTYLESUPDATED:
		case NPPN_DARKMODECHANGED:
			if (g_console)
				nplx::post([] { g_console->setColours(); });
			break;
		default: break;
	}
	python().notify(0, n);
	if (code == NPPN_SHUTDOWN)
		python().shutdown();
}

LRESULT message(UINT m, WPARAM, LPARAM l)
{
	if (m != NPPM_MSGTOPLUGIN || !l)
		return TRUE;
	const auto* info = reinterpret_cast<const CommunicationInfo*>(l);
	switch (info->internalMsg)
	{
		case PYSCR_EXECSCRIPT:
		case PYSCR_EXECSTATEMENT:
		{
			auto* e = static_cast<PythonScript_Exec*>(info->info);
			if (!e || e->structVersion != 1 || !e->script)
				return FALSE;
			e->deliverySuccess = runKind(info->internalMsg == PYSCR_EXECSCRIPT ? Kind::File : Kind::Statement, nplx::narrow(e->script),
				e->flags & PYSCRF_SYNC, true, e->completedEvent);
			return TRUE;
		}
		case PYSCR_SHOWCONSOLE:
			if (start())
				console()->show();
			return TRUE;
		default: return FALSE;
	}
}
}

NPLX_PLUGIN_EXPORT int getAbiVersion() { return NPLX_PLUGIN_ABI_VERSION; }
NPLX_PLUGIN_EXPORT void setInfo(NppData data) { nplx::host().setInfo(data); }
NPLX_PLUGIN_EXPORT const char* getName() { return kName; }
NPLX_PLUGIN_EXPORT FuncItem* getFuncsArray(int* n) { return items(n); }
NPLX_PLUGIN_EXPORT void beNotified(SCNotification* n) { notified(n); }
NPLX_PLUGIN_EXPORT LRESULT messageProc(UINT m, WPARAM w, LPARAM l) { return message(m, w, l); }
