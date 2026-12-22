//this file is part of EditorConfig plugin for Notepad++ (https://github.com/editorconfig/editorconfig-notepad-plus-plus)
//
//Copyright (C)2003 Don HO <donho@altern.org>
//Copyright (C)2025 Sven Strickroth <email@cs-ware.de>
//Copyright (C)2011-2016 EditorConfig Team <https://editorconfig.org>
//
//This program is free software; you can redistribute it and/or
//modify it under the terms of the GNU General Public License
//as published by the Free Software Foundation; either
//version 2 of the License, or (at your option) any later version.
//
// NPLX: upstream PluginDefinition.cpp, ported to NotePadLX (Linux) on the plugin kit. The editorconfig-core-c library is
// replaced by EditorConfigCore (the same results, from the specification), so the plugin needs nothing installed.

#include <cstdlib>
#include <cstring>
#include <sstream>
#include <string>

#include "EditorConfigCore.h"
#include "NplxPluginKit.h"

namespace
{
	constexpr int nbFunc = 6;
	FuncItem funcItem[nbFunc];

	bool parseConfig(ecore::Properties& props)
	{
		const std::string fileName = nplx::host().currentPath();
		if (fileName.empty() || fileName[0] != '/')
			return false; // a new document: no EditorConfig (upstream ignores EDITORCONFIG_PARSE_NOT_FULL_PATH)
		std::string error;
		props = ecore::propertiesOf(fileName, &error);
		return true;
	}

	// Set the syntax highlighting to "INI" for .editorconfig files
	void setSyntaxFromFilename()
	{
		const std::string path = nplx::host().currentPath();
		if (path.size() >= 13 && path.compare(path.size() - 13, 13, ".editorconfig") == 0
			&& (path.size() == 13 || path[path.size() - 14] == '/'))
			nplx::host().npp(NPPM_SETCURRENTLANGTYPE, 0, L_INI);
	}

	void loadConfig()
	{
		ecore::Properties props;
		if (!parseConfig(props))
			return;
		NppHandle curScintilla = nplx::host().currentView();
		if (!curScintilla)
			return;
		const nplx::Host& h = nplx::host();

		struct
		{
			const char* indent_style;
#define INDENT_SIZE_TAB (-1000) // indent_size = -1000 means indent_size = tab
			int indent_size;
			int tab_width;
			const char* end_of_line;
		} ecConf; // obtained EditorConfig settings will be here
		std::memset(&ecConf, 0, sizeof(ecConf));

		for (const auto& [n, v] : props)
		{
			const char* name = n.c_str();
			const char* value = v.c_str();
			if (!std::strcmp(name, "indent_style"))
				ecConf.indent_style = value;
			else if (!std::strcmp(name, "tab_width"))
				ecConf.tab_width = std::atoi(value);
			else if (!std::strcmp(name, "indent_size"))
			{
				const int value_i = std::atoi(value);
				if (!std::strcmp(value, "tab"))
					ecConf.indent_size = INDENT_SIZE_TAB;
				else if (value_i > 0)
					ecConf.indent_size = value_i;
			}
			else if (!std::strcmp(name, "end_of_line"))
				ecConf.end_of_line = value;
		}

		if (ecConf.indent_style)
		{
			if (!std::strcmp(ecConf.indent_style, "tab"))
				h.sciOn(curScintilla, SCI_SETUSETABS, true);
			else if (!std::strcmp(ecConf.indent_style, "space"))
				h.sciOn(curScintilla, SCI_SETUSETABS, false);
		}
		if (ecConf.indent_size > 0)
		{
			h.sciOn(curScintilla, SCI_SETINDENT, static_cast<WPARAM>(ecConf.indent_size));
			// We set the tab width here, so that this could be overrided then if ecConf.tab_wdith > 0
			h.sciOn(curScintilla, SCI_SETTABWIDTH, static_cast<WPARAM>(ecConf.indent_size));
		}
		if (ecConf.tab_width > 0)
			h.sciOn(curScintilla, SCI_SETTABWIDTH, static_cast<WPARAM>(ecConf.tab_width));
		if (ecConf.indent_size == INDENT_SIZE_TAB)
			// set indent_size to tab_width here
			h.sciOn(curScintilla, SCI_SETINDENT, static_cast<WPARAM>(h.sciOn(curScintilla, SCI_GETTABWIDTH)));
		if (ecConf.end_of_line)
		{
			if (!std::strcmp(ecConf.end_of_line, "lf"))
				h.sciOn(curScintilla, SCI_SETEOLMODE, SC_EOL_LF);
			else if (!std::strcmp(ecConf.end_of_line, "cr"))
				h.sciOn(curScintilla, SCI_SETEOLMODE, SC_EOL_CR);
			else if (!std::strcmp(ecConf.end_of_line, "crlf"))
				h.sciOn(curScintilla, SCI_SETEOLMODE, SC_EOL_CRLF);
		}
	}

