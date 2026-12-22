// TC Syslog Finder (https://github.com/bsagarzazu/npp-tc-syslog-finder), by bsagarzazu. GPL-2.0 (LICENSE).
//
// NPLX: upstream PluginDefinition.cpp, ported to NotePadLX (Linux) on the plugin kit: the folder search is QDir, the
// folder picker QFileDialog, "explore" opens the desktop's file manager, and the guessed syslog folder under
// SIEMENS_LOGGING_ROOT uses "/" (Teamcenter servers run on Linux too).

#include <QApplication>
#include <QDateTime>
#include <QDesktopServices>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QTimer>
#include <QUrl>

#include <cstdlib>
#include <cstring>
#include <set>
#include <string>

#include "NplxPluginKit.h"

namespace
{
	constexpr int nbFunc = 12;
	FuncItem funcItem[nbFunc];
	ShortcutKey syslogShortcut = { false, true, true, 'L' };
	ShortcutKey highlightPrefixShortcut = { false, true, true, 'P' };
	ShortcutKey folderShortcut = { false, true, true, 'F' };
	ShortcutKey rootShortcut = { false, true, true, 'R' };
	ShortcutKey cleanShortcut = { false, true, true, 'C' };

	const char szIniSection[] = "Settings";
	struct Config
	{
		std::string rootPath, syslogPath, syslogFilePattern, customPrefix, cleanupFilePattern, threshold;
		std::string debugColor, infoColor, warningColor, errorColor, otherColor;
	} cfg;

	nplx::Settings& settings()
	{
		static nplx::Settings s("TCSyslogFinder");
		return s;
	}

	void saveConfigValue(const char* key, const std::string& value)
	{
		settings().set(szIniSection, key, value);
		settings().save();
	}

	void loadConfig()
	{
		nplx::Settings& s = settings();
		const bool existed = QFile::exists(QString::fromStdString(s.path()));
		s.load();
		cfg.rootPath = s.get(szIniSection, "LogsRootPath");
		cfg.syslogPath = s.get(szIniSection, "SyslogPath");
		cfg.syslogFilePattern = s.get(szIniSection, "SyslogFilePattern", "tcserver*.syslog");
		cfg.customPrefix = s.get(szIniSection, "CustomPrefix");
		cfg.cleanupFilePattern = s.get(szIniSection, "CleanupFilePattern", "tcserver*.syslog");
		cfg.threshold = s.get(szIniSection, "CleanupThreshold", "7");
		cfg.debugColor = s.get(szIniSection, "DebugColor", "#91A0AE");
		cfg.infoColor = s.get(szIniSection, "InfoColor", "#7FAFD4");
		cfg.warningColor = s.get(szIniSection, "WarningColor", "#D6B66C");
		cfg.errorColor = s.get(szIniSection, "ErrorColor", "#D17C7C");
		cfg.otherColor = s.get(szIniSection, "OtherColor", "#A6A6A6");
		if (existed)
			return;
		// the first time: the paths from SIEMENS_LOGGING_ROOT, and every setting written out to be edited
		if (const char* env = std::getenv("SIEMENS_LOGGING_ROOT"); env && *env)
		{
			cfg.rootPath = env;
			const std::string guessed = cfg.rootPath + "/Teamcenter/ServerManagers/TcCluster/PoolA/TcServer";
			if (QFileInfo(QString::fromStdString(guessed)).isDir())
				cfg.syslogPath = guessed;
		}
		s.set(szIniSection, "LogsRootPath", cfg.rootPath);
		s.set(szIniSection, "SyslogPath", cfg.syslogPath);
		s.set(szIniSection, "SyslogFilePattern", cfg.syslogFilePattern);
		s.set(szIniSection, "CustomPrefix", cfg.customPrefix);
		s.set(szIniSection, "CleanupFilePattern", cfg.cleanupFilePattern);
		s.set(szIniSection, "CleanupThreshold", cfg.threshold);
		s.set(szIniSection, "DebugColor", cfg.debugColor);
		s.set(szIniSection, "InfoColor", cfg.infoColor);
		s.set(szIniSection, "WarningColor", cfg.warningColor);
		s.set(szIniSection, "ErrorColor", cfg.errorColor);
		s.set(szIniSection, "OtherColor", cfg.otherColor);
		s.save();
	}

