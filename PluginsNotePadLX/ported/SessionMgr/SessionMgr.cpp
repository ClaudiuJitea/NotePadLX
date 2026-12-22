// Session Manager for NotePadLX
// Copyright 2011,2013-2015 Michael Foster <http://mfoster.com/npp/>. GNU General Public License v3 or later (LICENSE).
// https://github.com/mike-foster/npp-session-manager
//
// NPLX: Session Manager 1.4.2 rewritten on the plugin kit and Qt, upstream's behaviour and files kept:
//  - <config>/SessionMgr/settings.xml (same elements and defaults), global.xml (the global properties: bookmarks,
//    folds, first visible line and language of every file, synchronized across the sessions), sessions/ with the
//    session files (*.npp-session, NotePadLX's session format, as Notepad++'s), backup/ (made at start-up).
//  - the menu: Sessions..., Settings..., Save current, Load previous, Help, About, then the favorite sessions; the
//    labels come from settings.xml (menuLabel*). The context menu entries go to NotePadLX's contextMenu.xml.
//  - the Sessions dialog (filters, wildcards, marks, Load, Previous, Save, New, Rename, Delete, Favorite, Load into
//    current, Load without closing, sorting by name or date) and the Settings dialog, both resizable and remembered.
//  - auto save on save, language change, margin click, file open and close (not at shutdown), before a load; auto
//    load at start-up; the session names in the title bar and the status bar.
//  - the P2P API (SessionMgrApi.h) through NPPM_MSGTOPLUGIN to "SessionMgr.so".
// Not kept: upstream wrote the file names of the session files as &#xNNNN; for the old TinyXML of Notepad++; the
// names stay UTF-8 here. The debug log settings are kept in the file but not used.

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDateTime>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMainWindow>
#include <QMessageBox>
#include <QPointer>
#include <QPushButton>
#include <QRadioButton>
#include <QRegularExpression>
#include <QTimer>
#include <QToolButton>
#include <QUrl>
#include <QVBoxLayout>

#include <dlfcn.h>

#include <algorithm>
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>

#include "NplxPluginKit.h"
#include "SessionMgrApi.h"
#include "tinyxml2.h"

namespace
{
	using nplx::host;
	using tinyxml2::XMLDocument;
	using tinyxml2::XMLElement;
	using tinyxml2::XMLHandle;

	constexpr const char* PLUGIN_FULL_NAME = "Session Manager";
	constexpr const char* PLUGIN_VERSION = "1.4.2.0";
	const QString SES_NAME_NONE = QStringLiteral("None");
	constexpr const char* SES_DEFAULT_CONTENTS =
		"<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<NotepadPlus><Session activeView=\"0\"><mainView activeIndex=\"0\"></mainView></Session></NotepadPlus>\n";
	constexpr const char* GLB_DEFAULT_CONTENT = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<NotepadPlus><FileProperties></FileProperties></NotepadPlus>\n";

	constexpr int SI_NONE = -1;
	constexpr int SI_CURRENT = -2;
	constexpr int SI_PREVIOUS = -3;
	constexpr int SI_DEFAULT = -4;
	constexpr int SORT_ORDER_ALPHA = 1;
	constexpr int SORT_ORDER_DATE = 2;
	constexpr int NPP_BOOKMARK_MARGIN_ID = 1;
	constexpr int NPP_FOLD_MARGIN_ID = 2;
	constexpr int MNU_BASE_MAX_ITEMS = 7;
	constexpr int MNU_MAX_FAVS = 20;

	QWidget* mainWindow()
	{
		auto* npp = static_cast<QWidget*>(host().data()._nppHandle);
		return npp ? npp->window() : nullptr;
	}

	void showError(const QString& text)
	{
		QMessageBox::warning(mainWindow(), QString::fromLatin1(PLUGIN_FULL_NAME), text);
	}

	bool createFileIfMissing(const QString& path, const char* contents)
	{
		if (QFileInfo::exists(path))
			return true;
		QFile f(path);
		if (!f.open(QIODevice::WriteOnly))
			return false;
		f.write(contents);
		return true;
	}

	// ---- paths (upstream System.cpp)
	QString g_cfgDir; // with the trailing slash
	QString settingsFile() { return g_cfgDir + QStringLiteral("settings.xml"); }
	QString globalFile() { return g_cfgDir + QStringLiteral("global.xml"); }
	QString ctxMenuFile()
	{
		char dir[1024] = {};
		host().npp(NPPM_GETNPPSETTINGSDIRPATH_UTF8, sizeof(dir), reinterpret_cast<LPARAM>(dir));
		return QString::fromUtf8(dir) + QStringLiteral("/contextMenu.xml");
	}

	// ---- settings (upstream Settings.cpp)
	namespace cfg
	{
		enum ContainerId
		{
			kSettings = 0,
			kFavorites,
			kFilters,
			kContainersCount
		};
		const char* containerNames[] = { "Settings", "Favorites", "Filters" };
		struct Setting
		{
			const char* name;
			const char* def;
			bool isInt;
			XMLElement* element = nullptr;
		};
		Setting settings[] = { { "automaticSave", "1", true }, { "automaticLoad", "0", true }, { "loadIntoCurrent", "0", true },
			{ "loadWithoutClosing", "0", true }, { "showInTitlebar", "0", true }, { "showInStatusbar", "0", true }, { "useGlobalProperties", "1", true },
			{ "cleanGlobalProperties", "0", true }, { "useContextMenu", "1", true }, { "backupOnStartup", "1", true }, { "sessionSaveDelay", "3", true },
			{ "settingsSavePoll", "2", true }, { "sessionDirectory", "", false }, { "sessionExtension", ".npp-session", false },
			{ "currentMark", "9674", true }, { "currentFavMark", "9830", true }, { "previousMark", "9702", true }, { "previousFavMark", "8226", true },
			{ "defaultMark", "9653", true }, { "defaultFavMark", "9652", true }, { "favoriteMark", "183", true }, { "useFilterWildcards", "0", true },
			{ "sessionSortOrder", "1", true }, { "currentSession", "Default", false }, { "previousSession", "Default", false },
			{ "defaultSession", "Default", false }, { "menuLabelMain", "&Session Manager", false }, { "menuLabelSub1", "&Sessions...", false },
			{ "menuLabelSub2", "Se&ttings...", false }, { "menuLabelSub3", "Sa&ve current", false }, { "menuLabelSub4", "Load &previous", false },
			{ "menuLabelSub5", "&Help", false }, { "menuLabelSub6", "&About...", false }, { "sessionsDialogWidth", "0", true },
			{ "sessionsDialogHeight", "0", true }, { "settingsDialogWidth", "0", true }, { "settingsDialogHeight", "0", true },
			{ "debugLogLevel", "0", true }, { "debugLogFile", "", false } };
		static_assert(sizeof(settings) / sizeof(settings[0]) == kSettingsCount);

		XMLDocument* doc = nullptr;
		XMLElement* containers[kContainersCount] = {};
		bool dirty = false;
		void onDirty();

		const char* raw(SettingId id)
		{
			const char* v = settings[id].element ? settings[id].element->Attribute("value") : nullptr;
			return v && *v ? v : settings[id].def;
		}
		QString getStr(SettingId id) { return QString::fromUtf8(raw(id)); }
		int getInt(SettingId id) { return std::atoi(raw(id)); }
		bool getBool(SettingId id) { return getInt(id) != 0; }
		void putStr(SettingId id, const QString& value)
		{
			if (value.isEmpty() || !settings[id].element)
				return;
			settings[id].element->SetAttribute("value", value.toUtf8().constData());
			onDirty();
		}
		void putInt(SettingId id, int v) { putStr(id, QString::number(v)); }
		void putBool(SettingId id, bool v) { putInt(id, v ? 1 : 0); }

		QStringList children(ContainerId c)
		{
			QStringList out;
			for (XMLElement* e = containers[c] ? containers[c]->FirstChildElement() : nullptr; e; e = e->NextSiblingElement())
				if (const char* v = e->Attribute("value"))
					out << QString::fromUtf8(v);
			return out;
		}
		XMLElement* getChild(ContainerId c, const QString& value)
		{
			if (value.isEmpty() || !containers[c])
				return nullptr;
			const QByteArray v = value.toUtf8();
			for (XMLElement* e = containers[c]->FirstChildElement(); e; e = e->NextSiblingElement())
				if (e->Attribute("value", v.constData()))
					return e;
			return nullptr;
		}
		void addChild(ContainerId c, const QString& value, bool append = true)
		{
			if (c == kSettings || value.isEmpty() || getChild(c, value))
				return;
			XMLElement* e = doc->NewElement("item");
			e->SetAttribute("value", value.toUtf8().constData());
			if (append)
				containers[c]->InsertEndChild(e);
			else
				containers[c]->InsertFirstChild(e);
			onDirty();
		}
		bool moveToTop(ContainerId c, const QString& value)
		{
			if (c == kSettings || value.isEmpty())
				return false;
			XMLElement* e = getChild(c, value);
			if (!e)
			{
				addChild(c, value, false);
				return true;
			}
			if (e->PreviousSiblingElement())
			{
				containers[c]->InsertFirstChild(e);
				onDirty();
				return true;
			}
			return false;
		}
		void deleteChildren(ContainerId c)
		{
			if (c == kSettings)
				return;
			containers[c]->DeleteChildren();
			onDirty();
		}

