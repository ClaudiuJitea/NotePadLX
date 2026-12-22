// Elastic Tabstops for NotePadLX: the Notepad++ plugin "ElasticTabstops" 1.5.0 on the NotePadLX plugin kit.
//
// Copyright (C)2016 Justin Dailey <dail8859@yahoo.com>,
// Copyright (C)2022 Marius Vasiliu <Polytech Paris Saclay>
// Parts were originally released under the MIT license, Copyright (c) 2007-2014 Nick Gravgaard, David Kinder.
// NotePadLX port: Copyright (C) 2026 the NotePadLX authors.
//
// ElasticTabstops is free software; you can redistribute it and/or modify it under
// the terms of the GNU General Public License as published by the Free Software Foundation;
// either version 2 of the License, or (at your option) any later version.
//
// This program is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY;
// without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
// See the GNU General Public License for more details.
//
// You should have received a copy of the GNU General Public License along with this program;
// if not, write to the Free Software Foundation, Inc., 675 Mass Ave, Cambridge, MA 02139, USA.
//
// The tab-stop computation (ETFile: StretchTabstops, ReplaceTabs, ReplaceSpaces, ComputeView) is upstream's, on
// Scintilla messages; the Win32 parts (the INI file, the menu state, the help resource, the about dialog) are rewritten.
// NPLX: min_padding of the settings is used (upstream always computed with 1).

#include <QCoreApplication>
#include <QFileInfo>

#include <dlfcn.h>

#include <algorithm>
#include <sstream>
#include <string>
#include <vector>

#include "NplxPluginKit.h"

namespace
{
	using nplx::host;
	using Pos = Sci_Position;

	const char* const NAME = "Elastic Tabstops";
	const char* const INI_SECTION_NAME = "Default settings";
	const char* const SELECTION_ONLY_NAME = "sel_only";
	const char* const GLOBAL_TABS_NAME = "glob_tabs";
	const char* const MIN_PADDING_NAME = "min_padding";
	const char* const KEEP_LEADING_TABS_NAME = "keep_leading_tabs";
	const char* const EXTENSIONS_NAME = "extensions";
	const char* const REMEMBER_ENABLED_FILES_NAME = "remember_enabled_files";
	const char* const DEFAULT_EXTENSION = "!*"; // default: no file
	constexpr Pos NB_LINES_TH = 1000;

	nplx::Settings& iniFile()
	{
		static nplx::Settings s("ElasticTabstops");
		return s;
	}

	std::string moduleDir()
	{
		Dl_info info{};
		dladdr(reinterpret_cast<void*>(&moduleDir), &info);
		return info.dli_fname ? QFileInfo(QString::fromUtf8(info.dli_fname)).absolutePath().toStdString() : std::string();
	}

	// the configuration of an open file, and the computation (upstream's ETFile)
	class ETFile
	{
	public:
		bool enabled;
		bool selOnly;
		bool globTabs;
		bool isDirty;
		NppHandle view;
		Pos startLine = 0, endLine = 0; // the last computed region
		std::string fname;

		ETFile(NppHandle v, bool _enabled, bool _selOnly, bool _globTabs, std::string _fname)
			: enabled(_enabled), selOnly(_selOnly), globTabs(_globTabs), isDirty(true), view(v), fname(std::move(_fname))
		{
		}

		// the INI section of a saved file ('[' and ']' cannot be in a section name)
		bool FilterName(std::string& section) const
		{
			if (fname.empty() || fname[0] != '/') // not saved, as "new 1"
				return false;
			section = fname;
			std::replace(section.begin(), section.end(), '[', '<');
			std::replace(section.begin(), section.end(), ']', '>');
			return true;
		}
		bool WriteToIni(nplx::Settings& ini) const
		{
			std::string section;
			if (!FilterName(section))
				return false;
			if (enabled)
			{
				ini.setBool(section, SELECTION_ONLY_NAME, selOnly);
				ini.setBool(section, GLOBAL_TABS_NAME, globTabs);
			}
			else
				ini.removeSection(section);
			return true;
		}
		bool ReadFromIni(const nplx::Settings& ini)
		{
			std::string section;
			if (!FilterName(section) || ini.get(section, SELECTION_ONLY_NAME).empty() || ini.get(section, GLOBAL_TABS_NAME).empty())
				return false;
			selOnly = ini.getBool(section, SELECTION_ONLY_NAME, selOnly);
			globTabs = ini.getBool(section, GLOBAL_TABS_NAME, globTabs);
			return enabled = true;
		}