	void warn(const char* text) { nplx::messageBox("TC Syslog Finder", text, true); }

	void scrollToEnd()
	{
		const nplx::Host& h = nplx::host();
		h.npp(NPPM_MENUCOMMAND, 0, IDM_VIEW_MONITORING);
		const Sci_Position nLastLine = h.sci(SCI_GETLINECOUNT) - 1;
		if (nLastLine >= 0)
		{
			h.sci(SCI_ENSUREVISIBLE, static_cast<WPARAM>(nLastLine));
			h.sci(SCI_GOTOLINE, static_cast<WPARAM>(nLastLine));
			h.sci(SCI_SCROLLCARET);
		}
	}

	// ---- log level highlighting (upstream)
	enum class LogLevel { Debug, Info, Warning, Error, Other };
	constexpr int logLevelCount = 5;
	int logLevelIndicatorIds[logLevelCount] = { -1, -1, -1, -1, -1 };
	std::set<UINT_PTR> highlightedBufferIds;

	bool parseRgbColor(const std::string& text, int* color)
	{
		if (text.size() != 7 || text[0] != '#')
			return false;
		char* end = nullptr;
		const long v = std::strtol(text.c_str() + 1, &end, 16);
		if (!end || *end)
			return false;
		*color = static_cast<int>(((v >> 16) & 0xFF) | (v & 0xFF00) | ((v & 0xFF) << 16)); // RGB() order
		return true;
	}

