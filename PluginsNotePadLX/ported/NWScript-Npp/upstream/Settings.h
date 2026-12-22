/** @file Settings.h
 * Controls the Plugin settings
 *
 **/
 // Copyright (C) 2022 - Leonardo Silva
 // The License.txt file describes the conditions under which this software may be distributed.

// NPLX: upstream's fields, sections and keys of NWScript-Npp.ini in a small INI reader/writer (upstream: MiniINI, jpcre2
// to split the lists). Booleans are written "true"/"false" as upstream. "compilerEngine" is written without the trailing space
// upstream's Save() had (so the choice is read back). The restart-hook keys are kept for the file's sake, but NotePadLX
// never restarts itself with them. The Notepad++ version check for Dark Theme reinstalls is not used.

#pragma once

#include <fstream>
#include <map>

#include "Common.h"

namespace NWScriptPlugin {

	enum class RestartMode { None, Normal, Admin };
	enum class RestartFunctionHook {
		None, ResetUserTokensPhase1, ResetEditorColorsPhase1, InstallDarkModePhase1, RepairOverrideMapPhase1, InstallAdditionalFilesPhase1
	};

	struct Settings {

		void InitSettings(const generic_string& sPluginConfigPath)
		{
			iniFilePathName = sPluginConfigPath;
			fileFiltersCompile = TEXT("*.nss");
			fileFiltersDisasm = TEXT("*.ncs");
		}

		// Menu command "Use Auto Indentation" enable/disable flag
		bool enableAutoIndentation = false;
		bool autoIndentationWarningAccepted = false;
		// Has the plugin installed the Engine Known Objects files once already?
		bool installedEngineKnownObjects = false;
		RestartMode notepadRestartMode = RestartMode::None;
		RestartFunctionHook notepadRestartFunction = RestartFunctionHook::None;
		// Controls auto-install Dark Theme
		bool darkThemePreviouslyInstalled = false;
		bool darkThemeInstallAttempt = false;
		generic_string notepadVersion;

		// Compiler settings
		bool compilerSettingsCreated = false;
		int neverwinterInstallChoice = 0;
		generic_string neverwinterOneInstallDir;
		generic_string neverwinterTwoInstallDir;
		bool ignoreInstallPaths = false;
		int compilerEngine = 0;
		uint32_t compilerFlags = 0;
		bool optimizeScript = true;
		bool useNonBiowareExtenstions = false;
		bool generateSymbols = false;
		int compileVersion = 174;
		bool useScriptPathToCompile = true;
		generic_string outputCompileDir;

		// Batch process files settings
		generic_string startingBatchFolder;
		int batchCompileMode = 0;
		bool recurseSubFolders = false;
		bool continueCompileOnFail = false;
		bool useScriptPathToBatchCompile = true;
		generic_string batchOutputCompileDir;

		// User's preferences
		bool autoDisplayDisassembled = true;
		bool autoDisplayDebugSymbols = true;
		bool autoInstallDarkTheme = false;
		bool legacyDarkModeUse = false;
		generic_string lastOpenedDir;

		// Plugin statistics
		int compileAttempts = 0;
		int compileSuccesses = 0;
		int compileFails = 0;
		int disassembledFiles = 0;
		int engineStructs = 0;
		int engineFunctionCount = 0;
		int engineConstants = 0;
		int userFunctionCount = 0;
		int userConstants = 0;

		// Compiler window settings
		int compilerWindowSelectedTab = 1;
		bool compilerWindowShowErrors = true;
		bool compilerWindowShowWarnings = true;
		bool compilerWindowShowInfos = false;
		bool compilerWindowConsoleWordWrap = true;
		bool compilerWindowConsoleShowErrors = true;
		bool compilerWindowConsoleShowWarnings = false;
		bool compilerWindowConsoleShowInfos = false;
		bool compilerWindowVisible = false;
		bool compilerWindowVisibleAllowChange = false;  // calculated on the fly... not to be saved

		std::string getChosenInstallDir() {
			return neverwinterInstallChoice == 0 ? properDirNameA(wstr2str(neverwinterOneInstallDir)) : properDirNameA(wstr2str(neverwinterTwoInstallDir));
		}

