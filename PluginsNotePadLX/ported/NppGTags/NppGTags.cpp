// NotePadLX port of NppGTags 5.2.0 by Pavel Nedev. GNU GPL v2.
//
// A front end to GNU Global: databases of a source tree (gtags), auto-completion, find file, definition, reference,
// search in source and other files, back and forward through the places visited.
//
// NPLX: a rewrite in Qt of upstream's Win32 plugin (GTags.cpp, CmdEngine, DbManager, Config, ResultWin, SearchWin,
// AutoCompleteWin, ActivityWin, SettingsWin, DocLocation), its behaviour kept:
//   - GNU Global is the system's (the "global" package of the distributions): global and gtags in the plugin's bin
//     folder, else in the folder the settings name (BinariesPath), else in PATH; upstream shipped Windows binaries
//   - results: a tree per search (file, then its lines) in place of upstream's folded Scintilla text
//   - auto-completion: Scintilla's list in place of upstream's window
//   - the parsers other than "default" (ctags, pygments) need a gtags.conf defining them (/etc/gtags.conf, ...), as
//     the distributions install
//   - library databases are separated by ':' in GTAGSLIBPATH

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QCompleter>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPointer>
#include <QProcess>
#include <QProgressDialog>
#include <QPushButton>
#include <QSpinBox>
#include <QStandardPaths>
#include <QStringListModel>
#include <QTabWidget>
#include <QTextStream>
#include <QTimer>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <dlfcn.h>

#include <algorithm>
#include <functional>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include "NplxPluginKit.h"
#include "PluginDockingQt.h"

using nplx::host;

namespace
{
const char* const kPluginName = "NppGTags";
const char* const kVersion = "5.2.0";

QWidget* mainWindow() { return static_cast<QWidget*>(host().data()._nppHandle); }

QString pluginDir()
{
	Dl_info info;
	if (!::dladdr(reinterpret_cast<void*>(&pluginDir), &info) || !info.dli_fname)
		return QString();
	return QFileInfo(QString::fromUtf8(info.dli_fname)).absolutePath();
}

void messageBox(const QString& title, const QString& text, bool warning = false)
{
	nplx::messageBox(title.toStdString(), text.toStdString(), warning);
}

// ---- commands (upstream CmdDefines.h, Cmd.cpp, CmdEngine.cpp)

enum CmdId { CREATE_DATABASE, UPDATE_SINGLE, AUTOCOMPLETE, AUTOCOMPLETE_SYMBOL, AUTOCOMPLETE_FILE, FIND_FILE, FIND_DEFINITION,
	FIND_REFERENCE, FIND_SYMBOL, GREP, GREP_TEXT, VERSION, CTAGS_VERSION };

const char* const kCmdName[] = { "Create Database", "Database Single File Update", "AutoComplete", "AutoComplete",
	"AutoComplete File Name", "Find File", "Find Definition", "Find Reference", "Find Symbol", "Search in Source Files",
	"Search in Other Files", "About", "About CTags" };

// ---- configuration (upstream Config.cpp): "Key = value" lines in NppGTags.cfg

const char* const kParsers[] = { "default", "ctags", "pygments" };

struct DbConfig
{
	int parser = 0;
	bool autoUpdate = true;
	bool useLibDb = false;
	QStringList libDbPaths;
	bool usePathFilter = false;
	QStringList pathFilters;

	bool read(const QString& key, const QString& value)
	{
		if (key == QLatin1String("Parser"))
		{
			for (int i = 0; i < 3; ++i)
				if (value == QLatin1String(kParsers[i]))
					parser = i;
		}
		else if (key == QLatin1String("AutoUpdate"))
			autoUpdate = value.startsWith(QLatin1String("yes"));
		else if (key == QLatin1String("UseLibraryDBs"))
			useLibDb = value.startsWith(QLatin1String("yes"));
		else if (key == QLatin1String("LibraryDBPaths"))
			libDbPaths = value.split(QLatin1Char(';'), Qt::SkipEmptyParts);
		else if (key == QLatin1String("UsePathFilters"))
			usePathFilter = value.startsWith(QLatin1String("yes"));
		else if (key == QLatin1String("PathFilters"))
			pathFilters = value.split(QLatin1Char(';'), Qt::SkipEmptyParts);
		else
			return false;
		return true;
	}
	void write(QTextStream& out) const
	{
		auto yn = [](bool b) { return b ? QStringLiteral("yes") : QStringLiteral("no"); };
		out << "Parser = " << kParsers[parser] << "\n";
		out << "AutoUpdate = " << yn(autoUpdate) << "\n";
		out << "UseLibraryDBs = " << yn(useLibDb) << "\n";
		out << "LibraryDBPaths = " << libDbPaths.join(QLatin1Char(';')) << "\n";
		out << "UsePathFilters = " << yn(usePathFilter) << "\n";
		out << "PathFilters = " << pathFilters.join(QLatin1Char(';')) << "\n";
	}
};

template <typename F> bool readCfgFile(const QString& file, F onLine)
{
	QFile f(file);
	if (!f.open(QIODevice::ReadOnly | QIODevice::Text))
		return false;
	QTextStream in(&f);
	while (!in.atEnd())
	{
		const QString line = in.readLine();
		if (line.startsWith(QLatin1Char('#')))
			continue;
		const int eq = line.indexOf(QLatin1String(" = "));
		if (eq > 0)
			onLine(line.left(eq).trimmed(), line.mid(eq + 3).trimmed());
	}
	return true;
}

struct Settings
{
	bool keepSearchWinOpen = false;
	int triggerAutocmplAfter = 0; // 0: off
	bool useDefDb = false;
	QString defDbPath;
	bool re = false;
	bool ic = false;
	QString binariesPath; // NPLX: where global and gtags are, if not in the plugin's folder nor in PATH
	DbConfig genericDbCfg;
	bool dirty = false;

	QString file() const { return QString::fromStdString(host().pluginsConfigDir()) + QStringLiteral("/NppGTags.cfg"); }

	bool load()
	{
		*this = Settings();
		return readCfgFile(file(), [this](const QString& key, const QString& value) {
			if (key == QLatin1String("KeepSearchWinOpen"))
				keepSearchWinOpen = value.startsWith(QLatin1String("yes"));
			else if (key == QLatin1String("TriggerAutocmplAfter"))
				triggerAutocmplAfter = std::clamp(value.toInt(), 0, 9);
			else if (key == QLatin1String("UseDefaultDB"))
				useDefDb = value.startsWith(QLatin1String("yes"));
			else if (key == QLatin1String("DefaultDBPath"))
				defDbPath = value;
			else if (key == QLatin1String("RegExp"))
				re = value.startsWith(QLatin1String("yes"));
			else if (key == QLatin1String("IgnoreCase"))
				ic = value.startsWith(QLatin1String("yes"));
			else if (key == QLatin1String("BinariesPath"))
				binariesPath = value;
			else
				genericDbCfg.read(key, value);
		});
	}

	bool save()
	{
		QDir().mkpath(QFileInfo(file()).absolutePath());
		QFile f(file());
		if (!f.open(QIODevice::WriteOnly | QIODevice::Text | QIODevice::Truncate))
			return false;
		QTextStream out(&f);
		auto yn = [](bool b) { return b ? QStringLiteral("yes") : QStringLiteral("no"); };
		out << "# Configuration file for NotePadLX NppGTags plugin\n# This file is automatically generated and will be overwritten on next NppGTags config\n";
		out << "KeepSearchWinOpen = " << yn(keepSearchWinOpen) << "\n";
		out << "TriggerAutocmplAfter = " << triggerAutocmplAfter << "\n";
		out << "UseDefaultDB = " << yn(useDefDb) << "\n";
		out << "DefaultDBPath = " << defDbPath << "\n";
		out << "RegExp = " << yn(re) << "\n";
		out << "IgnoreCase = " << yn(ic) << "\n";
		out << "BinariesPath = " << binariesPath << "\n";
		genericDbCfg.write(out);
		dirty = false;
		return true;
	}
} g_settings;

// ---- databases (upstream DbManager.cpp): the nearest folder up holding GTAGS

struct Db
{
	QString path; // the folder of GTAGS, without a trailing '/'
	DbConfig cfg;
	bool busy = false; // being written

