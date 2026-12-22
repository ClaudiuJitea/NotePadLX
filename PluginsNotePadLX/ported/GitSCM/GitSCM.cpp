// GitSCM (https://github.com/vinsworldcom/nppGitSCM), by Michael J. Vincent. GPL-2.0 (LICENSE).
//
// NPLX: upstream PluginDefinition.cpp, GitPanelDlg.cpp and SettingsDlg.cpp, ported to NotePadLX (Linux) on the plugin
// kit with Qt widgets. What differs, for Linux:
//   * The commands upstream runs in a console window ("cmd /c git ... & pause": Status, Commit, Diff, Log, Blame,
//     Pull, Push) run in a terminal emulator, which waits for Enter. The terminal is the "Git Prompt" setting, or the
//     first one found ($TERMINAL, x-terminal-emulator, gnome-terminal, konsole, ...).
//   * Add, Unstage and Restore run git directly and show git's message if it fails; Restore asks first, as it throws
//     the changes away.
//   * TortoiseGit does not exist on Linux, so "Use TortoiseGit" is left out, and Branch/Checkout (TortoiseGit only
//     upstream) picks a branch in a list and checks it out (a new name creates it).
//   * The panel reads "git status --porcelain -z", so names with spaces or renames are listed right.
//   * The Explorer menu ("Standard Menu") of the panel's context menu is left out.

#include <QApplication>
#include <QCheckBox>
#include <QDesktopServices>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QIcon>
#include <QInputDialog>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QPointer>
#include <QProcess>
#include <QPushButton>
#include <QStandardPaths>
#include <QTimer>
#include <QToolBar>
#include <QTreeWidget>
#include <QUrl>
#include <QVBoxLayout>

#include <dlfcn.h>
#include <string>
#include <vector>

#include "NplxPluginKit.h"
#include "NplxIcons.h"

#include <QHash>
#include "PluginDockingQt.h"

namespace
{
	const char sectionName[] = "Git";
	const char VER_STRING[] = "1.4.10.1";
	constexpr int nbFunc = 20;
	constexpr int DOCKABLE_INDEX = 4;
	FuncItem funcItem[nbFunc];

	std::string g_GitPath, g_GitPrompt;
	bool g_NppReady = false, g_useNppColors = false, g_RaisePanel = false, g_RefScnFocus = false;
	bool g_DiffWordDiff = false, g_gitGuiBlame = false, g_Debug = false;
	int g_LVDelay = 0;

	nplx::Settings& settings()
	{
		static nplx::Settings s("GitSCM");
		return s;
	}

	std::string pluginDir()
	{
		Dl_info info{};
		if (!::dladdr(reinterpret_cast<void*>(&pluginDir), &info) || !info.dli_fname)
			return {};
		std::string p = info.dli_fname;
		return p.substr(0, p.find_last_of('/'));
	}

	QIcon icon(const char* name)
	{
		static const QHash<QLatin1String, QString> names = { { QLatin1String("gitgui"), QStringLiteral("git") }, { QLatin1String("gitk"), QStringLiteral("branch") },
			{ QLatin1String("prompt"), QStringLiteral("terminal") }, { QLatin1String("pull"), QStringLiteral("download") }, { QLatin1String("push"), QStringLiteral("upload") },
			{ QLatin1String("status"), QStringLiteral("list") }, { QLatin1String("commit"), QStringLiteral("check") }, { QLatin1String("add"), QStringLiteral("plus") },
			{ QLatin1String("unstage"), QStringLiteral("minus") }, { QLatin1String("restore"), QStringLiteral("undo") }, { QLatin1String("blame"), QStringLiteral("alert") },
			{ QLatin1String("settings"), QStringLiteral("gear") } }; // diff, log: their own names
		return nplx::icon(names.value(QLatin1String(name), QLatin1String(name)));
	}
	QWidget* nppWindow() { return static_cast<QWidget*>(nplx::host().data()._nppHandle); }

	QString gitExe()
	{
		return g_GitPath.empty() ? QStringLiteral("git") : QDir(QString::fromStdString(g_GitPath)).filePath(QStringLiteral("git"));
	}
	QString gitTool(const char* tool) // git-gui, gitk: next to git when a path is set
	{
		return g_GitPath.empty() ? QString::fromLatin1(tool) : QDir(QString::fromStdString(g_GitPath)).filePath(QString::fromLatin1(tool));
	}

