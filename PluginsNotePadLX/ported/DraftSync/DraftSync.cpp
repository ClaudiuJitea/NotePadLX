// NotePadLX rewrite of DraftSync 0.1.0.0 by Mohammed Belarrem (C#, MIT), https://github.com/belarrem/DraftSync
//
// Scratch notes synced across machines through a shared folder (a Dropbox, Nextcloud, Syncthing, Google Drive...
// folder): New Synced Note creates "<adjective>-<noun>.txt" in the folder and opens it; notes are saved automatically
// (after AutoSaveDelaySec of quiet, at the latest every MaxAutoSaveDelaySec); the folder is watched (file system
// events and polling every PollIntervalSec) so notes made on another machine open by themselves and notes changed
// there reload silently (the shown one keeps its caret and scroll position); a note deleted elsewhere stops syncing.
// Closing a note asks Dismiss (close here, keep the file), Delete Everywhere or Cancel; an empty, never edited note
// is just deleted. Save As outside the folder "graduates" a note (removed from the folder), inside it renames it.
// Every note has <folder>/.draftsync/<name>.meta.json (name, createdBy, createdAt, lastModifiedBy, lastModifiedAt,
// deleted); dismissed notes are listed in <config>/DraftSync/DraftSync.dismissed.json; the settings are in
// <config>/DraftSync/DraftSync.ini [DraftSync], as upstream. On start-up (after StartupDelaySec) every note of the
// folder that is not dismissed or deleted opens.
//
// NPLX: upstream also turns the host's Ctrl+N into "New Synced Note" by hooking the keyboard; here New Synced Note
// has its own shortcut (Ctrl+Alt+N, as upstream's menu item) and Ctrl+N keeps making ordinary tabs. Open Sync Folder
// opens the desktop's file manager. Paths compare case-sensitively. An unconfigured sync folder is reported in the
// status bar at start-up (upstream: a message box).

#include <QCheckBox>
#include <QDateTime>
#include <QDesktopServices>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFileSystemWatcher>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QSysInfo>
#include <QTimeZone>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QMap>
#include <QMessageBox>
#include <QPushButton>
#include <QRandomGenerator>
#include <QSaveFile>
#include <QSet>
#include <QSpinBox>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>

#include <memory>
#include <string>

#include "NplxPluginKit.h"
#include "menuCmdID.h"

using nplx::host;

namespace
{
constexpr const char* kName = "DraftSync";

QString configDir() { return QString::fromStdString(host().pluginsConfigDir()) + QStringLiteral("/DraftSync"); }
QWidget* mainWindow() { return static_cast<QWidget*>(host().data()._nppHandle); }
QString nowIso() { return QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs); }

void info(const QString& text, bool warning = false) { nplx::messageBox(kName, text.toStdString(), warning); }

// ------------------------------------------------------------------------------------------------- settings

struct Settings
{
	QString syncFolder, machineId, fileExtension = QStringLiteral(".txt");
	int autoSaveDelaySec = 3, maxAutoSaveDelaySec = 10, pollIntervalSec = 5, startupDelaySec = 5;
	bool openRemoteTabsAutomatically = true;

	bool valid() const { return !syncFolder.trimmed().isEmpty() && QFileInfo(syncFolder).isDir(); }
	QString metaFolder() const { return syncFolder + QStringLiteral("/.draftsync"); }

	void load()
	{
		nplx::Settings ini("DraftSync/DraftSync");
		ini.load();
		auto s = [&](const char* k, const QString& d) { return QString::fromStdString(ini.get("DraftSync", k, d.toStdString())); };
		auto i = [&](const char* k, int d) { return ini.getInt("DraftSync", k, d); };
		syncFolder = s("SyncFolder", QString());
		machineId = s("MachineId", QString());
		fileExtension = s("FileExtension", QStringLiteral(".txt"));
		if (fileExtension.isEmpty())
			fileExtension = QStringLiteral(".txt");
		autoSaveDelaySec = std::max(1, i("AutoSaveDelaySec", 3));
		maxAutoSaveDelaySec = std::max(1, i("MaxAutoSaveDelaySec", 10));
		pollIntervalSec = std::max(1, i("PollIntervalSec", 5));
		startupDelaySec = std::max(0, i("StartupDelaySec", 5));
		const QString open = s("OpenRemoteTabsAutomatically", QStringLiteral("true")).toLower();
		openRemoteTabsAutomatically = open == QLatin1String("true") || open == QLatin1String("1") || open == QLatin1String("yes");
	}

	void save() const
	{
		QDir().mkpath(configDir());
		nplx::Settings ini("DraftSync/DraftSync");
		ini.load();
		ini.set("DraftSync", "SyncFolder", syncFolder.toStdString());
		ini.set("DraftSync", "MachineId", machineId.toStdString());
		ini.set("DraftSync", "FileExtension", fileExtension.toStdString());
		ini.setInt("DraftSync", "AutoSaveDelaySec", autoSaveDelaySec);
		ini.setInt("DraftSync", "MaxAutoSaveDelaySec", maxAutoSaveDelaySec);
		ini.setInt("DraftSync", "PollIntervalSec", pollIntervalSec);
		ini.setInt("DraftSync", "StartupDelaySec", startupDelaySec);
		ini.set("DraftSync", "OpenRemoteTabsAutomatically", openRemoteTabsAutomatically ? "true" : "false");
		ini.save();
	}