		void saveSettings()
		{
			if (!doc)
				return;
			if (doc->SaveFile(settingsFile().toUtf8().constData()) != tinyxml2::XML_SUCCESS)
				showError(QStringLiteral("Error saving the settings file \"%1\".").arg(settingsFile()));
			else
				dirty = false;
		}

		// upstream polls every settingsSavePoll seconds for changes to save
		void onDirty()
		{
			dirty = true;
			static QTimer* t = nullptr;
			if (!t)
			{
				t = new QTimer(qApp);
				t->setSingleShot(true);
				QObject::connect(t, &QTimer::timeout, t, [] {
					if (dirty)
						saveSettings();
				});
			}
			if (!t->isActive())
				t->start(std::max(1, getInt(kSettingsSavePoll)) * 1000);
		}

		void confirmDefaultSession();

		bool setSessionDirectory(QString dir, bool confirmDefSes = true)
		{
			if (dir.isEmpty())
				dir = g_cfgDir + QStringLiteral("sessions/");
			else
			{
				if (!dir.endsWith(QLatin1Char('/')))
					dir += QLatin1Char('/');
				if (!QDir().mkpath(dir))
				{
					showError(QStringLiteral("Error creating session directory \"%1\".").arg(dir));
					return false;
				}
			}
			QDir().mkpath(dir);
			putStr(kSessionDirectory, dir);
			if (confirmDefSes)
				confirmDefaultSession();
			return true;
		}

		void setSessionExtension(QString ext, bool confirmDefSes = true)
		{
			if (ext.isEmpty())
				ext = QStringLiteral(".npp-session");
			else if (!ext.startsWith(QLatin1Char('.')))
				ext.prepend(QLatin1Char('.'));
			putStr(kSessionExtension, ext);
			if (confirmDefSes)
				confirmDefaultSession();
		}

		bool isSortAlpha() { return getInt(kSessionSortOrder) == SORT_ORDER_ALPHA; }
		bool isFavorite(const QString& name) { return getChild(kFavorites, name) != nullptr; }
		QString mark(SettingId id) { return QString(QChar(static_cast<char16_t>(getInt(id)))); }

		bool loadSettings()
		{
			const QString file = settingsFile();
			if (!QFileInfo::exists(file))
			{
				createFileIfMissing(file, "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<SessionMgr/>\n");
				dirty = true;
			}
			doc = new XMLDocument();
			if (doc->LoadFile(file.toUtf8().constData()) != tinyxml2::XML_SUCCESS)
			{
				showError(QStringLiteral("Error loading the settings file \"%1\".").arg(file));
				return false;
			}
			XMLElement* root = doc->FirstChildElement("SessionMgr");
			if (!root)
			{
				root = doc->NewElement("SessionMgr");
				doc->InsertEndChild(root);
				dirty = true;
			}
			for (int c = 0; c < kContainersCount; ++c)
			{
				XMLElement* e = root->FirstChildElement(containerNames[c]);
				if (!e)
				{
					e = doc->NewElement(containerNames[c]);
					root->InsertEndChild(e);
					dirty = true;
				}
				containers[c] = e;
			}
			XMLElement* prev = nullptr;
			for (int id = 0; id < kSettingsCount; ++id)
			{
				XMLElement* e = containers[kSettings]->FirstChildElement(settings[id].name);
				if (!e)
				{
					e = doc->NewElement(settings[id].name);
					e->SetAttribute("value", settings[id].def);
					if (prev)
						containers[kSettings]->InsertAfterChild(prev, e);
					else
						containers[kSettings]->InsertEndChild(e);
					dirty = true;
				}
				settings[id].element = e;
				prev = e;
			}
			if (getStr(kSessionDirectory).isEmpty())
				setSessionDirectory(QString(), false);
			addChild(kFilters, QStringLiteral("*"));
			if (dirty)
				saveSettings();
			return true;
		}
	}

	// ---- global properties (upstream Properties.cpp)
	namespace prp
	{
		void deleteChildren(XMLElement* parent, const char* name)
		{
			for (XMLElement* e = parent->FirstChildElement(name); e;)
			{
				XMLElement* next = e->NextSiblingElement(name);
				parent->DeleteChild(e);
				e = next;
			}
		}

		void copyLines(XMLDocument& dst, XMLElement* to, XMLElement* from, const char* name)
		{
			deleteChildren(to, name);
			for (XMLElement* e = from->FirstChildElement(name); e; e = e->NextSiblingElement(name))
			{
				XMLElement* n = dst.NewElement(name);
				to->InsertEndChild(n);
				if (const char* line = e->Attribute("line"))
					n->SetAttribute("line", line);
			}
		}

		XMLElement* findFile(XMLElement* props, const char* target)
		{
			for (XMLElement* g = props ? props->FirstChildElement("File") : nullptr; g; g = g->NextSiblingElement("File"))
				if (target && g->Attribute("filename", target))
					return g;
			return nullptr;
		}

		bool load(XMLDocument& d, const QString& path, const char* what)
		{
			if (d.LoadFile(path.toUtf8().constData()) == tinyxml2::XML_SUCCESS)
				return true;
			showError(QStringLiteral("Error loading %1 \"%2\".").arg(QString::fromLatin1(what), path));
			return false;
		}

		void save(XMLDocument& d, const QString& path)
		{
			if (!d.FirstChild() || !d.FirstChild()->ToDeclaration())
				d.InsertFirstChild(d.NewDeclaration());
			if (d.SaveFile(path.toUtf8().constData()) != tinyxml2::XML_SUCCESS)
				showError(QStringLiteral("Error saving \"%1\".").arg(path));
		}

		XMLElement* globalProps(XMLDocument& g)
		{
			XMLElement* root = g.FirstChildElement("NotepadPlus");
			if (!root)
			{
				root = g.NewElement("NotepadPlus");
				g.InsertEndChild(root);
			}
			XMLElement* props = root->FirstChildElement("FileProperties");
			if (!props)
			{
				props = g.NewElement("FileProperties");
				root->InsertEndChild(props);
			}
			return props;
		}

		// the views of a session file: mainView, then subView
		std::vector<XMLElement*> views(XMLDocument& d)
		{
			std::vector<XMLElement*> out;
			XMLElement* s = XMLHandle(&d).FirstChildElement("NotepadPlus").FirstChildElement("Session").ToElement();
			if (!s)
				return out;
			if (XMLElement* m = s->FirstChildElement("mainView"))
				out.push_back(m);
			if (XMLElement* v = s->FirstChildElement("subView"))
				out.push_back(v);
			return out;
		}

		// after a session is saved: the global bookmarks, folds, firstVisibleLine and language from the session
		void updateGlobalFromSession(const QString& sesFile)
		{
			XMLDocument g, local;
			if (!load(g, globalFile(), "the global properties file") || !load(local, sesFile, "session file"))
				return;
			XMLElement* props = globalProps(g);
			for (XMLElement* view : views(local))
				for (XMLElement* f = view->FirstChildElement("File"); f; f = f->NextSiblingElement("File"))
				{
					const char* target = f->Attribute("filename");
					if (!target)
						continue;
					XMLElement* gf = findFile(props, target);
					if (!gf)
					{
						gf = g.NewElement("File");
						gf->SetAttribute("filename", target);
					}
					props->InsertFirstChild(gf); // an existing element moves to the top
					gf->SetAttribute("lang", f->Attribute("lang") ? f->Attribute("lang") : "");
					gf->SetAttribute("firstVisibleLine", f->Attribute("firstVisibleLine") ? f->Attribute("firstVisibleLine") : "0");
					copyLines(g, gf, f, "Mark");
					copyLines(g, gf, f, "Fold");
				}
			save(g, globalFile());
		}

