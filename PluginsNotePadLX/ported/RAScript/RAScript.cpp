// RAScript for NotePadLX - Notepad++ plugin defining the RAScript grammar (RetroAchievements scripts)
// Copyright (c) 2025 Joshua Raphael. MIT License (LICENSE).
// https://github.com/joshraphael/npp-rascript
//
// NPLX: npp-rascript 0.5.0 for NotePadLX (Linux). upstream/Parser.cpp (the TextMate-like grammar engine, boost
// regex) and tinyxml2 are upstream's, Parser.cpp patched for Linux (UTF-8 decoding, the regexes' Unicode classes).
// This file is upstream's RAScript.cpp and LexRAScript.cpp on the plugin kit:
//  - RAScript.xml (the rascript-syntax v0.5.1 grammar and styles upstream builds into its DLL) is installed next to
//    the .so and written to the plugins config folder at start-up, as upstream does from its resource; NotePadLX
//    reads the styles from there.
//  - the lexer styles whole lines from the grammar (its light or dark styles, following the dark mode) and keeps
//    the styles' backgrounds on the editor's default background.

#include <cassert>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include <dlfcn.h>

#include "NplxPluginKit.h"

#include "ILexer.h"
#include "Lexilla.h"
#include "Scintilla.h"
#include "SciLexer.h"

#include "PropSetSimple.h"
#include "LexerModule.h"
#include "DefaultLexer.h"
#include "LexAccessor.h"
#include "StyleContext.h"

#include "Parser.hpp"
#include "tinyxml2.h"

namespace
{
	using nplx::host;

	// bumped when Notepad++ may have reset the styles (theme, style configurator, dark mode, tab switch), so the lexer
	// checks the backgrounds again
	int styleGeneration = 0;

	std::string pluginDir()
	{
		Dl_info info{};
		if (!::dladdr(reinterpret_cast<void*>(&pluginDir), &info) || !info.dli_fname)
			return {};
		return std::filesystem::path(info.dli_fname).parent_path().string();
	}

	std::string configFile() { return host().pluginsConfigDir() + "/RAScript.xml"; }

	std::string readAll(const std::string& path)
	{
		std::ifstream in(path, std::ios::binary);
		std::ostringstream ss;
		ss << in.rdbuf();
		return ss.str();
	}

	// upstream commandMenuInit: RAScript.xml written to the config folder, byte for byte as released
	void installGrammar()
	{
		const std::string bundled = readAll(pluginDir() + "/RAScript.xml");
		if (bundled.empty())
			return;
		const std::string target = configFile();
		if (readAll(target) == bundled)
			return;
		std::error_code ec;
		std::filesystem::create_directories(host().pluginsConfigDir(), ec);
		std::ofstream out(target, std::ios::binary | std::ios::trunc);
		out.write(bundled.data(), static_cast<std::streamsize>(bundled.size()));
	}

	class LexRAScript : public Lexilla::DefaultLexer
	{
	public:
		LexRAScript() : DefaultLexer("RAScript", SCLEX_AUTOMATIC) {}
		~LexRAScript() override { FreeGrammar(grammar); }
		static Scintilla::ILexer5* LexerFactory() { return new LexRAScript(); }
		void SCI_METHOD Release() override { delete this; }
		int SCI_METHOD Version() const override { return Scintilla::lvRelease5; }
		void SCI_METHOD Lex(Sci_PositionU startPos, Sci_Position lengthDoc, int initStyle, Scintilla::IDocument* pAccess) override;

	private:
		Grammar* grammar = nullptr;
		bool grammarDarkMode = false;
		void* backgroundsView = nullptr;
		long backgroundsColor = -1;
		int backgroundsGeneration = -1;
	};