	QString cfgFile() const { return path + QStringLiteral("/NppGTags.cfg"); }
	void loadCfg()
	{
		cfg = g_settings.genericDbCfg;
		readCfgFile(cfgFile(), [this](const QString& key, const QString& value) { cfg.read(key, value); });
	}
	void saveCfg() const
	{
		QFile f(cfgFile());
		if (!f.open(QIODevice::WriteOnly | QIODevice::Text | QIODevice::Truncate))
			return;
		QTextStream out(&f);
		out << "# NppGTags database config\n";
		cfg.write(out);
	}
};
using DbPtr = std::shared_ptr<Db>;
std::vector<DbPtr> g_dbs; // known (opened or being created)

bool dbExistsIn(const QString& folder) { return QFileInfo::exists(folder + QStringLiteral("/GTAGS")); }

DbPtr dbAt(const QString& folder)
{
	const QString path = QDir::cleanPath(folder);
	for (const DbPtr& db : g_dbs)
		if (db->path == path)
			return db;
	if (!dbExistsIn(path))
		return nullptr;
	auto db = std::make_shared<Db>();
	db->path = path;
	db->loadCfg();
	g_dbs.push_back(db);
	return db;
}

DbPtr dbFor(const QString& file)
{
	QDir dir = QFileInfo(file).absoluteDir();
	while (true)
	{
		if (dbExistsIn(dir.path()))
			return dbAt(dir.path());
		if (!dir.cdUp())
			return nullptr;
	}
}

DbPtr registerDb(const QString& folder)
{
	if (DbPtr db = dbAt(folder))
		return db;
	auto db = std::make_shared<Db>();
	db->path = QDir::cleanPath(folder);
	db->cfg = g_settings.genericDbCfg;
	g_dbs.push_back(db);
	return db;
}

bool deleteDb(const DbPtr& db)
{
	bool ok = true;
	for (const char* name : { "GTAGS", "GRTAGS", "GPATH", "GSYMS", "NppGTags.cfg" })
	{
		const QString file = db->path + QLatin1Char('/') + QLatin1String(name);
		if (QFileInfo::exists(file))
			ok = QFile::remove(file) && ok;
	}
	g_dbs.erase(std::remove(g_dbs.begin(), g_dbs.end(), db), g_dbs.end());
	return ok;
}

QString currentFile() { return QString::fromStdString(host().currentPath()); }

// ---- the binaries

QString binary(const char* name)
{
	const QString n = QString::fromLatin1(name);
	for (const QString& dir : { pluginDir() + QStringLiteral("/bin"), g_settings.binariesPath })
		if (!dir.isEmpty() && QFileInfo(dir + QLatin1Char('/') + n).isExecutable())
			return dir + QLatin1Char('/') + n;
	return QStandardPaths::findExecutable(n);
}

QString gtagsConf()
{
	for (const QString& f : { pluginDir() + QStringLiteral("/bin/gtags.conf"), QDir::homePath() + QStringLiteral("/.globalrc"),
			 QStringLiteral("/etc/gtags.conf"), QStringLiteral("/etc/gtags/gtags.conf"), QStringLiteral("/usr/local/etc/gtags.conf"),
			 QStringLiteral("/usr/share/gtags/gtags.conf") })
		if (QFileInfo::exists(f))
			return f;
	return QString();
}

struct Cmd
{
	CmdId id;
	DbPtr db;
	QString tag;
	bool ic = false;
	bool re = false;
	bool autorun = false;
	bool skipLibs = false;
	QString file; // UPDATE_SINGLE
	// the result
	enum Status { CANCELLED, RUN_ERROR, FAILED, OK } status = RUN_ERROR;
	QString output;
	QString errors;
};
using CmdPtr = std::shared_ptr<Cmd>;
using Completion = std::function<void(const CmdPtr&)>;

QStringList arguments(const Cmd& cmd)
{
	const QString tag = cmd.tag;
	QStringList args;
	switch (cmd.id)
	{
		case CREATE_DATABASE: args = { QStringLiteral("-c"), QStringLiteral("--skip-unreadable") }; break;
		case UPDATE_SINGLE: args = { QStringLiteral("-c"), QStringLiteral("--skip-unreadable"), QStringLiteral("--single-update"), cmd.file }; break;
		case AUTOCOMPLETE: args = { QStringLiteral("-cT"), tag }; break;
		case AUTOCOMPLETE_SYMBOL: args = { QStringLiteral("-cs"), tag }; break;
		case AUTOCOMPLETE_FILE: args = { QStringLiteral("-cPo"), QStringLiteral("--match-part=all"), tag }; break;
		case FIND_FILE: args = { QStringLiteral("-Po"), tag }; break;
		case FIND_DEFINITION: args = { QStringLiteral("-dT"), QStringLiteral("--result=grep"), QStringLiteral("--path-style=abslib"), tag }; break;
		case FIND_REFERENCE: args = { QStringLiteral("-r"), QStringLiteral("--result=grep"), tag }; break;
		case FIND_SYMBOL: args = { QStringLiteral("-s"), QStringLiteral("--result=grep"), tag }; break;
		case GREP: args = { QStringLiteral("-g"), QStringLiteral("--result=grep"), tag }; break;
		case GREP_TEXT: args = { QStringLiteral("-gO"), QStringLiteral("--result=grep"), tag }; break;
		case VERSION:
		case CTAGS_VERSION: args = { QStringLiteral("--version") }; break;
	}
	if (cmd.id == CREATE_DATABASE || cmd.id == UPDATE_SINGLE)
	{
		if (cmd.db && cmd.db->cfg.parser != 0)
		{
			const QString conf = gtagsConf();
			if (!conf.isEmpty())
				args << QStringLiteral("--gtagsconf") << conf;
			args << QStringLiteral("--gtagslabel=") + QLatin1String(kParsers[cmd.db->cfg.parser]);
		}
	}
	else if (cmd.id != VERSION && cmd.id != CTAGS_VERSION)
	{
		args << (cmd.ic ? QStringLiteral("-i") : QStringLiteral("-M"));
		if (!cmd.re)
			args << QStringLiteral("--literal");
	}
	return args;
}

std::set<QProcess*> g_running;

// runs the command; the completion called in the event loop (upstream: a thread and a message to the main window)
bool run(const CmdPtr& cmd, Completion done, bool wait = false)
{
	const char* program = cmd->id == CREATE_DATABASE || cmd->id == UPDATE_SINGLE ? "gtags" : (cmd->id == CTAGS_VERSION ? "ctags" : "global");
	const QString exe = binary(program);
	if (exe.isEmpty())
	{
		cmd->status = Cmd::RUN_ERROR;
		cmd->errors = QStringLiteral("%1 not found: please install GNU Global (the \"global\" package of your distribution), "
									 "or name its folder in the settings.").arg(QLatin1String(program));
		done(cmd);
		return false;
	}
	auto* process = new QProcess;
	g_running.insert(process);
	if (cmd->db && cmd->id != VERSION && cmd->id != CTAGS_VERSION)
		process->setWorkingDirectory(cmd->db->path);
	QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
	QStringList libs;
	if (cmd->db && !cmd->skipLibs && (cmd->id == AUTOCOMPLETE || cmd->id == FIND_DEFINITION) && cmd->db->cfg.useLibDb)
		for (const QString& lib : cmd->db->cfg.libDbPaths)
			if (!QDir::cleanPath(lib).startsWith(cmd->db->path + QLatin1Char('/')) && QDir::cleanPath(lib) != cmd->db->path)
				libs << lib;
	env.insert(QStringLiteral("GTAGSLIBPATH"), libs.join(QLatin1Char(':')));
	process->setProcessEnvironment(env);

	// the activity window, if it takes long (upstream ActivityWin: after 300 ms; the database creation at once)
	auto* showTimer = new QTimer(process);
	showTimer->setSingleShot(true);
	QObject::connect(showTimer, &QTimer::timeout, process, [process, cmd] {
		QString header = QString::fromLatin1(kCmdName[cmd->id]);
		if (cmd->id != VERSION && cmd->id != CTAGS_VERSION)
			header += QStringLiteral(" - \"%1\"").arg(cmd->id == CREATE_DATABASE ? cmd->db->path : cmd->tag);
		auto* dlg = new QProgressDialog(header, QStringLiteral("Cancel"), 0, 0, mainWindow());
		dlg->setObjectName(QStringLiteral("NppGTagsActivity"));
		dlg->setWindowTitle(QString::fromLatin1(kPluginName));
		dlg->setAttribute(Qt::WA_DeleteOnClose);
		QObject::connect(dlg, &QProgressDialog::canceled, process, [process, cmd] {
			cmd->status = Cmd::CANCELLED;
			process->kill();
		});
		QObject::connect(process, &QProcess::finished, dlg, &QProgressDialog::close);
		dlg->show();
	});
	showTimer->start(cmd->id == CREATE_DATABASE ? 0 : 300);
	QObject::connect(process, &QProcess::finished, process, [process, cmd, done](int code, QProcess::ExitStatus st) {
		g_running.erase(process);
		cmd->output = QString::fromUtf8(process->readAllStandardOutput());
		cmd->errors = QString::fromUtf8(process->readAllStandardError()).trimmed();
		if (cmd->status != Cmd::CANCELLED)
		{
			if (st != QProcess::NormalExit)
				cmd->status = Cmd::RUN_ERROR;
			else if (cmd->output.isEmpty() && !cmd->errors.isEmpty() && cmd->id != CREATE_DATABASE && cmd->id != UPDATE_SINGLE)
				cmd->status = Cmd::FAILED;
			else if (code != 0 && cmd->output.isEmpty() && !cmd->errors.isEmpty())
				cmd->status = Cmd::FAILED;
			else
				cmd->status = Cmd::OK;
		}
		if (cmd->id == CREATE_DATABASE && cmd->status == Cmd::OK)
			cmd->db->saveCfg();
		if (cmd->db)
			cmd->db->busy = false;
		process->deleteLater();
		done(cmd);
	});
	QObject::connect(process, &QProcess::errorOccurred, process, [process, cmd, done](QProcess::ProcessError e) {
		if (e != QProcess::FailedToStart)
			return;
		g_running.erase(process);
		cmd->status = Cmd::RUN_ERROR;
		if (cmd->db)
			cmd->db->busy = false;
		process->deleteLater();
		done(cmd);
	});
	if (cmd->db && (cmd->id == CREATE_DATABASE || cmd->id == UPDATE_SINGLE))
		cmd->db->busy = true;
	process->start(exe, arguments(*cmd));
	if (wait)
		process->waitForFinished(-1);
	return true;
}

void reportFailure(const CmdPtr& cmd)
{
	const QString title = QString::fromLatin1(kCmdName[cmd->id]);
	if (cmd->status == Cmd::FAILED)
		messageBox(title, cmd->errors + QStringLiteral("\nTry re-creating database."), true);
	else if (cmd->status == Cmd::RUN_ERROR)
		messageBox(title, cmd->errors.isEmpty() ? QStringLiteral("Running GTags failed") : cmd->errors, true);
}

// ---- the editor

bool selectionVertical() { return host().sci(SCI_GETSELECTIONMODE) == SC_SEL_RECTANGLE || host().sci(SCI_GETSELECTIONMODE) == SC_SEL_THIN; }

QString selectedText()
{
	return QString::fromStdString(host().selectedText());
}

// the word at the caret: whole (or, partial, up to the caret); selected when asked
QString wordAtCaret(bool partial, bool select)
{
	const Sci_Position pos = host().sci(SCI_GETCURRENTPOS);
	const Sci_Position start = host().sci(SCI_WORDSTARTPOSITION, static_cast<WPARAM>(pos), 1);
	const Sci_Position end = partial ? pos : host().sci(SCI_WORDENDPOSITION, static_cast<WPARAM>(pos), 1);
	if (end <= start)
		return QString();
	if (select)
		host().sci(SCI_SETSEL, static_cast<WPARAM>(start), end);
	return QString::fromStdString(host().textRange(start, end));
}

enum WordSelection { DONT_SELECT, FULL_SELECT, PARTIAL_SELECT };

QString getSelection(bool skipPreSelect = false, WordSelection selectWord = FULL_SELECT, bool highlight = true)
{
	if (selectionVertical())
		return QString();
	QString tag;
	if (!skipPreSelect)
		tag = selectedText();
	if (skipPreSelect || (tag.isEmpty() && selectWord != DONT_SELECT))
		tag = wordAtCaret(selectWord == PARTIAL_SELECT, highlight);
	return tag;
}

// ---- back and forward (upstream DocLocation.cpp)

struct Location
{
	QString file;
	Sci_Position pos;
};
std::vector<Location> g_locations;
size_t g_locIndex = 0; // the place after the current one
const size_t kMaxLocations = 100;

void openAt(const QString& file, Sci_Position pos)
{
	if (file != currentFile())
		host().npp(NPPM_DOOPEN, 0, reinterpret_cast<LPARAM>(file.toStdWString().c_str()));
	host().sci(SCI_GOTOPOS, static_cast<WPARAM>(pos));
	host().sci(SCI_SCROLLCARET);
}

void pushLocation()
{
	const QString file = currentFile();
	if (file.isEmpty())
		return;
	g_locations.resize(g_locIndex);
	g_locations.push_back({ file, host().sci(SCI_GETCURRENTPOS) });
	if (g_locations.size() > kMaxLocations)
		g_locations.erase(g_locations.begin());
	g_locIndex = g_locations.size();
}

void goBack()
{
	if (g_locIndex == 0)
		return;
	if (g_locIndex == g_locations.size())
	{
		// where we are, for Forward
		g_locations.push_back({ currentFile(), host().sci(SCI_GETCURRENTPOS) });
	}
	--g_locIndex;
	const Location loc = g_locations[g_locIndex];
	if (QFileInfo::exists(loc.file))
		openAt(loc.file, loc.pos);
}

void goForward()
{
	if (g_locIndex + 1 >= g_locations.size())
		return;
	++g_locIndex;
	const Location loc = g_locations[g_locIndex];
	if (QFileInfo::exists(loc.file))
		openAt(loc.file, loc.pos);
	if (g_locIndex + 1 == g_locations.size())
		g_locations.pop_back(); // back at the start of the walk
}

// jumps to line (1-based) of file, the tag selected in the line if found
void jumpTo(const QString& file, int line, const QString& tag, bool ic)
{
	pushLocation();
	if (file != currentFile())
		host().npp(NPPM_DOOPEN, 0, reinterpret_cast<LPARAM>(file.toStdWString().c_str()));
	const Sci_Position start = host().sci(SCI_POSITIONFROMLINE, static_cast<WPARAM>(std::max(0, line - 1)));
	const QString text = QString::fromStdString(host().lineText(std::max(0, line - 1)));
	const int at = tag.isEmpty() ? -1 : text.indexOf(tag, 0, ic ? Qt::CaseInsensitive : Qt::CaseSensitive);
	host().sci(SCI_ENSUREVISIBLE, static_cast<WPARAM>(std::max(0, line - 1)));
	if (at >= 0)
	{
		const Sci_Position b = start + static_cast<Sci_Position>(text.left(at).toUtf8().size());
		const Sci_Position e = b + static_cast<Sci_Position>(text.mid(at, tag.size()).toUtf8().size());
		host().sci(SCI_SETSEL, static_cast<WPARAM>(e), b);
	}
	else
		host().sci(SCI_GOTOPOS, static_cast<WPARAM>(start));
	host().sci(SCI_SCROLLCARET);
	if (auto* view = static_cast<QWidget*>(host().currentView()))
		view->setFocus();
}

// ---- the results window (upstream ResultWin)

// NPLX: a separator's index: NotePadLX runs the command dlgID at start when the panel was visible (upstream: 0, Auto
// Complete); the results of the last session are not kept
const int kDlgId = 7;
QPointer<QWidget> g_resultWin;
QTabWidget* g_tabs = nullptr;
DockedWidgetData g_dockData;

void activateItem(QTreeWidgetItem* item)
{
	if (!item)
		return;
	auto* tree = item->treeWidget();
	const QString dbPath = tree->property("dbPath").toString();
	const QString tag = tree->property("tag").toString();
	const bool ic = tree->property("ic").toBool();
	QString file = item->data(0, Qt::UserRole).toString();
	int line = item->data(0, Qt::UserRole + 1).toInt();
	if (file.isEmpty())
		return;
	if (QFileInfo(file).isRelative())
		file = dbPath + QLatin1Char('/') + file;
	if (!QFileInfo::exists(file))
	{
		messageBox(QString::fromLatin1(kPluginName), QStringLiteral("File \"%1\" not found.").arg(file), true);
		return;
	}
	if (line <= 0 && tree->property("cmd").toInt() == FIND_FILE)
	{
		pushLocation();
		host().npp(NPPM_DOOPEN, 0, reinterpret_cast<LPARAM>(file.toStdWString().c_str()));
		if (auto* view = static_cast<QWidget*>(host().currentView()))
			view->setFocus();
		return;
	}
	if (line <= 0)
	{
		item->setExpanded(!item->isExpanded());
		return;
	}
	jumpTo(file, line, tag, ic);
}

class ResultTree : public QTreeWidget
{
public:
	using QTreeWidget::QTreeWidget;

protected:
	void keyPressEvent(QKeyEvent* e) override
	{
		if (e->key() == Qt::Key_Return || e->key() == Qt::Key_Enter || e->key() == Qt::Key_Space)
		{
			activateItem(currentItem());
			return;
		}
		if (e->key() == Qt::Key_Escape)
		{
			if (auto* view = static_cast<QWidget*>(host().currentView()))
				view->setFocus();
			return;
		}
		if (e->key() == Qt::Key_W && (e->modifiers() & Qt::ControlModifier))
		{
			const int i = g_tabs->indexOf(this);
			if (i >= 0)
			{
				g_tabs->removeTab(i);
				deleteLater();
			}
			return;
		}
		QTreeWidget::keyPressEvent(e);
	}
};

void ensureResultWin()
{
	if (g_resultWin)
		return;
	auto* w = new QWidget;
	w->setObjectName(QStringLiteral("NppGTagsResults"));
	auto* layout = new QVBoxLayout(w);
	layout->setContentsMargins(0, 0, 0, 0);
	g_tabs = new QTabWidget(w);
	g_tabs->setObjectName(QStringLiteral("tabs"));
	g_tabs->setTabsClosable(true);
	g_tabs->setDocumentMode(true);
	QObject::connect(g_tabs, &QTabWidget::tabCloseRequested, g_tabs, [](int i) {
		QWidget* tab = g_tabs->widget(i);
		g_tabs->removeTab(i);
		delete tab;
		if (g_tabs->count() == 0)
			host().npp(NPPM_DMMHIDE, 0, reinterpret_cast<LPARAM>(g_resultWin.data()));
	});
	layout->addWidget(g_tabs);
	g_resultWin = w;
	g_dockData.hClient = w;
	g_dockData.pszName = "NppGTags";
	g_dockData.dlgID = kDlgId;
	g_dockData.uMask = DWS_DF_CONT_BOTTOM;
	g_dockData.pszModuleName = "NppGTags.so";
	host().npp(NPPM_DMMREGASDCKDLG, 0, reinterpret_cast<LPARAM>(&g_dockData));
}

QString header(const Cmd& cmd, int hits, int files)
{
	QString h = QStringLiteral("%1 \"%2\"").arg(QLatin1String(kCmdName[cmd.id]), cmd.tag);
	if (cmd.re || cmd.ic)
	{
		QStringList opts;
		if (cmd.re)
			opts << QStringLiteral("regexp");
		if (cmd.ic)
			opts << QStringLiteral("ignore case");
		h += QStringLiteral(" (") + opts.join(QStringLiteral(", ")) + QLatin1Char(')');
	}
	if (cmd.id == FIND_FILE)
		h += hits == 1 ? QStringLiteral(" (1 hit)") : QStringLiteral(" (%1 hits)").arg(hits);
	else
		h += QStringLiteral(" (%1 in %2)").arg(hits == 1 ? QStringLiteral("1 hit") : QStringLiteral("%1 hits").arg(hits),
			files == 1 ? QStringLiteral("1 file") : QStringLiteral("%1 files").arg(files));
	return h + QStringLiteral(" in \"%1\"").arg(cmd.db->path);
}

bool filtered(const DbConfig& cfg, const QString& dbPath, const QString& entry)
{
	if (!cfg.usePathFilter)
		return false;
	const QString path = QFileInfo(entry).isRelative() ? dbPath + QLatin1Char('/') + entry : entry;
	for (const QString& f : cfg.pathFilters)
	{
		const QString filter = QDir::cleanPath(QFileInfo(f).isRelative() ? dbPath + QLatin1Char('/') + f : f);
		if (QDir::cleanPath(path).startsWith(filter + QLatin1Char('/')))
			return true;
	}
	return false;
}

// shows the result in a tab (a search done again replaces its tab); false when nothing is left to show
bool showResult(const CmdPtr& cmd)
{
	const DbConfig& cfg = cmd->db->cfg;
	auto* tree = new ResultTree;
	tree->setObjectName(QStringLiteral("results"));
	tree->setHeaderHidden(true);
	tree->setColumnCount(1);
	tree->setProperty("dbPath", cmd->db->path);
	tree->setProperty("tag", cmd->tag);
	tree->setProperty("ic", cmd->ic);
	tree->setProperty("cmd", static_cast<int>(cmd->id));
	QObject::connect(tree, &QTreeWidget::itemActivated, tree, [](QTreeWidgetItem* item, int) { activateItem(item); });
	int hits = 0;
	int files = 0;
	const QStringList lines = cmd->output.split(QLatin1Char('\n'), Qt::SkipEmptyParts);
	if (cmd->id == FIND_FILE)
	{
		for (QString line : lines)
		{
			line = line.trimmed();
			if (line.isEmpty() || filtered(cfg, cmd->db->path, line))
				continue;
			auto* item = new QTreeWidgetItem(tree, { line });
			item->setData(0, Qt::UserRole, line);
			++hits;
		}
		files = hits;
	}
	else
	{
		// file:line:text
		bool filterReoccurring = false;
		if (cmd->id == FIND_DEFINITION && cfg.useLibDb)
			for (const QString& lib : cfg.libDbPaths)
				if (cmd->db->path.startsWith(QDir::cleanPath(lib)))
					filterReoccurring = true;
		std::set<QString> seen;
		QTreeWidgetItem* fileItem = nullptr;
		QString previous;
		bool previousFiltered = false;
		for (const QString& line : lines)
		{
			const int c1 = line.indexOf(QLatin1Char(':'));
			const int c2 = c1 < 0 ? -1 : line.indexOf(QLatin1Char(':'), c1 + 1);
			if (c2 < 0)
				return false;
			const QString file = line.left(c1);
			const int number = line.mid(c1 + 1, c2 - c1 - 1).toInt();
			const QString text = line.mid(c2 + 1).trimmed();
			if (file != previous)
			{
				previous = file;
				previousFiltered = filtered(cfg, cmd->db->path, file);
				if (!previousFiltered)
				{
					fileItem = new QTreeWidgetItem(tree, { file });
					fileItem->setData(0, Qt::UserRole, file);
					fileItem->setData(0, Qt::UserRole + 1, 0);
					QFont bold = fileItem->font(0);
					bold.setBold(true);
					fileItem->setFont(0, bold);
					++files;
				}
			}
			if (previousFiltered)
				continue;
			if (filterReoccurring && !seen.insert(line).second)
				continue;
			auto* item = new QTreeWidgetItem(fileItem, { QStringLiteral("line %1:\t%2").arg(number).arg(text) });
			item->setData(0, Qt::UserRole, file);
			item->setData(0, Qt::UserRole + 1, number);
			++hits;
		}
		tree->expandAll();
	}
	if (hits == 0)
	{
		delete tree;
		return false;
	}
	ensureResultWin();
	auto* page = new QWidget;
	page->setProperty("key", QStringLiteral("%1|%2|%3").arg(cmd->id).arg(cmd->tag, cmd->db->path));
	auto* layout = new QVBoxLayout(page);
	layout->setContentsMargins(2, 2, 2, 2);
	auto* label = new QLabel(header(*cmd, hits, files), page);
	label->setObjectName(QStringLiteral("header"));
	label->setTextInteractionFlags(Qt::TextSelectableByMouse);
	layout->addWidget(label);
	layout->addWidget(tree);
	tree->setParent(page);
	// the same search again: its tab replaced
	for (int i = 0; i < g_tabs->count(); ++i)
		if (g_tabs->widget(i)->property("key") == page->property("key"))
		{
			QWidget* old = g_tabs->widget(i);
			g_tabs->removeTab(i);
			delete old;
			break;
		}
	const int index = g_tabs->addTab(page, cmd->tag);
	g_tabs->setTabToolTip(index, label->text());
	g_tabs->setCurrentIndex(index);
	host().npp(NPPM_DMMSHOW, 0, reinterpret_cast<LPARAM>(g_resultWin.data()));
	tree->setCurrentItem(tree->topLevelItem(0));
	tree->setFocus();
	return true;
}

void showResultCB(const CmdPtr& cmd)
{
	if (cmd->status == Cmd::OK)
	{
		if (!cmd->output.trimmed().isEmpty())
		{
			if (showResult(cmd))
				return;
		}
		messageBox(QString::fromLatin1(kCmdName[cmd->id]), QStringLiteral("\"%1\" not found.").arg(cmd->tag));
		return;
	}
	reportFailure(cmd);
}

// a definition not found: searched as a symbol
void findCB(const CmdPtr& cmd)
{
	if (cmd->status == Cmd::OK && cmd->output.trimmed().isEmpty() && cmd->id == FIND_DEFINITION)
	{
		cmd->id = FIND_SYMBOL;
		run(cmd, showResultCB);
		return;
	}
	if (cmd->status == Cmd::OK && cmd->output.trimmed().isEmpty() && cmd->id == FIND_REFERENCE)
	{
		cmd->id = FIND_SYMBOL;
		run(cmd, showResultCB);
		return;
	}
	showResultCB(cmd);
}

// ---- databases for the commands (upstream getDatabase)

void createDatabaseAt(const QString& folder);

DbPtr getDatabase(bool writeEn = false, bool skipDialogs = false)
{
	DbPtr db = dbFor(currentFile());
	if (!db && !writeEn && g_settings.useDefDb && !g_settings.defDbPath.isEmpty())
		db = dbAt(g_settings.defDbPath);
	if (!db)
	{
		if (skipDialogs)
			return nullptr;
		if (writeEn)
		{
			messageBox(QString::fromLatin1(kPluginName), QStringLiteral("GTags database not found"));
			return nullptr;
		}
		if (!nplx::askYesNo(kPluginName, "GTags database not found.\n\nDo you want to create it?"))
			return nullptr;
		const QString folder = QFileDialog::getExistingDirectory(mainWindow(), QStringLiteral("Select the root folder of the database"),
			QFileInfo(currentFile()).absolutePath());
		if (!folder.isEmpty())
			createDatabaseAt(folder);
		return nullptr;
	}
	if (db->busy)
	{
		if (!skipDialogs)
			messageBox(QString::fromLatin1(kPluginName), QStringLiteral("Database at\n\"%1\"\nis currently in use.\nPlease try again later.").arg(db->path));
		return nullptr;
	}
	return db;
}

void dbWriteCB(const CmdPtr& cmd)
{
	if (cmd->status != Cmd::OK)
	{
		if (cmd->id == CREATE_DATABASE && !dbExistsIn(cmd->db->path))
			g_dbs.erase(std::remove(g_dbs.begin(), g_dbs.end(), cmd->db), g_dbs.end());
		if (cmd->status != Cmd::CANCELLED)
			reportFailure(cmd);
		return;
	}
	if (!cmd->errors.isEmpty() && cmd->id == CREATE_DATABASE)
		messageBox(QString::fromLatin1(kCmdName[cmd->id]), cmd->errors, true);
}

void createDatabaseAt(const QString& folder)
{
	DbPtr db = registerDb(folder);
	auto cmd = std::make_shared<Cmd>();
	cmd->id = CREATE_DATABASE;
	cmd->db = db;
	run(cmd, dbWriteCB);
}

// ---- the search window (upstream SearchWin): the word to look for, with completion

QPointer<QDialog> g_searchWin;

void showSearchWin(CmdId id, const QString& initial, bool enableRE = true)
{
	DbPtr db = getDatabase();
	if (!db)
		return;
	if (g_searchWin)
		g_searchWin->close();
	auto* dlg = new QDialog(mainWindow());
	g_searchWin = dlg;
	dlg->setObjectName(QStringLiteral("NppGTagsSearch"));
	dlg->setAttribute(Qt::WA_DeleteOnClose);
	dlg->setWindowTitle(QString::fromLatin1(kCmdName[id]) + QStringLiteral(" - \"") + db->path + QLatin1Char('"'));
	auto* layout = new QVBoxLayout(dlg);
	auto* edit = new QComboBox(dlg);
	edit->setObjectName(QStringLiteral("search"));
	edit->setEditable(true);
	edit->setInsertPolicy(QComboBox::NoInsert);
	edit->setEditText(initial);
	edit->setMinimumWidth(400);
	layout->addWidget(edit);
	auto* row = new QHBoxLayout;
	auto* re = new QCheckBox(QStringLiteral("&RegExp"), dlg);
	re->setObjectName(QStringLiteral("regexp"));
	re->setChecked(g_settings.re && enableRE);
	re->setEnabled(enableRE);
	auto* ic = new QCheckBox(QStringLiteral("Match &case"), dlg); // upstream: "Match Case", the inverse of Ignore Case
	ic->setObjectName(QStringLiteral("matchCase"));
	ic->setChecked(!g_settings.ic);
	row->addWidget(re);
	row->addWidget(ic);
	row->addStretch();
	auto* ok = new QPushButton(QStringLiteral("OK"), dlg);
	ok->setObjectName(QStringLiteral("ok"));
	ok->setDefault(true);
	row->addWidget(ok);
	layout->addLayout(row);
	// completion of what is typed, from the database (upstream: the auto-complete commands as one types)
	auto* model = new QStringListModel(dlg);
	auto* completer = new QCompleter(model, dlg);
	completer->setCaseSensitivity(Qt::CaseInsensitive);
	edit->setCompleter(completer);
	auto* timer = new QTimer(dlg);
	timer->setSingleShot(true);
	timer->setInterval(250);
	QObject::connect(edit, &QComboBox::editTextChanged, timer, qOverload<>(&QTimer::start));
	QObject::connect(timer, &QTimer::timeout, dlg, [id, db, edit, ic, model, dlg] {
		const QString text = edit->currentText();
		if (text.isEmpty() || db->busy || id == GREP || id == GREP_TEXT)
			return;
		auto cmd = std::make_shared<Cmd>();
		cmd->id = id == FIND_FILE ? AUTOCOMPLETE_FILE : (id == FIND_DEFINITION ? AUTOCOMPLETE : AUTOCOMPLETE_SYMBOL);
		cmd->db = db;
		cmd->tag = id == FIND_FILE ? QStringLiteral("/") + text : text;
		cmd->ic = !ic->isChecked();
		cmd->skipLibs = true;
		QPointer<QDialog> alive(dlg);
		run(cmd, [alive, model](const CmdPtr& c) {
			if (!alive || c->status != Cmd::OK)
				return;
			model->setStringList(c->output.split(QLatin1Char('\n'), Qt::SkipEmptyParts));
		});
	});
	QObject::connect(ok, &QPushButton::clicked, dlg, [id, db, edit, re, ic, dlg] {
		const QString tag = edit->currentText();
		if (tag.isEmpty())
			return;
		g_settings.re = re->isChecked() || (g_settings.re && !re->isEnabled());
		g_settings.ic = !ic->isChecked();
		g_settings.dirty = true;
		auto cmd = std::make_shared<Cmd>();
		cmd->id = id;
		cmd->db = db;
		cmd->tag = tag;
		cmd->ic = !ic->isChecked();
		cmd->re = re->isEnabled() && re->isChecked();
		if (!g_settings.keepSearchWinOpen)
			dlg->close();
		run(cmd, id == FIND_DEFINITION || id == FIND_REFERENCE ? Completion(findCB) : Completion(showResultCB));
	});
	dlg->show();
	edit->setFocus();
	edit->lineEdit()->selectAll();
}

// ---- the commands

void search(CmdId id, const QString& tag, const DbPtr& db, Completion done)
{
	auto cmd = std::make_shared<Cmd>();
	cmd->id = id;
	cmd->db = db;
	cmd->tag = tag;
	cmd->ic = g_settings.ic;
	run(cmd, std::move(done));
}

void showAutoComplete(const QStringList& words, int typed)
{
	if (words.isEmpty())
		return;
	QStringList sorted = words;
	sorted.removeDuplicates();
	sorted.sort(Qt::CaseInsensitive);
	const QByteArray list = sorted.join(QLatin1Char('\n')).toUtf8();
	host().sci(SCI_AUTOCSETSEPARATOR, '\n');
	host().sci(SCI_AUTOCSETIGNORECASE, g_settings.ic ? 1 : 0);
	host().sci(SCI_AUTOCSETORDER, SC_ORDER_PRESORTED);
	host().sci(SCI_AUTOCSHOW, static_cast<WPARAM>(typed), reinterpret_cast<LPARAM>(list.constData()));
}

void autoComplete(bool autorun)
{
	const QString tag = getSelection(true, PARTIAL_SELECT, false);
	if (tag.isEmpty())
		return;
	DbPtr db = getDatabase(false, autorun);
	if (!db)
		return;
	const int typed = static_cast<int>(tag.toUtf8().size());
	auto first = std::make_shared<Cmd>();
	first->id = AUTOCOMPLETE;
	first->db = db;
	first->tag = tag;
	first->ic = g_settings.ic;
	first->autorun = autorun;
	// definitions, then symbols (upstream halfComplCB)
	run(first, [typed](const CmdPtr& cmd) {
		if (cmd->status != Cmd::OK)
		{
			if (!cmd->autorun)
				reportFailure(cmd);
			return;
		}
		const QStringList defs = cmd->output.split(QLatin1Char('\n'), Qt::SkipEmptyParts);
		cmd->id = AUTOCOMPLETE_SYMBOL;
		cmd->output.clear();
		run(cmd, [defs, typed](const CmdPtr& c) {
			QStringList all = defs;
			if (c->status == Cmd::OK)
				all += c->output.split(QLatin1Char('\n'), Qt::SkipEmptyParts);
			showAutoComplete(all, typed);
		});
	});
}

void cmdAutoComplete() { autoComplete(false); }

void cmdAutoCompleteFile()
{
	const QString tag = getSelection(true, PARTIAL_SELECT, false);
	if (tag.isEmpty())
		return;
	DbPtr db = getDatabase();
	if (!db)
		return;
	const int typed = static_cast<int>(tag.toUtf8().size());
	search(AUTOCOMPLETE_FILE, QStringLiteral("/") + tag, db, [typed](const CmdPtr& cmd) {
		if (cmd->status != Cmd::OK)
		{
			reportFailure(cmd);
			return;
		}
		// the file names, as upstream's LineParser: the name part only
		QStringList names;
		for (const QString& line : cmd->output.split(QLatin1Char('\n'), Qt::SkipEmptyParts))
			names << QFileInfo(line).fileName();
		showAutoComplete(names, typed);
	});
}

// the results window focused: searches in its database, the tag being its selection
bool resultWinFocused()
{
	return g_resultWin && g_resultWin->isVisible() && g_resultWin->isAncestorOf(QApplication::focusWidget());
}

void findCommand(CmdId id, Completion done, WordSelection selection = FULL_SELECT)
{
	QString tag;
	DbPtr db;
	if (resultWinFocused())
	{
		auto* tree = qobject_cast<QTreeWidget*>(QApplication::focusWidget());
		if (tree && tree->currentItem())
		{
			// the item's text: a file name, or the line's text
			const QString text = tree->currentItem()->text(0);
			tag = text.contains(QLatin1Char('\t')) ? QString() : text;
			db = dbAt(tree->property("dbPath").toString());
		}
	}
	if (tag.isEmpty())
	{
		tag = getSelection(false, selection);
		db = nullptr;
	}
	if (tag.isEmpty())
	{
		const QString initial = id == FIND_FILE ? QFileInfo(currentFile()).completeBaseName() : QString();
		showSearchWin(id, initial, id != FIND_DEFINITION && id != FIND_REFERENCE);
		return;
	}
	if (!db)
		db = getDatabase();
	if (!db)
		return;
	if (id == FIND_REFERENCE && db->cfg.parser == 1)
	{
		messageBox(QString::fromLatin1(kPluginName), QStringLiteral("Ctags parser doesn't support reference search"));
		return;
	}
	search(id, tag, db, std::move(done));
}

void cmdFindFile() { findCommand(FIND_FILE, showResultCB, DONT_SELECT); }
void cmdFindDefinition() { findCommand(FIND_DEFINITION, findCB); }
void cmdFindReference() { findCommand(FIND_REFERENCE, findCB); }
void cmdSearchSrc() { findCommand(GREP, showResultCB); }
void cmdSearchOther() { findCommand(GREP_TEXT, showResultCB); }

FuncItem g_menu[21];
const int kIgnoreCaseItem = 8;

void cmdIgnoreCase()
{
	g_settings.ic = !g_settings.ic;
	host().setMenuCheck(g_menu[kIgnoreCaseItem], g_settings.ic);
	g_settings.dirty = true;
}

void cmdCreateDatabase()
{
	DbPtr db = dbFor(currentFile());
	if (db)
	{
		if (db->busy)
		{
			messageBox(QString::fromLatin1(kPluginName), QStringLiteral("Database at\n\"%1\"\nis currently in use.\nPlease try again later.").arg(db->path));
			return;
		}
		if (!nplx::askYesNo(kPluginName, QStringLiteral("Database at\n\"%1\"\nexists.\nRe-create?").arg(db->path).toStdString()))
			return;
		createDatabaseAt(db->path);
		return;
	}
	const QString start = currentFile().isEmpty() ? QDir::homePath() : QFileInfo(currentFile()).absolutePath();
	const QString folder = QFileDialog::getExistingDirectory(mainWindow(), QStringLiteral("Select the root folder of the database"), start);
	if (!folder.isEmpty())
		createDatabaseAt(folder);
}

void cmdDeleteDatabase()
{
	DbPtr db = getDatabase(true);
	if (!db)
		return;
	if (!nplx::askYesNo(kPluginName, QStringLiteral("Delete database from\n\"%1\"?").arg(db->path).toStdString()))
		return;
	if (deleteDb(db))
		messageBox(QString::fromLatin1(kPluginName), QStringLiteral("GTags database deleted"));
	else
		messageBox(QString::fromLatin1(kPluginName), QStringLiteral("Deleting database failed, is it read-only?"), true);
}

void cmdToggleWindowsFocus()
{
	QWidget* focus = QApplication::focusWidget();
	auto* editor = static_cast<QWidget*>(host().currentView());
	auto focusResults = [] {
		if (!g_resultWin || !g_resultWin->isVisible() || !g_tabs || !g_tabs->currentWidget())
			return false;
		if (auto* tree = g_tabs->currentWidget()->findChild<QTreeWidget*>())
			tree->setFocus();
		return true;
	};
	auto focusSearch = [] {
		if (!g_searchWin)
			return false;
		g_searchWin->activateWindow();
		g_searchWin->findChild<QComboBox*>()->setFocus();
		return true;
	};
	if (focus == editor)
	{
		if (!focusResults() && !focusSearch())
			editor->setFocus();
	}
	else if (resultWinFocused())
	{
		if (!focusSearch())
			editor->setFocus();
	}
	else
		editor->setFocus();
}

// ---- settings (upstream SettingsWin)

void dbConfigWidgets(QFormLayout* form, QWidget* parent, const DbConfig& cfg, std::function<void(DbConfig&)>& apply)
{
	auto* parser = new QComboBox(parent);
	parser->setObjectName(QStringLiteral("parser"));
	for (const char* p : kParsers)
		parser->addItem(QString::fromLatin1(p));
	parser->setCurrentIndex(cfg.parser);
	form->addRow(QStringLiteral("Code parser:"), parser);
	auto* autoUpdate = new QCheckBox(QStringLiteral("Auto update the database when a file is saved"), parent);
	autoUpdate->setObjectName(QStringLiteral("autoUpdate"));
	autoUpdate->setChecked(cfg.autoUpdate);
	form->addRow(autoUpdate);
	auto* useLib = new QCheckBox(QStringLiteral("Use library databases"), parent);
	useLib->setObjectName(QStringLiteral("useLibDb"));
	useLib->setChecked(cfg.useLibDb);
	form->addRow(useLib);
	auto* libs = new QPlainTextEdit(cfg.libDbPaths.join(QLatin1Char('\n')), parent);
	libs->setObjectName(QStringLiteral("libDbPaths"));
	libs->setMaximumHeight(70);
	form->addRow(QStringLiteral("Library databases (one a line):"), libs);
	auto* usePf = new QCheckBox(QStringLiteral("Leave out the results under these paths"), parent);
	usePf->setObjectName(QStringLiteral("usePathFilter"));
	usePf->setChecked(cfg.usePathFilter);
	form->addRow(usePf);
	auto* filters = new QPlainTextEdit(cfg.pathFilters.join(QLatin1Char('\n')), parent);
	filters->setObjectName(QStringLiteral("pathFilters"));
	filters->setMaximumHeight(70);
	form->addRow(QStringLiteral("Path filters (one a line):"), filters);
	apply = [=](DbConfig& c) {
		c.parser = parser->currentIndex();
		c.autoUpdate = autoUpdate->isChecked();
		c.useLibDb = useLib->isChecked();
		c.libDbPaths = libs->toPlainText().split(QLatin1Char('\n'), Qt::SkipEmptyParts);
		c.usePathFilter = usePf->isChecked();
		c.pathFilters = filters->toPlainText().split(QLatin1Char('\n'), Qt::SkipEmptyParts);
	};
}

void cmdSettings()
{
	if (g_searchWin)
		g_searchWin->close();
	DbPtr db = dbFor(currentFile());
	if (db && db->busy)
	{
		messageBox(QString::fromLatin1(kPluginName), QStringLiteral("Database at\n\"%1\"\nis currently in use.\nIts config cannot be modified at the moment.").arg(db->path));
		db = nullptr;
	}
	QDialog dlg(mainWindow());
	dlg.setObjectName(QStringLiteral("NppGTagsSettings"));
	dlg.setWindowTitle(QStringLiteral("NppGTags Settings"));
	auto* layout = new QVBoxLayout(&dlg);
	auto* general = new QGroupBox(QStringLiteral("General"), &dlg);
	auto* gform = new QFormLayout(general);
	auto* keepOpen = new QCheckBox(QStringLiteral("Keep the search window open after a search"), general);
	keepOpen->setObjectName(QStringLiteral("keepSearchWinOpen"));
	keepOpen->setChecked(g_settings.keepSearchWinOpen);
	gform->addRow(keepOpen);
	auto* trigger = new QSpinBox(general);
	trigger->setObjectName(QStringLiteral("triggerAutocmplAfter"));
	trigger->setRange(0, 9);
	trigger->setSpecialValueText(QStringLiteral("off"));
	trigger->setValue(g_settings.triggerAutocmplAfter);
	gform->addRow(QStringLiteral("Auto-complete after typed characters:"), trigger);
	auto* useDef = new QCheckBox(QStringLiteral("Use a default database when none is found"), general);
	useDef->setObjectName(QStringLiteral("useDefDb"));
	useDef->setChecked(g_settings.useDefDb);
	gform->addRow(useDef);
	auto* defPath = new QLineEdit(g_settings.defDbPath, general);
	defPath->setObjectName(QStringLiteral("defDbPath"));
	gform->addRow(QStringLiteral("Default database:"), defPath);
	auto* bin = new QLineEdit(g_settings.binariesPath, general);
	bin->setObjectName(QStringLiteral("binariesPath"));
	bin->setPlaceholderText(binary("global").isEmpty() ? QStringLiteral("GNU Global not found") : QFileInfo(binary("global")).absolutePath());
	gform->addRow(QStringLiteral("GNU Global folder:"), bin);
	layout->addWidget(general);
	auto* generic = new QGroupBox(QStringLiteral("Defaults for new databases"), &dlg);
	auto* genForm = new QFormLayout(generic);
	std::function<void(DbConfig&)> applyGeneric, applyDb;
	dbConfigWidgets(genForm, generic, g_settings.genericDbCfg, applyGeneric);
	layout->addWidget(generic);
	if (db)
	{
		auto* dbBox = new QGroupBox(QStringLiteral("Database \"%1\"").arg(db->path), &dlg);
		dbBox->setObjectName(QStringLiteral("database"));
		auto* dbForm = new QFormLayout(dbBox);
		dbConfigWidgets(dbForm, dbBox, db->cfg, applyDb);
		layout->addWidget(dbBox);
	}
	auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
	layout->addWidget(buttons);
	QObject::connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
	QObject::connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
	if (dlg.exec() != QDialog::Accepted)
		return;
	g_settings.keepSearchWinOpen = keepOpen->isChecked();
	g_settings.triggerAutocmplAfter = trigger->value();
	g_settings.useDefDb = useDef->isChecked();
	g_settings.defDbPath = defPath->text();
	g_settings.binariesPath = bin->text();
	applyGeneric(g_settings.genericDbCfg);
	g_settings.save();
	if (db)
	{
		const int oldParser = db->cfg.parser;
		applyDb(db->cfg);
		db->saveCfg();
		if (db->cfg.parser != oldParser
			&& nplx::askYesNo(kPluginName, "Database code parser changed.\nRe-create the database now?"))
			createDatabaseAt(db->path);
	}
}

void cmdAbout()
{
	auto cmd = std::make_shared<Cmd>();
	cmd->id = VERSION;
	run(cmd, [](const CmdPtr& c) {
		QString text = QStringLiteral("GNU Global front end. GNU GPL v2.\nCurrent GNU Global version:\n");
		text += c->status == Cmd::OK ? c->output.trimmed() : (c->errors.isEmpty() ? QStringLiteral("VERSION READ FAILED") : c->errors);
		nplx::showAbout(NPLX_PORT_INFO, text.toStdString());
	});
}

// ---- the database kept up to date (upstream OnFileChange)

void onFileChange(const QString& file)
{
	if (file.isEmpty())
		return;
	QDir dir = QFileInfo(file).absoluteDir();
	while (true)
	{
		if (dbExistsIn(dir.path()))
		{
			DbPtr db = dbAt(dir.path());
			if (db && db->cfg.autoUpdate && !db->busy)
			{
				auto cmd = std::make_shared<Cmd>();
				cmd->id = UPDATE_SINGLE;
				cmd->db = db;
				cmd->file = QDir(db->path).relativeFilePath(file);
				run(cmd, [](const CmdPtr& c) {
					if (c->status == Cmd::RUN_ERROR)
						reportFailure(c);
				});
			}
		}
		if (!dir.cdUp())
			break;
	}
}

void setItem(int i, const char* name, PFUNCPLUGINCMD fn)
{
	nplx::setItemName(g_menu[i], name);
	g_menu[i]._pFunc = fn;
}

FuncItem* menuItems()
{
	static bool done = false;
	if (!done)
	{
		done = true;
		setItem(0, kCmdName[AUTOCOMPLETE], cmdAutoComplete);
		setItem(1, kCmdName[AUTOCOMPLETE_FILE], cmdAutoCompleteFile);
		setItem(2, kCmdName[FIND_FILE], cmdFindFile);
		setItem(3, kCmdName[FIND_DEFINITION], cmdFindDefinition);
		setItem(4, kCmdName[FIND_REFERENCE], cmdFindReference);
		setItem(5, kCmdName[GREP], cmdSearchSrc);
		setItem(6, kCmdName[GREP_TEXT], cmdSearchOther);
		setItem(kIgnoreCaseItem, "Ignore Case", cmdIgnoreCase);
		setItem(10, "Go Back", goBack);
		setItem(11, "Go Forward", goForward);
		setItem(13, kCmdName[CREATE_DATABASE], cmdCreateDatabase);
		setItem(14, "Delete Database", cmdDeleteDatabase);
		setItem(16, "Toggle Windows Focus", cmdToggleWindowsFocus);
		setItem(18, "Settings...", cmdSettings);
		setItem(20, "About...", cmdAbout);
	}
	return g_menu;
}

bool g_ready = false;
QString g_renamedFrom;

void onNotify(SCNotification* n)
{
	if (n->nmhdr.hwndFrom == host().data()._nppHandle)
	{
		switch (n->nmhdr.code)
		{
			case NPPN_READY:
				g_settings.load();
				if (!QFileInfo::exists(g_settings.file()))
					g_settings.save();
				host().setMenuCheck(g_menu[kIgnoreCaseItem], g_settings.ic);
				g_ready = true;
				break;
			case NPPN_FILESAVED:
				if (g_ready)
					onFileChange(QString::fromStdString(host().pathOfBuffer(static_cast<UINT_PTR>(n->nmhdr.idFrom))));
				break;
			case NPPN_FILEBEFORERENAME:
			case NPPN_FILEBEFOREDELETE:
				g_renamedFrom = QString::fromStdString(host().pathOfBuffer(static_cast<UINT_PTR>(n->nmhdr.idFrom)));
				break;
			case NPPN_FILERENAMECANCEL:
			case NPPN_FILEDELETEFAILED:
				g_renamedFrom.clear();
				break;
			case NPPN_FILERENAMED:
				if (g_ready)
				{
					onFileChange(QString::fromStdString(host().pathOfBuffer(static_cast<UINT_PTR>(n->nmhdr.idFrom))));
					onFileChange(g_renamedFrom);
				}
				g_renamedFrom.clear();
				break;
			case NPPN_FILEDELETED:
				if (g_ready)
					onFileChange(g_renamedFrom);
				g_renamedFrom.clear();
				break;
			case NPPN_SHUTDOWN:
				g_ready = false;
				if (g_settings.dirty)
					g_settings.save();
				for (QProcess* p : g_running)
					p->kill();
				break;
			default: break;
		}
		return;
	}
	if (!g_ready)
		return;
	// auto-completion as one types (upstream OnUserInput)
	if (n->nmhdr.code == SCN_CHARADDED && g_settings.triggerAutocmplAfter > 0 && !host().sci(SCI_AUTOCACTIVE))
	{
		const Sci_Position pos = host().sci(SCI_GETCURRENTPOS);
		const Sci_Position start = host().sci(SCI_WORDSTARTPOSITION, static_cast<WPARAM>(pos), 1);
		if (pos - start >= g_settings.triggerAutocmplAfter)
			autoComplete(true);
	}
}

LRESULT onMessage(UINT, WPARAM, LPARAM) { return TRUE; }
} // namespace

// NPLX: for the tests
NPLX_PLUGIN_EXPORT int nplxGTagsBusy() { return static_cast<int>(g_running.size()); }
NPLX_PLUGIN_EXPORT void* nplxGTagsResults() { return g_resultWin.data(); }
NPLX_PLUGIN_EXPORT void nplxGTagsCreateDatabase(const char* folder) { createDatabaseAt(QString::fromUtf8(folder)); }
NPLX_PLUGIN_EXPORT void nplxGTagsReloadSettings() { g_settings.load(); }

NPLX_PLUGIN_ENTRY_POINTS(kPluginName, menuItems(), 21, onNotify, onMessage)