		// before a session is loaded: its bookmarks, folds and languages from the global properties
		void updateSessionFromGlobal(const QString& sesFile)
		{
			XMLDocument g, local;
			if (!load(g, globalFile(), "the global properties file") || !load(local, sesFile, "session file"))
				return;
			XMLElement* props = globalProps(g);
			bool changed = false;
			for (XMLElement* view : views(local))
				for (XMLElement* f = view->FirstChildElement("File"); f; f = f->NextSiblingElement("File"))
				{
					XMLElement* gf = findFile(props, f->Attribute("filename"));
					if (!gf)
						continue;
					changed = true;
					if (const char* lang = gf->Attribute("lang"))
						f->SetAttribute("lang", lang);
					copyLines(local, f, gf, "Mark");
					copyLines(local, f, gf, "Fold");
				}
			if (changed)
				save(local, sesFile);
		}

		// a file opened into a session: its bookmarks, folds and first visible line from the global properties
		void updateDocumentFromGlobal(UINT_PTR bufferId)
		{
			char path[4096] = {};
			host().npp(NPPM_GETFULLPATHFROMBUFFERID_UTF8, bufferId, reinterpret_cast<LPARAM>(path));
			XMLDocument g;
			if (!path[0] || !load(g, globalFile(), "the global properties file"))
				return;
			XMLElement* gf = findFile(globalProps(g), path);
			if (!gf)
				return;
			const auto pos = host().npp(NPPM_GETPOSFROMBUFFERID, bufferId, 0);
			const NppHandle view = (pos & (1 << 30)) == 0 ? host().data()._scintillaMainHandle : host().data()._scintillaSecondHandle;
			for (XMLElement* m = gf->FirstChildElement("Mark"); m; m = m->NextSiblingElement("Mark"))
			{
				host().sciOn(view, SCI_GOTOLINE, static_cast<WPARAM>(m->IntAttribute("line")));
				host().npp(NPPM_MENUCOMMAND, 0, IDM_SEARCH_TOGGLE_BOOKMARK);
			}
			for (XMLElement* m = gf->FirstChildElement("Fold"); m; m = m->NextSiblingElement("Fold"))
			{
				host().sciOn(view, SCI_GOTOLINE, static_cast<WPARAM>(m->IntAttribute("line")));
				host().npp(NPPM_MENUCOMMAND, 0, IDM_VIEW_FOLD_CURRENT);
			}
			host().sciOn(view, SCI_GOTOLINE, static_cast<WPARAM>(gf->IntAttribute("firstVisibleLine")));
		}

		void removeMissingFilesFromGlobal()
		{
			XMLDocument g;
			if (!load(g, globalFile(), "the global properties file"))
				return;
			XMLElement* props = globalProps(g);
			bool changed = false;
			for (XMLElement* f = props->FirstChildElement("File"); f;)
			{
				XMLElement* next = f->NextSiblingElement("File");
				const char* name = f->Attribute("filename");
				if (name && !QFileInfo::exists(QString::fromUtf8(name)))
				{
					props->DeleteChild(f);
					changed = true;
				}
				f = next;
			}
			if (changed)
				save(g, globalFile());
		}
	}

	// ---- sessions (upstream SessionMgr.cpp)
	struct Session
	{
		int index = 0;
		bool isVisible = false;
		bool isFavorite = false;
		QDateTime modified;
		QString name;
	};
	std::vector<Session> g_sessions;
	int g_curIdx = SI_NONE, g_prvIdx = SI_NONE, g_defIdx = SI_NONE;
	UINT_PTR g_bidFileOpened = 0;
	bool g_appReady = false, g_sesLoading = false, g_fileOpenedFromCmdLine = false, g_shuttingDown = false;

	void updateNppBars();
	void updateFavorites(bool clearAll = false);

	int normalize(int si)
	{
		if (si == SI_CURRENT)
			si = g_curIdx;
		else if (si == SI_PREVIOUS)
			si = g_prvIdx;
		if (si == SI_DEFAULT)
			si = g_defIdx;
		return si;
	}
	bool isValidIndex(int si) { return si >= 0 && si < static_cast<int>(g_sessions.size()); }
	QString sessionName(int si = SI_CURRENT)
	{
		si = normalize(si);
		return isValidIndex(si) ? g_sessions[static_cast<size_t>(si)].name : SES_NAME_NONE;
	}
	QString sessionFile(int si) { return cfg::getStr(kSessionDirectory) + sessionName(si) + cfg::getStr(kSessionExtension); }
	QString fileOfName(const QString& name) { return cfg::getStr(kSessionDirectory) + name + cfg::getStr(kSessionExtension); }
	int sessionIndex(const QString& name)
	{
		if (name.isEmpty())
			return g_defIdx;
		for (size_t i = 0; i < g_sessions.size(); ++i)
			if (g_sessions[i].name == name)
				return static_cast<int>(i);
		return g_defIdx;
	}
	Session* sessionObject(int si)
	{
		si = normalize(si);
		return isValidIndex(si) ? &g_sessions[static_cast<size_t>(si)] : nullptr;
	}

	void cfg::confirmDefaultSession()
	{
		const QString oldFile = g_cfgDir + QStringLiteral("default") + getStr(kSessionExtension);
		const QString newFile = getStr(kSessionDirectory) + getStr(kDefaultSession) + getStr(kSessionExtension);
		if (QFileInfo::exists(oldFile))
		{
			if (!QFile::copy(oldFile, newFile))
				createFileIfMissing(newFile, SES_DEFAULT_CONTENTS);
			QFile::remove(oldFile);
		}
		else
			createFileIfMissing(newFile, SES_DEFAULT_CONTENTS);
	}

	void readSessionDirectory(bool firstLoad = false)
	{
		QString sesCur, sesPrv;
		if (!g_sessions.empty())
		{
			if (g_curIdx > SI_NONE)
				sesCur = g_sessions[static_cast<size_t>(g_curIdx)].name;
			if (g_prvIdx > SI_NONE)
				sesPrv = g_sessions[static_cast<size_t>(g_prvIdx)].name;
			g_sessions.clear();
		}
		else
		{
			sesCur = cfg::getStr(kCurrentSession);
			sesPrv = cfg::getStr(kPreviousSession);
		}
		const QString ext = cfg::getStr(kSessionExtension);
		const QFileInfoList files = QDir(cfg::getStr(kSessionDirectory)).entryInfoList({ QLatin1Char('*') + ext }, QDir::Files);
		if (files.isEmpty())
		{
			g_curIdx = SI_DEFAULT;
			return;
		}
		for (const QFileInfo& fi : files)
		{
			Session s;
			s.name = fi.fileName().left(fi.fileName().size() - ext.size());
			s.modified = fi.lastModified();
			s.isFavorite = cfg::isFavorite(s.name);
			g_sessions.push_back(s);
		}
		auto alpha = [](const Session& a, const Session& b) { return QString::localeAwareCompare(a.name, b.name) < 0; };
		if (cfg::isSortAlpha())
			std::stable_sort(g_sessions.begin(), g_sessions.end(), alpha);
		else
			std::stable_sort(g_sessions.begin(), g_sessions.end(), [&](const Session& a, const Session& b) {
				if (a.modified != b.modified)
					return a.modified > b.modified;
				return alpha(a, b);
			});
		for (size_t i = 0; i < g_sessions.size(); ++i)
			g_sessions[i].index = static_cast<int>(i);
		g_defIdx = SI_NONE;
		g_defIdx = sessionIndex(cfg::getStr(kDefaultSession));
		if (firstLoad && !cfg::getBool(kAutomaticLoad))
		{
			g_prvIdx = sessionIndex(cfg::getStr(kCurrentSession));
			cfg::putStr(kPreviousSession, sessionName(g_prvIdx));
			g_curIdx = g_defIdx;
			cfg::putStr(kCurrentSession, cfg::getStr(kDefaultSession));
		}
		else
		{
			g_curIdx = sessionIndex(sesCur);
			g_prvIdx = sessionIndex(sesPrv);
		}
	}

	void saveSession(int si = SI_CURRENT)
	{
		if (!g_appReady || g_sesLoading)
			return;
		si = normalize(si);
		if (si <= SI_NONE)
			return;
		const QString file = sessionFile(si);
		const std::wstring w = file.toStdWString();
		host().npp(NPPM_SAVECURRENTSESSION, 0, reinterpret_cast<LPARAM>(w.c_str()));
		g_curIdx = si;
		if (cfg::getBool(kUseGlobalProperties))
			prp::updateGlobalFromSession(file);
	}