	private:
		struct ItemData
		{
			int itemWidth, maxWidth; // item width and column width then cumulated in tabstop position
			Pos tabPos;              // tab position or INVALID_POSITION if item without tab
		};
		std::vector<std::vector<ItemData>> grid;
		int charWidth = 1;
		int tab_width_minimum = 0, tab_width_padding = 0;

		LRESULT call(UINT m, WPARAM w = 0, LPARAM l = 0) const { return host().sciOn(view, m, w, l); }

		int Item2ColWidth(int text_width_in_tab) const
		{
			text_width_in_tab = std::max(text_width_in_tab, tab_width_minimum);
			return text_width_in_tab + tab_width_padding;
		}
		int GetTextWidth(Pos start, Pos end) const
		{
			std::string s(static_cast<size_t>(end - start + 1), 0);
			Sci_TextRangeFull range{ { start, end }, s.data() };
			call(SCI_GETTEXTRANGEFULL, 0, reinterpret_cast<LPARAM>(&range));
			const int style = static_cast<int>(call(SCI_GETSTYLEAT, static_cast<WPARAM>(start)));
			return static_cast<int>(call(SCI_TEXTWIDTH, static_cast<WPARAM>(style), reinterpret_cast<LPARAM>(s.c_str())));
		}
		void StretchTabstops()
		{
			grid.clear();
			if (startLine > endLine)
				return;
			grid.resize(static_cast<size_t>(endLine - startLine));
			std::vector<int> maxColWidth; // used only if globTabs==true
			for (Pos line = startLine; line < endLine; line++)
			{
				const Pos lineEnd = call(SCI_GETLINEENDPOSITION, static_cast<WPARAM>(line));
				Pos currentPos = call(SCI_POSITIONFROMLINE, static_cast<WPARAM>(line));
				Pos itemStart = currentPos;
				size_t idx = 0;
				while (currentPos != lineEnd)
				{
					const bool isTab = ('\t' == static_cast<unsigned char>(call(SCI_GETCHARAT, static_cast<WPARAM>(currentPos))));
					const Pos nextPos = call(SCI_POSITIONAFTER, static_cast<WPARAM>(currentPos));
					if (isTab || nextPos == lineEnd)
					{
						// if last item has no ending tab then count current char in the text width
						if (!isTab && nextPos == lineEnd)
							currentPos = nextPos;
						const int itemWidth = (itemStart == currentPos) ? 0 : GetTextWidth(itemStart, currentPos);
						int maxWidth = Item2ColWidth(itemWidth);
						if (line > startLine && grid[line - startLine - 1].size() > idx)
							maxWidth = std::max(maxWidth, grid[line - startLine - 1][idx].maxWidth);
						if (globTabs) // keep max width of each column in maxColWidth
						{
							if (maxColWidth.size() > idx)
								maxColWidth[idx] = std::max(maxColWidth[idx], maxWidth);
							else
								maxColWidth.push_back(maxWidth);
						}
						grid[line - startLine].push_back({ itemWidth, maxWidth, (isTab ? currentPos : Pos(INVALID_POSITION)) });
						itemStart = nextPos;
						idx++;
					}
					currentPos = nextPos;
				}
			}
			if (globTabs)
			{
				// cumulate global tabstop positions
				for (size_t i = 1; i < maxColWidth.size(); i++)
					maxColWidth[i] += maxColWidth[i - 1];
				// diffuse over all items
				for (auto& row : grid)
					for (size_t j = 0; j < row.size(); j++)
						row[j].maxWidth = maxColWidth[j];
			}
			else
			{
				// locally cumulating and back-tracking over preceding items
				for (size_t i = grid.size(); i-- > 0;)
				{
					for (size_t j = 0; j < grid[i].size(); j++)
						if (i + 1 < grid.size() && grid[i + 1].size() > j)
							grid[i][j].maxWidth = grid[i + 1][j].maxWidth; // if exist South item
						else
							grid[i][j].maxWidth += (j ? grid[i][j - 1].maxWidth : 0); // else use West item
				}
			}
			for (Pos line = startLine; line < endLine; line++)
				for (const ItemData& item : grid[line - startLine])
					call(SCI_ADDTABSTOP, static_cast<WPARAM>(line), item.maxWidth);
		}