	static QString generateMachineId()
	{
		return QSysInfo::machineHostName() + QLatin1Char('-') + QStringLiteral("%1").arg(QRandomGenerator::global()->bounded(0x10000), 4, 16, QLatin1Char('0'));
	}
} g_settings;

// --------------------------------------------------------------------------------------------- names, meta

const char* const kAdjectives[] = { "fuzzy", "turbo", "cosmic", "sneaky", "dizzy", "velvet", "neon", "quantum", "sleepy", "grumpy", "wobbly", "zesty",
	"crispy", "phantom", "solar", "atomic", "rusty", "bouncy", "mystic", "pixel", "copper", "frozen", "golden", "hollow", "ivory", "jolly", "lunar",
	"marble", "nimble", "orange", "plucky", "quirky", "rapid", "silver", "tangy", "ultra", "vivid", "wicked", "zippy", "amber", "blazing", "chunky",
	"dapper", "eager", "frosty", "gentle", "hasty", "icy", "jazzy", "keen", "lanky", "mellow", "nutty", "olive", "peppy", "quaint", "rosy", "spicy",
	"toasty", "urban", "witty", "young", "zealous", "bold", "calm", "dark", "easy", "fair", "glad", "hazy", "idle", "jumpy", "kind", "lazy", "mild",
	"neat", "odd", "pale", "quiet", "rich", "safe", "tall", "vast", "warm", "extra", "fresh", "grand", "happy", "iron", "lucky", "magic", "noble",
	"opal", "proud", "royal", "sharp", "swift", "tough", "wise", "brave", "coral", "dusty", "elfin", "fiery", "giddy", "hefty", "itchy", "jiffy",
	"knack", "lofty", "merry", "nerdy", "onyx", "perky", "rebel", "smoky", "timid", "stark", "wacky", "yappy", "agile", "breezy", "classy",
	"dazzling", "eclectic", "flashy", "glossy", "honest", "brash", "lively", "moody", "noisy", "ornate", "punchy", "ritzy", "snappy", "trendy",
	"unique", "velvety", "wavy", "xenial", "youthful", "zappy", "artsy", "bubbly", "cheeky", "dreamy", "edgy", "funky", "gloomy", "hippy", "indie",
	"spry", "kooky", "loopy", "misty", "nifty", "outlaw", "prissy", "balmy", "rowdy", "sassy", "tidy", "upbeat", "vexed", "weary", "xeric",
	"wiry", "ashen", "beefy", "crisp", "damp", "earthy", "flaky", "gaudy", "husky", "inky", "juicy", "lithe", "leafy", "murky", "nervy",
	"ornery", "pithy", "queasy", "rustic", "silky", "tacky", "unruly", "vapid", "wordy", "exact", "tawny", "zonal", "astral", "bendy", "plush",
	"mossy" };
const char* const kNouns[] = { "lobster", "pancake", "waffle", "thunder", "mango", "donut", "falcon", "cactus", "penguin", "pretzel", "walrus", "badger",
	"turnip", "rocket", "pebble", "dragon", "otter", "pickle", "comet", "acorn", "biscuit", "candle", "dagger", "eclipse", "ferret", "goblin", "hammer",
	"igloo", "jigsaw", "kettle", "lantern", "muffin", "nebula", "orchid", "parrot", "quasar", "raven", "sphinx", "teapot", "urchin", "violin",
	"whistle", "yeti", "zephyr", "anchor", "button", "cobalt", "delta", "ember", "flagon", "gazelle", "hermit", "indigo", "jackal", "kitten", "lemon",
	"marmot", "napkin", "ocelot", "pirate", "quiver", "riddle", "saddle", "tangle", "unison", "vortex", "wombat", "bobcat", "summit", "tablet",
	"gadget", "helmet", "insect", "jersey", "kernel", "lizard", "magnet", "nickel", "osprey", "piston", "raptor", "shovel", "tinker", "vessel", "wasp",
	"carbon", "drifter", "gibbon", "hobbit", "impala", "jumble", "kennel", "llama", "moose", "newt", "oyster", "puffin", "rascal", "socket", "toucan",
	"vulcan", "walnut", "zipper", "alpaca", "beetle", "condor", "donkey", "gopher", "hornet", "iguana", "jaguar", "koala", "lemur", "mantis",
	"narwhal", "okapi", "plover", "quokka", "ringer", "starling", "tundra", "uplift", "vapor", "wizard", "xenops", "yarrow", "zinnia", "turret",
	"barrel", "castle", "droplet", "engine", "fossil", "glacier", "harbor", "island", "jungle", "lagoon", "meadow", "noodle", "outpost", "portal",
	"quarry", "ripple", "shoal", "cavern", "pinnacle", "valley", "whorl", "zenith", "acrobat", "bandit", "capsule", "dancer", "enigma", "fanfare",
	"gemstone", "herald", "icon", "jester", "kestrel", "labyrinth", "mandolin", "nomad", "oracle", "phantom", "quartz", "ranger", "scepter", "tome",
	"utopia", "vanguard", "wanderer", "xylem", "yeoman", "zeal", "arbor", "blizzard", "crater", "druid", "fern", "grotto", "haven", "inlet",
	"jasper", "keystone", "lore", "mortar", "niche", "omen", "prism", "quill", "relic", "squall", "thrush", "umbra", "vesper", "wicket", "cobble" };