	bool isLevelWordCharacter(char ch)
	{
		return (ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') || ch == '_';
	}

	bool containsLevelToken(const char* line, size_t lineLength, const char* token)
	{
		const size_t tokenLength = std::strlen(token);
		if (tokenLength > lineLength)
			return false;
		for (size_t i = 0; i + tokenLength <= lineLength; ++i)
		{
			if (i > 0 && isLevelWordCharacter(line[i - 1]))
				continue;
			if (i + tokenLength < lineLength && isLevelWordCharacter(line[i + tokenLength]))
				continue;
			size_t j = 0;
			while (j < tokenLength)
			{
				char ch = line[i + j];
				if (ch >= 'a' && ch <= 'z')
					ch = static_cast<char>(ch - 'a' + 'A');
				if (ch != token[j])
					break;
				++j;
			}
			if (j == tokenLength)
				return true;
		}
		return false;
	}

	LogLevel classifyLogLevel(const char* line, size_t lineLength)
	{
		if (containsLevelToken(line, lineLength, "ERROR") || containsLevelToken(line, lineLength, "FATAL") || containsLevelToken(line, lineLength, "CRITICAL"))
			return LogLevel::Error;
		if (containsLevelToken(line, lineLength, "WARNING") || containsLevelToken(line, lineLength, "WARN"))
			return LogLevel::Warning;
		if (containsLevelToken(line, lineLength, "INFO"))
			return LogLevel::Info;
		if (containsLevelToken(line, lineLength, "DEBUG") || containsLevelToken(line, lineLength, "TRACE"))
			return LogLevel::Debug;
		return LogLevel::Other;
	}

	void clearPrefixLineHighlights(Sci_Position docLength)
	{
		for (int id : logLevelIndicatorIds)
		{
			if (id < 0)
				continue;
			nplx::host().sci(SCI_SETINDICATORCURRENT, static_cast<WPARAM>(id));
			nplx::host().sci(SCI_INDICATORCLEARRANGE, 0, docLength);
		}
	}

	void markPrefixLinesByLevel(const std::string& customPrefix)
	{
		const nplx::Host& h = nplx::host();
		const UINT_PTR bufferId = static_cast<UINT_PTR>(h.npp(NPPM_GETCURRENTBUFFERID));
		if (bufferId == 0)
			return;
		auto highlighted = highlightedBufferIds.find(bufferId);
		if (highlighted != highlightedBufferIds.end())
		{
			clearPrefixLineHighlights(h.sci(SCI_GETLENGTH));
			highlightedBufferIds.erase(highlighted);
			return;
		}
		if (customPrefix.empty())
		{
			warn("Custom prefix not set. Use 'Edit Settings' to set it.");
			return;
		}
		int colors[logLevelCount];
		const std::string* colorValues[logLevelCount] = { &cfg.debugColor, &cfg.infoColor, &cfg.warningColor, &cfg.errorColor, &cfg.otherColor };
		for (int i = 0; i < logLevelCount; ++i)
		{
			if (!parseRgbColor(*colorValues[i], &colors[i]))
			{
				warn("A lint color is invalid. Use the #RRGGBB format in the settings.");
				return;
			}
		}
		if (logLevelIndicatorIds[0] < 0)
		{
			int firstIndicatorId = 0;
			if (!h.npp(NPPM_ALLOCATEINDICATOR, logLevelCount, reinterpret_cast<LPARAM>(&firstIndicatorId)))
			{
				warn("Unable to allocate indicators for log highlighting.");
				return;
			}
			for (int i = 0; i < logLevelCount; ++i)
				logLevelIndicatorIds[i] = firstIndicatorId + i;
		}
		const Sci_Position docLength = h.sci(SCI_GETLENGTH);
		const Sci_Position lineCount = h.sci(SCI_GETLINECOUNT);
		const LRESULT previousIndicatorId = h.sci(SCI_GETINDICATORCURRENT);
		const LRESULT previousSearchFlags = h.sci(SCI_GETSEARCHFLAGS);
		const LRESULT previousTargetStart = h.sci(SCI_GETTARGETSTART);
		const LRESULT previousTargetEnd = h.sci(SCI_GETTARGETEND);
		for (int i = 0; i < logLevelCount; ++i)
		{
			h.sci(SCI_INDICSETSTYLE, static_cast<WPARAM>(logLevelIndicatorIds[i]), INDIC_FULLBOX);
			h.sci(SCI_INDICSETFORE, static_cast<WPARAM>(logLevelIndicatorIds[i]), colors[i]);
			h.sci(SCI_INDICSETALPHA, static_cast<WPARAM>(logLevelIndicatorIds[i]), 55);
		}
		clearPrefixLineHighlights(docLength);
		h.sci(SCI_SETSEARCHFLAGS, SCFIND_NONE);
		for (Sci_Position lineNumber = 0; lineNumber < lineCount; ++lineNumber)
		{
			const Sci_Position lineStart = h.sci(SCI_POSITIONFROMLINE, static_cast<WPARAM>(lineNumber));
			const Sci_Position lineEnd = h.sci(SCI_GETLINEENDPOSITION, static_cast<WPARAM>(lineNumber));
			h.sci(SCI_SETTARGETRANGE, static_cast<WPARAM>(lineStart), lineEnd);
			if (h.sci(SCI_SEARCHINTARGET, customPrefix.size(), reinterpret_cast<LPARAM>(customPrefix.c_str())) < 0)
				continue;
			const std::string line = h.lineText(lineNumber);
			const LogLevel level = classifyLogLevel(line.data(), line.size());
			h.sci(SCI_SETINDICATORCURRENT, static_cast<WPARAM>(logLevelIndicatorIds[static_cast<int>(level)]));
			h.sci(SCI_INDICATORFILLRANGE, static_cast<WPARAM>(lineStart), lineEnd - lineStart);
		}
		h.sci(SCI_SETSEARCHFLAGS, static_cast<WPARAM>(previousSearchFlags));
		h.sci(SCI_SETTARGETRANGE, static_cast<WPARAM>(previousTargetStart), previousTargetEnd);
		h.sci(SCI_SETINDICATORCURRENT, static_cast<WPARAM>(previousIndicatorId));
		highlightedBufferIds.insert(bufferId);
	}

	QFileInfoList matching(const std::string& dir, const std::string& pattern)
	{
		return QDir(QString::fromStdString(dir)).entryInfoList({ QString::fromStdString(pattern) }, QDir::Files);
	}

	// ---- commands
	void openLatestSyslog()
	{
		loadConfig();
		if (cfg.syslogPath.empty())
		{
			warn("Path not set. Use 'Set TC Syslog Path'.");
			return;
		}
		const QFileInfoList files = matching(cfg.syslogPath, cfg.syslogFilePattern);
		if (files.isEmpty())
		{
			warn("No syslog files found.");
			return;
		}
		QFileInfo latest = files.first();
		for (const QFileInfo& f : files)
			if (f.lastModified() > latest.lastModified())
				latest = f;
		const std::string path = latest.absoluteFilePath().toStdString();
		if (nplx::host().npp(NPPM_DOOPEN_UTF8, 0, reinterpret_cast<LPARAM>(path.c_str())))
			QTimer::singleShot(0, qApp, scrollToEnd);
	}

	void highlightLinesContainingPrefixByLevel()
	{
		loadConfig();
		markPrefixLinesByLevel(cfg.customPrefix);
	}

	void explore(const std::string& path, const char* notSet)
	{
		if (path.empty())
			warn(notSet);
		else
			QDesktopServices::openUrl(QUrl::fromLocalFile(QString::fromStdString(path)));
	}

	void openSyslogFolder()
	{
		loadConfig();
		explore(cfg.syslogPath, "Path not set. Use 'Set TC Syslog Path'.");
	}

	void openRootFolder()
	{
		loadConfig();
		explore(cfg.rootPath, "Path not set. It is usually detected automatically from SIEMENS_LOGGING_ROOT or can be set in 'Edit Settings'.");
	}

	void cleanOldSyslogs()
	{
		loadConfig();
		if (cfg.syslogPath.empty())
		{
			warn("Path not set. Use 'Set TC Syslog Path'.");
			return;
		}
		int iThreshold = std::atoi(cfg.threshold.c_str());
		if (iThreshold <= 0 && cfg.threshold != "0")
			iThreshold = 7;
		if (!nplx::askYesNo("Clean Logs", "Delete all syslogs older than " + std::to_string(iThreshold) + " days?"))
			return;
		const QFileInfoList files = matching(cfg.syslogPath, cfg.cleanupFilePattern);
		if (files.isEmpty())
			return;
		const QDateTime limit = QDateTime::currentDateTime().addDays(-iThreshold);
		for (const QFileInfo& f : files)
			if (f.lastModified() < limit)
				QFile::remove(f.absoluteFilePath());
		nplx::messageBox("Success", "Old logs cleaned.");
	}

	void setSyslogPath()
	{
		loadConfig();
		const QString dir = QFileDialog::getExistingDirectory(QApplication::activeWindow(),
			QStringLiteral("Select Teamcenter syslog directory"), QString::fromStdString(cfg.syslogPath));
		if (dir.isEmpty())
			return;
		cfg.syslogPath = dir.toStdString();
		saveConfigValue("SyslogPath", cfg.syslogPath);
	}

	void openSettings()
	{
		loadConfig();
		nplx::host().npp(NPPM_DOOPEN_UTF8, 0, reinterpret_cast<LPARAM>(settings().path().c_str()));
		nplx::messageBox("TC Syslog Finder",
			"Configuration file opened.\n\nUpdate the settings and save the file (Ctrl+S).\n"
			"Changes will apply immediately on your next search.");
	}

	void openGitHubRepo() { nplx::openUrl("https://github.com/bsagarzazu/npp-tc-syslog-finder"); }

	void showAbout()
	{
		nplx::showAbout(NPLX_PORT_INFO, "Instantly find and open the latest Teamcenter syslog in Notepad++.\nLicense: GPL-2.0");
	}

	struct Init
	{
		Init()
		{
			auto set = [](int i, const char* name, PFUNCPLUGINCMD fn, ShortcutKey* sk = nullptr) {
				nplx::setItemName(funcItem[i], name);
				funcItem[i]._pFunc = fn;
				funcItem[i]._pShKey = sk;
			};
			set(0, "Open Latest TC Syslog", openLatestSyslog, &syslogShortcut);
			set(1, "Highlight Lines Containing Prefix by Level", highlightLinesContainingPrefixByLevel, &highlightPrefixShortcut);
			set(3, "Open Syslog Folder", openSyslogFolder, &folderShortcut);
			set(4, "Open TC Logs Root Folder", openRootFolder, &rootShortcut);
			set(5, "Clean Old Syslogs", cleanOldSyslogs, &cleanShortcut);
			set(7, "Set TC Syslog Path", setSyslogPath);
			set(8, "Edit Settings", openSettings);
			set(10, "GitHub Repository", openGitHubRepo);
			set(11, "About TC Syslog Finder", showAbout);
		}
	} init;

	void notify(SCNotification* n)
	{
		if (n->nmhdr.code == NPPN_FILECLOSED)
			highlightedBufferIds.erase(n->nmhdr.idFrom);
	}
	LRESULT message(UINT, WPARAM, LPARAM) { return TRUE; }
}

NPLX_PLUGIN_ENTRY_POINTS("TC Syslog Finder", funcItem, nbFunc, notify, message)