	public:
		void ClearAllTabstops(Pos from = 0, Pos to = -1) const
		{
			const Pos lineCount = call(SCI_GETLINECOUNT);
			if (to < 0 || to > lineCount)
				to = lineCount;
			for (Pos i = std::max<Pos>(from, 0); i < to; ++i)
				call(SCI_CLEARTABSTOPS, static_cast<WPARAM>(i));
		}
		void ReplaceTabs()
		{
			std::string spaces;
			call(SCI_BEGINUNDOACTION);
			ClearAllTabstops();
			// replace tabs in reverse order
			for (size_t i = grid.size(); i-- > 0;)
			{
				for (size_t j = grid[i].size(); j-- > 0;)
				{
					if (grid[i][j].tabPos == INVALID_POSITION)
						continue;
					call(SCI_SETTARGETRANGE, static_cast<WPARAM>(grid[i][j].tabPos), grid[i][j].tabPos + 1);
					const int width = (grid[i][j].maxWidth - (j ? grid[i][j - 1].maxWidth : 0) - grid[i][j].itemWidth) / charWidth;
					if (width > static_cast<int>(spaces.length()))
						spaces.resize(static_cast<size_t>(width), ' ');
					call(SCI_REPLACETARGET, static_cast<WPARAM>(std::max(width, 0)), reinterpret_cast<LPARAM>(spaces.c_str()));
				}
			}
			call(SCI_ENDUNDOACTION);
		}
		void ReplaceSpaces() const
		{
			Pos startPos = 0, endPos;
			if (selOnly)
			{
				startPos = call(SCI_POSITIONFROMLINE, static_cast<WPARAM>(call(SCI_LINEFROMPOSITION, static_cast<WPARAM>(call(SCI_GETSELECTIONSTART)))));
				endPos = call(SCI_GETLINEENDPOSITION, static_cast<WPARAM>(call(SCI_LINEFROMPOSITION, static_cast<WPARAM>(call(SCI_GETSELECTIONEND)))));
			}
			else
				endPos = call(SCI_GETLENGTH);
			if (endPos - startPos > NB_LINES_TH
				&& !nplx::askYesNo("Warning", "Replacing spaces in more than 1000 lines can block you editor\nfor a long time. Are you sure (and patient) to doing this?"))
				return;
			struct Range
			{
				Pos start, end;
			};
			std::vector<Range> pos;
			bool first = true;
			Pos start = 0;
			for (Pos currentPos = startPos; currentPos < endPos; currentPos = call(SCI_POSITIONAFTER, static_cast<WPARAM>(currentPos)))
			{
				const bool isSpace = (' ' == static_cast<unsigned char>(call(SCI_GETCHARAT, static_cast<WPARAM>(currentPos))));
				if (isSpace)
				{
					if (first)
					{
						first = false;
						start = currentPos;
					}
				}
				else if (!first)
				{
					first = true;
					pos.push_back({ start, currentPos });
				}
			}
			call(SCI_BEGINUNDOACTION);
			for (size_t i = pos.size(); i-- > 0;)
			{
				call(SCI_SETTARGETRANGE, static_cast<WPARAM>(pos[i].start), pos[i].end);
				call(SCI_REPLACETARGET, 1, reinterpret_cast<LPARAM>("\t"));
			}
			call(SCI_ENDUNDOACTION);
		}
		// two ranges: the whole file, or the lines of the current selection
		void ComputeView(int min_padding = 1)
		{
			Pos _startLine, _endLine;
			if (selOnly)
			{
				_startLine = call(SCI_LINEFROMPOSITION, static_cast<WPARAM>(call(SCI_GETSELECTIONSTART)));
				_endLine = call(SCI_LINEFROMPOSITION, static_cast<WPARAM>(call(SCI_GETSELECTIONEND))) + 1;
			}
			else
			{
				_startLine = 0;
				_endLine = call(SCI_GETLINECOUNT);
			}
			if (!isDirty && _startLine == startLine && _endLine == endLine)
				return;
			// The width of a tab is (tab_width_minimum + tab_width_padding); since the user can adjust the padding we adjust the minimum
			charWidth = std::max(1, static_cast<int>(call(SCI_TEXTWIDTH, STYLE_DEFAULT, reinterpret_cast<LPARAM>(" "))));
			tab_width_padding = charWidth * min_padding;
			tab_width_minimum = std::max(charWidth * static_cast<int>(call(SCI_GETTABWIDTH)) - tab_width_padding, 0);
			ClearAllTabstops();
			startLine = _startLine, endLine = _endLine;
			isDirty = false;
			StretchTabstops();
		}
	};

