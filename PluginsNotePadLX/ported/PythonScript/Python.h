// The embedded Python and the functions behind the Npp module. GPL v2 or later.
#pragma once
#include <functional>
#include <string>
#include <vector>

struct SCNotification;

namespace pyscr
{
class Console;

struct Setup
{
	std::string library;               // the libpython to use; empty: the newest of the system
	std::string moduleDir;             // the folder with Npp.py
	std::string version;
	std::vector<std::string> arguments;
	std::vector<std::string> folders;  // for sys.path
	bool foldersFirst = true;
};

// what a worker runs; done(true if there was no error) comes on the worker's thread
enum class Kind { File = 0, Statement = 1, ConsoleLine = 2 };

class Python
{
public:
	// GUI thread. Empty: running, else what is wrong.
	std::string start(const Setup& setup, Console* console);
	bool running() const { return _running; }
	std::string version() const;

	int runNow(Kind kind, const std::string& text);        // on this thread
	bool runLater(Kind kind, const std::string& text, std::function<void(int)> done, bool queue); // false: busy
	bool busy() const;
	void interrupt(Kind kind);                             // KeyboardInterrupt in the script or the console's statement
	void notify(int source, SCNotification* n);            // 0: NotePadLX, 1 and 2: the views
	void shutdown();

private:
	bool _running = false;
};

Python& python();
}