		generic_string getIncludeDirs() { return additionalIncludeDirs; }
		generic_string getFileFiltersCompile() { return fileFiltersCompile; }
		generic_string getFileFiltersDisasm() { return fileFiltersDisasm; }
		void setIncludeDirs(const generic_string& newDirs) { additionalIncludeDirs = newDirs; }
		void setFileFiltersCompile(const generic_string& newFilters) { fileFiltersCompile = newFilters; }
		void setFileFiltersDisasm(const generic_string& newFilters) { fileFiltersDisasm = newFilters; }

		// upstream PATHSPLITREGEX \"?([^;"]+)\"?;? and FILTERSREGEX ([^,]+)
		std::vector<generic_string> getIncludeDirsV() {
			std::vector<generic_string> results;
			generic_string current;
			for (wchar_t c : additionalIncludeDirs + L";")
			{
				if (c == L';') {
					if (!current.empty())
						results.push_back(properDirNameW(current));
					current.clear();
				}
				else if (c != L'"')
					current.push_back(c);
			}
			return results;
		}
		std::vector<generic_string> getFileFiltersCompileV() { return splitFilters(fileFiltersCompile); }
		std::vector<generic_string> getFileFiltersDisasmV() { return splitFilters(fileFiltersDisasm); }

		void setIncludeDirs(const std::vector<generic_string>& newDirs) {
			additionalIncludeDirs.clear();
			for (const generic_string& m : newDirs)
				additionalIncludeDirs.append(m);
		}