	enum FctIdx
	{
		IdxToggleEnabled = 0, IdxToggleSelOnly, IdxToggleGlobTabs, IdxSep1, IdxConvEt2Spaces, IdxConvSpaces2Et, IdxSep2, IdxToggleRemember, IdxEditSettings,
		IdxResetSettings, IdxShowHelp, IdxShowAbout, LastFctIdx
	};
	FuncItem funcItem[LastFctIdx];

	class ConfigManager
	{
	public:
		bool selOnly, globTabs, keepLeadingTabs, rememberEnabledFiles;
		int minPadding;
		std::vector<std::string> file_extensions;
		std::vector<ETFile> fileCfg;
		int fgIdx[2] = { -1, -1 }; // fileCfg index for each foreground view (or -1 if none)
		int fgView = -1;

		void Reset()
		{
			selOnly = true;
			globTabs = true;
			file_extensions.assign(1, DEFAULT_EXTENSION);
			minPadding = 1;
			keepLeadingTabs = false;
			rememberEnabledFiles = false;
		}
		ConfigManager() { Reset(); }

		static int IdxView(const void* view)
		{
			if (view == host().data()._scintillaMainHandle)
				return 0;
			if (view == host().data()._scintillaSecondHandle)
				return 1;
			return -1;
		}
		static NppHandle viewOf(int idx) { return idx ? host().data()._scintillaSecondHandle : host().data()._scintillaMainHandle; }