	QString getCurrentFile() { return QString::fromStdString(nplx::host().currentPath()); }
	QString getCurrentFileDirectory()
	{
		const QFileInfo fi(getCurrentFile());
		return fi.isAbsolute() ? fi.absolutePath() : QString();
	}

	const char noDirectory[] = "Current directory is empty.\n  Is this a \"new 1\" file or have you saved it?\n"
	                           "  Is the file in a current git repo directory?";

	// ---- the terminal (upstream: a console window)
	QString findTerminal()
	{
		if (!g_GitPrompt.empty())
			return QString::fromStdString(g_GitPrompt);
		if (const QString t = qEnvironmentVariable("TERMINAL"); !t.isEmpty() && !QStandardPaths::findExecutable(t).isEmpty())
			return t;
		for (const char* t : { "x-terminal-emulator", "gnome-terminal", "ptyxis", "kgx", "konsole", "xfce4-terminal", "mate-terminal",
				"lxterminal", "tilix", "terminator", "alacritty", "kitty", "foot", "wezterm", "urxvt", "xterm" })
			if (!QStandardPaths::findExecutable(QString::fromLatin1(t)).isEmpty())
				return QString::fromLatin1(t);
		return {};
	}

	// the arguments that make <terminal> run a command
	QStringList terminalExec(const QString& terminal)
	{
		const QString name = QFileInfo(QProcess::splitCommand(terminal).value(0)).fileName();
		if (name == QLatin1String("gnome-terminal") || name == QLatin1String("ptyxis") || name == QLatin1String("kgx"))
			return { QStringLiteral("--") };
		if (name == QLatin1String("xfce4-terminal") || name == QLatin1String("mate-terminal") || name == QLatin1String("terminator"))
			return { QStringLiteral("-x") };
		if (name == QLatin1String("kitty") || name == QLatin1String("foot"))
			return {};
		if (name == QLatin1String("wezterm"))
			return { QStringLiteral("start"), QStringLiteral("--") };
		return { QStringLiteral("-e") };
	}

	bool startTerminal(const QStringList& command, const QString& dir)
	{
		const QString terminal = findTerminal();
		QStringList args = QProcess::splitCommand(terminal);
		if (args.isEmpty())
		{
			nplx::messageBox("Failed", "Could not find a terminal emulator.\n\nSet one as \"Git Prompt\" in the Git SCM settings.", true);
			return false;
		}
		const QString program = args.takeFirst();
		if (!command.isEmpty())
			args << terminalExec(terminal) << command;
		if (g_Debug)
			qDebug("GitSCM: %s %s", qUtf8Printable(program), qUtf8Printable(args.join(' ')));
		if (!QProcess::startDetached(program, args, dir))
		{
			nplx::messageBox("Failed", "Could not launch " + program.toStdString() + ".", true);
			return false;
		}
		return true;
	}

	void updatePanel();
	void updatePanelLoc();

	// upstream ExecGitCommand: git <args> [files], in the current file's folder
	//   pause: in a terminal that waits for Enter; gui: a GUI tool, detached; else: run here, an error is shown
	enum class Run { Terminal, Gui, Here };
	void ExecGitCommand(const QString& program, const QStringList& args, const std::vector<QString>& files, bool ignoreFiles, Run how)
	{
		const QString dir = getCurrentFileDirectory();
		if (dir.isEmpty() && how != Run::Gui)
		{
			nplx::messageBox("Failed", std::string("Could not launch Git.\n\n") + noDirectory, true);
			return;
		}
		QStringList all = args;
		if (!ignoreFiles)
			for (const QString& f : files)
				all << f;
		if (how == Run::Terminal)
		{
			QStringList cmd = { QStringLiteral("sh"), QStringLiteral("-c"),
				QStringLiteral("\"$@\"; printf '\\n%s' 'Press Enter to close this window...'; read _"), QStringLiteral("sh"), program };
			startTerminal(cmd << all, dir);
		}
		else if (how == Run::Gui)
		{
			if (!QProcess::startDetached(program, all, dir))
				nplx::messageBox("Failed", "Could not launch " + program.toStdString() + ".\n\nIs it installed?", true);
		}
		else
		{
			QProcess p;
			p.setWorkingDirectory(dir);
			p.start(program, all);
			if (!p.waitForFinished(30000) || p.exitStatus() != QProcess::NormalExit || p.exitCode() != 0)
			{
				const QString err = QString::fromUtf8(p.readAllStandardError()).trimmed();
				nplx::messageBox("Failed", "git " + all.join(' ').toStdString() + "\n\n"
					+ (err.isEmpty() ? p.errorString().toStdString() : err.toStdString()), true);
			}
		}
		updatePanel();
	}