		void Load()
		{
			readIni();
			if (!GetBoolean("Plugin Startup", "_bValidINI"))
				return;

			enableAutoIndentation = GetBoolean("Plugin Functions", "enableAutoIndentation");
			autoIndentationWarningAccepted = GetBoolean("Plugin Functions", "autoIndentationWarningAccepted");
			installedEngineKnownObjects = GetBoolean("Plugin Functions", "installedEngineKnownObjects");
			notepadRestartMode = static_cast<RestartMode>(GetNumber("Notepad Restart", "notepadRestartMode"));
			notepadRestartFunction = static_cast<RestartFunctionHook>(GetNumber("Notepad Restart", "notepadRestartFunction"));

			compilerSettingsCreated = GetBoolean("Compiler Settings", "compilerSettingsCreated");
			neverwinterInstallChoice = GetNumber("Compiler Settings", "neverwinterInstallChoice");
			neverwinterOneInstallDir = properDirNameW(GetString("Compiler Settings", "neverwinterOneInstallDir"));
			neverwinterTwoInstallDir = properDirNameW(GetString("Compiler Settings", "neverwinterTwoInstallDir"));
			ignoreInstallPaths = GetBoolean("Compiler Settings", "ignoreInstallPaths");
			additionalIncludeDirs = GetString("Compiler Settings", "additionalIncludeDirs");
			compilerEngine = GetNumber("Compiler Settings", "compilerEngine");
			compilerFlags = static_cast<uint32_t>(GetNumber("Compiler Settings", "compilerFlags"));
			optimizeScript = GetBoolean("Compiler Settings", "optimizeScript");
			useNonBiowareExtenstions = GetBoolean("Compiler Settings", "useNonBiowareExtenstions");
			generateSymbols = GetBoolean("Compiler Settings", "generateSymbols");
			compileVersion = GetNumber("Compiler Settings", "compileVersion");
			useScriptPathToCompile = GetBoolean("Compiler Settings", "useScriptPathToCompile");
			outputCompileDir = properDirNameW(GetString("Compiler Settings", "outputCompileDir"));

			startingBatchFolder = properDirNameW(GetString("Batch Processing", "startingBatchFolder"));
			fileFiltersCompile = GetString("Batch Processing", "fileFiltersCompile");
			fileFiltersDisasm = GetString("Batch Processing", "fileFiltersDisasm");
			batchCompileMode = GetNumber("Batch Processing", "batchCompileMode");
			recurseSubFolders = GetBoolean("Batch Processing", "recurseSubFolders");
			continueCompileOnFail = GetBoolean("Batch Processing", "continueCompileOnFail");
			useScriptPathToBatchCompile = GetBoolean("Batch Processing", "useScriptPathToBatchCompile");
			batchOutputCompileDir = properDirNameW(GetString("Batch Processing", "batchOutputCompileDir"));

			autoDisplayDisassembled = GetBoolean("User's Preferences", "autoDisplayDisassembled");
			autoDisplayDebugSymbols = GetBoolean("User's Preferences", "autoDisplayDebugSymbols");
			autoInstallDarkTheme = GetBoolean("User's Preferences", "autoInstallDarkTheme");
			legacyDarkModeUse = GetBoolean("User's Preferences", "legacyDarkModeUse");
			lastOpenedDir = properDirNameW(GetString("User's Preferences", "lastOpenedDir"));

			darkThemePreviouslyInstalled = GetBoolean("Auto-Install", "darkThemePreviouslyInstalled");
			darkThemeInstallAttempt = GetBoolean("Auto-Install", "darkThemeInstallAttempt");
			notepadVersion = GetString("Auto-Install", "notepadVersion");

			compileAttempts = GetNumber("User Statistics", "compileAttempts");
			compileSuccesses = GetNumber("User Statistics", "compileSuccesses");
			compileFails = GetNumber("User Statistics", "compileFails");
			disassembledFiles = GetNumber("User Statistics", "disassembledFiles");
			engineStructs = GetNumber("User Statistics", "engineStructs");
			engineFunctionCount = GetNumber("User Statistics", "engineFunctionCount");
			engineConstants = GetNumber("User Statistics", "engineConstants");
			userFunctionCount = GetNumber("User Statistics", "userFunctionCount");
			userConstants = GetNumber("User Statistics", "userConstants");

			compilerWindowSelectedTab = GetNumber("Compiler Window", "compilerWindowSelectedTab");
			compilerWindowShowErrors = GetBoolean("Compiler Window", "compilerWindowShowErrors");
			compilerWindowShowWarnings = GetBoolean("Compiler Window", "compilerWindowShowWarnings");
			compilerWindowShowInfos = GetBoolean("Compiler Window", "compilerWindowShowInfos");
			compilerWindowConsoleWordWrap = GetBoolean("Compiler Window", "compilerWindowConsoleWordWrap");
			compilerWindowConsoleShowErrors = GetBoolean("Compiler Window", "compilerWindowConsoleShowErrors");
			compilerWindowConsoleShowWarnings = GetBoolean("Compiler Window", "compilerWindowConsoleShowWarnings");
			compilerWindowConsoleShowInfos = GetBoolean("Compiler Window", "compilerWindowConsoleShowInfos");
			compilerWindowVisible = GetBoolean("Compiler Window", "compilerWindowVisible");

			// Validate the directories, as upstream
			if (!isValidDirectory(neverwinterOneInstallDir) && !isValidDirectory(neverwinterTwoInstallDir) && !ignoreInstallPaths)
			{
				neverwinterOneInstallDir.clear();
				neverwinterTwoInstallDir.clear();
				compilerSettingsCreated = false;
			}
			if (!isValidDirectory(neverwinterOneInstallDir) && neverwinterInstallChoice == 0 && !ignoreInstallPaths)
			{
				neverwinterOneInstallDir.clear();
				compilerSettingsCreated = false;
			}
			if (!isValidDirectory(neverwinterTwoInstallDir) && neverwinterInstallChoice == 1 && !ignoreInstallPaths)
			{
				neverwinterTwoInstallDir.clear();
				compilerSettingsCreated = false;
			}
			generic_string validPaths;
			for (const generic_string& s : getIncludeDirsV())
			{
				if (isValidDirectory(s))
					validPaths.append(s).append(TEXT(";"));
				else
					compilerSettingsCreated = false;
			}
			additionalIncludeDirs = validPaths;
			if (compileVersion != 174 && compileVersion != 169)
			{
				compileVersion = 174;
				compilerSettingsCreated = false;
			}
			if (!isValidDirectory(outputCompileDir) && !useScriptPathToCompile)
			{
				outputCompileDir.clear();
				compilerSettingsCreated = false;
			}
			if (!isValidDirectory(lastOpenedDir))
				lastOpenedDir.clear();
		}