	void loadSession(int si, bool lic, bool lwc, bool firstLoad = false)
	{
		if (!g_appReady || g_sesLoading)
			return;
		si = normalize(si);
		if (si <= SI_NONE)
			return;
		if (!lic && g_curIdx > SI_NONE && !firstLoad)
		{
			if (cfg::getBool(kAutomaticSave))
				saveSession(g_curIdx); // the current session saved before it is closed
			g_prvIdx = g_curIdx;
			cfg::putStr(kPreviousSession, g_sessions[static_cast<size_t>(g_prvIdx)].name);
		}
		g_sesLoading = true;
		const QString file = sessionFile(si);
		if (cfg::getBool(kUseGlobalProperties))
			prp::updateSessionFromGlobal(file);
		if (!lwc)
			host().npp(NPPM_MENUCOMMAND, 0, IDM_FILE_CLOSEALL);
		const QByteArray utf8 = file.toUtf8();
		host().npp(NPPM_LOADSESSION_UTF8, 0, reinterpret_cast<LPARAM>(utf8.constData()));
		g_sesLoading = false;
		if (!lic)
		{
			g_curIdx = si;
			cfg::putStr(kCurrentSession, g_sessions[static_cast<size_t>(si)].name);
			updateNppBars();
		}
		if (firstLoad && g_fileOpenedFromCmdLine)
			host().npp(NPPM_ACTIVATEDOC, 0, 0);
	}

	void loadSession(int si) { loadSession(si, cfg::getBool(kLoadIntoCurrent), cfg::getBool(kLoadWithoutClosing)); }

	void resetPreviousIndex()
	{
		g_prvIdx = g_defIdx;
		cfg::putStr(kPreviousSession, cfg::getStr(kDefaultSession));
		updateNppBars();
	}

	void renameSession(int si, const QString& newName)
	{
		if (!isValidIndex(si))
			return;
		g_sessions[static_cast<size_t>(si)].name = newName;
		bool curOrPrv = false;
		if (si == g_curIdx)
		{
			curOrPrv = true;
			cfg::putStr(kCurrentSession, newName);
		}
		if (si == g_prvIdx)
		{
			curOrPrv = true;
			cfg::putStr(kPreviousSession, newName);
		}
		if (si == g_defIdx)
			cfg::putStr(kDefaultSession, newName);
		if (curOrPrv)
			updateNppBars();
	}

	// ---- the title bar and the status bar
	bool g_settingTitle = false;
	QString withoutBracketedPrefix(QString s)
	{
		int i = 0;
		while (i < s.size() && s[i] == QLatin1Char('['))
		{
			while (i < s.size() && s[i] != QLatin1Char(']'))
				++i;
			if (i < s.size())
				++i;
			while (i < s.size() && s[i] == QLatin1Char(' '))
				++i;
		}
		return s.mid(i);
	}

	void updateTitle()
	{
		if (!g_appReady || g_settingTitle || !cfg::getBool(kShowInTitlebar))
			return;
		QWidget* w = mainWindow();
		const QString title = QLatin1Char('[') + sessionName(SI_CURRENT) + QStringLiteral("] ") + withoutBracketedPrefix(w->windowTitle());
		if (title == w->windowTitle())
			return;
		g_settingTitle = true;
		w->setWindowTitle(title);
		g_settingTitle = false;
	}

	void updateNppBars()
	{
		if (!g_appReady)
			return;
		if (cfg::getBool(kShowInStatusbar))
			host().setStatus((QStringLiteral("session : ") + sessionName(SI_CURRENT) + QStringLiteral("    previous : ") + sessionName(SI_PREVIOUS)).toStdString());
		updateTitle();
	}

	// ---- the menus (upstream Menu.cpp, ContextMenu.cpp)
	FuncItem g_menuItems[MNU_BASE_MAX_ITEMS + 1 + MNU_MAX_FAVS];
	int g_menuItemsCount = MNU_BASE_MAX_ITEMS;
	QString g_menuMainLabel = QStringLiteral("&Session Manager");
	QString menuLabel(int idx) { return idx == -1 ? g_menuMainLabel : QString::fromUtf8(g_menuItems[idx]._itemName); }

	namespace ctx
	{
		XMLDocument* ctxDoc = nullptr;
		XMLElement* lastFav = nullptr;

		XMLElement* newItem(const QString* itemName)
		{
			XMLElement* e = ctxDoc->NewElement("Item");
			const QByteArray main = g_menuMainLabel.toUtf8();
			e->SetAttribute("FolderName", main.constData());
			if (!itemName)
				e->SetAttribute("id", "0");
			else
			{
				QString noAmp = *itemName;
				noAmp.remove(QLatin1Char('&'));
				// NPLX: the plugin is "Session Manager" in NotePadLX's Plugins menu, whatever the main label
				e->SetAttribute("PluginEntryName", PLUGIN_FULL_NAME);
				e->SetAttribute("ItemNameAs", itemName->toUtf8().constData());
				e->SetAttribute("PluginCommandItemName", noAmp.toUtf8().constData());
			}
			return e;
		}

		void save()
		{
			if (cfg::getBool(kUseContextMenu) && ctxDoc)
				if (ctxDoc->SaveFile(ctxMenuFile().toUtf8().constData()) != tinyxml2::XML_SUCCESS)
					showError(QStringLiteral("Error saving the context menu file \"%1\".").arg(ctxMenuFile()));
		}

		XMLElement* favSeparator()
		{
			if (!ctxDoc)
			{
				ctxDoc = new XMLDocument();
				if (ctxDoc->LoadFile(ctxMenuFile().toUtf8().constData()) != tinyxml2::XML_SUCCESS)
				{
					delete ctxDoc;
					ctxDoc = nullptr;
					return nullptr; // NPLX: no contextMenu.xml of the user's (the built-in menu is used): nothing to add to
				}
			}
			XMLElement* sci = XMLHandle(ctxDoc).FirstChildElement("NotepadPlus").FirstChildElement("ScintillaContextMenu").ToElement();
			if (!sci)
				return nullptr;
			const QByteArray main = g_menuMainLabel.toUtf8(), about = menuLabel(MNU_BASE_MAX_ITEMS - 1).toUtf8();
			XMLElement* item = sci->FirstChildElement("Item");
			for (; item; item = item->NextSiblingElement("Item"))
				if (item->Attribute("FolderName", main.constData()) && item->Attribute("ItemNameAs", about.constData()))
					break;
			XMLElement* sep = nullptr;
			if (!item)
			{
				for (int i = 0; i < MNU_BASE_MAX_ITEMS; ++i)
				{
					const QString label = menuLabel(i);
					sci->InsertEndChild(newItem(i == 4 ? nullptr : &label));
				}
				sep = newItem(nullptr);
				sci->InsertEndChild(sep);
				save();
			}
			else
			{
				sep = item->NextSiblingElement("Item");
				if (!sep || !sep->Attribute("FolderName", main.constData()) || !sep->Attribute("id", "0"))
				{
					sep = newItem(nullptr);
					sci->InsertAfterChild(item, sep);
					save();
				}
			}
			return sep;
		}

		void deleteFavorites()
		{
			if (!cfg::getBool(kUseContextMenu))
				return;
			lastFav = nullptr;
			XMLElement* sep = favSeparator();
			if (!sep)
				return;
			const QByteArray main = g_menuMainLabel.toUtf8();
			XMLElement* parent = sep->Parent()->ToElement();
			for (XMLElement* f = sep->NextSiblingElement("Item"); f && f->Attribute("FolderName", main.constData());)
			{
				XMLElement* next = f->NextSiblingElement("Item");
				parent->DeleteChild(f);
				f = next;
			}
		}

		void addFavorite(const QString& name)
		{
			if (!cfg::getBool(kUseContextMenu))
				return;
			XMLElement* after = lastFav ? lastFav : favSeparator();
			if (!after)
				return;
			XMLElement* f = newItem(&name);
			after->Parent()->ToElement()->InsertAfterChild(after, f);
			lastFav = f;
		}

		void unload()
		{
			delete ctxDoc;
			ctxDoc = nullptr;
			lastFav = nullptr;
		}
	}

	void updateFavorites(bool clearAll)
	{
		cfg::deleteChildren(cfg::kFavorites);
		ctx::deleteFavorites();
		for (Session& s : g_sessions)
		{
			if (clearAll)
				s.isFavorite = false;
			else if (s.isFavorite)
			{
				cfg::addChild(cfg::kFavorites, s.name);
				ctx::addFavorite(s.name);
			}
		}
		ctx::save();
	}