		void LoadIni()
		{
			nplx::Settings& ini = iniFile();
			ini.load();
			selOnly = ini.getBool(INI_SECTION_NAME, SELECTION_ONLY_NAME, selOnly);
			globTabs = ini.getBool(INI_SECTION_NAME, GLOBAL_TABS_NAME, globTabs);
			minPadding = std::clamp(ini.getInt(INI_SECTION_NAME, MIN_PADDING_NAME, minPadding), 1, 255);
			keepLeadingTabs = ini.getBool(INI_SECTION_NAME, KEEP_LEADING_TABS_NAME, keepLeadingTabs);
			rememberEnabledFiles = ini.getBool(INI_SECTION_NAME, REMEMBER_ENABLED_FILES_NAME, rememberEnabledFiles);
			const std::string ext = ini.get(INI_SECTION_NAME, EXTENSIONS_NAME);
			if (!ext.empty())
			{
				file_extensions.clear();
				std::istringstream is(ext);
				for (std::string e; is >> e;)
					file_extensions.push_back(e);
			}
			if (file_extensions.empty())
				file_extensions.push_back(DEFAULT_EXTENSION);
		}
		void SaveIni() const
		{
			nplx::Settings& ini = iniFile();
			ini.setBool(INI_SECTION_NAME, SELECTION_ONLY_NAME, selOnly);
			ini.setBool(INI_SECTION_NAME, GLOBAL_TABS_NAME, globTabs);
			ini.setInt(INI_SECTION_NAME, MIN_PADDING_NAME, minPadding);
			ini.setBool(INI_SECTION_NAME, KEEP_LEADING_TABS_NAME, keepLeadingTabs);
			ini.setBool(INI_SECTION_NAME, REMEMBER_ENABLED_FILES_NAME, rememberEnabledFiles);
			std::string ext;
			for (const std::string& e : file_extensions)
				ext += (ext.empty() ? "" : " ") + e;
			ini.set(INI_SECTION_NAME, EXTENSIONS_NAME, ext);
			ini.save();
		}
		static bool IsIniFilePath(const std::string& fname) { return fname == iniFile().path(); }