QString randomName()
{
	auto* rng = QRandomGenerator::global();
	return QString::fromLatin1(kAdjectives[rng->bounded(static_cast<int>(std::size(kAdjectives)))]) + QLatin1Char('-')
		+ QString::fromLatin1(kNouns[rng->bounded(static_cast<int>(std::size(kNouns)))]);
}

QString generateName()
{
	for (int i = 0; i < 100; ++i)
	{
		const QString n = randomName();
		if (!QFileInfo::exists(g_settings.syncFolder + QLatin1Char('/') + n + g_settings.fileExtension))
			return n;
	}
	return randomName() + QLatin1Char('-') + QString::number(QDateTime::currentMSecsSinceEpoch(), 16);
}

QString notePath(const QString& name) { return g_settings.syncFolder + QLatin1Char('/') + name + g_settings.fileExtension; }
QString metaPath(const QString& name) { return g_settings.metaFolder() + QLatin1Char('/') + name + QStringLiteral(".meta.json"); }
QString noteNameOf(const QString& path) { return QFileInfo(path).completeBaseName(); }
bool inSyncFolder(const QString& path)
{
	return g_settings.valid() && QFileInfo(path).absolutePath() == QFileInfo(g_settings.syncFolder).absoluteFilePath();
}

struct Meta
{
	QString name, createdBy, createdAt, lastModifiedBy, lastModifiedAt;
	bool deleted = false;
	bool valid = false;

	static Meta create(const QString& name)
	{
		const QString now = nowIso();
		return Meta{ name, g_settings.machineId, now, g_settings.machineId, now, false, true };
	}

	static Meta read(const QString& name)
	{
		QFile f(metaPath(name));
		if (!f.open(QIODevice::ReadOnly))
			return {};
		const QJsonObject o = QJsonDocument::fromJson(f.readAll()).object();
		if (o.isEmpty())
			return {};
		auto s = [&](const char* k) { return o.value(QLatin1String(k)).toString(); };
		return Meta{ s("name"), s("createdBy"), s("createdAt"), s("lastModifiedBy"), s("lastModifiedAt"), o.value(QStringLiteral("deleted")).toBool(), true };
	}

	bool write() const
	{
		QDir().mkpath(g_settings.metaFolder());
		QJsonObject o;
		o[QStringLiteral("name")] = name;
		o[QStringLiteral("createdBy")] = createdBy;
		o[QStringLiteral("createdAt")] = createdAt;
		o[QStringLiteral("lastModifiedBy")] = lastModifiedBy;
		o[QStringLiteral("lastModifiedAt")] = lastModifiedAt;
		o[QStringLiteral("deleted")] = deleted;
		QSaveFile f(metaPath(name));
		return f.open(QIODevice::WriteOnly) && f.write(QJsonDocument(o).toJson(QJsonDocument::Indented)) >= 0 && f.commit();
	}
};

void markDeleted(const QString& name)
{
	Meta m = Meta::read(name);
	if (!m.valid)
		m = Meta::create(name);
	m.deleted = true;
	m.write();
}

// -------------------------------------------------------------------------------------------- dismissed list

struct Dismissed
{
	QSet<QString> names;
	QString file() const { return configDir() + QStringLiteral("/DraftSync.dismissed.json"); }
	void load()
	{
		names.clear();
		QFile f(file());
		if (!f.open(QIODevice::ReadOnly))
			return;
		for (const QJsonValue v : QJsonDocument::fromJson(f.readAll()).object().value(QStringLiteral("dismissed")).toArray())
			if (const QString n = v.toObject().value(QStringLiteral("name")).toString(); !n.trimmed().isEmpty())
				names.insert(n);
	}
	void save() const
	{
		QJsonArray a;
		const QString now = nowIso();
		QStringList sorted(names.begin(), names.end());
		sorted.sort();
		for (const QString& n : sorted)
			a.append(QJsonObject{ { QStringLiteral("name"), n }, { QStringLiteral("dismissedAt"), now } });
		QDir().mkpath(configDir());
		QSaveFile f(file());
		if (f.open(QIODevice::WriteOnly))
		{
			f.write(QJsonDocument(QJsonObject{ { QStringLiteral("dismissed"), a } }).toJson(QJsonDocument::Indented));
			f.commit();
		}
	}
	void dismiss(const QString& n)
	{
		names.insert(n);
		save();
	}
} g_dismissed;

// --------------------------------------------------------------------------------------------- managed tabs