	void ExecGit(const QStringList& args, const std::vector<QString>& files, bool ignoreFiles, Run how)
	{
		ExecGitCommand(gitExe(), args, files, ignoreFiles, how);
	}

	// runs git in dir and returns its output (upstream DemoDlg::execCommand)
	bool execCommand(const QString& dir, const QStringList& args, QByteArray& out)
	{
		out.clear();
		if (dir.isEmpty())
			return false;
		QProcess p;
		p.setWorkingDirectory(dir);
		p.start(gitExe(), args);
		if (!p.waitForFinished(10000))
		{
			out = p.errorString().toUtf8();
			return false;
		}
		if (p.exitCode() != 0)
		{
			out = p.readAllStandardError();
			return false;
		}
		out = p.readAllStandardOutput();
		return true;
	}

	std::vector<QString> current(const std::vector<QString>& files)
	{
		return files.empty() ? std::vector<QString>{ getCurrentFile() } : files;
	}

	// ---- the commands
	void gitGuiFiles(const std::vector<QString>& files = {}) { ExecGitCommand(gitTool("git-gui"), {}, files, true, Run::Gui); }
	void giTkFiles(const std::vector<QString>& files = {}) { ExecGitCommand(gitTool("gitk"), { QStringLiteral("--all") }, files, true, Run::Gui); }
	void statusAllFiles(const std::vector<QString>& files = {}) { ExecGit({ QStringLiteral("status") }, files, true, Run::Terminal); }
	void commitAllFiles(const std::vector<QString>& files = {}) { ExecGit({ QStringLiteral("commit") }, files, true, Run::Terminal); }
	void addFileFiles(const std::vector<QString>& files = {}) { ExecGit({ QStringLiteral("add"), QStringLiteral("--") }, current(files), false, Run::Here); }
	void unstageFileFiles(const std::vector<QString>& files = {}) { ExecGit({ QStringLiteral("reset"), QStringLiteral("HEAD"), QStringLiteral("--") }, current(files), false, Run::Here); }
	void diffFileFiles(const std::vector<QString>& files = {})
	{
		QStringList args = { QStringLiteral("diff") };
		if (g_DiffWordDiff)
			args << QStringLiteral("--word-diff");
		ExecGit(args << QStringLiteral("--"), current(files), false, Run::Terminal);
	}
	void restoreFileFiles(const std::vector<QString>& files = {})
	{
		const std::vector<QString> f = current(files);
		QStringList names;
		for (const QString& n : f)
			names << QFileInfo(n).fileName();
		if (!nplx::askYesNo("Restore", "Throw away the changes to " + names.join(QStringLiteral(", ")).toStdString() + "?\n\nThis cannot be undone."))
			return;
		ExecGit({ QStringLiteral("checkout"), QStringLiteral("--") }, f, false, Run::Here);
	}
	void logFileFiles(const std::vector<QString>& files = {}) { ExecGit({ QStringLiteral("log"), QStringLiteral("--") }, current(files), false, Run::Terminal); }
	void blameFileFiles(const std::vector<QString>& files = {})
	{
		const nplx::Host& h = nplx::host();
		const Sci_Position line = h.sci(SCI_LINEFROMPOSITION, static_cast<WPARAM>(h.sci(SCI_GETCURRENTPOS)));
		if (g_gitGuiBlame)
			ExecGitCommand(gitTool("git-gui"), { QStringLiteral("blame"), QStringLiteral("--line=%1").arg(line + 1) }, current(files), false, Run::Gui);
		else
			ExecGit({ QStringLiteral("blame") }, current(files), false, Run::Terminal);
	}
	void pullFileFiles(const std::vector<QString>& files = {}) { ExecGit({ QStringLiteral("pull") }, files, true, Run::Terminal); }
	void pushFileFiles(const std::vector<QString>& files = {}) { ExecGit({ QStringLiteral("push") }, files, true, Run::Terminal); }