		bool shouldEnableExt(const std::string& ext) const
		{
			for (const std::string& extension : file_extensions)
			{
				if (extension == "*")
					return true;
				if (extension == "!*")
					return false;
				const bool negated = extension[0] == '!';
				if (QString::fromStdString(ext).compare(QString::fromStdString(extension.substr(negated)), Qt::CaseInsensitive) == 0)
					return !negated;
			}
			return false;
		}
		bool shouldEnableFile(const std::string& fname) const
		{
			const size_t slash = fname.rfind('/');
			const size_t dot = fname.rfind('.');
			return shouldEnableExt(dot != std::string::npos && (slash == std::string::npos || dot > slash) ? fname.substr(dot) : std::string());
		}
		int AddFile(const std::string& fname, int idxView)
		{
			for (int i = 0; i < static_cast<int>(fileCfg.size()); i++)
				if (fileCfg[i].fname == fname)
				{
					fileCfg[i].isDirty = true;
					fileCfg[i].view = viewOf(idxView);
					return i;
				}
			// priority: individual settings > extension settings
			fileCfg.emplace_back(viewOf(idxView), shouldEnableFile(fname), selOnly, globTabs, fname);
			if (rememberEnabledFiles)
				fileCfg.back().ReadFromIni(iniFile());
			return static_cast<int>(fileCfg.size()) - 1;
		}
		int FindFile(const std::string& fname) const
		{
			for (int i = 0; i < static_cast<int>(fileCfg.size()); i++)
				if (fileCfg[i].fname == fname)
					return i;
			return -1;
		}
		ETFile* current()
		{
			if (fgView < 0 || fgIdx[fgView] < 0 || fgIdx[fgView] >= static_cast<int>(fileCfg.size()))
				return nullptr;
			return &fileCfg[fgIdx[fgView]];
		}
		void UpdateMenu(const ETFile& cfg) const
		{
			host().setMenuCheck(funcItem[IdxToggleEnabled], cfg.enabled);
			host().setMenuCheck(funcItem[IdxToggleSelOnly], cfg.selOnly);
			host().setMenuCheck(funcItem[IdxToggleGlobTabs], cfg.globTabs);
			host().setMenuCheck(funcItem[IdxToggleRemember], rememberEnabledFiles);
		}
		void OnNppBufferActivated(UINT_PTR buffer)
		{
			const LRESULT res = host().npp(NPPM_GETPOSFROMBUFFERID, buffer, 0);
			if (res == -1)
				return;
			fgView = static_cast<int>(static_cast<unsigned long>(res) >> 30);
			if (fgView > 1)
				return;
			fgIdx[fgView] = AddFile(host().pathOfBuffer(buffer), fgView);
			UpdateMenu(fileCfg[fgIdx[fgView]]);
		}
		void markDirty(const void* view)
		{
			const int idxView = IdxView(view);
			if (idxView != -1 && fgIdx[idxView] != -1)
				fileCfg[fgIdx[idxView]].isDirty = true;
		}
		void OnNppWordStyleUpdated()
		{
			for (int i : fgIdx)
				if (i != -1)
					fileCfg[i].isDirty = true;
		}
		void OnScnUpdateUI(const void* view)
		{
			const int idxView = IdxView(view);
			if (idxView == -1 || fgIdx[idxView] == -1)
				return;
			ETFile& cfg = fileCfg[fgIdx[idxView]];
			if (cfg.enabled)
				cfg.ComputeView(minPadding);
		}
		void OnFileSaved(UINT_PTR buffer)
		{
			ETFile* cfg = current();
			const std::string fname = host().pathOfBuffer(buffer);
			if (!cfg || fname.empty())
				return;
			cfg->fname = fname;
			if (!IsIniFilePath(fname))
				return;
			LoadIni(); // the defaults apply to files opened from now on
			nplx::messageBox("Information", "Default settings will be applied only to new opened files");
		}
		void OnFileBeforeClosed(UINT_PTR buffer)
		{
			const int idx = FindFile(host().pathOfBuffer(buffer));
			if (idx == -1)
				return;
			for (int& i : fgIdx)
				if (i != -1)
				{
					if (i > idx)
						i--;
					else if (i == idx)
						i = -1;
				}
			if (rememberEnabledFiles)
			{
				fileCfg[idx].WriteToIni(iniFile());
				iniFile().save();
			}
			fileCfg.erase(fileCfg.begin() + idx);
		}
		void OnToggleEnabled()
		{
			ETFile* cfg = current();
			if (!cfg)
				return;
			cfg->enabled = !cfg->enabled;
			UpdateMenu(*cfg);
			if (cfg->enabled)
			{
				cfg->isDirty = true;
				cfg->ComputeView(minPadding);
			}
			else
				cfg->ClearAllTabstops();
		}
		void OnToggle(bool ETFile::*option)
		{
			ETFile* cfg = current();
			if (!cfg)
				return;
			cfg->*option = !(cfg->*option);
			UpdateMenu(*cfg);
			if (cfg->enabled)
			{
				cfg->isDirty = true;
				cfg->ComputeView(minPadding);
			}
		}
		void OnToggleRemember()
		{
			rememberEnabledFiles = !rememberEnabledFiles;
			host().setMenuCheck(funcItem[IdxToggleRemember], rememberEnabledFiles);
		}
		void OnConvEt2Spaces()
		{
			ETFile* cfg = current();
			if (!cfg || !cfg->enabled)
				return;
			// replacing tabs with spaces sends notifications of all the changes: off meanwhile
			cfg->isDirty = true;
			cfg->ComputeView(minPadding);
			cfg->enabled = false;
			cfg->ReplaceTabs();
			cfg->enabled = true;
		}
		void OnConvSpaces2Et()
		{
			ETFile* cfg = current();
			if (!cfg || !cfg->enabled)
				return;
			cfg->enabled = false;
			cfg->ReplaceSpaces();
			cfg->isDirty = true;
			cfg->ComputeView(minPadding);
			cfg->enabled = true;
		}
		void OnEditSettings() const
		{
			const std::string path = iniFile().path();
			const bool open = host().npp(NPPM_SWITCHTOFILE_UTF8, 0, reinterpret_cast<LPARAM>(path.c_str())) != 0;
			if (open && !nplx::askYesNo("Warning", "The config file is already open\nOverwrite the current editted settings ?"))
				return;
			SaveIni();
			if (open)
				host().npp(NPPM_RELOADFILE_UTF8, 0, reinterpret_cast<LPARAM>(path.c_str()));
			else
				host().npp(NPPM_DOOPEN_UTF8, 0, reinterpret_cast<LPARAM>(path.c_str()));
		}
		void ShowHelp() const
		{
			const std::string path = moduleDir() + "/ElasticTabstops.txt";
			host().npp(NPPM_DOOPEN_UTF8, 0, reinterpret_cast<LPARAM>(path.c_str()));
		}
		void OnReset()
		{
			if (!nplx::askYesNo("Warning", "Are you sure to reset default settings\nand clean individual file settings ?"))
				return;
			Reset();
			QFile::remove(QString::fromStdString(iniFile().path()));
			iniFile().load();
			SaveIni();
		}
	};