struct Tab
{
	QString path, name;
	qint64 lastLocalWrite = 0; // ms
	bool edited = false;
	bool dirty = false;
	std::unique_ptr<QTimer> debounce, force;
	bool isEcho() const { return QDateTime::currentMSecsSinceEpoch() - lastLocalWrite < 2000; }
};

QMap<QString, std::shared_ptr<Tab>> g_tabs;
QString g_active;
QMap<UINT_PTR, QString> g_bufferPaths;
bool g_ready = false, g_shuttingDown = false, g_internalClose = false;
std::unique_ptr<QFileSystemWatcher> g_fsw;
std::unique_ptr<QTimer> g_poll;
QMap<QString, QDateTime> g_lastSeen;
QTimer* g_statusTimer = nullptr;

void saveTab(const QString& path);

void track(const QString& path, const QString& name)
{
	if (g_tabs.contains(path))
		return;
	auto t = std::make_shared<Tab>();
	t->path = path;
	t->name = name;
	t->debounce = std::make_unique<QTimer>();
	t->debounce->setSingleShot(true);
	t->force = std::make_unique<QTimer>();
	QObject::connect(t->debounce.get(), &QTimer::timeout, [path] { saveTab(path); });
	QObject::connect(t->force.get(), &QTimer::timeout, [path] { saveTab(path); });
	t->force->start(g_settings.maxAutoSaveDelaySec * 1000);
	g_tabs.insert(path, t);
}

void untrack(const QString& path) { g_tabs.remove(path); }

void showStatus(const QString& text, int ms = 20000)
{
	host().setStatus(text.toStdString());
	if (!g_statusTimer)
	{
		g_statusTimer = new QTimer(mainWindow());
		g_statusTimer->setSingleShot(true);
		QObject::connect(g_statusTimer, &QTimer::timeout, [] { host().setStatus(""); });
	}
	g_statusTimer->start(ms);
}

QStringList openFiles()
{
	QStringList out;
	for (int view : { MAIN_VIEW, SUB_VIEW })
	{
		const int n = static_cast<int>(host().npp(NPPM_GETNBOPENFILES, 0, view == MAIN_VIEW ? PRIMARY_VIEW : SECOND_VIEW));
		for (int i = 0; i < n; ++i)
			if (const LRESULT id = host().npp(NPPM_GETBUFFERIDFROMPOS, static_cast<WPARAM>(i), view))
				out << QString::fromStdString(host().pathOfBuffer(static_cast<UINT_PTR>(id)));
	}
	return out;
}

bool doOpen(const QString& path)
{
	const std::wstring w = nplx::widen(path.toStdString());
	return host().npp(NPPM_DOOPEN, 0, reinterpret_cast<LPARAM>(w.c_str())) != 0;
}

// opens a note without leaving the current tab
void openInBackground(const QString& path)
{
	const LRESULT prev = host().npp(NPPM_GETCURRENTBUFFERID);
	const LRESULT pos = prev ? host().npp(NPPM_GETPOSFROMBUFFERID, static_cast<WPARAM>(prev), 0) : -1;
	doOpen(path);
	if (prev && pos >= 0)
		host().npp(NPPM_ACTIVATEDOC, static_cast<WPARAM>((pos >> 30) & 0x3), pos & 0x3FFFFFFF);
}

// SaveManagedTab: the shown note saved by NotePadLX (a note in the background has no unsaved edits: it is saved
// when left), then its meta updated
void saveTab(const QString& path)
{
	auto it = g_tabs.find(path);
	if (it == g_tabs.end())
		return;
	Tab& t = **it;
	t.debounce->stop();
	if (path != g_active || !t.dirty)
		return;
	t.dirty = false;
	if (host().sci(SCI_GETLENGTH) > 1024 * 1024)
	{
		info(QStringLiteral("Note \"%1\" exceeds 1 MB. Auto-save skipped.").arg(t.name), true);
		return;
	}
	t.lastLocalWrite = QDateTime::currentMSecsSinceEpoch();
	host().npp(NPPM_SAVECURRENTFILE);
	Meta m = Meta::read(t.name);
	if (!m.valid)
		m = Meta::create(t.name);
	m.lastModifiedBy = g_settings.machineId;
	m.lastModifiedAt = nowIso();
	m.write();
}

// ------------------------------------------------------------------------------------------ remote changes

bool isOpen(const QString& path) { return openFiles().contains(path); }

void remoteAppeared(const QString& name)
{
	if (!g_settings.openRemoteTabsAutomatically)
		return;
	const QString path = notePath(name);
	if (g_tabs.contains(path) || isOpen(path) || g_dismissed.names.contains(name))
		return;
	const Meta m = Meta::read(name);
	if (!m.valid || m.createdBy == g_settings.machineId || m.deleted)
		return;
	openInBackground(path);
	track(path, name);
	showStatus(QStringLiteral("DraftSync: opened remote note \"%1\"").arg(name));
}

