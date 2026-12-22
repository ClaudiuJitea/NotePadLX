// HiddenLexers 1.0.0.0 (https://github.com/pryrt/NppPlugin-HiddenLexers), ported to NotePadLX (Linux).
// Copyright (C) 2026 Peter C. Jones <pryrtcode@pryrt.com>. GPL v3 (see LICENSE).
// Enables Lexilla lexers that the editor does not show in its Language menu, by file extension, with the styles,
// keywords and properties of <plugins config>/HiddenLexers/HiddenLexers.json (same file and format as upstream).
// The upstream ConfigFromJson (nlohmann/json 3.11.3, vendored in upstream/) and HiddenLexerInterface logic is kept here.
// NPLX: the file extension comes from the path (upstream: PathCchFindExtension, the same last extension).
// NPLX: a colour that is not RRGGBB hex keeps the theme's default colour (upstream: undefined/std::stoul exception).
// NPLX: the config is read at NPPN_READY (upstream: in setInfo; the kit has no setInfo hook), and before the
// first lexer check if a buffer is activated earlier.
// NPLX: the About dialog is Qt (no Hyperlinks library: Qt link labels).

#include "NplxPluginKit.h"

#include <QDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QLabel>
#include <QPushButton>
#include <QVBoxLayout>

#include <array>
#include <filesystem>
#include <fstream>
#include <map>
#include <stdexcept>
#include <string>

#include "json.hpp"

namespace
{
	constexpr const char* versionName = "HiddenLexers";
	constexpr const char* versionString = "1.0.0.0";
	constexpr const char* versionAuthor = "Peter Jones <pryrtcode@pryrt.com>";
	constexpr const char* versionUrl = "https://github.com/pryrt/NppPlugin-HiddenLexers/";

	using nplx::host;

	struct StyleInfo
	{
		std::string fgColor, bgColor, fontStyle;
		bool isBold = false, isItalic = false, isUnderline = false, isEOLFilled = false;
	};
	using StylerMap = std::map<std::string, StyleInfo>;