		bool Save()
		{
			SetBoolean("Plugin Startup", "_bValidINI", true);

			SetBoolean("Plugin Functions", "enableAutoIndentation", enableAutoIndentation);
			SetBoolean("Plugin Functions", "autoIndentationWarningAccepted", autoIndentationWarningAccepted);
			SetBoolean("Plugin Functions", "installedEngineKnownObjects", installedEngineKnownObjects);
			SetNumber("Notepad Restart", "notepadRestartMode", static_cast<int>(notepadRestartMode));
			SetNumber("Notepad Restart", "notepadRestartFunction", static_cast<int>(notepadRestartFunction));

			SetBoolean("Compiler Settings", "compilerSettingsCreated", compilerSettingsCreated);
			SetNumber("Compiler Settings", "neverwinterInstallChoice", neverwinterInstallChoice);
			SetString("Compiler Settings", "neverwinterOneInstallDir", neverwinterOneInstallDir);
			SetString("Compiler Settings", "neverwinterTwoInstallDir", neverwinterTwoInstallDir);
			SetBoolean("Compiler Settings", "ignoreInstallPaths", ignoreInstallPaths);
			SetString("Compiler Settings", "additionalIncludeDirs", additionalIncludeDirs);
			SetNumber("Compiler Settings", "compilerEngine", compilerEngine);
			SetNumber("Compiler Settings", "compilerFlags", static_cast<int>(compilerFlags));
			SetBoolean("Compiler Settings", "optimizeScript", optimizeScript);
			SetBoolean("Compiler Settings", "useNonBiowareExtenstions", useNonBiowareExtenstions);
			SetBoolean("Compiler Settings", "generateSymbols", generateSymbols);
			SetNumber("Compiler Settings", "compileVersion", compileVersion);
			SetBoolean("Compiler Settings", "useScriptPathToCompile", useScriptPathToCompile);
			SetString("Compiler Settings", "outputCompileDir", outputCompileDir);

			SetString("Batch Processing", "startingBatchFolder", startingBatchFolder);
			SetString("Batch Processing", "fileFiltersCompile", fileFiltersCompile);
			SetString("Batch Processing", "fileFiltersDisasm", fileFiltersDisasm);
			SetNumber("Batch Processing", "batchCompileMode", batchCompileMode);
			SetBoolean("Batch Processing", "recurseSubFolders", recurseSubFolders);
			SetBoolean("Batch Processing", "continueCompileOnFail", continueCompileOnFail);
			SetBoolean("Batch Processing", "useScriptPathToBatchCompile", useScriptPathToBatchCompile);
			SetString("Batch Processing", "batchOutputCompileDir", batchOutputCompileDir);

			SetBoolean("User's Preferences", "autoDisplayDisassembled", autoDisplayDisassembled);
			SetBoolean("User's Preferences", "autoDisplayDebugSymbols", autoDisplayDebugSymbols);
			SetBoolean("User's Preferences", "autoInstallDarkTheme", autoInstallDarkTheme);
			SetBoolean("User's Preferences", "legacyDarkModeUse", legacyDarkModeUse);
			SetString("User's Preferences", "lastOpenedDir", lastOpenedDir);

			SetBoolean("Auto-Install", "darkThemePreviouslyInstalled", darkThemePreviouslyInstalled);
			SetBoolean("Auto-Install", "darkThemeInstallAttempt", darkThemeInstallAttempt);
			SetString("Auto-Install", "notepadVersion", notepadVersion);

			SetNumber("User Statistics", "compileAttempts", compileAttempts);
			SetNumber("User Statistics", "compileSuccesses", compileSuccesses);
			SetNumber("User Statistics", "compileFails", compileFails);
			SetNumber("User Statistics", "disassembledFiles", disassembledFiles);
			SetNumber("User Statistics", "engineStructs", engineStructs);
			SetNumber("User Statistics", "engineFunctionCount", engineFunctionCount);
			SetNumber("User Statistics", "engineConstants", engineConstants);
			SetNumber("User Statistics", "userFunctionCount", userFunctionCount);
			SetNumber("User Statistics", "userConstants", userConstants);

			SetNumber("Compiler Window", "compilerWindowSelectedTab", compilerWindowSelectedTab);
			SetBoolean("Compiler Window", "compilerWindowShowErrors", compilerWindowShowErrors);
			SetBoolean("Compiler Window", "compilerWindowShowWarnings", compilerWindowShowWarnings);
			SetBoolean("Compiler Window", "compilerWindowShowInfos", compilerWindowShowInfos);
			SetBoolean("Compiler Window", "compilerWindowConsoleWordWrap", compilerWindowConsoleWordWrap);
			SetBoolean("Compiler Window", "compilerWindowConsoleShowErrors", compilerWindowConsoleShowErrors);
			SetBoolean("Compiler Window", "compilerWindowConsoleShowWarnings", compilerWindowConsoleShowWarnings);
			SetBoolean("Compiler Window", "compilerWindowConsoleShowInfos", compilerWindowConsoleShowInfos);
			SetBoolean("Compiler Window", "compilerWindowVisible", compilerWindowVisible);

			return writeIni();
		}