void remoteChanged(const QString& name)
{
	const QString path = notePath(name);
	auto it = g_tabs.find(path);
	if (it == g_tabs.end())
	{
		remoteAppeared(name);
		return;
	}
	const Tab& t = **it;
	if (t.isEcho())
		return;
	const Meta m = Meta::read(name);
	if (!m.valid || m.lastModifiedBy == g_settings.machineId)
		return;
	QFile f(path);
	if (!f.open(QIODevice::ReadOnly))
		return;
	const QByteArray content = f.readAll();
	if (path != g_active)
	{
		const std::wstring w = nplx::widen(path.toStdString());
		host().npp(NPPM_RELOADFILE, 0, reinterpret_cast<LPARAM>(w.c_str()));
		showStatus(QStringLiteral("DraftSync: updated \"%1\" from remote").arg(name), 10000);
		return;
	}
	const LRESULT caret = host().sci(SCI_GETCURRENTPOS), first = host().sci(SCI_GETFIRSTVISIBLELINE);
	host().sci(SCI_SETTEXT, 0, reinterpret_cast<LPARAM>(content.constData()));
	host().sci(SCI_SETSAVEPOINT);
	(*it)->dirty = false;
	host().sci(SCI_GOTOPOS, static_cast<WPARAM>(std::min<LRESULT>(caret, host().sci(SCI_GETLENGTH))));
	host().sci(SCI_SETFIRSTVISIBLELINE, static_cast<WPARAM>(first));
	showStatus(QStringLiteral("DraftSync: updated \"%1\" from remote").arg(name));
}

void remoteDeleted(const QString& name)
{
	const QString path = notePath(name);
	if (!g_tabs.contains(path))
		return;
	untrack(path);
	showStatus(QStringLiteral("DraftSync: note \"%1\" was deleted remotely").arg(name));
	const std::wstring w = nplx::widen(path.toStdString());
	host().npp(NPPM_SWITCHTOFILE, 0, reinterpret_cast<LPARAM>(w.c_str()));
}

QMap<QString, QDateTime> scanFolder()
{
	QMap<QString, QDateTime> current;
	const QFileInfoList files = QDir(g_settings.syncFolder).entryInfoList({ QLatin1Char('*') + g_settings.fileExtension }, QDir::Files);
	for (const QFileInfo& fi : files)
		current.insert(fi.completeBaseName(), fi.lastModified(QTimeZone::UTC));
	return current;
}

void poll()
{
	if (!g_settings.valid() || g_shuttingDown)
		return;
	const QMap<QString, QDateTime> current = scanFolder();
	const QMap<QString, QDateTime> before = g_lastSeen;
	g_lastSeen = current;
	for (auto it = current.cbegin(); it != current.cend(); ++it)
	{
		if (!before.contains(it.key()))
			remoteAppeared(it.key());
		else if (it.value() > before.value(it.key()))
			remoteChanged(it.key());
	}
	for (auto it = before.cbegin(); it != before.cend(); ++it)
		if (!current.contains(it.key()))
			remoteDeleted(it.key());
}

void startWatching()
{
	g_lastSeen = scanFolder();
	g_fsw = std::make_unique<QFileSystemWatcher>(QStringList{ g_settings.syncFolder });
	QObject::connect(g_fsw.get(), &QFileSystemWatcher::directoryChanged, [] { QTimer::singleShot(300, mainWindow(), poll); });
	QObject::connect(g_fsw.get(), &QFileSystemWatcher::fileChanged, [] { QTimer::singleShot(300, mainWindow(), poll); });
	for (const QString& n : g_lastSeen.keys())
		g_fsw->addPath(notePath(n));
	g_poll = std::make_unique<QTimer>();
	QObject::connect(g_poll.get(), &QTimer::timeout, poll);
	g_poll->start(g_settings.pollIntervalSec * 1000);
}

void startupScan()
{
	if (!g_settings.valid())
		return;
	QDir().mkpath(g_settings.metaFolder());
	startWatching();
	const QStringList open = openFiles();
	for (auto it = g_lastSeen.cbegin(); it != g_lastSeen.cend(); ++it)
	{
		const QString& name = it.key();
		const QString path = notePath(name);
		if (g_dismissed.names.contains(name) || open.contains(path) || g_tabs.contains(path))
			continue;
		const Meta m = Meta::read(name);
		if (m.valid && m.deleted)
			continue;
		if (g_settings.openRemoteTabsAutomatically)
		{
			openInBackground(path);
			track(path, name);
			showStatus(QStringLiteral("DraftSync: opened \"%1\"").arg(name));
		}
	}
}

// ---------------------------------------------------------------------------------------------- commands

bool checkFolder()
{
	if (g_settings.valid())
		return true;
	info(QStringLiteral("DraftSync sync folder is not configured or does not exist.\nPlease configure it via Plugins > DraftSync > Settings."), true);
	return false;
}

void closeCurrentSilently()
{
	g_internalClose = true;
	host().npp(NPPM_MENUCOMMAND, 0, IDM_FILE_CLOSE);
	g_internalClose = false;
}

void newNote()
{
	if (!checkFolder())
		return;
	const QString name = generateName();
	const QString path = notePath(name);
	QFile f(path);
	if (!f.open(QIODevice::WriteOnly))
		return info(QStringLiteral("Could not create ") + path, true);
	f.close();
	Meta::create(name).write();
	g_lastSeen.insert(name, QFileInfo(path).lastModified(QTimeZone::UTC));
	track(path, name);
	doOpen(path);
}