	// upstream's default config (ConfigFromJson::_cfg_exists_or_created)
	const char* const defaultConfig = R"myMultiLineJSON({
    "extensions": {
        "adoc": "asciidoc",
        "md": "markdown",
        "markdown": "markdown",
        "stata": "stata",
        "do": "stata"
    },
    "lexers": {
        "asciidoc": {
            "0  SCE_ASCIIDOC_DEFAULT":        { "fgColor": "", "bgColor": "", "fontStyle": "0" },
            "1  SCE_ASCIIDOC_STRONG1":        { "fgColor": "224466", "bgColor": "", "fontStyle": "1" },
            "2  SCE_ASCIIDOC_STRONG2":        { "fgColor": "224466", "bgColor": "", "fontStyle": "5" },
            "3  SCE_ASCIIDOC_EM1":            { "fgColor": "663300", "bgColor": "", "fontStyle": "2" },
            "4  SCE_ASCIIDOC_EM2":            { "fgColor": "663300", "bgColor": "", "fontStyle": "6" },
            "5  SCE_ASCIIDOC_HEADER1":        { "fgColor": "FFFFFF", "bgColor": "A2B6BF", "fontStyle": "1", "eolFilled": "1" },
            "6  SCE_ASCIIDOC_HEADER2":        { "fgColor": "336193", "bgColor": "DFEAF4", "fontStyle": "1", "eolFilled": "1" },
            "7  SCE_ASCIIDOC_HEADER3":        { "fgColor": "0080C0", "bgColor": "F0F9FF", "fontStyle": "1", "eolFilled": "1" },
            "8  SCE_ASCIIDOC_HEADER4":        { "fgColor": "007F7F", "bgColor": "", "fontStyle": "1", "eolFilled": "1" },
            "9  SCE_ASCIIDOC_HEADER5":        { "fgColor": "408080", "bgColor": "", "fontStyle": "1", "eolFilled": "1" },
            "10 SCE_ASCIIDOC_HEADER6":        { "fgColor": "5183C4", "bgColor": "", "fontStyle": "1", "eolFilled": "1" },
            "11 SCE_ASCIIDOC_ULIST_ITEM":     { "fgColor": "555555", "bgColor": "", "fontStyle": "0" },
            "12 SCE_ASCIIDOC_OLIST_ITEM":     { "fgColor": "555555", "bgColor": "", "fontStyle": "0" },
            "13 SCE_ASCIIDOC_BLOCKQUOTE":     { "fgColor": "A46000", "bgColor": "FFFFC0", "fontStyle": "0" },
            "14 SCE_ASCIIDOC_LINK":           { "fgColor": "0000AA", "bgColor": "", "fontStyle": "4" },
            "15 SCE_ASCIIDOC_CODEBK":         { "fgColor": "EEEEEE", "bgColor": "000088", "fontStyle": "0" },
            "16 SCE_ASCIIDOC_PASSBK":         { "fgColor": "EEEEEE", "bgColor": "000088", "fontStyle": "0" },
            "17 SCE_ASCIIDOC_COMMENT":        { "fgColor": "008000", "bgColor": "", "fontStyle": "0" },
            "18 SCE_ASCIIDOC_COMMENTBK":      { "fgColor": "008000", "bgColor": "", "fontStyle": "0" },
            "19 SCE_ASCIIDOC_LITERAL":        { "fgColor": "EEEEEE", "bgColor": "000088", "fontStyle": "0" },
            "20 SCE_ASCIIDOC_LITERALBK":      { "fgColor": "EEEEEE", "bgColor": "000088", "fontStyle": "0" },
            "21 SCE_ASCIIDOC_ATTRIB":         { "fgColor": "CC00CC", "bgColor": "", "fontStyle": "0" },
            "22 SCE_ASCIIDOC_ATTRIBVAL":      { "fgColor": "CC00CC", "bgColor": "DDDDDD", "fontStyle": "1" },
            "23 SCE_ASCIIDOC_MACRO":          { "fgColor": "CC8800", "bgColor": "", "fontStyle": "2" },
            "options": {},
            "keywords": [ "", "", "", "", "", "", "", "", "" ]
        },
        "markdown": {
            "0  SCE_MARKDOWN_DEFAULT"    : { "fgColor": "", "bgColor": "", "fontStyle": "0" },
            "1  SCE_MARKDOWN_LINE_BEGIN" : { "fgColor": "DADADA", "bgColor": "FF0000", "fontStyle": "0" },
            "2  SCE_MARKDOWN_STRONG1"    : { "fgColor": "224466", "bgColor": "", "fontStyle": "1" },
            "3  SCE_MARKDOWN_STRONG2"    : { "fgColor": "224466", "bgColor": "", "fontStyle": "5" },
            "4  SCE_MARKDOWN_EM1"        : { "fgColor": "663300", "bgColor": "", "fontStyle": "2" },
            "5  SCE_MARKDOWN_EM2"        : { "fgColor": "663300", "bgColor": "", "fontStyle": "6" },
            "6  SCE_MARKDOWN_HEADER1"    : { "fgColor": "FFFFFF", "bgColor": "A2B6BF", "fontStyle": "1", "eolFilled": "1" },
            "7  SCE_MARKDOWN_HEADER2"    : { "fgColor": "336193", "bgColor": "DFEAF4", "fontStyle": "1", "eolFilled": "1" },
            "8  SCE_MARKDOWN_HEADER3"    : { "fgColor": "0080C0", "bgColor": "F0F9FF", "fontStyle": "1", "eolFilled": "1" },
            "9  SCE_MARKDOWN_HEADER4"    : { "fgColor": "007F7F", "bgColor": "", "fontStyle": "1", "eolFilled": "1" },
            "10 SCE_MARKDOWN_HEADER5"    : { "fgColor": "408080", "bgColor": "", "fontStyle": "1", "eolFilled": "1" },
            "11 SCE_MARKDOWN_HEADER6"    : { "fgColor": "5183C4", "bgColor": "", "fontStyle": "1", "eolFilled": "1" },
            "12 SCE_MARKDOWN_PRECHAR"    : { "fgColor": "", "bgColor": "", "fontStyle": "0" },
            "13 SCE_MARKDOWN_ULIST_ITEM" : { "fgColor": "555555", "bgColor": "", "fontStyle": "0" },
            "14 SCE_MARKDOWN_OLIST_ITEM" : { "fgColor": "555555", "bgColor": "", "fontStyle": "0" },
            "15 SCE_MARKDOWN_BLOCKQUOTE" : { "fgColor": "A46000", "bgColor": "FFFFC0", "fontStyle": "0" },
            "16 SCE_MARKDOWN_STRIKEOUT"  : { "fgColor": "888888", "bgColor": "", "fontStyle": "0" },
            "17 SCE_MARKDOWN_HRULE"      : { "fgColor": "FFFFFF", "bgColor": "FFC040", "fontStyle": "0" },
            "18 SCE_MARKDOWN_LINK"       : { "fgColor": "0000AA", "bgColor": "", "fontStyle": "4" },
            "19 SCE_MARKDOWN_CODE"       : { "fgColor": "EEEEEE", "bgColor": "000088", "fontStyle": "0" },
            "20 SCE_MARKDOWN_CODE2"      : { "fgColor": "EEEEEE", "bgColor": "000088", "fontStyle": "0" },
            "21 SCE_MARKDOWN_CODEBK"     : { "fgColor": "EEEEEE", "bgColor": "000088", "fontStyle": "0" },
            "options": { "lexer.markdown.header.eolfill": "1" },
            "keywords": [ "", "", "", "", "", "", "", "", "" ]
        },
        "stata": {
            "0  SCE_STATA_DEFAULT"        : { "fgColor": "", "bgColor": "", "fontStyle": "0", "eolFilled": "0" },
            "1  SCE_STATA_COMMENT"        : { "fgColor": "008000", "bgColor": "", "fontStyle": "0" },
            "2  SCE_STATA_COMMENTLINE"    : { "fgColor": "008000", "bgColor": "", "fontStyle": "0" },
            "3  SCE_STATA_COMMENTBLOCK"   : { "fgColor": "008000", "bgColor": "", "fontStyle": "0" },
            "4  SCE_STATA_NUMBER"         : { "fgColor": "FF0000", "bgColor": "", "fontStyle": "0" },
            "5  SCE_STATA_OPERATOR"       : { "fgColor": "000080", "bgColor": "", "fontStyle": "0" },
            "6  SCE_STATA_IDENTIFIER"     : { "fgColor": "000000", "bgColor": "", "fontStyle": "0" },
            "7  SCE_STATA_STRING"         : { "fgColor": "808080", "bgColor": "", "fontStyle": "0" },
            "8  SCE_STATA_TYPE"           : { "fgColor": "FF8000", "bgColor": "", "fontStyle": "0" },
            "9  SCE_STATA_WORD"           : { "fgColor": "0000FF", "bgColor": "", "fontStyle": "0" },
            "10 SCE_STATA_GLOBAL_MACRO"   : { "fgColor": "FF00FF", "bgColor": "", "fontStyle": "0" },
            "11 SCE_STATA_MACRO"          : { "fgColor": "FF00FF", "bgColor": "", "fontStyle": "0" },
            "options": {},
            "keywords": [
                "anova by ci clear correlate describe diagplot drop edit exit gen generate graph help if infile input list log lookup oneway pcorr plot predict qnorm regress replace save sebarr set sort stem summ summarize tab tabulate test ttest use",
                "byte int long float double strL str",
                "", "", "", "", "", "", ""
            ]
        }
    }
}
)myMultiLineJSON";

	// ConfigFromJson
	class ConfigFromJson
	{
	public:
		ConfigFromJson()
		{
			_configFilePath = host().pluginsConfigDir() + "/" + versionName + "/" + versionName + ".json";
			if (!existsOrCreated())
				return;
			try
			{
				_status = parse();
			}
			catch (nlohmann::json::exception& e)
			{
				nplx::messageBox("HiddenLexers: JSON Error", std::string("JSON Error in HiddenLexers config: ") + e.what(), true);
				_status = false;
			}
			catch (std::runtime_error& e)
			{
				nplx::messageBox("HiddenLexers: Data Error", std::string("Data Error in HiddenLexers config: ") + e.what(), true);
				_status = false;
			}
			catch (std::exception& e)
			{
				nplx::messageBox("HiddenLexers: Unrecognized ConfigFile Error", std::string("Unrecognized Error in HiddenLexers config: ") + e.what(), true);
				_status = false;
			}
		}

		bool status() const { return _status; }
		const std::string& configFilePath() const { return _configFilePath; }
		std::map<std::string, std::string> ext2Lex;
		std::map<std::string, StylerMap> styles;
		std::map<std::string, std::array<std::string, 9>> keywords;
		std::map<std::string, std::map<std::string, std::string>> options;

	private:
		bool existsOrCreated() const
		{
			std::error_code ec;
			if (std::filesystem::exists(_configFilePath, ec))
				return true;
			std::filesystem::create_directories(std::filesystem::path(_configFilePath).parent_path(), ec);
			std::ofstream out(_configFilePath, std::ios::binary);
			if (!out)
				return false;
			out << defaultConfig;
			return static_cast<bool>(out);
		}

		bool parse()
		{
			std::ifstream fstr(_configFilePath);
			nlohmann::json cfgdata = nlohmann::json::parse(fstr);

			if (!cfgdata.contains("extensions") || !cfgdata["extensions"].is_object())
				throw std::runtime_error("JSON must contain 'extensions' object");
			if (!cfgdata.contains("lexers") || !cfgdata["lexers"].is_object())
				throw std::runtime_error("JSON must contain 'lexers' object");

			for (const auto& item : cfgdata["extensions"].items())
			{
				if (!item.value().is_string())
					throw std::runtime_error(std::string("JSON 'extensions' must contain 'ext': 'lexerName' string-pairs\nProblem with ") + item.key());
				std::string v;
				item.value().get_to(v);
				ext2Lex[item.key()] = v;
			}

			for (const auto& oLex : cfgdata["lexers"].items())
			{
				if (!oLex.value().is_object())
					throw std::runtime_error(std::string("JSON 'lexers' must contain 'lexerName': {...} pairs\nProblem with ") + oLex.key());
				const std::string sLexerName = oLex.key();

				StylerMap thisStyler;
				for (const auto& stylePair : oLex.value().items())
				{
					if (!(stylePair.value().is_object() || stylePair.value().is_array()))
						throw std::runtime_error(std::string("JSON lexer info must contain 'styleID': {...} or 'options': {...} or 'keywords': [] pairs\nProblem with lexer=")
							+ sLexerName + " key=" + stylePair.key());
					const auto& oStyle = stylePair.value();
					if (stylePair.key() == "options")
					{
						if (!stylePair.value().is_object())
							throw std::runtime_error(std::string("JSON lexer info options must contain an object of \"variable\": \"value\" pairs\nProblem with lexer = ")
								+ sLexerName + " key = " + stylePair.key());
						for (const auto& itemOption : stylePair.value().items())
						{
							std::string sOptionValue = itemOption.value();
							options[sLexerName][itemOption.key()] = sOptionValue;
						}
					}
					else if (stylePair.key() == "keywords")
					{
						if (!stylePair.value().is_array())
							throw std::runtime_error(std::string("JSON lexer info keywords must contain array of strings\nProblem with lexer=") + sLexerName + " key=" + stylePair.key());
						for (const auto& itemKeyword : stylePair.value().items())
						{
							const unsigned long idx = std::stoul(itemKeyword.key(), nullptr, 10);
							std::string sKeywords = itemKeyword.value();
							if (idx <= 8)
								keywords[sLexerName][idx] = sKeywords;
							else
								throw std::runtime_error(std::string("JSON lexer info keywords must contain array of 9 strings\nProblem with lexer=") + sLexerName
									+ " key=" + stylePair.key() + " idx=" + itemKeyword.key());
						}
					}
					else // an actual style
					{
						StyleInfo thisStyle { "", "", "0" };
						for (const auto& styleAttrib : oStyle.items())
						{
							std::string thisVal;
							styleAttrib.value().get_to(thisVal);
							if (styleAttrib.key() == "fgColor")
								thisStyle.fgColor = thisVal;
							else if (styleAttrib.key() == "bgColor")
								thisStyle.bgColor = thisVal;
							else if (styleAttrib.key() == "eolFilled")
							{
								if (thisVal.empty())
									thisVal = "0";
								thisStyle.isEOLFilled = std::stoi(thisVal);
							}
							else if (styleAttrib.key() == "fontStyle")
							{
								if (thisVal.empty())
									thisVal = "0";
								thisStyle.fontStyle = thisVal;
								const int val = std::stoi(thisVal);
								thisStyle.isBold = val & 0x01;
								thisStyle.isItalic = val & 0x02;
								thisStyle.isUnderline = val & 0x04;
							}
						}
						thisStyler[stylePair.key()] = thisStyle;
					}
				}
				styles[sLexerName] = thisStyler;
			}
			return true;
		}

		bool _status = false;
		std::string _configFilePath;
	};

	// HiddenLexerInterface
	struct HiddenLexerInterface
	{
		NppHandle curView {};
		std::map<std::string, std::string> mapExt2Lexer;
		std::map<std::string, StylerMap> mapStyles;
		std::map<std::string, std::array<std::string, 9>> mapKeywords;
		std::map<std::string, std::map<std::string, std::string>> mapOptions;
		std::string jsonPath;
		bool launched = false;

		void launch()
		{
			launched = true;
			configure();
		}

		bool configure()
		{
			ConfigFromJson cfg;
			if (!cfg.status())
				return false;
			jsonPath = cfg.configFilePath();
			mapExt2Lexer = cfg.ext2Lex;
			mapStyles = cfg.styles;
			mapKeywords = cfg.keywords;
			mapOptions = cfg.options;
			checkLexers(); // update the current view
			return true;
		}

		void checkSavedJson(UINT_PTR bufferId)
		{
			if (!jsonPath.empty() && host().pathOfBuffer(bufferId) == jsonPath)
				launch(); // reread config, since it just changed
		}

		void checkLexers()
		{
			if (!launched)
			{
				launch(); // checks the current view when the config is read
				return;
			}
			curView = host().currentView();
			if (!curView)
				return;
			const std::string fileName = host().currentPath();
			if (fileName.empty())
				return;
			std::string ext = std::filesystem::path(fileName).extension().string();
			if (ext.empty())
				return;
			if (ext[0] == '.')
				ext.erase(0, 1);
			if (auto it = mapExt2Lexer.find(ext); it != mapExt2Lexer.end())
				applyLexer(it->second);
		}

		void applyLexer(const std::string& lexerName)
		{
			// must create it every time (upstream: tried caching it, and it complained)
			const LRESULT iLexer = host().npp(NPPM_CREATELEXER_UTF8, 0, reinterpret_cast<LPARAM>(lexerName.c_str()));
			if (!iLexer)
				return;
			host().sciOn(curView, SCI_SETILEXER, 0, iLexer);
			setColors(lexerName);
			setKeywords(lexerName);
			setOptions(lexerName);
			host().setStatus(lexerName);
			host().sciOn(curView, SCI_COLOURISE, 0, -1);
		}

		static bool rrggbb(const std::string& text, LPARAM& bgr)
		{
			if (text.size() != 6 || text.find_first_not_of("0123456789abcdefABCDEF") != std::string::npos)
				return false;
			const std::string bbggrr = { text[4], text[5], text[2], text[3], text[0], text[1] };
			bgr = static_cast<LPARAM>(std::stoul(bbggrr, nullptr, 16));
			return true;
		}

		void setColors(const std::string& lexerName)
		{
			auto it = mapStyles.find(lexerName);
			if (it == mapStyles.end())
				return;
			const LPARAM defFG = host().npp(NPPM_GETEDITORDEFAULTFOREGROUNDCOLOR);
			const LPARAM defBG = host().npp(NPPM_GETEDITORDEFAULTBACKGROUNDCOLOR);
			for (const auto& [styleId, info] : it->second)
			{
				WPARAM id = 0;
				try
				{
					id = static_cast<WPARAM>(std::stoul(styleId, nullptr, 10));
				}
				catch (const std::exception&)
				{
					continue;
				}
				LPARAM fg = defFG;
				LPARAM bg = defBG;
				if (!info.fgColor.empty() && !rrggbb(info.fgColor, fg))
					fg = defFG;
				if (!info.bgColor.empty() && !rrggbb(info.bgColor, bg))
					bg = defBG;
				host().sciOn(curView, SCI_STYLESETFORE, id, fg);
				host().sciOn(curView, SCI_STYLESETBACK, id, bg);
				host().sciOn(curView, SCI_STYLESETBOLD, id, info.isBold);
				host().sciOn(curView, SCI_STYLESETITALIC, id, info.isItalic);
				host().sciOn(curView, SCI_STYLESETUNDERLINE, id, info.isUnderline);
				host().sciOn(curView, SCI_STYLESETEOLFILLED, id, info.isEOLFilled);
			}
		}

		void setKeywords(const std::string& lexerName)
		{
			auto it = mapKeywords.find(lexerName);
			if (it == mapKeywords.end())
				return;
			for (WPARAM i = 0; i < 9; i++)
				host().sciOn(curView, SCI_SETKEYWORDS, i, reinterpret_cast<LPARAM>(it->second[i].c_str()));
		}

		void setOptions(const std::string& lexerName)
		{
			auto it = mapOptions.find(lexerName);
			if (it == mapOptions.end())
				return;
			for (const auto& [name, value] : it->second)
				host().sciOn(curView, SCI_SETPROPERTY, reinterpret_cast<WPARAM>(name.c_str()), reinterpret_cast<LPARAM>(value.c_str()));
		}

		void editJson()
		{
			if (!launched)
				launch();
			if (!jsonPath.empty())
				host().npp(NPPM_DOOPEN_UTF8, 0, reinterpret_cast<LPARAM>(jsonPath.c_str()));
		}
	};

	HiddenLexerInterface& lexers()
	{
		static HiddenLexerInterface instance;
		return instance;
	}

	void cmdEditJson() { lexers().editJson(); }
	void cmdReloadJson() { lexers().launch(); }

	void cmdAboutModal()
	{
		nplx::showAbout(NPLX_PORT_INFO, "Lexers Scintilla has that the Language menu does not show.\nThis code is licensed under GPLv3.\nLibraries: nlohmann/json 3.11.3 = Copyright 2025 Niels Lohmann {json.nlohmann.me}", static_cast<QWidget*>(host().data()._nppHandle));
	}

	FuncItem funcItem[4];

	struct Init
	{
		Init()
		{
			nplx::setItemName(funcItem[0], "Edit Config File: HiddenLexers.json");
			funcItem[0]._pFunc = cmdEditJson;
			nplx::setItemName(funcItem[1], "Reread Config");
			funcItem[1]._pFunc = cmdReloadJson;
			nplx::setItemName(funcItem[2], ""); // separator
			nplx::setItemName(funcItem[3], "About HiddenLexers");
			funcItem[3]._pFunc = cmdAboutModal;
		}
	} init;

	void notify(SCNotification* n)
	{
		switch (n->nmhdr.code)
		{
			case NPPN_READY:
				lexers().launch();
				break;
			case NPPN_LANGCHANGED:
			case NPPN_BUFFERACTIVATED:
				lexers().checkLexers();
				break;
			case NPPN_FILESAVED:
				lexers().checkSavedJson(static_cast<UINT_PTR>(n->nmhdr.idFrom));
				break;
			default:
				break;
		}
	}

	LRESULT message(UINT, WPARAM, LPARAM) { return TRUE; }
}

NPLX_PLUGIN_ENTRY_POINTS("HiddenLexers", funcItem, 4, notify, message)