	// ---- the dialogs (upstream DlgSessions, DlgNew, DlgRename, DlgDelete, DlgSettings)
	QString askName(QWidget* parent, const QString& title, const QString& initial, int* mode = nullptr, const QString& fillName = QString())
	{
		QDialog dlg(parent);
		dlg.setObjectName(mode ? QStringLiteral("SessionMgrNew") : QStringLiteral("SessionMgrRename"));
		dlg.setWindowTitle(title);
		auto* v = new QVBoxLayout(&dlg);
		QRadioButton *empty = nullptr, *open = nullptr, *copy = nullptr;
		auto* name = new QLineEdit(initial);
		name->setObjectName(QStringLiteral("name"));
		if (mode)
		{
			auto* box = new QGroupBox(QStringLiteral("Create new session"));
			auto* bv = new QVBoxLayout(box);
			empty = new QRadioButton(QStringLiteral("As an &empty session"));
			open = new QRadioButton(QStringLiteral("As a copy of the &current session"));
			copy = new QRadioButton(QStringLiteral("As a copy of the &selected session"));
			empty->setObjectName(QStringLiteral("empty"));
			open->setObjectName(QStringLiteral("current"));
			copy->setObjectName(QStringLiteral("selected"));
			empty->setChecked(true);
			for (QRadioButton* r : { empty, open, copy })
			{
				bv->addWidget(r);
				// upstream: picking an option fills an empty name with the selected session's
				QObject::connect(r, &QRadioButton::clicked, name, [name, fillName] {
					if (name->text().isEmpty())
						name->setText(fillName);
					name->setFocus();
				});
			}
			v->addWidget(box);
		}
		auto* form = new QFormLayout;
		form->addRow(QStringLiteral("&Name:"), name);
		v->addLayout(form);
		auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
		v->addWidget(buttons);
		QObject::connect(buttons, &QDialogButtonBox::accepted, &dlg, [&] {
			if (name->text().trimmed().isEmpty())
			{
				QMessageBox::warning(&dlg, QString::fromLatin1(PLUGIN_FULL_NAME), QStringLiteral("Missing file name."));
				return;
			}
			dlg.accept();
		});
		QObject::connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
		name->setFocus();
		name->selectAll();
		if (dlg.exec() != QDialog::Accepted)
			return QString();
		if (mode)
			*mode = empty->isChecked() ? 0 : (open->isChecked() ? 1 : 2);
		return name->text().trimmed();
	}

	class SessionsDialog : public QDialog
	{
	public:
		explicit SessionsDialog(QWidget* parent) : QDialog(parent)
		{
			setObjectName(QStringLiteral("SessionMgrSessions"));
			setWindowTitle(QStringLiteral("Sessions"));
			auto* h = new QHBoxLayout(this);
			auto* left = new QVBoxLayout;
			auto* filterRow = new QHBoxLayout;
			filters = new QComboBox;
			filters->setObjectName(QStringLiteral("filters"));
			filters->setEditable(true);
			filters->setInsertPolicy(QComboBox::NoInsert);
			filters->lineEdit()->setMaxLength(49);
			wild = new QCheckBox(QStringLiteral("* ?"));
			wild->setObjectName(QStringLiteral("wildcards"));
			filterRow->addWidget(filters, 1);
			filterRow->addWidget(wild);
			left->addLayout(filterRow);
			list = new QListWidget;
			list->setObjectName(QStringLiteral("sessions"));
			list->installEventFilter(this);
			left->addWidget(list, 1);
			h->addLayout(left, 1);
			auto* right = new QVBoxLayout;
			auto button = [&](const char* name, const QString& text) {
				auto* b = new QPushButton(text);
				b->setObjectName(QString::fromLatin1(name));
				right->addWidget(b);
				return b;
			};
			auto* load = button("load", QStringLiteral("&Load"));
			load->setDefault(true);
			auto* previous = button("previous", QStringLiteral("&Previous"));
			auto* saveBtn = button("save", QStringLiteral("&Save"));
			auto* newBtn = button("new", QStringLiteral("New..."));
			auto* renBtn = button("rename", QStringLiteral("Rename..."));
			auto* delBtn = button("delete", QStringLiteral("Delete..."));
			auto* favBtn = button("favorite", QStringLiteral("&Favorite"));
			auto* close = button("close", QStringLiteral("Close"));
			right->addSpacing(8);
			lic = new QCheckBox(QStringLiteral("Load &into current"));
			lic->setObjectName(QStringLiteral("loadIntoCurrent"));
			lwc = new QCheckBox(QStringLiteral("Load &without closing"));
			lwc->setObjectName(QStringLiteral("loadWithoutClosing"));
			right->addWidget(lic);
			right->addWidget(lwc);
			right->addSpacing(8);
			byAlpha = new QRadioButton(QStringLiteral("Sort by &alpha"));
			byAlpha->setObjectName(QStringLiteral("sortAlpha"));
			byDate = new QRadioButton(QStringLiteral("Sort by &date"));
			byDate->setObjectName(QStringLiteral("sortDate"));
			right->addWidget(byAlpha);
			right->addWidget(byDate);
			right->addStretch(1);
			h->addLayout(right);

			inInit = true;
			wild->setChecked(cfg::getBool(kUseFilterWildcards));
			lic->setChecked(cfg::getBool(kLoadIntoCurrent));
			lwc->setChecked(cfg::getBool(kLoadWithoutClosing));
			(cfg::isSortAlpha() ? byAlpha : byDate)->setChecked(true);
			populateFilters();
			populateSessions();
			const int w = cfg::getInt(kSessionsDialogWidth), hh = cfg::getInt(kSessionsDialogHeight);
			if (w > 0 && hh > 0)
				resize(w, hh);
			inInit = false;
			list->setFocus();

			connect(list, &QListWidget::itemDoubleClicked, this, [this] { onLoad(); });
			connect(load, &QPushButton::clicked, this, [this] { onLoad(); });
			connect(previous, &QPushButton::clicked, this, [this] {
				finish();
				loadSession(SI_PREVIOUS, lic->isChecked(), lwc->isChecked());
			});
			connect(saveBtn, &QPushButton::clicked, this, [load] {
				saveSession(SI_CURRENT);
				load->setFocus();
			});
			connect(newBtn, &QPushButton::clicked, this, [this] { onNew(); });
			connect(renBtn, &QPushButton::clicked, this, [this] { onRename(); });
			connect(delBtn, &QPushButton::clicked, this, [this] { onDelete(); });
			connect(favBtn, &QPushButton::clicked, this, [this] { onFavorite(); });
			connect(close, &QPushButton::clicked, this, &QDialog::reject);
			connect(lic, &QCheckBox::clicked, this, [this](bool on) {
				if (on)
					lwc->setChecked(true);
			});
			auto sortChanged = [this] {
				if (inInit)
					return;
				cfg::putInt(kSessionSortOrder, byAlpha->isChecked() ? SORT_ORDER_ALPHA : SORT_ORDER_DATE);
				readSessionDirectory();
				populateSessions();
			};
			connect(byAlpha, &QRadioButton::toggled, this, sortChanged);
			connect(wild, &QCheckBox::clicked, this, [this](bool on) {
				cfg::putBool(kUseFilterWildcards, on);
				populateSessions();
			});
			connect(filters, &QComboBox::editTextChanged, this, [this](const QString& text) {
				if (inInit || text.isEmpty() || text == currentFilter)
					return;
				currentFilter = text;
				populateSessions();
			});
			connect(filters, &QComboBox::activated, this, [this](int i) {
				const QString text = filters->itemText(i);
				const bool dif = text != currentFilter;
				currentFilter = text;
				if (cfg::moveToTop(cfg::kFilters, currentFilter))
				{
					populateFilters();
					if (dif)
						populateSessions();
				}
				list->setFocus();
			});
		}

		// the filter typed is kept at the top of the list when leaving (upstream CBN_KILLFOCUS)
		void done(int r) override
		{
			if (!currentFilter.isEmpty())
				cfg::moveToTop(cfg::kFilters, currentFilter);
			cfg::putInt(kSessionsDialogWidth, width());
			cfg::putInt(kSessionsDialogHeight, height());
			if (favoriteChanged && r == QDialog::Rejected)
				updateFavorites();
			QDialog::done(r);
		}

	protected:
		bool eventFilter(QObject* o, QEvent* e) override
		{
			// upstream onVirtualKey: a letter, a digit or '-' selects the first session beginning with it
			if (o == list && e->type() == QEvent::KeyPress)
			{
				const QString t = static_cast<QKeyEvent*>(e)->text();
				if (t.size() == 1 && (t[0].isLetterOrNumber() || t[0] == QLatin1Char('-')))
				{
					for (int i = 0; i < list->count(); ++i)
						if (sessionName(list->item(i)->data(Qt::UserRole).toInt()).startsWith(t, Qt::CaseInsensitive))
						{
							list->setCurrentRow(i);
							break;
						}
					return true;
				}
			}
			return QDialog::eventFilter(o, e);
		}

