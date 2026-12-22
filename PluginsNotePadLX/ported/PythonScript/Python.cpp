// The embedded Python and the functions behind the Npp module. GPL v2 or later.
//
// Upstream links python3xx.dll and boost::python. Here libpython is found and loaded when the first script runs, so that
// the plugin has no fixed Python version; only six functions of its stable ABI are used. The Npp module is Python code
// (python/Npp.py) that reaches the editor through the functions of kTable below, called with ctypes. ctypes releases
// the GIL during a call and takes it for a call back, so a script waiting for the GUI thread never blocks it.
#include "Python.h"

#include "Console.h"
#include "NplxPluginKit.h"
#include "Regex.h"

#include <QAction>
#include <QApplication>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QElapsedTimer>
#include <QLabel>
#include <QLibrary>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPointer>
#include <QPushButton>
#include <QRegularExpression>
#include <QThread>
#include <QVBoxLayout>

#include <atomic>
#include <condition_variable>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <dlfcn.h>
#include <map>
#include <mutex>
#include <thread>

using nplx::host;

namespace pyscr
{
namespace
{
// ---- libpython

struct Api
{
	void (*InitializeEx)(int) = nullptr;
	int (*SimpleString)(const char*) = nullptr;
	void* (*SaveThread)() = nullptr;
	int (*GilEnsure)() = nullptr;
	const char* (*GetVersion)() = nullptr;
} g_api;

std::vector<std::string> libraries() // the newest Python first
{
	std::vector<std::pair<int, std::string>> found;
	const QRegularExpression name(QStringLiteral("^libpython3\\.(\\d+)\\.so(\\.1\\.0)?$"));
	QStringList dirs { QStringLiteral("/usr/lib/x86_64-linux-gnu"), QStringLiteral("/usr/lib/aarch64-linux-gnu"), QStringLiteral("/usr/lib64"),
		QStringLiteral("/usr/lib"), QStringLiteral("/usr/local/lib"), QStringLiteral("/usr/local/lib64") };
	for (const QString& d : dirs)
		for (const QString& f : QDir(d).entryList({ QStringLiteral("libpython3.*.so*") }, QDir::Files))
			if (const auto m = name.match(f); m.hasMatch() && m.captured(1).toInt() >= 8)
				found.emplace_back(m.captured(1).toInt(), (d + QLatin1Char('/') + f).toStdString());
	std::stable_sort(found.begin(), found.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
	std::vector<std::string> r;
	for (auto& f : found)
		r.push_back(std::move(f.second));
	return r;
}

bool load(const std::string& path, std::string& error)
{
	void* lib = dlopen(path.c_str(), RTLD_NOW | RTLD_GLOBAL); // global: Python's own modules look for its symbols
	if (!lib)
	{
		error = dlerror();
		return false;
	}
	const auto get = [&](auto& f, const char* name) {
		f = reinterpret_cast<std::remove_reference_t<decltype(f)>>(dlsym(lib, name));
		if (!f)
			error = path + ": no " + name;
		return f != nullptr;
	};
	return get(g_api.InitializeEx, "Py_InitializeEx") && get(g_api.SimpleString, "PyRun_SimpleString")
		&& get(g_api.SaveThread, "PyEval_SaveThread") && get(g_api.GilEnsure, "PyGILState_Ensure") && get(g_api.GetVersion, "Py_GetVersion");
}

std::string quoted(const std::string& s) // a Python string
{
	std::string r = "b'";
	char hex[8];
	for (unsigned char c : s)
	{
		std::snprintf(hex, sizeof hex, "\\x%02x", c);
		r += hex;
	}
	return r + "'.decode('utf-8','surrogateescape')";
}

std::string quoted(const std::vector<std::string>& list)
{
	std::string r = "[";
	for (const std::string& s : list)
		r += quoted(s) + ",";
	return r + "]";
}

// ---- the GUI thread

Console* g_console = nullptr;
std::atomic<bool> g_closing { false };
std::atomic<int> g_wanted[4096]; // by notification code: how many callbacks
std::map<void*, QPointer<QWidget>> g_views; // GUI thread: the Scintilla views that scripts may use

int (*g_run)(int, const char*) = nullptr;
void (*g_notify)(int, void*) = nullptr;

QWidget* mainWindow() { return static_cast<QWidget*>(host().data()._nppHandle); }

template <class F>
auto onGui(F f) -> decltype(f())
{
	using R = decltype(f());
	const auto run = [&]() -> R {
		if (g_console)
			g_console->flush(); // what was printed before
		return f();
	};
	if (QThread::currentThread() == qApp->thread())
		return run();
	if (g_closing)
	{
		if constexpr (std::is_void_v<R>)
			return;
		else
			return R {};
	}
	if constexpr (std::is_void_v<R>)
		QMetaObject::invokeMethod(mainWindow(), run, Qt::BlockingQueuedConnection);
	else
	{
		R r {};
		QMetaObject::invokeMethod(mainWindow(), [&] { r = run(); }, Qt::BlockingQueuedConnection);
		return r;
	}
}

NppHandle viewOf(size_t view)
{
	switch (view)
	{
		case 0: return host().currentView();
		case 1: return host().data()._scintillaMainHandle;
		case 2: return host().data()._scintillaSecondHandle;
		case 3: return nullptr;
		default: break;
	}
	auto* p = reinterpret_cast<void*>(view);
	if (p == host().data()._scintillaMainHandle || p == host().data()._scintillaSecondHandle)
		return p;
	const auto it = g_views.find(p);
	return it != g_views.end() && it->second ? p : nullptr;
}

// ---- the functions for the Npp module, in the order of _npp_bridge.py

ptrdiff_t bSend(size_t view, int message, size_t w, ptrdiff_t l)
{
	return onGui([&]() -> ptrdiff_t {
		NppHandle v = viewOf(view);
		return v ? host().sciOn(v, static_cast<UINT>(message), w, l) : 0;
	});
}

ptrdiff_t bNpp(int message, size_t w, ptrdiff_t l)
{
	return onGui([&]() -> ptrdiff_t {
		const LRESULT r = host().npp(static_cast<UINT>(message), w, l);
		if (message == NPPM_CREATESCINTILLAHANDLE && r)
			g_views[reinterpret_cast<void*>(r)] = reinterpret_cast<QWidget*>(r);
		return r;
	});
}

void bWant(int code, int step)
{
	if (code >= 0 && code < 4096)
		g_wanted[code] += step;
}

ptrdiff_t bConsole(int what, const char* text, size_t length)
{
	if (g_closing || !g_console)
		return 0;
	if (what <= 1)
	{
		g_console->write(std::string_view(text, length), what == 1);
		return 0;
	}
	return onGui([&]() -> ptrdiff_t {
		switch (what)
		{
			case 2: g_console->clear(); break;
			case 3: g_console->show(); break;
			case 4: g_console->hide(); break;
			case 5:
			{
				void* v = g_console->view();
				g_views[v] = static_cast<QWidget*>(v);
				return reinterpret_cast<ptrdiff_t>(v);
			}
			default: break;
		}
		return 0;
	});
}

int messageBox(const QString& text, const QString& title, int flags)
{
	QMessageBox box(QApplication::activeWindow() ? QApplication::activeWindow() : mainWindow());
	box.setObjectName(QStringLiteral("PythonScriptMessageBox"));
	box.setWindowTitle(title);
	box.setTextFormat(Qt::PlainText);
	box.setText(text);
	switch (flags & 0xf0)
	{
		case 0x10: box.setIcon(QMessageBox::Critical); break;
		case 0x20: box.setIcon(QMessageBox::Question); break;
		case 0x30: box.setIcon(QMessageBox::Warning); break;
		case 0x40: box.setIcon(QMessageBox::Information); break;
		default: break;
	}
	std::vector<std::pair<QAbstractButton*, int>> buttons;
	const auto add = [&](QMessageBox::StandardButton b, int id) { buttons.emplace_back(box.addButton(b), id); };
	switch (flags & 0xf)
	{
		case 1: add(QMessageBox::Ok, 1); add(QMessageBox::Cancel, 2); break;
		case 2: add(QMessageBox::Abort, 3); add(QMessageBox::Retry, 4); add(QMessageBox::Ignore, 5); break;
		case 3: add(QMessageBox::Yes, 6); add(QMessageBox::No, 7); add(QMessageBox::Cancel, 2); break;
		case 4: add(QMessageBox::Yes, 6); add(QMessageBox::No, 7); break;
		case 5: add(QMessageBox::Retry, 4); add(QMessageBox::Cancel, 2); break;
		case 6:
			add(QMessageBox::Cancel, 2);
			buttons.emplace_back(box.addButton(QStringLiteral("Try Again"), QMessageBox::AcceptRole), 10);
			buttons.emplace_back(box.addButton(QStringLiteral("Continue"), QMessageBox::AcceptRole), 11);
			break;
		default: add(QMessageBox::Ok, 1); break;
	}
	const size_t def = static_cast<size_t>(flags >> 8 & 0xf);
	box.setDefaultButton(qobject_cast<QPushButton*>(buttons[std::min(def, buttons.size() - 1)].first));
	box.exec();
	for (const auto& [b, id] : buttons)
		if (b == box.clickedButton())
			return id;
	return 2;
}

int bMessageBox(const char* text, const char* title, int flags)
{
	return onGui([&] { return messageBox(QString::fromUtf8(text), QString::fromUtf8(title), flags); });
}

char* bPrompt(const char* prompt, const char* title, const char* text)
{
	return onGui([&]() -> char* {
		QDialog d(QApplication::activeWindow() ? QApplication::activeWindow() : mainWindow());
		d.setObjectName(QStringLiteral("PythonScriptPrompt"));
		d.setWindowTitle(QString::fromUtf8(title));
		auto* layout = new QVBoxLayout(&d);
		auto* label = new QLabel(QString::fromUtf8(prompt), &d);
		label->setTextFormat(Qt::PlainText);
		label->setWordWrap(true);
		auto* edit = new QPlainTextEdit(QString::fromUtf8(text), &d);
		edit->setObjectName(QStringLiteral("text"));
		edit->setTabChangesFocus(true);
		edit->selectAll();
		auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &d);
		layout->addWidget(label);
		layout->addWidget(edit, 1);
		layout->addWidget(buttons);
		QObject::connect(buttons, &QDialogButtonBox::accepted, &d, &QDialog::accept);
		QObject::connect(buttons, &QDialogButtonBox::rejected, &d, &QDialog::reject);
		d.resize(420, 180);
		edit->setFocus();
		return d.exec() == QDialog::Accepted ? strdup(edit->toPlainText().toUtf8().constData()) : nullptr;
	});
}

void bFree(void* p) { std::free(p); }

QString plain(QString name) // of a menu item: no mnemonic, no shortcut
{
	name = name.section(QLatin1Char('\t'), 0, 0);
	const int i = static_cast<int>(name.indexOf(QLatin1Char('&')));
	if (i >= 0 && i < name.size() - 1 && name[i + 1] != QLatin1Char('&'))
		name.remove(i, 1);
	return name;
}

QAction* findItem(const QList<QAction*>& actions, const QString& parent, const QString& menu, const QString& option)
{
	const bool here = menu.isNull() || parent.compare(menu, Qt::CaseInsensitive) == 0;
	if (here)
		for (QAction* a : actions)
			if (!a->menu() && !a->isSeparator() && plain(a->text()).compare(option, Qt::CaseInsensitive) == 0)
				return a;
	for (QAction* a : actions)
		if (a->menu())
			if (QAction* r = findItem(a->menu()->actions(), plain(a->text()), menu, option))
				return r;
	return nullptr;
}

int bRunMenu(const char* menuName, const char* option)
{
	return onGui([&]() -> int {
		QAction* found = nullptr;
		const QString item = QString::fromUtf8(option);
		if (menuName[0] == '\1') // a plugin
		{
			auto* plugins = reinterpret_cast<QMenu*>(host().npp(NPPM_GETMENUHANDLE, 0));
			for (QAction* a : plugins ? plugins->actions() : QList<QAction*>())
				if (a->menu() && plain(a->text()).compare(QString::fromUtf8(menuName + 1), Qt::CaseInsensitive) == 0)
				{
					found = findItem(a->menu()->actions(), {}, {}, item);
					break;
				}
		}
		else if (auto* bar = reinterpret_cast<QMenuBar*>(host().npp(NPPM_GETMENUHANDLE, 1)))
			found = findItem(bar->actions(), QStringLiteral(""), QString::fromUtf8(menuName), item);
		if (!found || !found->isEnabled())
			return 0;
		found->trigger();
		return 1;
	});
}

void bReplaceAll(size_t view, int count, ptrdiff_t* spans, const char* text, ptrdiff_t* lengths)
{
	onGui([&] {
		NppHandle v = viewOf(view);
		if (!v)
			return;
		const auto sci = [v](UINT m, WPARAM w = 0, LPARAM l = 0) { return host().sciOn(v, m, w, l); };
		for (int i = 0; i < count; ++i)
			text += lengths[i];
		sci(SCI_BEGINUNDOACTION);
		for (int i = count - 1; i >= 0; --i)
		{
			text -= lengths[i];
			sci(SCI_SETTARGETRANGE, static_cast<WPARAM>(spans[2 * i]), spans[2 * i + 1]);
			sci(SCI_REPLACETARGET, static_cast<WPARAM>(lengths[i]), reinterpret_cast<LPARAM>(text));
		}
		sci(SCI_ENDUNDOACTION);
	});
}

ptrdiff_t bMisc(int what, ptrdiff_t a, ptrdiff_t b)
{
	return onGui([&]() -> ptrdiff_t {
		switch (what)
		{
			case 0: return reinterpret_cast<ptrdiff_t>(a == 3 ? host().data()._nppHandle : viewOf(static_cast<size_t>(a)));
			case 1:
			{
				const auto shown = [](NppHandle v) { return static_cast<QWidget*>(v)->isVisibleTo(mainWindow()); };
				return !shown(host().data()._scintillaMainHandle) || !shown(host().data()._scintillaSecondHandle);
			}
			case 2: QApplication::alert(mainWindow(), static_cast<int>(a * b * 2)); return 0;
			case 3:
				if (NppHandle v = viewOf(static_cast<size_t>(a)))
					static_cast<QWidget*>(v)->setUpdatesEnabled(b != 0);
				return 0;
			default: return 0;
		}
	});
}

void bSetCalls(void* run, void* notify)
{
	g_run = reinterpret_cast<decltype(g_run)>(run);
	g_notify = reinterpret_cast<decltype(g_notify)>(notify);
}

void* const kTable[] = {
	reinterpret_cast<void*>(bSend), reinterpret_cast<void*>(bNpp), reinterpret_cast<void*>(bWant), reinterpret_cast<void*>(bConsole),
	reinterpret_cast<void*>(bMessageBox), reinterpret_cast<void*>(bPrompt), reinterpret_cast<void*>(bFree), reinterpret_cast<void*>(bRunMenu),
	reinterpret_cast<void*>(bReplaceAll), reinterpret_cast<void*>(regex::open), reinterpret_cast<void*>(regex::next),
	reinterpret_cast<void*>(regex::expand), reinterpret_cast<void*>(regex::group), reinterpret_cast<void*>(regex::close),
	reinterpret_cast<void*>(bMisc), reinterpret_cast<void*>(bSetCalls),
};

// ---- the threads of the scripts and of the console's statements

class Worker
{
public:
	struct Job
	{
		Kind kind;
		std::string text;
		std::function<void(int)> done;
	};
	bool add(Job job, bool queue)
	{
		std::lock_guard lock(_mutex);
		if (_busy && !queue)
			return false;
		if (!_started)
		{
			_started = true;
			std::thread([this] { run(); }).detach(); // ends with the process: a script may be in a call that can't be stopped
		}
		_busy = true;
		_jobs.push_back(std::move(job));
		_wake.notify_one();
		return true;
	}
	bool busy() const { return _busy; }

private:
	void run()
	{
		g_api.GilEnsure();
		g_api.SaveThread(); // this thread keeps its Python state (threading.local, current_thread)
		for (;;)
		{
			Job job;
			{
				std::unique_lock lock(_mutex);
				_wake.wait(lock, [this] { return !_jobs.empty(); });
				job = std::move(_jobs.front());
				_jobs.pop_front();
			}
			const int r = g_closing ? 0 : g_run(static_cast<int>(job.kind), job.text.c_str());
			{
				std::lock_guard lock(_mutex);
				_busy = !_jobs.empty();
			}
			if (job.done && !g_closing)
				job.done(r);
		}
	}