	void gitGui() { gitGuiFiles(); }
	void giTk() { giTkFiles(); }
	void statusAll() { statusAllFiles(); }
	void commitAll() { commitAllFiles(); }
	void addFile() { addFileFiles(); }
	void unstageFile() { unstageFileFiles(); }
	void restoreFile() { restoreFileFiles(); }
	void diffFile() { diffFileFiles(); }
	void logFile() { logFileFiles(); }
	void blameFile() { blameFileFiles(); }
	void pullFile() { pullFileFiles(); }
	void pushFile() { pushFileFiles(); }

	void branchFile()
	{
		const QString dir = getCurrentFileDirectory();
		QByteArray out, cur;
		if (!execCommand(dir, { QStringLiteral("branch"), QStringLiteral("--format=%(refname:short)") }, out))
		{
			nplx::messageBox("Branch/Checkout", dir.isEmpty() ? std::string(noDirectory) : out.toStdString(), true);
			return;
		}
		execCommand(dir, { QStringLiteral("branch"), QStringLiteral("--show-current") }, cur);
		const QStringList branches = QString::fromUtf8(out).split('\n', Qt::SkipEmptyParts);
		bool ok = false;
		const QString chosen = QInputDialog::getItem(nppWindow(), QStringLiteral("Branch/Checkout"),
			QStringLiteral("Check out the branch (a new name creates it):"), branches,
			std::max<qsizetype>(0, branches.indexOf(QString::fromUtf8(cur).trimmed())), true, &ok).trimmed();
		if (!ok || chosen.isEmpty() || chosen == QString::fromUtf8(cur).trimmed())
			return;
		if (branches.contains(chosen))
			ExecGit({ QStringLiteral("checkout"), chosen }, {}, true, Run::Here);
		else
			ExecGit({ QStringLiteral("checkout"), QStringLiteral("-b"), chosen }, {}, true, Run::Here);
	}

	void gitPromptIn(const QString& dir) { startTerminal({}, dir.isEmpty() ? QDir::homePath() : dir); }

	// ---- the settings (upstream SettingsDlg)
	void saveSettings()
	{
		nplx::Settings& s = settings();
		s.set(sectionName, "GitPath", g_GitPath);
		s.set(sectionName, "GitPrompt", g_GitPrompt);
		s.setBool(sectionName, "UseNppColors", g_useNppColors);
		s.setBool(sectionName, "RaisePanelorToggle", g_RaisePanel);
		s.setBool(sectionName, "RefreshScnFocus", g_RefScnFocus);
		s.setBool(sectionName, "DiffWordDiff", g_DiffWordDiff);
		s.setBool(sectionName, "GitGuiBlame", g_gitGuiBlame);
		s.save();
	}