	private:
		int selectedIndex() const
		{
			const QListWidgetItem* it = list->currentItem();
			return it ? it->data(Qt::UserRole).toInt() : g_defIdx;
		}

		void finish()
		{
			if (favoriteChanged)
			{
				updateFavorites();
				favoriteChanged = false;
			}
			accept();
		}

		void onLoad()
		{
			const int si = selectedIndex();
			const bool l1 = lic->isChecked(), l2 = lwc->isChecked();
			finish();
			loadSession(si, l1, l2);
		}

		void onNew()
		{
			int mode = 0;
			const QString name = askName(this, QStringLiteral("Create New Session"), QString(), &mode, sessionName(selectedIndex()));
			if (name.isEmpty())
				return;
			const QString dst = fileOfName(name);
			if (mode == 0)
				createFileIfMissing(dst, SES_DEFAULT_CONTENTS);
			else if (mode == 1)
			{
				const std::wstring w = dst.toStdWString();
				host().npp(NPPM_SAVECURRENTSESSION, 0, reinterpret_cast<LPARAM>(w.c_str()));
			}
			else if (!QFile::copy(sessionFile(selectedIndex()), dst))
			{
				showError(QStringLiteral("Error copying to \"%1\".").arg(dst));
				return;
			}
			readSessionDirectory();
			populateSessions(sessionIndex(name));
		}

		void onRename()
		{
			Session* s = sessionObject(selectedIndex());
			if (!s)
				return;
			const QString name = askName(this, QStringLiteral("Rename Selected Session"), s->name);
			if (name.isEmpty())
				return;
			const QString src = sessionFile(s->index), dst = fileOfName(name);
			if (!QFile::rename(src, dst))
			{
				showError(QStringLiteral("Error renaming from \"%1\" to \"%2\".").arg(src, dst));
				return;
			}
			renameSession(s->index, name);
			if (s->isFavorite)
				updateFavorites();
			readSessionDirectory();
			populateSessions(sessionIndex(name));
		}

		void onDelete()
		{
			Session* s = sessionObject(selectedIndex());
			if (!s)
				return;
			if (s->index == g_defIdx)
			{
				QMessageBox::warning(this, QString::fromLatin1(PLUGIN_FULL_NAME), QStringLiteral("Cannot delete the default session."));
				return;
			}
			if (s->index == g_curIdx)
			{
				QMessageBox::warning(this, QString::fromLatin1(PLUGIN_FULL_NAME), QStringLiteral("Cannot delete the current session."));
				return;
			}
			QMessageBox box(QMessageBox::Question, QStringLiteral("Delete Selected Session"),
				QStringLiteral("Are you sure you want to delete the selected session \"%1\"?").arg(s->name), QMessageBox::Ok | QMessageBox::Cancel, this);
			box.setObjectName(QStringLiteral("SessionMgrDelete"));
			if (box.exec() != QMessageBox::Ok)
				return;
			if (!QFile::remove(sessionFile(s->index)))
			{
				showError(QStringLiteral("Error deleting \"%1\".").arg(sessionFile(s->index)));
				return;
			}
			if (s->isFavorite)
				favoriteChanged = true;
			if (s->index == g_prvIdx)
				resetPreviousIndex();
			readSessionDirectory();
			populateSessions();
		}

		void onFavorite()
		{
			Session* s = sessionObject(selectedIndex());
			if (!s)
				return;
			s->isFavorite = !s->isFavorite;
			list->currentItem()->setText(markOf(*s) + QLatin1Char('\t') + s->name);
			favoriteChanged = true;
		}

		void populateFilters()
		{
			const bool was = inInit;
			inInit = true;
			filters->clear();
			const QStringList all = cfg::children(cfg::kFilters);
			filters->addItems(all);
			if (!all.isEmpty())
			{
				filters->setCurrentIndex(0);
				currentFilter = all.first();
			}
			else
				currentFilter.clear();
			inInit = was;
		}

		bool isFiltered(const Session& s) const
		{
			if (currentFilter.isEmpty() || currentFilter == QLatin1String("*") || s.index == g_curIdx || s.index == g_prvIdx)
				return true;
			if (cfg::getBool(kUseFilterWildcards))
			{
				const QRegularExpression re(QRegularExpression::wildcardToRegularExpression(currentFilter, QRegularExpression::UnanchoredWildcardConversion),
					QRegularExpression::CaseInsensitiveOption);
				return QRegularExpression(QLatin1Char('^') + re.pattern() + QLatin1Char('$'), QRegularExpression::CaseInsensitiveOption).match(s.name).hasMatch();
			}
			return s.name.startsWith(currentFilter, Qt::CaseInsensitive);
		}

		static QString markOf(const Session& s)
		{
			if (s.isFavorite)
			{
				if (s.index == g_curIdx)
					return cfg::mark(kCurrentFavMark);
				if (s.index == g_prvIdx)
					return cfg::mark(kPreviousFavMark);
				if (s.index == g_defIdx)
					return cfg::mark(kDefaultFavMark);
				return cfg::mark(kFavoriteMark);
			}
			if (s.index == g_curIdx)
				return cfg::mark(kCurrentMark);
			if (s.index == g_prvIdx)
				return cfg::mark(kPreviousMark);
			if (s.index == g_defIdx)
				return cfg::mark(kDefaultMark);
			return QStringLiteral(" ");
		}

		void populateSessions(int selIdx = SI_CURRENT)
		{
			list->clear();
			if (selIdx == SI_CURRENT)
				selIdx = g_curIdx;
			int selRow = -1;
			for (Session& s : g_sessions)
			{
				s.isVisible = isFiltered(s);
				if (!s.isVisible)
					continue;
				auto* item = new QListWidgetItem(markOf(s) + QLatin1Char('\t') + s.name);
				item->setData(Qt::UserRole, s.index);
				list->addItem(item);
				if (s.index == selIdx)
					selRow = list->count() - 1;
			}
			if (list->count())
				list->setCurrentRow(selRow >= 0 ? selRow : 0);
		}

		QComboBox* filters;
		QCheckBox *wild, *lic, *lwc;
		QListWidget* list;
		QRadioButton *byAlpha, *byDate;
		QString currentFilter;
		bool inInit = false;
		bool favoriteChanged = false;
	};

	void showSessions()
	{
		readSessionDirectory();
		SessionsDialog dlg(mainWindow());
		dlg.exec();
	}

	void showSettings()
	{
		QDialog dlg(mainWindow());
		dlg.setObjectName(QStringLiteral("SessionMgrSettings"));
		dlg.setWindowTitle(QStringLiteral("Settings"));
		auto* v = new QVBoxLayout(&dlg);
		auto check = [&](const char* name, const QString& text, SettingId id) {
			auto* c = new QCheckBox(text);
			c->setObjectName(QString::fromLatin1(name));
			c->setChecked(cfg::getBool(id));
			v->addWidget(c);
			return c;
		};
		auto* asv = check("automaticSave", QStringLiteral("Auto save"), kAutomaticSave);
		auto* ald = check("automaticLoad", QStringLiteral("Auto load"), kAutomaticLoad);
		auto* lic = check("loadIntoCurrent", QStringLiteral("Load into current"), kLoadIntoCurrent);
		auto* lwc = check("loadWithoutClosing", QStringLiteral("Load without closing"), kLoadWithoutClosing);
		auto* sitb = check("showInTitlebar", QStringLiteral("Show in title bar"), kShowInTitlebar);
		auto* sisb = check("showInStatusbar", QStringLiteral("Show in status bar"), kShowInStatusbar);
		auto* gbkm = check("useGlobalProperties", QStringLiteral("Global properties"), kUseGlobalProperties);
		auto* ctxm = check("useContextMenu", QStringLiteral("Use context menu"), kUseContextMenu);
		auto* form = new QFormLayout;
		auto* dirRow = new QHBoxLayout;
		auto* dir = new QLineEdit(cfg::getStr(kSessionDirectory));
		dir->setObjectName(QStringLiteral("sessionDirectory"));
		auto* browse = new QToolButton;
		browse->setText(QStringLiteral("..."));
		dirRow->addWidget(dir, 1);
		dirRow->addWidget(browse);
		auto* ext = new QLineEdit(cfg::getStr(kSessionExtension));
		ext->setObjectName(QStringLiteral("sessionExtension"));
		form->addRow(QStringLiteral("Session files folder:"), dirRow);
		form->addRow(QStringLiteral("Session file extension:"), ext);
		v->addLayout(form);
		auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
		v->addWidget(buttons);
		QObject::connect(browse, &QToolButton::clicked, &dlg, [&] {
			const QString d = QFileDialog::getExistingDirectory(&dlg, QStringLiteral("Select a folder for the session files"), dir->text());
			if (!d.isEmpty())
				dir->setText(d);
		});
		QObject::connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
		QObject::connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
		const int w = cfg::getInt(kSettingsDialogWidth), h = cfg::getInt(kSettingsDialogHeight);
		if (w > 0 && h > 0)
			dlg.resize(w, h);
		dir->setFocus();
		const int r = dlg.exec();
		cfg::putInt(kSettingsDialogWidth, dlg.width());
		cfg::putInt(kSettingsDialogHeight, dlg.height());
		if (r != QDialog::Accepted)
			return;
		if (cfg::getBool(kUseContextMenu) && !ctxm->isChecked())
			ctx::unload();
		cfg::putBool(kAutomaticSave, asv->isChecked());
		cfg::putBool(kAutomaticLoad, ald->isChecked());
		cfg::putBool(kLoadIntoCurrent, lic->isChecked());
		cfg::putBool(kLoadWithoutClosing, lwc->isChecked());
		cfg::putBool(kShowInTitlebar, sitb->isChecked());
		cfg::putBool(kShowInStatusbar, sisb->isChecked());
		cfg::putBool(kUseGlobalProperties, gbkm->isChecked());
		cfg::putBool(kUseContextMenu, ctxm->isChecked());
		const QString oldDir = cfg::getStr(kSessionDirectory), oldExt = cfg::getStr(kSessionExtension);
		if (!cfg::setSessionDirectory(dir->text().trimmed()))
			return;
		cfg::setSessionExtension(ext->text().trimmed());
		cfg::saveSettings();
		if (cfg::getStr(kSessionDirectory) != oldDir || cfg::getStr(kSessionExtension) != oldExt)
			readSessionDirectory();
		updateNppBars();
	}