	std::mutex _mutex;
	std::condition_variable _wake;
	std::deque<Job> _jobs;
	std::atomic<bool> _busy { false };
	bool _started = false;
};

Worker& worker(Kind kind) // never destroyed: their threads may outlive main()
{
	static auto* scripts = new Worker;
	static auto* statements = new Worker;
	return kind == Kind::ConsoleLine ? *statements : *scripts;
}
}

Python& python()
{
	static Python p;
	return p;
}

std::string Python::start(const Setup& setup, Console* console)
{
	if (_running)
		return {};
	g_console = console;
	std::string error;
	if (!g_api.GetVersion)
	{
		const std::vector<std::string> candidates = setup.library.empty() ? libraries() : std::vector { setup.library };
		for (const std::string& path : candidates)
			if (load(path, error))
				break;
		if (!g_api.GetVersion)
			return candidates.empty() ? "The Python library (libpython3) is not installed. Install it with the package manager, for example: "
				"sudo apt install libpython3-dev" : "The Python library could not be loaded.\n" + error;
	}
	g_api.InitializeEx(0); // no signal handlers
	char table[32];
	std::snprintf(table, sizeof table, "%p", static_cast<const void*>(kTable));
	const std::string code = "import sys\nsys.path.insert(0, " + quoted(setup.moduleDir) + ")\nsys.dont_write_bytecode = True\nimport _npp_run\n"
		"sys.dont_write_bytecode = False\n_npp_run.start(" + table + ", " + quoted(setup.version) + ", " + quoted(setup.arguments) + ", "
		+ quoted(setup.folders) + ", " + (setup.foldersFirst ? "True" : "False") + ")\n";
	const bool ok = g_api.SimpleString(code.c_str()) == 0 && g_run;
	g_api.SaveThread();
	if (!ok)
		return "Python " + version() + " could not load the Npp module (its message is on the standard error of NotePadLX).";
	_running = true;
	return {};
}

std::string Python::version() const { return g_api.GetVersion ? g_api.GetVersion() : ""; }

int Python::runNow(Kind kind, const std::string& text) { return _running ? g_run(static_cast<int>(kind), text.c_str()) : 0; }

bool Python::runLater(Kind kind, const std::string& text, std::function<void(int)> done, bool queue)
{
	return _running && worker(kind).add({ kind, text, std::move(done) }, queue);
}

bool Python::busy() const { return _running && worker(Kind::File).busy(); }

void Python::interrupt(Kind kind)
{
	if (_running)
		g_run(3, kind == Kind::ConsoleLine ? "1" : "0");
}

void Python::notify(int source, SCNotification* n)
{
	const unsigned code = n->nmhdr.code;
	if (_running && !g_closing && code < 4096 && g_wanted[code] > 0)
		g_notify(source, n);
}

void Python::shutdown()
{
	if (!_running || g_closing)
		return;
	g_run(4, "");
	QElapsedTimer t;
	t.start();
	bool asked = false;
	while ((worker(Kind::File).busy() || worker(Kind::ConsoleLine).busy()) && t.elapsed() < 2000)
	{
		if (!asked && (asked = true))
		{
			interrupt(Kind::File);
			interrupt(Kind::ConsoleLine);
		}
		QCoreApplication::sendPostedEvents(mainWindow(), QEvent::MetaCall); // what the scripts wait for
		QThread::msleep(5);
	}
	g_closing = true;
	QCoreApplication::sendPostedEvents(mainWindow(), QEvent::MetaCall);
}
}