	void SCI_METHOD LexRAScript::Lex(Sci_PositionU startPos, Sci_Position lengthDoc, int initStyle, Scintilla::IDocument* pAccess)
	{
		Lexilla::LexAccessor styler(pAccess);
		NppHandle curScintilla = host().currentView();
		if (!curScintilla)
			return;
		const long bgColor = static_cast<long>(host().npp(NPPM_GETEDITORDEFAULTBACKGROUNDCOLOR, 0, 0));
		const bool darkModeEnabled = host().npp(NPPM_ISDARKMODEENABLED, 0, 0) != 0;
		bool reloaded = false;
		if (grammar == nullptr || darkModeEnabled != grammarDarkMode)
		{
			const std::string data = readAll(configFile());
			if (data.empty())
				return;
			tinyxml2::XMLDocument configDoc;
			if (configDoc.Parse(data.c_str(), data.size()) != tinyxml2::XML_SUCCESS || !configDoc.RootElement())
				return;
			tinyxml2::XMLElement* root = configDoc.RootElement()->FirstChildElement("RAScript");
			if (!root)
				return;
			// line states are indexes into the old grammar's states, so restyle everything
			FreeGrammar(grammar);
			grammar = LoadGrammar(root, darkModeEnabled);
			grammarDarkMode = darkModeEnabled;
			reloaded = true;
			startPos = 0;
			lengthDoc = pAccess->Length();
		}
		// a style's background set while styling redraws the whole view, so the backgrounds are set first, and only
		// checked when something they depend on changed
		if (reloaded || curScintilla != backgroundsView || bgColor != backgroundsColor || styleGeneration != backgroundsGeneration)
		{
			for (int style : GrammarStyles(grammar))
				if (host().sciOn(curScintilla, SCI_STYLEGETBACK, static_cast<WPARAM>(style)) != bgColor)
					host().sciOn(curScintilla, SCI_STYLESETBACK, static_cast<WPARAM>(style), bgColor);
			backgroundsView = curScintilla;
			backgroundsColor = bgColor;
			backgroundsGeneration = styleGeneration;
		}
		// whole lines, from the state the line before ended in
		const Sci_Position length = pAccess->Length();
		const Sci_Position firstLine = pAccess->LineFromPosition(static_cast<Sci_Position>(startPos));
		const Sci_Position start = pAccess->LineStart(firstLine);
		const Sci_Position rangeEnd = static_cast<Sci_Position>(startPos) + lengthDoc;
		const Sci_Position lastLine = pAccess->LineFromPosition(rangeEnd > start ? rangeEnd - 1 : start);
		Sci_Position end = pAccess->LineStart(lastLine + 1);
		if (end > length)
			end = length;
		if (end <= start)
			return;
		std::string text(static_cast<size_t>(end - start), '\0');
		pAccess->GetCharRange(&text[0], start, end - start);
		std::vector<int> styles;
		std::vector<int> lineStates;
		ParseLines(grammar, text, firstLine > 0 ? styler.GetLineState(firstLine - 1) : 0, styles, lineStates);
		for (size_t i = 0; i < lineStates.size(); i++)
			styler.SetLineState(firstLine + static_cast<Sci_Position>(i), lineStates[i]);
		Lexilla::StyleContext sc(static_cast<Sci_PositionU>(start), static_cast<Sci_PositionU>(end - start), initStyle, styler);
		for (; sc.More(); sc.Forward())
			sc.SetState(styles[static_cast<size_t>(sc.currentPos) - static_cast<size_t>(start)]);
		sc.Complete();
		styler.Flush();
	}

	FuncItem funcItem[1];

	void about()
	{
		nplx::showAbout(NPLX_PORT_INFO, "Syntax highlighting for RAScript, the RetroAchievements scripting language (.rascript files): choose Language > RAScript.\nFor code tools, the rascript-language-server works with an LSP client plugin.\nCopyright (c) 2025 Joshua Raphael. MIT License.");
	}

	// getFuncsArray: after setInfo and before NotePadLX reads the lexer's XML
	FuncItem* menuItems()
	{
		static bool done = false;
		if (!done)
		{
			done = true;
			installGrammar();
			nplx::setItemName(funcItem[0], "About RAScript");
			funcItem[0]._pFunc = about;
		}
		return funcItem;
	}

	void onNotify(SCNotification* n)
	{
		switch (n->nmhdr.code)
		{
			case NPPN_DARKMODECHANGED:
			case NPPN_BUFFERACTIVATED:
			case NPPN_WORDSTYLESUPDATED:
			{
				++styleGeneration;
				if (NppHandle view = host().currentView())
				{
					char lexer[32] = {};
					host().sciOn(view, SCI_GETLEXERLANGUAGE, 0, reinterpret_cast<LPARAM>(lexer));
					if (std::strcmp(lexer, "RAScript") == 0)
						host().sciOn(view, SCI_COLOURISE, 0, -1);
				}
				break;
			}
			default: break;
		}
	}

	LRESULT onMessage(UINT, WPARAM, LPARAM) { return TRUE; }
}

NPLX_PLUGIN_ENTRY_POINTS("RAScript", menuItems(), 1, onNotify, onMessage)

// ---- the Lexilla exports
NPLX_PLUGIN_EXPORT int LEXILLA_CALL GetLexerCount() { return 1; }

NPLX_PLUGIN_EXPORT void LEXILLA_CALL GetLexerName(unsigned int index, char* name, int buflength)
{
	if (index == 0 && buflength > 0)
	{
		std::strncpy(name, "RAScript", static_cast<size_t>(buflength) - 1);
		name[buflength - 1] = '\0';
	}
}

NPLX_PLUGIN_EXPORT Lexilla::LexerFactoryFunction LEXILLA_CALL GetLexerFactory(unsigned int index)
{
	return index == 0 ? LexRAScript::LexerFactory : nullptr;
}

NPLX_PLUGIN_EXPORT Scintilla::ILexer5* LEXILLA_CALL CreateLexer(const char* name)
{
	return name && std::strcmp(name, "RAScript") == 0 ? LexRAScript::LexerFactory() : nullptr;
}