QString currentManaged()
{
	const QString path = QString::fromStdString(host().currentPath());
	if (!g_tabs.contains(path))
	{
		info(QStringLiteral("The current tab is not a synced DraftSync note."));
		return QString();
	}
	return path;
}

void deleteNote()
{
	const QString path = currentManaged();
	if (path.isEmpty())
		return;
	const QString name = g_tabs[path]->name;
	if (QMessageBox::warning(mainWindow(), QStringLiteral("DraftSync — Delete Note"), QStringLiteral("Delete \"%1\" everywhere (all machines)?").arg(name),
			QMessageBox::Yes | QMessageBox::No)
		!= QMessageBox::Yes)
		return;
	untrack(path);
	markDeleted(name);
	QFile::remove(path);
	g_lastSeen.remove(name);
	closeCurrentSilently();
}

void renameNote()
{
	const QString path = currentManaged();
	if (path.isEmpty() || !checkFolder())
		return;
	const QString oldName = g_tabs[path]->name;
	g_tabs[path]->dirty = true;
	saveTab(path);
	const QString newName = generateName();
	const QString newPath = notePath(newName);
	if (!QFile::copy(path, newPath))
		return info(QStringLiteral("Could not create ") + newPath, true);
	Meta::create(newName).write();
	untrack(path);
	closeCurrentSilently();
	QFile::remove(path);
	QFile::remove(metaPath(oldName));
	g_lastSeen.remove(oldName);
	g_lastSeen.insert(newName, QFileInfo(newPath).lastModified(QTimeZone::UTC));
	track(newPath, newName);
	doOpen(newPath);
}

void openSyncFolder()
{
	if (!g_settings.valid())
		return info(QStringLiteral("Sync folder is not configured or does not exist."), true);
	QDesktopServices::openUrl(QUrl::fromLocalFile(g_settings.syncFolder));
}

void restoreAll()
{
	g_dismissed.names.clear();
	g_dismissed.save();
	info(QStringLiteral("Dismissed notes list cleared.\nRestart NotePadLX to re-open previously dismissed notes."));
}

void showDismissed()
{
	QStringList names(g_dismissed.names.begin(), g_dismissed.names.end());
	names.sort();
	if (names.isEmpty())
		return nplx::messageBox("DraftSync — Dismissed Notes", "No dismissed notes.");
	nplx::messageBox("DraftSync — Dismissed Notes", ("Dismissed notes on this machine:\n\n" + names.join(QLatin1Char('\n'))
														+ "\n\nUse 'Restore All Dismissed Notes' to re-open all of them.")
														.toStdString());
}

void settingsDialog()
{
	QDialog dlg(mainWindow());
	dlg.setObjectName(QStringLiteral("DraftSyncSettings"));
	dlg.setWindowTitle(QStringLiteral("DraftSync Settings"));
	auto* layout = new QVBoxLayout(&dlg);
	auto* form = new QFormLayout;
	auto* folderRow = new QHBoxLayout;
	auto* folder = new QLineEdit(g_settings.syncFolder, &dlg);
	folder->setObjectName(QStringLiteral("syncFolder"));
	auto* browse = new QPushButton(QStringLiteral("Browse…"), &dlg);
	QObject::connect(browse, &QPushButton::clicked, &dlg, [&dlg, folder] {
		const QString d = QFileDialog::getExistingDirectory(&dlg, QStringLiteral("Sync Folder"), folder->text());
		if (!d.isEmpty())
			folder->setText(d);
	});
	folderRow->addWidget(folder, 1);
	folderRow->addWidget(browse);
	auto* machine = new QLabel(g_settings.machineId, &dlg);
	machine->setTextInteractionFlags(Qt::TextSelectableByMouse);
	auto* ext = new QLineEdit(g_settings.fileExtension, &dlg);
	ext->setObjectName(QStringLiteral("fileExtension"));
	auto* autoSave = new QSpinBox(&dlg);
	autoSave->setObjectName(QStringLiteral("autoSaveDelay"));
	autoSave->setRange(1, 300);
	autoSave->setValue(g_settings.autoSaveDelaySec);
	auto* pollBox = new QSpinBox(&dlg);
	pollBox->setObjectName(QStringLiteral("pollInterval"));
	pollBox->setRange(1, 300);
	pollBox->setValue(g_settings.pollIntervalSec);
	auto* autoOpen = new QCheckBox(QStringLiteral("Auto-open remote notes"), &dlg);
	autoOpen->setObjectName(QStringLiteral("autoOpen"));
	autoOpen->setChecked(g_settings.openRemoteTabsAutomatically);
	form->addRow(QStringLiteral("Sync Folder:"), folderRow);
	form->addRow(QStringLiteral("Machine ID:"), machine);
	form->addRow(QStringLiteral("File Extension:"), ext);
	form->addRow(QStringLiteral("Auto-save delay (sec):"), autoSave);
	form->addRow(QStringLiteral("Poll interval (sec):"), pollBox);
	form->addRow(QString(), autoOpen);
	layout->addLayout(form);
	auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
	layout->addWidget(buttons);
	QObject::connect(buttons, &QDialogButtonBox::accepted, &dlg, [&] {
		const QString f = folder->text().trimmed();
		if (!f.isEmpty() && !QFileInfo(f).isDir())
		{
			QMessageBox::warning(&dlg, QStringLiteral("DraftSync"), QStringLiteral("The sync folder does not exist."));
			return;
		}
		dlg.accept();
	});
	QObject::connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
	if (dlg.exec() != QDialog::Accepted)
		return;
	g_settings.syncFolder = QDir::cleanPath(folder->text().trimmed());
	if (folder->text().trimmed().isEmpty())
		g_settings.syncFolder.clear();
	QString e = ext->text().trimmed();
	if (e.isEmpty())
		e = QStringLiteral(".txt");
	if (!e.startsWith(QLatin1Char('.')))
		e.prepend(QLatin1Char('.'));
	g_settings.fileExtension = e;
	g_settings.autoSaveDelaySec = autoSave->value();
	g_settings.pollIntervalSec = pollBox->value();
	g_settings.openRemoteTabsAutomatically = autoOpen->isChecked();
	g_settings.save();
	g_fsw.reset();
	g_poll.reset();
	if (g_settings.valid())
		startupScan();
}