	ConfigManager elTabs;

	void FctToggleEnabled() { elTabs.OnToggleEnabled(); }
	void FctToggleSelOnly() { elTabs.OnToggle(&ETFile::selOnly); }
	void FctToggleGlobTabs() { elTabs.OnToggle(&ETFile::globTabs); }
	void FctConvEt2Spaces() { elTabs.OnConvEt2Spaces(); }
	void FctConvSpaces2Et() { elTabs.OnConvSpaces2Et(); }
	void FctToggleRemember() { elTabs.OnToggleRemember(); }
	void FctEditSettings() { elTabs.OnEditSettings(); }
	void FctResetSettings() { elTabs.OnReset(); }
	void FctShowHelp() { elTabs.ShowHelp(); }
	void FctShowAbout()
	{
		nplx::showAbout(NPLX_PORT_INFO, "Elastic tabstops: the columns of tab-separated text line up.\nAuthors: Justin Dailey, Marius Vasiliu. Licensed under GPLv2.");
	}

	struct Init
	{
		Init()
		{
			const struct
			{
				const char* name;
				PFUNCPLUGINCMD fn;
			} items[LastFctIdx] = { { "Enable", FctToggleEnabled }, { "Selection only", FctToggleSelOnly }, { "Global tabs", FctToggleGlobTabs },
				{ "", nullptr }, { "Convert Elastic Tabs to Spaces", FctConvEt2Spaces }, { "Convert Spaces to Elastic Tabs", FctConvSpaces2Et },
				{ "", nullptr }, { "Remember enabled files", FctToggleRemember }, { "Save and edit default settings...", FctEditSettings },
				{ "Reset and save default settings", FctResetSettings }, { "Help...", FctShowHelp }, { "About...", FctShowAbout } };
			for (int i = 0; i < LastFctIdx; ++i)
			{
				nplx::setItemName(funcItem[i], items[i].name);
				funcItem[i]._pFunc = items[i].fn;
			}
		}
	} init;

	void notify(SCNotification* n)
	{
		const void* from = n->nmhdr.hwndFrom;
		if (from != host().data()._nppHandle && ConfigManager::IdxView(from) == -1)
			return;
		switch (n->nmhdr.code)
		{
			case NPPN_READY:
				elTabs.LoadIni();
				elTabs.OnNppBufferActivated(static_cast<UINT_PTR>(host().npp(NPPM_GETCURRENTBUFFERID)));
				break;
			case NPPN_BUFFERACTIVATED: elTabs.OnNppBufferActivated(n->nmhdr.idFrom); break;
			case NPPN_WORDSTYLESUPDATED: elTabs.OnNppWordStyleUpdated(); break;
			case SCN_MODIFIED:
				if (n->modificationType & (SC_MOD_INSERTTEXT | SC_MOD_DELETETEXT))
					elTabs.markDirty(from);
				break;
			case SCN_ZOOM: elTabs.markDirty(from); break;
			case SCN_UPDATEUI: elTabs.OnScnUpdateUI(from); break;
			case NPPN_SHUTDOWN: elTabs.SaveIni(); break;
			case NPPN_FILESAVED: elTabs.OnFileSaved(n->nmhdr.idFrom); break;
			case NPPN_FILEBEFORECLOSE: elTabs.OnFileBeforeClosed(n->nmhdr.idFrom); break;
			default: break;
		}
	}

	LRESULT message(UINT, WPARAM, LPARAM) { return TRUE; }
}

NPLX_PLUGIN_ENTRY_POINTS(NAME, funcItem, LastFctIdx, notify, message)
