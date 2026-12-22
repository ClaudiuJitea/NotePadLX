// Task List (https://github.com/Megabyteceer/npp-task-list), Copyright (C) blitowitz and Megabyteceer; based on the
// Notepad++ plugin template, Copyright (C) 2003 Don HO. GNU General Public License version 2 or later (LICENSE).
//
// NPLX: Task List 2.7 for NotePadLX (Linux), its PluginDefinition.cpp, config.cpp and TaskListDlg.cpp rewritten on the
// plugin kit and Qt: the docked list (shown at start-up, as upstream) of every keyword of the configuration in the
// current document, from the keyword to the end of its line, keyword by keyword (whole word, case sensitive), rescanned
// at most every 200 ms after a change or a tab switch; a double click selects the item in the editor. The configuration
// keeps upstream's format: <config>/NppTaskList/npp_task_list.cfg if it exists, else the npp_task_list.cfg installed with
// the plugin (config/), else "TODO:" alone.

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QListWidget>
#include <QPointer>
#include <QTimer>
#include <QVBoxLayout>

#include <dlfcn.h>

#include <string>
#include <vector>

#include "NplxPluginKit.h"
#include "PluginDockingQt.h"

namespace
{
	const char* const TITLE = "NPP Task List";
	constexpr int k_current_version = 1;
	constexpr size_t k_max_keyword_length = 255;

	// ---- config.cpp
	std::vector<std::string> g_keywords;

	enum class Load { Success, NoFile, FileFailed, DefaultFailed };

	// upstream's grammar: "name=" then one value per line, an empty line ends the values
	bool parseConfig(const QByteArray& bytes, std::vector<std::string>& keywords)
	{
		enum class Value { Invalid, Version, Keywords } current = Value::Invalid;
		bool versionConfirmed = false;
		keywords.clear();
		for (QByteArray line : bytes.split('\n'))
		{
			if (line.endsWith('\r'))
				line.chop(1);
			if (current == Value::Invalid)
			{
				if (line == "version=")
					current = Value::Version;
				else if (line == "keywords=")
					current = Value::Keywords;
				else
					return false; // not a setting name
				continue;
			}
			if (line.isEmpty())
			{
				current = Value::Invalid;
				continue;
			}
			if (current == Value::Version)
			{
				if (versionConfirmed || line.trimmed().toInt() != k_current_version)
					return false;
				versionConfirmed = true;
			}
			else if (static_cast<size_t>(line.size()) <= k_max_keyword_length)
				keywords.push_back(line.toStdString());
			else
				return false;
		}
		return versionConfirmed;
	}

	QString moduleDir()
	{
		Dl_info info{};
		if (dladdr(reinterpret_cast<void*>(&moduleDir), &info) && info.dli_fname)
			return QFileInfo(QString::fromUtf8(info.dli_fname)).absolutePath();
		return {};
	}

	QString configPath()
	{
		const QString own = QString::fromStdString(nplx::host().pluginsConfigDir()) + QStringLiteral("/NppTaskList/npp_task_list.cfg");
		return QFileInfo(own).isFile() ? own : moduleDir() + QStringLiteral("/config/npp_task_list.cfg");
	}

	Load loadConfig()
	{
		QFile f(configPath());
		if (f.open(QIODevice::ReadOnly))
		{
			// a file with a trailing empty line would end on an empty value: ignored, as upstream's reader does
			QByteArray bytes = f.readAll();
			while (bytes.endsWith('\n') || bytes.endsWith('\r'))
				bytes.chop(1);
			if (parseConfig(bytes, g_keywords))
				return Load::Success;
			parseConfig("version=\n1\n\nkeywords=\nTODO:", g_keywords);
			return Load::FileFailed;
		}
		return parseConfig("version=\n1\n\nkeywords=\nTODO:", g_keywords) ? Load::NoFile : Load::DefaultFailed;
	}

	// ---- the list (TaskListDlg.cpp)
	struct TodoItem
	{
		std::string text;
		Sci_Position start = 0, end = 0;
	};

	class TaskListPanel : public QWidget
	{
	public:
		TaskListPanel()
		{
			setObjectName(QStringLiteral("NppTaskList"));
			auto* layout = new QVBoxLayout(this);
			layout->setContentsMargins(0, 0, 0, 0);
			list = new QListWidget(this);
			list->setObjectName(QStringLiteral("tasks"));
			layout->addWidget(list);
			connect(list, &QListWidget::itemDoubleClicked, this, [this](QListWidgetItem* item) { goTo(list->row(item)); });
			connect(list, &QListWidget::itemActivated, this, [this](QListWidgetItem* item) { goTo(list->row(item)); });
		}

		void setList(std::vector<TodoItem>&& items)
		{
			std::string fingerprint;
			for (const TodoItem& i : items)
				fingerprint += std::to_string(i.start) + ':' + i.text + '\n';
			if (fingerprint == _fingerprint)
				return;
			_fingerprint = fingerprint;
			_items = std::move(items);
			list->clear();
			for (const TodoItem& i : _items)
				list->addItem(QString::fromStdString(i.text));
		}