void about()
{
	nplx::showAbout(NPLX_PORT_INFO, ("Syncs scratch notes across machines via a shared folder. MIT License.\nMachine ID: " + (g_settings.machineId.isEmpty() ? QStringLiteral("not initialized") : g_settings.machineId)).toStdString());
}

// --------------------------------------------------------------------------------------------- the close dialog

enum class CloseChoice
{
	Dismiss,
	DeleteEverywhere,
	Cancel
};

CloseChoice askClose(const QString& name)
{
	QMessageBox box(QMessageBox::Question, QStringLiteral("DraftSync"), QStringLiteral("Close synced note \"%1\"?").arg(name), QMessageBox::NoButton, mainWindow());
	box.setObjectName(QStringLiteral("DraftSyncClose"));
	QPushButton* dismiss = box.addButton(QStringLiteral("Dismiss"), QMessageBox::AcceptRole);
	QPushButton* del = box.addButton(QStringLiteral("Delete Everywhere"), QMessageBox::DestructiveRole);
	box.addButton(QMessageBox::Cancel);
	box.setDefaultButton(dismiss);
	box.exec();
	if (box.clickedButton() == dismiss)
		return CloseChoice::Dismiss;
	if (box.clickedButton() == del)
		return CloseChoice::DeleteEverywhere;
	return CloseChoice::Cancel;
}

// ---------------------------------------------------------------------------------------------- notifications

void onBeforeClose(UINT_PTR buffer)
{
	const QString path = QString::fromStdString(host().pathOfBuffer(buffer));
	auto it = g_tabs.find(path);
	if (it == g_tabs.end())
		return;
	if (g_shuttingDown)
	{
		saveTab(path);
		return;
	}
	if (g_internalClose)
		return;
	const std::shared_ptr<Tab> t = *it;
	saveTab(path);
	QFile f(path);
	const QByteArray content = f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
	if (!t->edited && content.trimmed().isEmpty())
	{
		untrack(path);
		QFile::remove(path);
		QFile::remove(metaPath(t->name));
		g_lastSeen.remove(t->name);
		return;
	}
	switch (askClose(t->name))
	{
		case CloseChoice::Dismiss:
			g_dismissed.dismiss(t->name);
			untrack(path);
			break;
		case CloseChoice::DeleteEverywhere:
			untrack(path);
			markDeleted(t->name);
			QFile::remove(path);
			g_lastSeen.remove(t->name);
			break;
		case CloseChoice::Cancel:
			// the close goes on (NotePadLX can't be stopped here): the note is opened again
			untrack(path);
			QTimer::singleShot(0, mainWindow(), [path, name = t->name] {
				if (!g_tabs.contains(path) && QFileInfo::exists(path))
				{
					doOpen(path);
					track(path, name);
				}
			});
			break;
	}
}

void onSaved(UINT_PTR buffer)
{
	const QString newPath = QString::fromStdString(host().pathOfBuffer(buffer));
	const QString oldPath = g_bufferPaths.value(buffer);
	if (!oldPath.isEmpty() && oldPath != newPath && g_tabs.contains(oldPath))
	{
		// Save As: graduated out of the folder, or renamed inside it
		const QString oldName = g_tabs[oldPath]->name;
		untrack(oldPath);
		QFile::remove(oldPath);
		QFile::remove(metaPath(oldName));
		g_lastSeen.remove(oldName);
		if (inSyncFolder(newPath))
		{
			const QString newName = noteNameOf(newPath);
			Meta::create(newName).write();
			track(newPath, newName);
			g_lastSeen.insert(newName, QFileInfo(newPath).lastModified(QTimeZone::UTC));
		}
	}
	if (!newPath.isEmpty())
		g_bufferPaths.insert(buffer, newPath);
	if (auto it = g_tabs.find(newPath); it != g_tabs.end())
	{
		(*it)->lastLocalWrite = QDateTime::currentMSecsSinceEpoch();
		g_lastSeen.insert((*it)->name, QFileInfo(newPath).lastModified(QTimeZone::UTC));
	}
}