	std::string pluginDir()
	{
		Dl_info info{};
		if (!::dladdr(reinterpret_cast<void*>(&pluginDir), &info) || !info.dli_fname)
			return {};
		return std::filesystem::path(info.dli_fname).parent_path().string();
	}

	void cbSessions() { showSessions(); }
	void cbSettings() { showSettings(); }
	void cbSaveCurrent() { saveSession(SI_CURRENT); }
	void cbLoadPrevious() { loadSession(SI_PREVIOUS); }
	void cbHelp() { nplx::openUrl(pluginDir() + "/doc/SessionMgr.html"); }
	void cbAbout()
	{
		nplx::showAbout(NPLX_PORT_INFO, "Special thanks to..\n- Don Ho and team, for Notepad++\n- You! for using Session Manager\n- Dave Brotherstone, for PluginManager\n- Jack Handy, for wildcardMatch\n- Jens Lorenz and Thell Fowler, for example code\n- Julien Audo, for ResEdit\n- Lee Thomason, for TinyXML2\n- Nemanja Trifunovic, for UTF8-CPP\n- Users at the plugin forum, for testing and feedback\nCopyright 2011-2015 Michael Foster. GNU GPL v3.");
	}
	template <int N> void cbFav() { loadSession(sessionIndex(QString::fromUtf8(g_menuItems[MNU_BASE_MAX_ITEMS + N]._itemName))); }
	using Fn = void (*)();
	const Fn favFns[MNU_MAX_FAVS] = { cbFav<1>, cbFav<2>, cbFav<3>, cbFav<4>, cbFav<5>, cbFav<6>, cbFav<7>, cbFav<8>, cbFav<9>, cbFav<10>, cbFav<11>,
		cbFav<12>, cbFav<13>, cbFav<14>, cbFav<15>, cbFav<16>, cbFav<17>, cbFav<18>, cbFav<19>, cbFav<20> };

	void backupFiles()
	{
		const QString backup = g_cfgDir + QStringLiteral("backup/");
		const QString sesBackup = backup + QStringLiteral("sessions/");
		if (!QDir().mkpath(sesBackup))
			return;
		auto copyOver = [](const QString& from, const QString& to) {
			if (!QFileInfo::exists(from))
				return;
			QFile::remove(to);
			QFile::copy(from, to);
		};
		copyOver(settingsFile(), backup + QStringLiteral("settings.xml"));
		copyOver(globalFile(), backup + QStringLiteral("global.xml"));
		copyOver(ctxMenuFile(), backup + QStringLiteral("contextMenu.xml"));
		const QDir sesDir(cfg::getStr(kSessionDirectory));
		for (const QFileInfo& fi : sesDir.entryInfoList(QDir::Files))
			copyOver(fi.filePath(), sesBackup + fi.fileName());
	}

	// upstream sys_init, app_init, mnu_init: run from getFuncsArray, after setInfo
	FuncItem* menuItems()
	{
		static bool done = false;
		if (done)
			return g_menuItems;
		done = true;
		// NPLX: without a plugins config folder (a host that gives none) there is nothing to load, and no error to show
		const std::string configDir = host().pluginsConfigDir();
		g_cfgDir = QString::fromStdString(configDir) + QStringLiteral("/SessionMgr/");
		if (!configDir.empty())
		{
			QDir().mkpath(g_cfgDir);
			createFileIfMissing(globalFile(), GLB_DEFAULT_CONTENT);
		}
		const bool loaded = !configDir.empty() && cfg::loadSettings();
		if (loaded)
		{
			QDir().mkpath(cfg::getStr(kSessionDirectory));
			cfg::confirmDefaultSession();
			if (cfg::getBool(kBackupOnStartup))
				backupFiles();
			if (cfg::getBool(kCleanGlobalProperties))
				prp::removeMissingFilesFromGlobal();
			readSessionDirectory(true);
			g_menuMainLabel = cfg::getStr(kMenuLabelMain);
		}
		const SettingId labels[] = { kMenuLabelSub1, kMenuLabelSub2, kMenuLabelSub3, kMenuLabelSub4, kSettingsCount, kMenuLabelSub5, kMenuLabelSub6 };
		const Fn fns[] = { cbSessions, cbSettings, cbSaveCurrent, cbLoadPrevious, nullptr, cbHelp, cbAbout };
		for (int i = 0; i < MNU_BASE_MAX_ITEMS; ++i)
		{
			const QString label = labels[i] == kSettingsCount ? QStringLiteral("-") : (loaded ? cfg::getStr(labels[i]) : QString::fromUtf8(cfg::settings[labels[i]].def));
			nplx::setItemName(g_menuItems[i], label.toUtf8().constData());
			g_menuItems[i]._pFunc = fns[i];
		}
		if (loaded)
		{
			const QStringList favs = cfg::children(cfg::kFavorites);
			int n = 0;
			for (const QString& f : favs)
			{
				if (n >= MNU_MAX_FAVS)
					break;
				FuncItem& item = g_menuItems[MNU_BASE_MAX_ITEMS + 1 + n];
				nplx::setItemName(item, f.toUtf8().constData());
				item._pFunc = favFns[n];
				++n;
			}
			if (n > 0)
			{
				nplx::setItemName(g_menuItems[MNU_BASE_MAX_ITEMS], "-");
				g_menuItems[MNU_BASE_MAX_ITEMS]._pFunc = nullptr;
				g_menuItemsCount = MNU_BASE_MAX_ITEMS + 1 + n;
			}
		}
		return g_menuItems;
	}
	int menuCount()
	{
		menuItems();
		return g_menuItemsCount;
	}

	// ---- timers (upstream polls them on every notification)
	QTimer* singleShot()
	{
		auto* t = new QTimer(qApp);
		t->setSingleShot(true);
		return t;
	}
	QTimer* g_closeTimer = nullptr;  // a file closed: save unless NotePadLX is shutting down
	QTimer* g_marginTimer = nullptr; // a bookmark or fold margin click: save

	void onNppReady()
	{
		g_appReady = true;
		g_closeTimer = singleShot();
		QObject::connect(g_closeTimer, &QTimer::timeout, g_closeTimer, [] {
			if (g_appReady && !g_sesLoading && !g_shuttingDown)
				saveSession(g_curIdx);
		});
		g_marginTimer = singleShot();
		QObject::connect(g_marginTimer, &QTimer::timeout, g_marginTimer, [] {
			if (g_appReady && !g_sesLoading)
				saveSession(g_curIdx);
		});
		QObject::connect(mainWindow(), &QWidget::windowTitleChanged, mainWindow(), [](const QString&) { QTimer::singleShot(0, [] { updateTitle(); }); });
		if (cfg::getBool(kAutomaticLoad))
		{
			g_prvIdx = sessionIndex(cfg::getStr(kPreviousSession));
			const QString cur = cfg::getStr(kCurrentSession);
			// no current session yet (lic = false), and the files of the command line stay open (lwc = true)
			if (!cur.isEmpty())
				loadSession(sessionIndex(cur), false, true, true);
		}
		updateNppBars();
	}