	bool isNewline(char c) { return c == '\n' || c == '\r'; }

	// insert the final newline or remove any remaining newlines
	void insertFinalNewline(bool insert)
	{
		const nplx::Host& h = nplx::host();
		NppHandle curScintilla = h.currentView();
		const intptr_t lastLine = h.sciOn(curScintilla, SCI_GETLINECOUNT) - 1;
		intptr_t length = h.sciOn(curScintilla, SCI_LINELENGTH, static_cast<WPARAM>(lastLine));
		if (insert)
		{
			// If there is an empty last line, we're done
			if (length == 0)
				return;
			const char* eol = "";
			switch (static_cast<int>(h.sciOn(curScintilla, SCI_GETEOLMODE)))
			{
				case SC_EOL_CRLF: eol = "\r\n"; break;
				case SC_EOL_CR: eol = "\r"; break;
				case SC_EOL_LF: eol = "\n"; break;
			}
			length = static_cast<intptr_t>(std::strlen(eol));
			if (length != 0)
				h.sciOn(curScintilla, SCI_APPENDTEXT, static_cast<WPARAM>(length), reinterpret_cast<LPARAM>(eol));
			return;
		}
		// Is there an non-empty last line, we're done
		if (length != 0)
			return;
		// Find the last non-newline character
		length = h.sciOn(curScintilla, SCI_GETTEXTLENGTH);
		intptr_t pos = length;
		while (pos > 0 && isNewline(static_cast<char>(h.sciOn(curScintilla, SCI_GETCHARAT, static_cast<WPARAM>(pos - 1)))))
			pos--;
		// Remove the final newline(s)
		h.sciOn(curScintilla, SCI_DELETERANGE, static_cast<WPARAM>(pos), length - pos);
	}

	// Fix the indentation of the document
	void fixIndentation()
	{
		const nplx::Host& h = nplx::host();
		NppHandle curScintilla = h.currentView();
		h.sciOn(curScintilla, SCI_BEGINUNDOACTION);
		const int linecount = static_cast<int>(h.sciOn(curScintilla, SCI_GETLINECOUNT)) - 1;
		for (int line = 1; line <= linecount; line++)
		{
			const int level = static_cast<int>(h.sciOn(curScintilla, SCI_GETLINEINDENTATION, static_cast<WPARAM>(line)));
			// Increase and decrease the indention level to reset the indentation style
			h.sciOn(curScintilla, SCI_SETLINEINDENTATION, static_cast<WPARAM>(line), level + 1);
			h.sciOn(curScintilla, SCI_SETLINEINDENTATION, static_cast<WPARAM>(line), level);
		}
		h.sciOn(curScintilla, SCI_ENDUNDOACTION);
	}

	void selectBufferId(uptr_t bufferId)
	{
		const int32_t docPosInfo = static_cast<int32_t>(nplx::host().npp(NPPM_GETPOSFROMBUFFERID, bufferId, 0));
		if (docPosInfo == -1)
			return;
		nplx::host().npp(NPPM_ACTIVATEDOC, static_cast<WPARAM>(docPosInfo >> 30), docPosInfo & 0x3FFFFFFF);
	}