		QListWidget* list;

	private:
		void goTo(int row)
		{
			if (row < 0 || row >= static_cast<int>(_items.size()))
				return;
			const nplx::Host& h = nplx::host();
			const TodoItem& item = _items[static_cast<size_t>(row)];
			h.sci(SCI_ENSUREVISIBLE, static_cast<WPARAM>(h.sci(SCI_LINEFROMPOSITION, static_cast<WPARAM>(item.start))));
			h.sci(SCI_SETSEL, static_cast<WPARAM>(item.end), item.start);
			static_cast<QWidget*>(h.currentView())->setFocus();
		}

		std::string _fingerprint = "\x01";
		std::vector<TodoItem> _items;
	};

	QPointer<TaskListPanel> g_panel;
	bool g_needRescan = false;

	// MyTimerProc: each keyword, whole word and case sensitive, then the rest of its line
	void scan()
	{
		if (!g_panel || !g_needRescan)
			return;
		g_needRescan = false;
		const nplx::Host& h = nplx::host();
		const Sci_Position length = h.sci(SCI_GETLENGTH);
		std::vector<TodoItem> todos;
		for (const std::string& keyword : g_keywords)
		{
			Sci_TextToFindFull search{};
			search.lpstrText = keyword.c_str();
			search.chrg.cpMin = 0;
			search.chrg.cpMax = length;
			while (search.chrg.cpMin <= length && h.sci(SCI_FINDTEXTFULL, SCFIND_MATCHCASE | SCFIND_WHOLEWORD, reinterpret_cast<LPARAM>(&search)) > -1)
			{
				TodoItem item;
				item.start = search.chrgText.cpMin;
				item.end = h.sci(SCI_GETLINEENDPOSITION, static_cast<WPARAM>(h.sci(SCI_LINEFROMPOSITION, static_cast<WPARAM>(item.start))));
				item.text = h.textRange(item.start, item.end);
				todos.push_back(std::move(item));
				search.chrg.cpMin = todos.back().end + 1;
			}
		}
		g_panel->setList(std::move(todos));
	}

	void findTasks() { g_needRescan = true; }

	QTimer* timer()
	{
		static QTimer* t = nullptr;
		if (!t)
		{
			t = new QTimer(qApp);
			t->setInterval(200);
			QObject::connect(t, &QTimer::timeout, t, scan);
		}
		return t;
	}

	constexpr int nbFunc = 3;
	FuncItem funcItem[nbFunc];

	void displayDialog()
	{
		if (!g_panel)
		{
			g_panel = new TaskListPanel;
			static DockedWidgetData data;
			data.hClient = g_panel;
			data.pszName = "Task List";
			data.dlgID = 0;
			data.uMask = DWS_DF_CONT_RIGHT;
			data.pszModuleName = "NppTaskList.so";
			nplx::host().npp(NPPM_DMMREGASDCKDLG, 0, reinterpret_cast<LPARAM>(&data));
		}
		nplx::host().npp(NPPM_DMMSHOW, 0, reinterpret_cast<LPARAM>(g_panel.data()));
		timer()->start();
		findTasks();
	}

	void reloadConfig()
	{
		const Load r = loadConfig();
		if (r == Load::DefaultFailed)
			nplx::messageBox(TITLE, "Failed to load default config, Task List will not work", false);
		else if (r == Load::FileFailed)
			nplx::messageBox(TITLE, "Failed loading config file, falling back to defaults (only 'TODO:' is supported)", false);
		findTasks();
	}

	void displayAbout()
	{
		nplx::showAbout(NPLX_PORT_INFO, "Lists every TODO: (and the other keywords of npp_task_list.cfg) of the current document; double-click an item to go to it.\nConfiguration: " + configPath().toStdString() + "\nGNU General Public License v2 or later.");
	}

	struct Init
	{
		Init()
		{
			nplx::setItemName(funcItem[0], "Show Task List");
			funcItem[0]._pFunc = displayDialog;
			nplx::setItemName(funcItem[1], "Reload Task List Configuration");
			funcItem[1]._pFunc = reloadConfig;
			nplx::setItemName(funcItem[2], "About Task List");
			funcItem[2]._pFunc = displayAbout;
		}
	} init;

	void notify(SCNotification* n)
	{
		switch (n->nmhdr.code)
		{
			case NPPN_READY:
				reloadConfig();
				displayDialog();
				break;
			case SCN_MODIFIED:
			case NPPN_BUFFERACTIVATED:
				findTasks();
				break;
			case NPPN_SHUTDOWN:
				timer()->stop();
				break;
			default:
				break;
		}
	}

	LRESULT message(UINT, WPARAM, LPARAM) { return TRUE; }
}

NPLX_PLUGIN_ENTRY_POINTS("Task List", funcItem, nbFunc, notify, message)