	void onNotify(SCNotification* n)
	{
		const UINT_PTR bufferId = static_cast<UINT_PTR>(n->nmhdr.idFrom);
		const NppData& d = host().data();
		if (n->nmhdr.hwndFrom == d._nppHandle)
		{
			switch (n->nmhdr.code)
			{
				case NPPN_READY: onNppReady(); break;
				case NPPN_BEFORESHUTDOWN:
				case NPPN_SHUTDOWN:
					g_shuttingDown = true;
					if (g_closeTimer)
						g_closeTimer->stop();
					if (n->nmhdr.code == NPPN_SHUTDOWN)
					{
						g_appReady = false;
						if (cfg::dirty)
							cfg::saveSettings();
					}
					break;
				case NPPN_CANCELSHUTDOWN: g_shuttingDown = false; break;
				case NPPN_FILEOPENED:
					g_bidFileOpened = bufferId;
					if (!g_appReady)
						g_fileOpenedFromCmdLine = true;
					break;
				case NPPN_FILESAVED:
					updateNppBars();
					[[fallthrough]];
				case NPPN_LANGCHANGED:
					if (g_appReady && !g_sesLoading && cfg::getBool(kAutomaticSave))
						saveSession(g_curIdx);
					break;
				case NPPN_FILECLOSED:
					if (g_appReady && !g_sesLoading && !g_shuttingDown && cfg::getBool(kAutomaticSave) && g_closeTimer)
						g_closeTimer->start(std::max(0, cfg::getInt(kSessionSaveDelay)) * 1000);
					break;
				case NPPN_DOCORDERCHANGED:
					if (g_appReady && !g_sesLoading && cfg::getBool(kAutomaticSave))
						saveSession(g_curIdx);
					break;
				case NPPN_BUFFERACTIVATED:
					if (g_appReady && !g_sesLoading)
					{
						updateNppBars();
						if (g_bidFileOpened == bufferId) // activated right after it was opened
						{
							if (cfg::getBool(kUseGlobalProperties))
								prp::updateDocumentFromGlobal(g_bidFileOpened);
							if (cfg::getBool(kAutomaticSave))
								saveSession(g_curIdx);
						}
					}
					g_bidFileOpened = 0;
					break;
				default: break;
			}
		}
		else if (n->nmhdr.hwndFrom == d._scintillaMainHandle || n->nmhdr.hwndFrom == d._scintillaSecondHandle)
		{
			switch (n->nmhdr.code)
			{
				case SCN_SAVEPOINTLEFT:
				case SCN_SAVEPOINTREACHED:
					if (cfg::getBool(kShowInTitlebar))
						QTimer::singleShot(0, [] { updateTitle(); });
					break;
				case SCN_MARGINCLICK:
					if (g_appReady && !g_sesLoading && cfg::getBool(kAutomaticSave) && g_marginTimer &&
						(n->margin == NPP_BOOKMARK_MARGIN_ID || n->margin == NPP_FOLD_MARGIN_ID))
						g_marginTimer->start(1000);
					break;
				default: break;
			}
		}
	}

	void copyOut(wchar_t* dst, const QString& s)
	{
		const std::wstring w = s.toStdWString();
		const size_t n = std::min(w.size(), static_cast<size_t>(MAX_PATH - 1));
		std::wmemcpy(dst, w.data(), n);
		dst[n] = 0;
	}

	// the P2P API (upstream app_msgProc)
	LRESULT onMessage(UINT message, WPARAM, LPARAM lParam)
	{
		if (message != NPPM_MSGTOPLUGIN || !lParam)
			return 1;
		auto* api = reinterpret_cast<SessionMgrApiData*>(lParam);
		if (!g_appReady || g_sesLoading)
		{
			api->iData = SM_BUSY;
			return 1;
		}
		const QString wData = QString::fromWCharArray(api->wData);
		switch (api->message)
		{
			case SMM_SES_LOAD:
			{
				const int i = sessionIndex(wData);
				if (i <= SI_NONE)
					api->iData = SM_INVARG;
				else
				{
					loadSession(i);
					api->iData = SM_OK;
				}
				break;
			}
			case SMM_SES_LOAD_PRV:
				loadSession(SI_PREVIOUS);
				api->iData = SM_OK;
				break;
			case SMM_SES_LOAD_DEF:
				loadSession(SI_DEFAULT);
				api->iData = SM_OK;
				break;
			case SMM_SES_SAVE:
				saveSession(SI_CURRENT);
				api->iData = SM_OK;
				break;
			case SMM_SES_GET_NAME:
				copyOut(api->wData, sessionName(SI_CURRENT));
				api->iData = SM_OK;
				break;
			case SMM_SES_GET_FQN:
				copyOut(api->wData, sessionFile(SI_CURRENT));
				api->iData = SM_OK;
				break;
			case SMM_CFG_GET_INT:
			{
				const int si = api->iData;
				if ((si >= kAutomaticSave && si <= kSettingsSavePoll) || (si >= kCurrentMark && si <= kSessionSortOrder) ||
					(si >= kSessionsDialogWidth && si <= kDebugLogLevel))
				{
					api->wData[0] = static_cast<wchar_t>(cfg::getInt(static_cast<SettingId>(si)));
					api->iData = SM_OK;
				}
				else
					api->iData = SM_INVARG;
				break;
			}
			case SMM_CFG_PUT_INT:
			{
				const int si = api->iData;
				if ((si >= kAutomaticSave && si <= kSettingsSavePoll) || (si >= kCurrentMark && si <= kSessionSortOrder) || si == kDebugLogLevel)
				{
					const int v = static_cast<int>(api->wData[0]);
					if (si == kUseContextMenu && cfg::getBool(kUseContextMenu) && !v)
						ctx::unload();
					cfg::putInt(static_cast<SettingId>(si), v);
					if ((si == kShowInTitlebar || si == kShowInStatusbar) && v)
						updateNppBars();
					api->iData = SM_OK;
				}
				else
					api->iData = SM_INVARG;
				break;
			}
			case SMM_CFG_GET_STR:
			{
				const int si = api->iData;
				if (si >= 0 && si <= kDebugLogFile)
				{
					copyOut(api->wData, cfg::getStr(static_cast<SettingId>(si)));
					api->iData = SM_OK;
				}
				else
					api->iData = SM_INVARG;
				break;
			}
			case SMM_CFG_PUT_STR:
			{
				const int si = api->iData;
				if (si == kSessionDirectory)
				{
					if (!cfg::setSessionDirectory(wData))
						api->iData = SM_ERROR;
					else
					{
						cfg::saveSettings();
						readSessionDirectory();
						api->iData = SM_OK;
					}
				}
				else if (si == kSessionExtension)
				{
					cfg::setSessionExtension(wData);
					cfg::saveSettings();
					readSessionDirectory();
					api->iData = SM_OK;
				}
				else if ((si >= kMenuLabelMain && si <= kMenuLabelSub6) || si == kDebugLogFile)
				{
					cfg::putStr(static_cast<SettingId>(si), wData);
					api->iData = SM_OK;
				}
				else
					api->iData = SM_INVARG;
				break;
			}
			case SMM_NPP_CFG_DIR:
				copyOut(api->wData, QFileInfo(ctxMenuFile()).absolutePath());
				api->iData = SM_OK;
				break;
			case SMM_FAV_CLR:
				updateFavorites(true);
				api->iData = SM_OK;
				break;
			case SMM_FAV_SET:
			{
				const int i = sessionIndex(wData);
				Session* s = i > SI_NONE ? sessionObject(i) : nullptr;
				if (i <= SI_NONE)
					api->iData = SM_INVARG;
				else if (!s)
					api->iData = SM_ERROR;
				else
				{
					s->isFavorite = api->iData != 0;
					updateFavorites();
					api->iData = SM_OK;
				}
				break;
			}
			case SMM_FIL_CLR:
				cfg::deleteChildren(cfg::kFilters);
				cfg::addChild(cfg::kFilters, QStringLiteral("*"));
				api->iData = SM_OK;
				break;
			case SMM_FIL_ADD:
				cfg::moveToTop(cfg::kFilters, wData);
				api->iData = SM_OK;
				break;
			default: api->iData = SM_INVMSG; break;
		}
		return 1;
	}
}

NPLX_PLUGIN_ENTRY_POINTS("Session Manager", menuItems(), menuCount(), onNotify, onMessage)

// for the tests: the settings saved now, and the current session's name
NPLX_PLUGIN_EXPORT void nplxSessionMgrFlush()
{
	if (cfg::dirty)
		cfg::saveSettings();
}