	void onBeforeSave(uptr_t idFrom)
	{
		const nplx::Host& h = nplx::host();
		const uptr_t keepBufferID = static_cast<uptr_t>(h.npp(NPPM_GETCURRENTBUFFERID));
		selectBufferId(idFrom);
		ecore::Properties props;
		if (!parseConfig(props))
		{
			selectBufferId(keepBufferID);
			return;
		}
		enum { NPPEC_BOOLVAL_UNSPECIFIED = -1, NPPEC_BOOLVAL_FALSE = 0, NPPEC_BOOLVAL_TRUE = 1 };
		int trim_trailing_whitespace = NPPEC_BOOLVAL_UNSPECIFIED;
		int insert_final_newline = NPPEC_BOOLVAL_UNSPECIFIED;
		int end_of_line = 0;
		int charset = 0;
		for (const auto& [n, v] : props)
		{
			const char* name = n.c_str();
			const char* value = v.c_str();
			if (trim_trailing_whitespace == NPPEC_BOOLVAL_UNSPECIFIED && std::strcmp(name, "trim_trailing_whitespace") == 0)
			{
				if (std::strcmp(value, "true") == 0)
					trim_trailing_whitespace = NPPEC_BOOLVAL_TRUE;
				continue;
			}
			if (insert_final_newline == NPPEC_BOOLVAL_UNSPECIFIED && std::strcmp(name, "insert_final_newline") == 0)
			{
				if (std::strcmp(value, "true") == 0)
					insert_final_newline = NPPEC_BOOLVAL_TRUE;
				else if (std::strcmp(value, "false") == 0)
					insert_final_newline = NPPEC_BOOLVAL_FALSE;
				continue;
			}
			// Need to convert the end of lines?
			if (std::strcmp(name, "end_of_line") == 0)
			{
				if (std::strcmp(value, "lf") == 0)
					end_of_line = IDM_FORMAT_TOUNIX;
				else if (std::strcmp(value, "crlf") == 0)
					end_of_line = IDM_FORMAT_TODOS;
				else if (std::strcmp(value, "cr") == 0)
					end_of_line = IDM_FORMAT_TOMAC;
				continue;
			}
			// Need to convert the charset of the document?
			if (std::strcmp(name, "charset") == 0)
			{
				if (std::strcmp(value, "latin1") == 0)
					charset = IDM_FORMAT_CONV2_ANSI;
				else if (std::strcmp(value, "utf-8") == 0)
					charset = IDM_FORMAT_CONV2_AS_UTF_8;
				else if (std::strcmp(value, "utf-8-bom") == 0)
					charset = IDM_FORMAT_CONV2_UTF_8;
				else if (std::strcmp(value, "utf-16be") == 0)
					charset = IDM_FORMAT_CONV2_UTF_16BE;
				else if (std::strcmp(value, "utf-16le") == 0)
					charset = IDM_FORMAT_CONV2_UTF_16LE;
				continue;
			}
		}
		// Save the folding behavior and set it to 0 to keep folds from opening when modifying the file.
		NppHandle curScintilla = h.currentView();
		const int automatic_fold = static_cast<int>(h.sciOn(curScintilla, SCI_GETAUTOMATICFOLD));
		h.sciOn(curScintilla, SCI_SETAUTOMATICFOLD, 0);
		// Make sure there is no active selection
		const Sci_Position curPos = h.sciOn(curScintilla, SCI_GETCURRENTPOS);
		h.sciOn(curScintilla, SCI_SETEMPTYSELECTION, static_cast<WPARAM>(curPos));
		// Trailing whitespace needs to be trimmed before 'insert_final_newline' is applied.
		if (trim_trailing_whitespace == NPPEC_BOOLVAL_TRUE)
			h.npp(NPPM_MENUCOMMAND, 0, IDM_EDIT_TRIMTRAILING);
		if (insert_final_newline != NPPEC_BOOLVAL_UNSPECIFIED)
			insertFinalNewline(insert_final_newline == NPPEC_BOOLVAL_TRUE);
		if (end_of_line != 0)
			h.npp(NPPM_MENUCOMMAND, 0, end_of_line);
		if (charset != 0)
			h.npp(NPPM_MENUCOMMAND, 0, charset);
		// Restore the folding behavior
		h.sciOn(curScintilla, SCI_SETAUTOMATICFOLD, static_cast<WPARAM>(automatic_fold));
		selectBufferId(keepBufferID);
	}

	void showEditorConfigSettings()
	{
		ecore::Properties props;
		if (!parseConfig(props))
			return;
		std::ostringstream settings;
		settings << "Current EditorConfig settings:" << std::endl << std::endl;
		for (const auto& [name, value] : props)
			settings << name << " = " << value << std::endl;
		nplx::messageBox("EditorConfig", settings.str());
	}

	void showAboutDlg()
	{
		nplx::showAbout(NPLX_PORT_INFO, "Applies the .editorconfig settings of the files (EditorConfig specification, core built in).\nAuthors: EditorConfig Team. License: GPL-2.\nhttps://editorconfig.org");
	}

	struct Init
	{
		Init()
		{
			int id = 0;
			auto set = [&](const char* name, PFUNCPLUGINCMD fn) {
				nplx::setItemName(funcItem[id], name);
				funcItem[id++]._pFunc = fn;
			};
			set("Reload EditorConfig for this file", loadConfig);
			set("Show EditorConfig settings for this file", showEditorConfigSettings);
			set("", nullptr); // Separator
			set("Fix indentation", fixIndentation);
			set("", nullptr); // Separator
			set("About...", showAboutDlg);
		}
	} init;

	void notify(SCNotification* notifyCode)
	{
		switch (notifyCode->nmhdr.code)
		{
			case NPPN_BUFFERACTIVATED: // When new file opened, run set the conf
				setSyntaxFromFilename();
				loadConfig();
				break;
			case NPPN_FILEBEFORESAVE:
				onBeforeSave(notifyCode->nmhdr.idFrom);
				break;
			default:
				break;
		}
	}
	LRESULT message(UINT, WPARAM, LPARAM) { return TRUE; }
}

NPLX_PLUGIN_ENTRY_POINTS("EditorConfig", funcItem, nbFunc, notify, message)