void onReady()
{
	QDir().mkpath(configDir());
	g_settings.load();
	if (g_settings.machineId.isEmpty())
	{
		g_settings.machineId = Settings::generateMachineId();
		g_settings.save();
	}
	g_dismissed.load();
	g_ready = true;
	if (!g_settings.valid())
	{
		QTimer::singleShot(0, mainWindow(), [] { showStatus(QStringLiteral("DraftSync: sync folder not configured (Plugins > DraftSync > Settings)")); });
		return;
	}
	QDir().mkpath(g_settings.metaFolder());
	QTimer::singleShot(g_settings.startupDelaySec * 1000, mainWindow(), startupScan);
}

FuncItem g_funcs[9];

FuncItem* menuItems()
{
	static bool built = false;
	if (!built)
	{
		built = true;
		struct Item
		{
			const char* name;
			PFUNCPLUGINCMD f;
		};
		const Item items[] = { { "New Synced Note", newNote }, { "Delete This Note Everywhere", deleteNote }, { "Rename This Note", renameNote },
			{ "Open Sync Folder", openSyncFolder }, { "Restore All Dismissed Notes", restoreAll }, { "Show Dismissed Notes", showDismissed }, { nullptr, nullptr },
			{ "Settings", settingsDialog }, { "About", about } };
		for (int i = 0; i < 9; ++i)
			if (items[i].name)
			{
				nplx::setItemName(g_funcs[i], items[i].name);
				g_funcs[i]._pFunc = items[i].f;
			}
		static ShortcutKey newKey{ true, true, false, 'N' }, deleteKey{ true, true, false, 'D' };
		g_funcs[0]._pShKey = &newKey;
		g_funcs[1]._pShKey = &deleteKey;
	}
	return g_funcs;
}

void onNotify(SCNotification* n)
{
	if (g_shuttingDown && n->nmhdr.code != NPPN_FILEBEFORECLOSE)
		return;
	switch (n->nmhdr.code)
	{
		case NPPN_READY:
			onReady();
			break;
		case NPPN_FILEOPENED:
		{
			const QString path = QString::fromStdString(host().pathOfBuffer(static_cast<UINT_PTR>(n->nmhdr.idFrom)));
			g_bufferPaths.insert(static_cast<UINT_PTR>(n->nmhdr.idFrom), path);
			if (g_ready && !g_tabs.contains(path) && inSyncFolder(path) && path.endsWith(g_settings.fileExtension))
				track(path, noteNameOf(path));
			break;
		}
		case NPPN_FILESAVED:
			onSaved(static_cast<UINT_PTR>(n->nmhdr.idFrom));
			break;
		case NPPN_FILEBEFORECLOSE:
			onBeforeClose(static_cast<UINT_PTR>(n->nmhdr.idFrom));
			break;
		case NPPN_BUFFERACTIVATED:
		{
			if (g_tabs.contains(g_active))
				saveTab(g_active);
			const UINT_PTR id = static_cast<UINT_PTR>(n->nmhdr.idFrom);
			g_active = QString::fromStdString(host().pathOfBuffer(id));
			g_bufferPaths.insert(id, g_active);
			break;
		}
		case SCN_MODIFIED:
			if ((n->modificationType & (SC_MOD_INSERTTEXT | SC_MOD_DELETETEXT)) && n->nmhdr.hwndFrom == host().currentView())
				if (auto it = g_tabs.find(g_active); it != g_tabs.end())
				{
					(*it)->dirty = true;
					(*it)->debounce->start(g_settings.autoSaveDelaySec * 1000);
					if (n->modificationType & SC_PERFORMED_USER)
						(*it)->edited = true;
				}
			break;
		case NPPN_BEFORESHUTDOWN:
			g_shuttingDown = true;
			if (g_tabs.contains(g_active))
				saveTab(g_active);
			break;
		case NPPN_SHUTDOWN:
			g_fsw.reset();
			g_poll.reset();
			g_tabs.clear();
			break;
		default:
			break;
	}
}

LRESULT onMessage(UINT, WPARAM, LPARAM) { return TRUE; }
} // namespace

NPLX_PLUGIN_ENTRY_POINTS(kName, menuItems(), 9, onNotify, onMessage)

// NPLX: for the tests: re-read the settings and scan the folder now; poll now; whether a path is a synced note;
// save the shown note now
NPLX_PLUGIN_EXPORT void nplxDraftSyncRestart()
{
	g_settings.load();
	g_dismissed.load();
	g_fsw.reset();
	g_poll.reset();
	startupScan();
}
NPLX_PLUGIN_EXPORT void nplxDraftSyncPoll() { poll(); }
NPLX_PLUGIN_EXPORT int nplxDraftSyncManaged(const char* path) { return g_tabs.contains(QString::fromUtf8(path)); }
NPLX_PLUGIN_EXPORT void nplxDraftSyncSaveNow()
{
	if (g_tabs.contains(g_active))
		saveTab(g_active);
}