		generic_string filePath() const { return iniFilePathName; }

	private:
		// Additional include dirs. Set/Get as list, save as string.
		generic_string additionalIncludeDirs;
		// File filters. Set/Get as list, save as string.
		generic_string fileFiltersCompile;
		generic_string fileFiltersDisasm;

		generic_string iniFilePathName;
		std::map<std::string, std::map<std::string, std::string>> iniFile;

		void readIni() {
			iniFile.clear();
			std::ifstream in(toPath(iniFilePathName));
			std::string line, section;
			auto trim = [](std::string v) {
				const size_t a = v.find_first_not_of(" \t\r");
				const size_t b = v.find_last_not_of(" \t\r");
				return a == std::string::npos ? std::string() : v.substr(a, b - a + 1);
			};
			while (std::getline(in, line))
			{
				line = trim(line);
				if (line.empty() || line[0] == ';' || line[0] == '#')
					continue;
				if (line.front() == '[' && line.back() == ']')
					section = trim(line.substr(1, line.size() - 2));
				else if (const size_t eq = line.find('='); eq != std::string::npos)
					iniFile[section][trim(line.substr(0, eq))] = trim(line.substr(eq + 1));
			}
		}

		bool writeIni() const {
			std::error_code ec;
			fs::create_directories(toPath(iniFilePathName).parent_path(), ec);
			std::ofstream out(toPath(iniFilePathName), std::ios::trunc);
			for (const auto& [section, keys] : iniFile)
			{
				out << '[' << section << "]\n";
				for (const auto& [key, value] : keys)
					out << key << " = " << value << "\n";
				out << "\n";
			}
			return out.good();
		}

		std::string iniGet(const char* section, const char* key) const {
			auto s = iniFile.find(section);
			if (s == iniFile.end())
				return std::string();
			auto k = s->second.find(key);
			return k == s->second.end() ? std::string() : k->second;
		}

		static std::vector<generic_string> splitFilters(const generic_string& filters) {
			std::vector<generic_string> results;
			generic_string current;
			for (wchar_t c : filters + L",")
			{
				if (c == L',') {
					if (!current.empty())
						results.push_back(current);
					current.clear();
				}
				else
					current.push_back(c);
			}
			return results;
		}

		int GetNumber(const char* section, const char* key) {
			const std::string value = iniGet(section, key);
			try { return value.empty() ? 0 : static_cast<int>(std::stoll(value)); }
			catch (...) { return 0; }
		}
		bool GetBoolean(const char* section, const char* key) {
			std::string value = toLowerCase(iniGet(section, key));
			if (value.empty() || value == "false")
				return false;
			if (value == "true")
				return true;
			return GetNumber(section, key) != 0;
		}
		generic_string GetString(const char* section, const char* key) { return nplxs::widen(iniGet(section, key)); }
		void iniSet(const char* section, const char* key, const std::string& value) { iniFile[section][key] = value; }
		void SetNumber(const char* section, const char* key, int value) { iniSet(section, key, std::to_string(value)); }
		void SetBoolean(const char* section, const char* key, bool value) { iniSet(section, key, value ? "true" : "false"); }
		void SetString(const char* section, const char* key, const generic_string& value) { iniSet(section, key, nplxs::narrow(value)); }
	};

}