	void doSettings()
	{
		QDialog dlg(nppWindow());
		dlg.setObjectName(QStringLiteral("GitSCMSettings"));
		dlg.setWindowTitle(QStringLiteral("Git SCM Settings"));
		auto* layout = new QVBoxLayout(&dlg);
		auto* group = new QGroupBox(QStringLiteral("Git Directory Path"), &dlg);
		auto* gl = new QVBoxLayout(group);
		auto* note = new QLabel(QStringLiteral("Git directory path is only needed if `git` cannot be found in your PATH environment variable."), group);
		note->setWordWrap(true);
		gl->addWidget(note);
		auto* pathRow = new QHBoxLayout;
		auto* browse = new QPushButton(QStringLiteral("&git ..."), group);
		auto* gitPath = new QLineEdit(QString::fromStdString(g_GitPath), group);
		pathRow->addWidget(browse);
		pathRow->addWidget(gitPath, 1);
		gl->addLayout(pathRow);
		layout->addWidget(group);
		QObject::connect(browse, &QPushButton::clicked, &dlg, [&] {
			const QString d = QFileDialog::getExistingDirectory(&dlg, QStringLiteral("Folder of git"), gitPath->text());
			if (!d.isEmpty())
				gitPath->setText(d);
		});
		auto* form = new QFormLayout;
		auto* prompt = new QLineEdit(QString::fromStdString(g_GitPrompt), &dlg);
		prompt->setPlaceholderText(findTerminal().isEmpty() ? QStringLiteral("(no terminal found)") : findTerminal() + QStringLiteral(" (found)"));
		form->addRow(QStringLiteral("Git &Prompt (terminal)"), prompt);
		layout->addLayout(form);
		auto* scnFocus = new QCheckBox(QStringLiteral("&Refresh Git Panel on editor focus"), &dlg);
		scnFocus->setChecked(g_RefScnFocus);
		auto* wordDiff = new QCheckBox(QStringLiteral("--word-&diff"), &dlg);
		wordDiff->setChecked(g_DiffWordDiff);
		auto* guiBlame = new QCheckBox(QStringLiteral("Blame with Git GUI"), &dlg);
		guiBlame->setChecked(g_gitGuiBlame);
		layout->addWidget(scnFocus);
		layout->addWidget(wordDiff);
		layout->addWidget(guiBlame);
		auto* bottom = new QHBoxLayout;
		auto* ver = new QLabel(QStringLiteral("Version <a href=\"https://github.com/VinsWorldcom/nppGitSCM\">%1</a>").arg(QLatin1String(VER_STRING)), &dlg);
		ver->setOpenExternalLinks(true);
		bottom->addWidget(ver);
		auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok, &dlg);
		bottom->addWidget(buttons);
		layout->addLayout(bottom);
		QObject::connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
		if (dlg.exec() != QDialog::Accepted)
			return;
		g_GitPath = gitPath->text().trimmed().toStdString();
		g_GitPrompt = prompt->text().trimmed().toStdString();
		g_RefScnFocus = scnFocus->isChecked();
		g_DiffWordDiff = wordDiff->isChecked();
		g_gitGuiBlame = guiBlame->isChecked();
		saveSettings();
		updatePanel();
	}

	// ---- the panel (upstream GitPanelDlg)
	enum { COL_I, COL_W, COL_FILE };

	class GitPanel : public QWidget
	{
	public:
		GitPanel()
		{
			setObjectName(QStringLiteral("GitSCMPanel"));
			auto* layout = new QVBoxLayout(this);
			layout->setContentsMargins(4, 4, 4, 4);
			auto addTool = [this](QToolBar* bar, const char* iconName, const char* tip, void (*fn)()) {
				QAction* a = bar->addAction(icon(iconName), QString::fromLatin1(tip));
				a->setObjectName(QString::fromLatin1(iconName));
				connect(a, &QAction::triggered, this, fn);
			};
			auto* bar1 = new QToolBar(this);
			bar1->setIconSize(QSize(16, 16));
			addTool(bar1, "gitgui", "Git GUI", gitGui);
			addTool(bar1, "gitk", "GiTk", giTk);
			QAction* prompt = bar1->addAction(icon("prompt"), QStringLiteral("Git Prompt"));
			connect(prompt, &QAction::triggered, this, [this] { gitPromptIn(updateLoc()); });
			bar1->addSeparator();
			addTool(bar1, "pull", "Pull", pullFile);
			addTool(bar1, "status", "Status", statusAll);
			bar1->addSeparator();
			addTool(bar1, "commit", "Commit", commitAll);
			addTool(bar1, "push", "Push", pushFile);
			layout->addWidget(bar1);
			auto* bar2 = new QToolBar(this);
			bar2->setIconSize(QSize(16, 16));
			auto addFilesTool = [this, bar2](const char* iconName, const char* tip, void (*withFiles)(const std::vector<QString>&), bool refresh) {
				QAction* a = bar2->addAction(icon(iconName), QString::fromLatin1(tip));
				a->setObjectName(QString::fromLatin1(iconName));
				connect(a, &QAction::triggered, this, [this, withFiles, refresh] {
					withFiles(getListSelected()); // none selected: the current file
					if (refresh)
						updateListWithDelay();
				});
			};
			addFilesTool("add", "Add", addFileFiles, true);
			addFilesTool("unstage", "Unstage", unstageFileFiles, true);
			addFilesTool("restore", "Restore", restoreFileFiles, true);
			addFilesTool("diff", "Diff", diffFileFiles, false);
			bar2->addSeparator();
			addTool(bar2, "log", "Log", logFile);
			addTool(bar2, "blame", "Blame", blameFile);
			bar2->addSeparator();
			addTool(bar2, "settings", "Settings", doSettings);
			layout->addWidget(bar2);

			auto* options = new QHBoxLayout;
			_nppColors = new QCheckBox(QStringLiteral("Use NotePadLX colors"), this);
			_nppColors->setChecked(g_useNppColors);
			_raise = new QCheckBox(QStringLiteral("Panel Raise (or Toggle)"), this);
			_raise->setChecked(g_RaisePanel);
			auto* remote = new QPushButton(QStringLiteral("Go to remote"), this);
			options->addWidget(remote);
			options->addWidget(_nppColors);
			options->addWidget(_raise);
			options->addStretch();
			layout->addLayout(options);
			connect(_nppColors, &QCheckBox::toggled, this, [this](bool on) { g_useNppColors = on; changeColors(); });
			connect(_raise, &QCheckBox::toggled, this, [](bool on) { g_RaisePanel = on; });
			connect(remote, &QPushButton::clicked, this, [this] {
				QByteArray out;
				if (execCommand(updateLoc(), { QStringLiteral("config"), QStringLiteral("--get"), QStringLiteral("remote.origin.url") }, out))
					QDesktopServices::openUrl(QUrl::fromUserInput(QString::fromUtf8(out).trimmed()));
			});

			auto* branchRow = new QHBoxLayout;
			_branch = new QLineEdit(this);
			_branch->setReadOnly(true);
			auto* branchButton = new QPushButton(QStringLiteral("Branch"), this);
			branchRow->addWidget(_branch, 1);
			branchRow->addWidget(branchButton);
			layout->addLayout(branchRow);
			connect(branchButton, &QPushButton::clicked, this, [this] { branchFile(); updateListWithDelay(); });
			_dir = new QLineEdit(this);
			_dir->setReadOnly(true);
			layout->addWidget(_dir);
			_branch->installEventFilter(this);
			_dir->installEventFilter(this);

			_list = new QTreeWidget(this);
			_list->setColumnCount(3);
			_list->setHeaderLabels({ QStringLiteral("I"), QStringLiteral("W"), QStringLiteral("File") });
			_list->setRootIsDecorated(false);
			_list->setSelectionMode(QAbstractItemView::ExtendedSelection);
			_list->setContextMenuPolicy(Qt::CustomContextMenu);
			_list->header()->setStretchLastSection(true);
			_list->setColumnWidth(COL_I, 25);
			_list->setColumnWidth(COL_W, 25);
			_list->installEventFilter(this);
			layout->addWidget(_list, 1);
			connect(_list, &QTreeWidget::itemDoubleClicked, this, [this](QTreeWidgetItem*, int column) { doubleClicked(column); });
			connect(_list, &QTreeWidget::customContextMenuRequested, this, &GitPanel::contextMenu);

			_timer.setSingleShot(true);
			connect(&_timer, &QTimer::timeout, this, [this] { updateList(); });
			changeColors();
		}

		QTreeWidget* list() const { return _list; }
		QLineEdit* branch() const { return _branch; }

		QString updateLoc()
		{
			const QString dir = getCurrentFileDirectory();
			_dir->setText(dir);
			return dir;
		}

		void updateListWithDelay()
		{
			if (g_NppReady)
				_timer.start(g_LVDelay > 0 ? g_LVDelay : 10);
		}

		void updateList()
		{
			_timer.stop();
			if (!g_NppReady)
				return;
			_list->clear();
			QByteArray out;
			if (execCommand(updateLoc(), { QStringLiteral("status"), QStringLiteral("--porcelain"), QStringLiteral("-z"), QStringLiteral("--branch") }, out))
			{
				const QList<QByteArray> entries = out.split('\0');
				for (int i = 0; i < entries.size(); ++i)
				{
					const QByteArray& e = entries[i];
					if (e.startsWith("## "))
					{
						_branch->setText(QString::fromUtf8(e.mid(3)));
						continue;
					}
					if (e.size() < 4)
						continue;
					auto* item = new QTreeWidgetItem(_list);
					item->setText(COL_I, QString::fromUtf8(e.mid(0, 1)));
					item->setText(COL_W, QString::fromUtf8(e.mid(1, 1)));
					item->setText(COL_FILE, QString::fromUtf8(e.mid(3)));
					if (e[0] == 'R' || e[0] == 'C')
						++i; // the original name
				}
			}
			else
			{
				_branch->setText(QString::fromUtf8(out).trimmed());
			}
		}

		// the selected files, absolute (upstream getListSelected): none if one is missing (deleted)
		std::vector<QString> getListSelected()
		{
			std::vector<QString> selected;
			const QList<QTreeWidgetItem*> items = _list->selectedItems();
			if (items.isEmpty())
				return selected;
			QByteArray top;
			if (!execCommand(updateLoc(), { QStringLiteral("rev-parse"), QStringLiteral("--show-toplevel") }, top))
				return selected;
			const QDir root(QString::fromUtf8(top).trimmed());
			for (QTreeWidgetItem* item : items)
			{
				const QString path = root.filePath(item->text(COL_FILE));
				if (!QFileInfo::exists(path))
					return {};
				selected.push_back(path);
			}
			return selected;
		}

	protected:
		bool eventFilter(QObject* o, QEvent* e) override
		{
			if ((o == _branch || o == _dir) && e->type() == QEvent::FocusIn)
				updateListWithDelay();
			else if (o == _list && e->type() == QEvent::KeyPress)
			{
				const int key = static_cast<QKeyEvent*>(e)->key();
				if (key == Qt::Key_Return || key == Qt::Key_Enter || key == Qt::Key_Space)
				{
					gotoFile();
					return true;
				}
			}
			return QWidget::eventFilter(o, e);
		}

		void keyPressEvent(QKeyEvent* e) override
		{
			if (e->key() == Qt::Key_Escape) // back to the editor
			{
				if (auto* editor = static_cast<QWidget*>(nplx::host().currentView()))
					editor->setFocus();
				return;
			}
			QWidget::keyPressEvent(e);
		}

		void showEvent(QShowEvent* e) override
		{
			QWidget::showEvent(e);
			nplx::host().setMenuCheck(funcItem[DOCKABLE_INDEX], true);
			updateList();
		}
		void hideEvent(QHideEvent* e) override
		{
			QWidget::hideEvent(e);
			nplx::host().setMenuCheck(funcItem[DOCKABLE_INDEX], false);
		}

	private:
		void open(const std::vector<QString>& files)
		{
			for (const QString& f : files)
			{
				if (QFileInfo(f).isDir()
					&& !nplx::askYesNo("Continue?", f.toStdString() + "\n\nIs a directory.  Continue to open all files?"))
					continue;
				const std::string path = f.toStdString();
				nplx::host().npp(NPPM_DOOPEN_UTF8, 0, reinterpret_cast<LPARAM>(path.c_str()));
			}
		}

		void gotoFile() { open(getListSelected()); }

		void doubleClicked(int column)
		{
			const std::vector<QString> files = getListSelected();
			if (files.empty())
				return;
			if (column == COL_I)
			{
				unstageFileFiles(files);
				updateListWithDelay();
			}
			else if (column == COL_W)
			{
				addFileFiles(files);
				updateListWithDelay();
			}
			else
				open(files);
		}

		void contextMenu(const QPoint& pos)
		{
			const std::vector<QString> files = getListSelected();
			if (files.empty())
				return;
			QMenu menu(this);
			menu.addAction(QStringLiteral("Open"), this, [this, files] { open(files); });
			menu.addSeparator();
			menu.addAction(QStringLiteral("Diff"), this, [files] { diffFileFiles(files); });
			menu.addAction(QStringLiteral("Add"), this, [this, files] { addFileFiles(files); updateListWithDelay(); });
			menu.addAction(QStringLiteral("Unstage"), this, [this, files] { unstageFileFiles(files); updateListWithDelay(); });
			menu.addAction(QStringLiteral("Restore"), this, [this, files] { restoreFileFiles(files); updateListWithDelay(); });
			menu.exec(_list->viewport()->mapToGlobal(pos));
		}

		void changeColors()
		{
			QPalette pal = QApplication::palette(_list);
			if (g_useNppColors)
			{
				auto color = [](LRESULT bgr) { return QColor(static_cast<int>(bgr & 0xFF), static_cast<int>((bgr >> 8) & 0xFF), static_cast<int>((bgr >> 16) & 0xFF)); };
				pal.setColor(QPalette::Base, color(nplx::host().sci(SCI_STYLEGETBACK, 0)));
				pal.setColor(QPalette::Text, color(nplx::host().sci(SCI_STYLEGETFORE, 0)));
			}
			_list->setPalette(pal);
		}

		QCheckBox* _nppColors;
		QCheckBox* _raise;
		QLineEdit* _branch;
		QLineEdit* _dir;
		QTreeWidget* _list;
		QTimer _timer;
	};

	QPointer<GitPanel> g_panel;

	void updatePanel()
	{
		if (g_panel && g_panel->isVisible())
			g_panel->updateList();
	}
	void updatePanelLoc()
	{
		if (g_panel && g_panel->isVisible())
		{
			g_panel->updateLoc();
			g_panel->updateListWithDelay();
		}
	}

	void gitPrompt() { gitPromptIn(g_panel && g_panel->isVisible() ? g_panel->updateLoc() : getCurrentFileDirectory()); }

	void DockableDlg()
	{
		const nplx::Host& h = nplx::host();
		if (!g_panel)
		{
			g_panel = new GitPanel;
			static DockedWidgetData data;
			static const std::string iconPath = nplx::iconFile(QStringLiteral("git"));
			data.hClient = g_panel;
			data.pszName = "Git SCM";
			data.dlgID = DOCKABLE_INDEX;
			data.uMask = DWS_DF_CONT_LEFT | DWS_ICONTAB;
			data.pszIconTab = iconPath.c_str();
			data.pszModuleName = "GitSCM.so";
			h.npp(NPPM_DMMREGASDCKDLG, 0, reinterpret_cast<LPARAM>(&data));
			h.npp(NPPM_DMMSHOW, 0, reinterpret_cast<LPARAM>(g_panel.data()));
			return;
		}
		if (!g_panel->isVisible() || g_RaisePanel)
		{
			h.npp(NPPM_DMMSHOW, 0, reinterpret_cast<LPARAM>(g_panel.data()));
			g_panel->raise();
		}
		else
			h.npp(NPPM_DMMHIDE, 0, reinterpret_cast<LPARAM>(g_panel.data()));
	}

	void commandMenuInit()
	{
		nplx::Settings& s = settings();
		s.load();
		g_GitPath = s.get(sectionName, "GitPath");
		g_GitPrompt = s.get(sectionName, "GitPrompt");
		g_useNppColors = s.getBool(sectionName, "UseNppColors", false);
		g_RaisePanel = s.getBool(sectionName, "RaisePanelorToggle", false);
		g_RefScnFocus = s.getBool(sectionName, "RefreshScnFocus", false);
		g_DiffWordDiff = s.getBool(sectionName, "DiffWordDiff", false);
		g_gitGuiBlame = s.getBool(sectionName, "GitGuiBlame", false);
		g_Debug = s.getBool(sectionName, "Debug", false);
		g_LVDelay = s.getInt(sectionName, "LVDelay", 0);
	}

	struct Init
	{
		Init()
		{
			auto set = [](int i, const char* name, PFUNCPLUGINCMD fn) {
				nplx::setItemName(funcItem[i], name);
				funcItem[i]._pFunc = fn;
			};
			set(0, "Git &GUI", gitGui);
			set(1, "GiT&k", giTk);
			set(2, "Git Pro&mpt", gitPrompt);
			set(DOCKABLE_INDEX, "Git Docking Panel", DockableDlg);
			set(6, "&Add File", addFile);
			set(7, "&Unstage File", unstageFile);
			set(8, "&Restore File", restoreFile);
			set(9, "&Diff File", diffFile);
			set(10, "&Log File", logFile);
			set(11, "&Blame File", blameFile);
			set(13, "&Pull", pullFile);
			set(14, "&Status", statusAll);
			set(15, "Bra&nch/Checkout", branchFile);
			set(16, "&Commit", commitAll);
			set(17, "Pus&h", pushFile);
			set(19, "S&ettings", doSettings);
		}
	} init;

	void notify(SCNotification* n)
	{
		switch (n->nmhdr.code)
		{
			case NPPN_TBMODIFICATION:
			{
				commandMenuInit();
				nplx::addToolbarIcon(funcItem[DOCKABLE_INDEX]._cmdID, QStringLiteral("git"));
				break;
			}
			case NPPN_READY:
				g_NppReady = true;
				updatePanelLoc();
				break;
			case NPPN_BUFFERACTIVATED:
				if (g_NppReady)
					updatePanelLoc();
				break;
			case SCN_FOCUSIN:
				if (g_NppReady && g_RefScnFocus)
					updatePanelLoc();
				break;
			case NPPN_FILESAVED:
				updatePanel();
				break;
			case NPPN_FILEOPENED:
				if (g_NppReady)
					updatePanel();
				break;
			case NPPN_SHUTDOWN:
				saveSettings();
				g_panel = nullptr; // NotePadLX owns the panel
				break;
			default:
				break;
		}
	}
	LRESULT message(UINT, WPARAM, LPARAM) { return TRUE; }
}

NPLX_PLUGIN_ENTRY_POINTS("Git SCM", funcItem, nbFunc, notify, message)

// for the tests: the panel, if made
NPLX_PLUGIN_EXPORT QWidget* nplxGitScmPanel() { return g_panel; }
