// DoxyIt for NotePadLX: the Notepad++ plugin "DoxyIt" 0.4.4 by Justin Dailey, on the NotePadLX plugin kit.
//
// This file is part of DoxyIt.
//
// Copyright (C)2013 Justin Dailey <dail8859@yahoo.com>
// NotePadLX port: Copyright (C) 2026 the NotePadLX authors.
//
// DoxyIt is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License
// as published by the Free Software Foundation; either version 2 of the License, or (at your option) any later version.
//
// This program is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied
// warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the GNU General Public License for more details.
//
// You should have received a copy of the GNU General Public License along with this program; if not, write to the Free
// Software Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301, USA.
//
// Upstream's Parsers.cpp, C_Parser.cpp, Python_Parser.cpp, Utils.cpp, JumpLocations.cpp and PluginDefinition.cpp,
// gathered here over Scintilla messages (upstream used a ScintillaEditor wrapper); trex is upstream's, unchanged but for
// its <windows.h>. Rewritten: the settings dialog (Qt), the keyboard hook (a Qt event filter: Tab goes to the next
// $(jump location), Esc clears them), the INI access (quotes keep the blanks, as GetPrivateProfileString did), the user
// names (passwd), and the indicator (reserved from NotePadLX instead of the fixed 15).

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFile>
#include <QLabel>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QKeyEvent>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRadioButton>
#include <QSysInfo>
#include <QTimer>
#include <QVBoxLayout>

#include <pwd.h>
#include <unistd.h>

#include <algorithm>
#include <cctype>
#include <cstring>
#include <ctime>
#include <map>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "NplxPluginKit.h"
#include "upstream/trex.h"

namespace
{
	using nplx::host;
	using Pos = Sci_Position;

	const char* const NPP_PLUGIN_NAME = "DoxyIt";
	const char* const VERSION_LINEAR_TEXT = "0.4.4";
	const char* const VERSION_STAGE = "";
	int JUMPLOCATION_INDICATOR = 15; // reserved at NPPN_READY

	LRESULT sci(UINT m, WPARAM w = 0, LPARAM l = 0) { return host().sci(m, w, l); }
	LRESULT SendNpp(UINT m, WPARAM w = 0, LPARAM l = 0) { return host().npp(m, w, l); }

	// ---- Utils.cpp
	std::string GetTextRange(Pos start, Pos end) { return end <= start ? std::string() : host().textRange(start, end); }

	std::string GetLineIndentString(Pos line)
	{
		return GetTextRange(sci(SCI_POSITIONFROMLINE, static_cast<WPARAM>(line)), sci(SCI_GETLINEINDENTPOSITION, static_cast<WPARAM>(line)));
	}

	// the whole line, its end of line included (SCI_GETLINE)
	std::string GetLine(Pos line)
	{
		if (line < 0 || line >= sci(SCI_GETLINECOUNT))
			return {};
		const Pos start = sci(SCI_POSITIONFROMLINE, static_cast<WPARAM>(line));
		return GetTextRange(start, start + sci(SCI_LINELENGTH, static_cast<WPARAM>(line)));
	}

	void ReplaceSel(const std::string& s) { sci(SCI_REPLACESEL, 0, reinterpret_cast<LPARAM>(s.c_str())); }

	// Insert str in front of each line between start and end; if the line already starts with it, skipped unless force
	void InsertStringBeforeLines(const std::string& str, Pos start, Pos end, bool force = false)
	{
		for (Pos i = start; i < end; ++i)
		{
			const Pos lineStart = sci(SCI_POSITIONFROMLINE, static_cast<WPARAM>(i));
			if (force || GetTextRange(lineStart, lineStart + static_cast<Pos>(str.length())).compare(0, str.length(), str) != 0)
				sci(SCI_INSERTTEXT, static_cast<WPARAM>(lineStart), reinterpret_cast<LPARAM>(str.c_str()));
		}
	}

	Pos FindNext(const char* text, Pos len = 200, bool regExp = false)
	{
		const Pos curPos = sci(SCI_GETCURRENTPOS);
		Sci_TextToFindFull ttf{ { curPos, curPos + len }, text, { 0, 0 } };
		return sci(SCI_FINDTEXTFULL, regExp ? SCFIND_REGEXP : 0, reinterpret_cast<LPARAM>(&ttf));
	}

	std::pair<Pos, Pos> FindInRange(const char* text, Pos start, Pos stop, bool regExp = false)
	{
		Sci_TextToFindFull ttf{ { start, stop }, text, { 0, 0 } };
		if (sci(SCI_FINDTEXTFULL, regExp ? SCFIND_REGEXP | SCFIND_CXX11REGEX : 0, reinterpret_cast<LPARAM>(&ttf)) != INVALID_POSITION)
			return { ttf.chrgText.cpMin, ttf.chrgText.cpMax };
		return { INVALID_POSITION, INVALID_POSITION };
	}

	const char* getEolStr()
	{
		static const char* eol[] = { "\r\n", "\r", "\n" };
		return eol[std::clamp<LRESULT>(sci(SCI_GETEOLMODE), 0, 2)];
	}

	bool isWhiteSpace(const std::string& str)
	{
		return std::all_of(str.begin(), str.end(), [](unsigned char c) { return std::isspace(c); });
	}

	std::string& stringReplace(std::string& str, const std::string& oldStr, const std::string& newStr)
	{
		size_t pos = 0;
		while ((pos = str.find(oldStr, pos)) != std::string::npos)
		{
			str.replace(pos, oldStr.length(), newStr);
			pos += newStr.length();
		}
		return str;
	}

	std::string replaced(std::string str, const std::string& oldStr, const std::string& newStr) { return stringReplace(str, oldStr, newStr); }

	std::vector<std::string> splitLines(const std::string& str, const std::string& split)
	{
		std::vector<std::string> lines;
		size_t prev_pos = 0, pos = 0;
		while ((pos = str.find(split, pos)) != std::string::npos)
		{
			lines.push_back(str.substr(prev_pos, pos - prev_pos));
			prev_pos = pos = pos + split.length();
		}
		lines.push_back(str.substr(prev_pos, std::string::npos));
		return lines;
	}

	// ---- Parsers.h / Parsers.cpp
	const char* const default_function_format = "\r\n"
												"$@brief $(Brief description)\r\n"
												"\r\n"
												"$@param [in] $PARAM $|$(Description for $PARAM)\r\n"
												"$@return $(Return description)\r\n"
												"\r\n"
												"$@details $(More details)\r\n";

	const char* const default_internal_function_format = "\r\n"
														 "$@brief $(Brief description)\r\n"
														 "\r\n"
														 "$@param [in] theParam $(Description)\r\n"
														 "$@return $(Return description)\r\n"
														 "\r\n"
														 "$@details $(More details)\r\n";

	const char* const default_file_format = "\r\n"
											"$@file $FILENAME\r\n"
											"$@brief $(Brief description)\r\n";

	struct Keywords
	{
		std::string function;
		std::vector<std::string> parameters;
		std::map<std::string, std::string> extras;
	};

	struct ParserSettings
	{
		std::string doc_start;
		std::string doc_line;
		std::string doc_end;
		std::string command_prefix;
		std::string function_format;
		std::string file_format;
		bool align = false;
	};

	using ParserStrategy = Keywords (*)(const ParserSettings* ps, const char* text);

	struct Parser
	{
		int lang_type = L_USER;
		std::string lang;          // the INI section: short language name
		std::string language_name; // user readable name
		std::string example;       // example to parse in the settings dialog
		bool external = false;     // a UDL
		ParserSettings ps;
		ParserStrategy strategy = nullptr;
	};

	std::vector<Parser> parsers;

	class TrRegex
	{
	public:
		TRex* regex = nullptr;
		explicit TrRegex(const char* pattern)
		{
			const TRexChar* error = nullptr;
			regex = trex_compile(pattern, &error);
		}
		~TrRegex() { trex_free(regex); }
	};

	Keywords parse_c(const ParserSettings*, const char* text)
	{
		static TrRegex tr_function("(?:([\\w:]+)[*&]*\\s+(?:[*&=]*\\s+)?[*&]*)?([^\\s\\(]+)\\s*(\\([^)]*\\))");
		static TrRegex tr_parameters("(\\$?\\w+|\\.\\.\\.)(\\s*=\\s*[\\\"\\w\\.']+)?\\s*[,)]");
		Keywords keywords;
		const TRexChar *begin, *end;
		int chevron = 0;

		// any commas within <...> go, for templates e.g. std::pair<int, double>
		std::string dup(text);
		for (char& c : dup)
		{
			if (c == '<')
				chevron++;
			else if (c == '>')
				chevron--;
			else if (c == ',' && chevron > 0)
				c = ' ';
		}

		if (trex_search(tr_function.regex, dup.c_str(), &begin, &end))
		{
			TRexMatch params_match, func_match;
			const TRexChar *p_begin, *p_end;
			trex_getsubexp(tr_function.regex, 2, &func_match);
			trex_getsubexp(tr_function.regex, 3, &params_match);
			keywords.function = std::string(func_match.begin, func_match.len);
			const TRexChar* cur_params = params_match.begin;
			while (trex_searchrange(tr_parameters.regex, cur_params, end, &p_begin, &p_end))
			{
				TRexMatch param_match;
				trex_getsubexp(tr_parameters.regex, 1, &param_match);
				// handle "func(void)" by skipping it
				if (strncmp(param_match.begin, "void", 4) != 0)
					keywords.parameters.push_back(std::string(param_match.begin, param_match.len));
				cur_params = p_end;
			}
		}
		return keywords;
	}

	Keywords parse_python(const ParserSettings*, const char* text)
	{
		static TrRegex tr_function("def\\s+(\\w+)\\s*(\\([^)]*\\))");
		static TrRegex tr_parameters("(\\w+)(\\s*=\\s*\\w+)?\\s*[,)]");
		Keywords keywords;
		const TRexChar *begin, *end;

		if (trex_search(tr_function.regex, text, &begin, &end))
		{
			TRexMatch params_match, func_match;
			const TRexChar *p_begin, *p_end;
			trex_getsubexp(tr_function.regex, 1, &func_match);
			trex_getsubexp(tr_function.regex, 2, &params_match);
			keywords.function = std::string(func_match.begin, func_match.len);
			const TRexChar* cur_params = params_match.begin;
			while (trex_searchrange(tr_parameters.regex, cur_params, end, &p_begin, &p_end))
			{
				TRexMatch param_match;
				trex_getsubexp(tr_parameters.regex, 1, &param_match);
				keywords.parameters.push_back(std::string(param_match.begin, param_match.len));
				cur_params = p_end;
			}
		}
		return keywords;
	}

	Parser makeParser(ParserStrategy st, int lt, const char* l, const char* ln, const char* e, const char* ds, const char* dl, const char* de, const char* cp)
	{
		Parser p;
		p.strategy = st;
		p.lang_type = lt;
		p.lang = l;
		p.language_name = ln;
		p.example = e;
		p.ps = { ds, dl, de, cp, default_function_format, default_file_format, false };
		return p;
	}

	void InitializeParsers()
	{
		parsers.clear();
		parsers.push_back(makeParser(parse_c, L_C, "C", "C", "int function(const char *ptr, int index)", "/**", " *  ", " */", "\\"));
		parsers.push_back(makeParser(parse_c, L_CPP, "CPP", "C++", "std::string function(const char *ptr, int &index)", "/**", " *  ", " */", "\\"));
		parsers.push_back(makeParser(parse_c, L_JAVA, "JAVA", "Java", "public boolean action(Event event, Object arg)", "/**", " *  ", " */", "@"));
		parsers.push_back(makeParser(parse_python, L_PYTHON, "PYTHON", "Python", "def foo(bar, string=None)", "## ", "#  ", "#  ", "@"));
		parsers.push_back(makeParser(parse_c, L_PHP, "PHP", "PHP", "function myFunction($abc, $defg)", "/**", " *  ", " */", "@"));
		parsers.push_back(makeParser(parse_c, L_JAVASCRIPT, "JS", "JavaScript", "function myFunction(abc, defg)", "/**", " *  ", " */", "@"));
		parsers.push_back(makeParser(parse_c, L_CS, "CS", "C#", "public int Method(ref int abc, int defg)", "/// ", "/// ", "/// ", "\\"));
	}

	void addNewParser(const std::string& name, const ParserSettings* ps = nullptr)
	{
		Parser p;
		p.lang_type = L_USER;
		p.lang = name;
		p.language_name = name;
		p.external = true;
		if (ps)
			p.ps = *ps;
		else
			p.ps = { "/**", " *  ", " */", "\\", default_internal_function_format, default_file_format, false };
		parsers.push_back(p);
	}

	std::string languageName(int langType)
	{
		const LRESULT len = SendNpp(NPPM_GETLANGUAGENAME_UTF8, static_cast<WPARAM>(langType), 0);
		if (len <= 0)
			return {};
		std::string name(static_cast<size_t>(len) + 1, '\0');
		SendNpp(NPPM_GETLANGUAGENAME_UTF8, static_cast<WPARAM>(langType), reinterpret_cast<LPARAM>(name.data()));
		name.resize(std::strlen(name.c_str()));
		return name;
	}

	int g_current = -1; // index in parsers

	// 'update' looks the parser of the current language up again; else the cached one
	const Parser* getCurrentParser(bool update = false)
	{
		if (update)
		{
			g_current = -1;
			int lang_type = L_TEXT;
			SendNpp(NPPM_GETCURRENTLANGTYPE, 0, reinterpret_cast<LPARAM>(&lang_type));
			if (lang_type == L_JS_EMBEDDED)
				lang_type = L_JAVASCRIPT;
			const std::string name = languageName(lang_type);
			for (size_t i = 0; i < parsers.size() && g_current < 0; ++i)
			{
				const Parser& p = parsers[i];
				if (lang_type == L_USER)
				{
					// "udl - mylangname"
					if (p.external && name.size() > 6 && p.language_name == name.substr(6))
						g_current = static_cast<int>(i);
				}
				else if (!p.external && p.lang_type == lang_type)
					g_current = static_cast<int>(i);
			}
			// any language by its name
			for (size_t i = 0; i < parsers.size() && g_current < 0; ++i)
				if (parsers[i].language_name == name)
					g_current = static_cast<int>(i);
		}
		return g_current >= 0 && g_current < static_cast<int>(parsers.size()) ? &parsers[g_current] : nullptr;
	}

	const ParserSettings* getCurrentParserSettings()
	{
		const Parser* p = getCurrentParser();
		return p ? &p->ps : nullptr;
	}

	void alignLines(std::vector<std::string>& lines)
	{
		const char* flag = "$|";
		size_t align_max = 0;
		for (const std::string& l : lines)
		{
			const size_t pos = l.find(flag);
			if (pos != std::string::npos)
				align_max = std::max(pos, align_max);
		}
		for (std::string& l : lines)
		{
			const size_t pos = l.find(flag);
			if (align_max != 0 && pos != std::string::npos)
				l.replace(pos, std::strlen(flag), align_max - pos, ' ');
		}
	}

	std::string FormatBlock(const ParserSettings* ps, Keywords& keywords, const std::string& format, const char* eol)
	{
		std::stringstream ss;
		std::vector<std::string>& params = keywords.parameters;
		std::string format_copy(format);

		stringReplace(format_copy, "$@", ps->command_prefix);
		// longer keywords first, such as $DATE_d before $DATE
		for (auto iter = keywords.extras.crbegin(); iter != keywords.extras.crend(); ++iter)
			stringReplace(format_copy, iter->first, iter->second);

		const std::vector<std::string> lines = splitLines(format_copy, "\r\n");
		for (size_t i = 0; i < lines.size(); ++i)
		{
			if (lines[i].find("$PARAM") != std::string::npos)
			{
				// the line once for each $PARAM
				std::vector<std::string> formatted_lines;
				for (const std::string& param : params)
				{
					std::string line = lines[i];
					stringReplace(line, "$PARAM", param);
					formatted_lines.push_back(line);
				}
				if (ps->align)
					alignLines(formatted_lines);
				else
					for (std::string& l : formatted_lines)
						stringReplace(l, "$|", "");
				for (size_t j = 0; j < formatted_lines.size(); ++j)
				{
					if (i == 0 && j == 0)
						ss << ps->doc_start << formatted_lines[j] << eol;
					else if (i == lines.size() - 1 && j == formatted_lines.size() - 1)
						ss << ps->doc_end << formatted_lines[j] << eol;
					else
						ss << ps->doc_line << formatted_lines[j] << eol;
				}
			}
			else
			{
				if (i == 0)
					ss << ps->doc_start << lines[i] << eol;
				else if (i == lines.size() - 1)
					ss << ps->doc_end << lines[i];
				else
					ss << ps->doc_line << lines[i] << eol;
			}
		}
		return ss.str();
	}

	void FillExtraKeywords(Keywords& kw, const std::string& fileName)
	{
		kw.extras["$COMPUTER"] = QSysInfo::machineHostName().toStdString();
		std::string user, fullUser;
		if (const passwd* pw = getpwuid(getuid()))
		{
			user = pw->pw_name ? pw->pw_name : "";
			fullUser = pw->pw_gecos ? pw->pw_gecos : "";
			fullUser = fullUser.substr(0, fullUser.find(',')); // the name field of the GECOS
		}
		kw.extras["$USER"] = user;
		kw.extras["$FULLUSER"] = fullUser;

		char infoBuf[256];
		const time_t t = std::time(nullptr);
		const tm* ts = std::localtime(&t);
		const char* character = "aAbBcdHIjmMpSUwWxXyYzZ";
		for (size_t uj = 0; uj < std::strlen(character); uj++)
		{
			const char format[3] = { '%', character[uj], 0 };
			const char search[8] = { '$', 'D', 'A', 'T', 'E', '_', character[uj], 0 };
			std::strftime(infoBuf, sizeof infoBuf - 1, format, ts);
			kw.extras[search] = infoBuf;
		}
		std::strftime(infoBuf, sizeof infoBuf - 1, "%Y-%m-%dT%H:%M:%S", ts);
		kw.extras["$DATE"] = infoBuf;
		kw.extras["$FUNCTION"] = kw.function; // there even when blank
		kw.extras["$FILENAME"] = fileName;
	}

	std::string currentFileName()
	{
		char name[4096] = {};
		SendNpp(NPPM_GETFILENAME_UTF8, sizeof name, reinterpret_cast<LPARAM>(name));
		return name;
	}

	std::string FormatFileBlock(const ParserSettings* ps, const std::string& fileName, const char* eol)
	{
		Keywords kw;
		FillExtraKeywords(kw, fileName);
		return FormatBlock(ps, kw, ps->file_format, eol);
	}

	std::string FormatFunctionBlock(const Parser* p, const ParserSettings* ps, const char* text, const std::string& fileName, const char* eol)
	{
		Keywords kw;
		if (!p->external)
		{
			kw = p->strategy(ps, text);
			if (kw.function.empty())
				return {};
		}
		FillExtraKeywords(kw, fileName);
		return FormatBlock(ps, kw, ps->function_format, eol);
	}

	const char* const PARSE_ERROR = "Error: Cannot parse function definition. Make sure the cursor is on the line directly above the function or method definition.";

	std::string GetFunctionToParse(bool quiet = false)
	{
		const Parser* p = getCurrentParser();
		if (!p || p->external)
			return {};
		// the text until a closing parenthesis: '(' first
		Pos found = FindNext("(");
		if (found == INVALID_POSITION)
			return {};
		// curline <= found <= curline+2
		const Pos curLine = sci(SCI_LINEFROMPOSITION, static_cast<WPARAM>(sci(SCI_GETCURRENTPOS)));
		const Pos foundLine = sci(SCI_LINEFROMPOSITION, static_cast<WPARAM>(found));
		if (foundLine < curLine || foundLine > curLine + 2)
			return {};
		if ((found = sci(SCI_BRACEMATCH, static_cast<WPARAM>(found), 0)) == INVALID_POSITION)
		{
			if (!quiet)
				nplx::messageBox(NPP_PLUGIN_NAME, PARSE_ERROR, true);
			return {};
		}
		return GetTextRange(sci(SCI_GETCURRENTPOS), found + 1);
	}

	std::pair<Pos, Pos> InsertDocumentationBlock(const std::string& block, const std::string& indentation)
	{
		const Pos startLine = sci(SCI_LINEFROMPOSITION, static_cast<WPARAM>(sci(SCI_GETSELECTIONEND)));
		const Pos startPos = sci(SCI_GETSELECTIONSTART);
		ReplaceSel(block);
		Pos endPos = sci(SCI_GETCURRENTPOS);
		if (!indentation.empty())
		{
			InsertStringBeforeLines(indentation, startLine, sci(SCI_LINEFROMPOSITION, static_cast<WPARAM>(endPos)) + 1);
			endPos = sci(SCI_GETCURRENTPOS);
		}
		return { startPos, endPos };
	}

	// ---- JumpLocations.cpp
	using Location = std::pair<Pos, Pos>;
	const Location INVALID_LOCATION = { INVALID_POSITION, INVALID_POSITION };
	const char* const JUMPLOCATION_REGEX = "\\$\\((.*?)\\)";

	bool IsLocationValid(const Location& location) { return location.first != INVALID_POSITION && location.second != INVALID_POSITION; }

	void PreProcessJumpLocation(Location& location)
	{
		if (!IsLocationValid(location))
			return;
		sci(SCI_SETTARGETRANGE, static_cast<WPARAM>(location.first), location.second);
		if (location.second - location.first == static_cast<Pos>(std::strlen("$()")))
			sci(SCI_REPLACETARGET, static_cast<WPARAM>(-1), reinterpret_cast<LPARAM>("()")); // "$()" is "()"
		else
		{
			// keep the text without "$(" and ")"
			const std::string text = GetTextRange(location.first, location.second);
			sci(SCI_REPLACETARGET, text.length() - 3, reinterpret_cast<LPARAM>(&text[2]));
		}
		location = { sci(SCI_GETTARGETSTART), sci(SCI_GETTARGETEND) };
	}

	Location FindNextJumpLocation(Pos startPosition, bool wrap)
	{
		const Pos curPos = startPosition;
		const Pos length = sci(SCI_GETTEXTLENGTH);
		const WPARAM ind = static_cast<WPARAM>(JUMPLOCATION_INDICATOR);
		if (sci(SCI_INDICATORALLONFOR, static_cast<WPARAM>(curPos)) & (1 << JUMPLOCATION_INDICATOR))
			return { sci(SCI_INDICATORSTART, ind, curPos), sci(SCI_INDICATOREND, ind, curPos) };
		Pos start = sci(SCI_INDICATOREND, ind, curPos);
		Pos end = sci(SCI_INDICATOREND, ind, start);
		if (wrap && (start == 0 || start >= length))
		{
			start = sci(SCI_INDICATOREND, ind, 0);
			end = sci(SCI_INDICATOREND, ind, start);
		}
		if (start != 0 && start < length)
			return { start, end };
		return INVALID_LOCATION;
	}

	void SelectMatchingJumpLocations(const Location& location)
	{
		if (!IsLocationValid(location))
			return;
		const std::string jumpLocationText = GetTextRange(location.first, location.second);
		if (jumpLocationText == "()") // an empty location matches no other
			return;
		Pos startPos = 0;
		do
		{
			const Location match = FindNextJumpLocation(startPos, false);
			if (!IsLocationValid(match))
				break;
			startPos = match.second + 1;
			if (match.first != location.first && jumpLocationText == GetTextRange(match.first, match.second))
				sci(SCI_ADDSELECTION, static_cast<WPARAM>(match.second), match.first);
		} while (startPos != INVALID_POSITION);
	}

	void MarkJumpLocationsInRange(Pos start, Pos end)
	{
		std::vector<Location> jumpLocations;
		Pos startPos = start;
		Location match = FindInRange(JUMPLOCATION_REGEX, startPos, end, true);
		while (IsLocationValid(match) && match.second > startPos)
		{
			jumpLocations.push_back(match);
			startPos = match.second;
			match = FindInRange(JUMPLOCATION_REGEX, startPos, end, true);
		}
		// backwards: PreProcessJumpLocation changes the text
		sci(SCI_SETINDICATORCURRENT, static_cast<WPARAM>(JUMPLOCATION_INDICATOR));
		for (auto it = jumpLocations.rbegin(); it != jumpLocations.rend(); ++it)
		{
			PreProcessJumpLocation(*it);
			sci(SCI_INDICATORFILLRANGE, static_cast<WPARAM>(it->first), it->second - it->first);
		}
	}

	bool GoToJumpLocation(const Location& location)
	{
		if (!IsLocationValid(location))
			return false;
		sci(SCI_SETSEL, static_cast<WPARAM>(location.first), location.second);
		SelectMatchingJumpLocations(location);
		sci(SCI_ROTATESELECTION); // to the selection made first
		sci(SCI_AUTOCCANCEL);
		sci(SCI_CALLTIPCANCEL);
		sci(SCI_CHOOSECARETX);
		return true;
	}

	bool IsLocationOnJumpLocation(const Location& location)
	{
		const WPARAM ind = static_cast<WPARAM>(JUMPLOCATION_INDICATOR);
		return IsLocationValid(location) && location.first != location.second && location.first == sci(SCI_INDICATORSTART, ind, location.first)
			&& location.second == sci(SCI_INDICATOREND, ind, location.second - 1);
	}

	bool GoToNextJumpLocation(Pos startPosition, bool wrap = true)
	{
		const Location selection = { sci(SCI_GETSELECTIONSTART), sci(SCI_GETSELECTIONEND) };
		const bool selectionWasOnJumpLocation = IsLocationOnJumpLocation(selection);
		if (selectionWasOnJumpLocation)
		{
			sci(SCI_SETINDICATORCURRENT, static_cast<WPARAM>(JUMPLOCATION_INDICATOR));
			sci(SCI_INDICATORCLEARRANGE, static_cast<WPARAM>(selection.first), selection.second - selection.first);
		}
		const Location location = FindNextJumpLocation(startPosition, wrap);
		if (IsLocationValid(location))
			return GoToJumpLocation(location);
		if (selectionWasOnJumpLocation)
		{
			// the last one is cleared: to its end
			sci(SCI_GOTOPOS, static_cast<WPARAM>(selection.second));
			return true;
		}
		return false;
	}

	void ProcessTextRangeForNewJumpLocations(Pos startPosition, Pos endPosition)
	{
		MarkJumpLocationsInRange(startPosition, endPosition);
		GoToNextJumpLocation(startPosition, false); // a new range: no wrap above it
	}

	void ClearJumpLocations()
	{
		sci(SCI_SETINDICATORCURRENT, static_cast<WPARAM>(JUMPLOCATION_INDICATOR));
		sci(SCI_INDICATORCLEARRANGE, 0, sci(SCI_GETTEXTLENGTH));
	}

	// ---- PluginDefinition.cpp: configuration
	bool do_active_commenting = true;

	enum
	{
		CmdFunction, CmdFile, CmdSep0, CmdActive, CmdSep1, CmdSettings, CmdAbout, nbFunc
	};
	FuncItem funcItem[nbFunc];

	nplx::Settings& ini()
	{
		static nplx::Settings s(NPP_PLUGIN_NAME);
		return s;
	}

	// a value is written in quotes to keep its blanks; read without them
	std::string unquote(const std::string& v)
	{
		if (v.size() >= 2 && v.front() == '"' && v.back() == '"')
			return v.substr(1, v.size() - 2);
		return v;
	}
	std::string quote(const std::string& v) { return "\"" + v + "\""; }
	bool readValue(const std::string& section, const std::string& key, std::string& out)
	{
		static const std::string missing = "\x01!!!";
		const std::string v = ini().get(section, key, missing);
		if (v == missing)
			return false;
		out = unquote(v);
		return true;
	}

	void configSave()
	{
		nplx::Settings& s = ini();
		for (const auto& p : parsers)
			s.removeSection(p.lang);
		s.removeSection("External");
		s.removeSection(NPP_PLUGIN_NAME);
		s.set(NPP_PLUGIN_NAME, "active_commenting", do_active_commenting ? "true" : "false");
		s.set(NPP_PLUGIN_NAME, "version", VERSION_LINEAR_TEXT);
		s.set(NPP_PLUGIN_NAME, "version_stage", VERSION_STAGE);
		for (const auto& p : parsers)
		{
			const ParserSettings& ps = p.ps;
			s.set(p.lang, "doc_start", quote(ps.doc_start));
			s.set(p.lang, "doc_line_", quote(ps.doc_line));
			s.set(p.lang, "doc_end__", quote(ps.doc_end));
			s.set(p.lang, "command_prefix", quote(ps.command_prefix));
			// \r\n as the literal "\r\n"
			s.set(p.lang, "file_format", quote(replaced(ps.file_format, "\r\n", "\\r\\n")));
			s.set(p.lang, "function_format", quote(replaced(ps.function_format, "\r\n", "\\r\\n")));
			if (!p.external)
				s.set(p.lang, "align", ps.align ? "true" : "false");
			else
				s.set("External", p.language_name, "");
		}
		s.save();
	}

	void configLoad()
	{
		nplx::Settings& s = ini();
		s.load();
		do_active_commenting = s.get(NPP_PLUGIN_NAME, "active_commenting", "true") == "true";
		for (auto& p : parsers)
		{
			std::string v;
			if (readValue(p.lang, "doc_start", v))
				p.ps.doc_start = v;
			if (readValue(p.lang, "doc_line_", v))
				p.ps.doc_line = v;
			if (readValue(p.lang, "doc_end__", v))
				p.ps.doc_end = v;
			if (readValue(p.lang, "command_prefix", v))
				p.ps.command_prefix = v;
			if (readValue(p.lang, "function_format", v))
				p.ps.function_format = stringReplace(v, "\\r\\n", "\r\n");
			if (readValue(p.lang, "file_format", v))
				p.ps.file_format = stringReplace(v, "\\r\\n", "\r\n");
			p.ps.align = s.get(p.lang, "align", p.ps.align ? "true" : "false") == "true";
		}
		// the UDLs: the keys of [External]
		QFile f(QString::fromStdString(s.path()));
		std::vector<std::string> external;
		if (f.open(QIODevice::ReadOnly | QIODevice::Text))
		{
			bool in = false;
			while (!f.atEnd())
			{
				const QString line = QString::fromUtf8(f.readLine()).trimmed();
				if (line.startsWith(QLatin1Char('[')))
					in = line == QLatin1String("[External]");
				else if (in && line.contains(QLatin1Char('=')))
					external.push_back(line.section(QLatin1Char('='), 0, 0).trimmed().toStdString());
			}
		}
		for (const std::string& name : external)
		{
			ParserSettings ps;
			std::string v;
			ps.doc_start = readValue(name, "doc_start", v) ? v : "/**";
			ps.doc_line = readValue(name, "doc_line_", v) ? v : " *  ";
			ps.doc_end = readValue(name, "doc_end__", v) ? v : " */";
			ps.command_prefix = readValue(name, "command_prefix", v) ? v : "\\";
			ps.function_format = readValue(name, "function_format", v) ? stringReplace(v, "\\r\\n", "\r\n") : default_internal_function_format;
			ps.file_format = readValue(name, "file_format", v) ? stringReplace(v, "\\r\\n", "\r\n") : default_file_format;
			addNewParser(name, &ps);
		}
	}

	// ---- menu commands
	void doxyItFunction()
	{
		const Parser* p = getCurrentParser();
		if (!p)
		{
			nplx::messageBox(NPP_PLUGIN_NAME, "Unrecognized language type.", true);
			return;
		}
		const std::string text = GetFunctionToParse();
		if (!p->external && text.empty())
		{
			nplx::messageBox(NPP_PLUGIN_NAME, PARSE_ERROR, true);
			return;
		}
		const std::string doc_block = FormatFunctionBlock(p, &p->ps, text.c_str(), currentFileName(), getEolStr());
		if (doc_block.empty())
		{
			nplx::messageBox(NPP_PLUGIN_NAME, PARSE_ERROR, true);
			return;
		}
		sci(SCI_BEGINUNDOACTION);
		const std::string indentation = GetLineIndentString(sci(SCI_LINEFROMPOSITION, static_cast<WPARAM>(sci(SCI_GETSELECTIONEND))) + 1);
		const auto range = InsertDocumentationBlock(doc_block, indentation);
		ProcessTextRangeForNewJumpLocations(range.first, range.second);
		sci(SCI_ENDUNDOACTION);
	}

	void doxyItFile()
	{
		const ParserSettings* ps = getCurrentParserSettings();
		if (!ps)
		{
			nplx::messageBox(NPP_PLUGIN_NAME, "Unrecognized language type.", true);
			return;
		}
		const std::string doc_block = FormatFileBlock(ps, currentFileName(), getEolStr());
		sci(SCI_BEGINUNDOACTION);
		const auto range = InsertDocumentationBlock(doc_block, std::string());
		ProcessTextRangeForNewJumpLocations(range.first, range.second);
		sci(SCI_ENDUNDOACTION);
	}

	void activeCommenting()
	{
		do_active_commenting = !do_active_commenting;
		host().setMenuCheck(funcItem[CmdActive], do_active_commenting);
	}

	// ---- the settings dialog (SettingsDialog.cpp, in Qt)
	class SettingsDialog : public QDialog
	{
	public:
		SettingsDialog()
			: QDialog(QApplication::activeWindow())
		{
			setObjectName(QStringLiteral("DoxyItSettings"));
			setWindowTitle(QStringLiteral("DoxyIt Settings"));
			_parsers = parsers;
			auto* layout = new QVBoxLayout(this);
			auto* top = new QHBoxLayout;
			top->addWidget(new QLabel(QStringLiteral("Language:")));
			_lang = new QComboBox;
			_lang->setObjectName(QStringLiteral("language"));
			top->addWidget(_lang, 1);
			auto* add = new QPushButton(QStringLiteral("Add UDL..."));
			top->addWidget(add);
			layout->addLayout(top);

			auto* middle = new QHBoxLayout;
			auto* settingsBox = new QGroupBox(QStringLiteral("Settings"));
			auto* form = new QFormLayout(settingsBox);
			_start = edit(QStringLiteral("start"));
			_line = edit(QStringLiteral("line"));
			_end = edit(QStringLiteral("end"));
			_prefix = edit(QStringLiteral("prefix"));
			_align = new QCheckBox(QStringLiteral("Align"));
			_align->setObjectName(QStringLiteral("align"));
			form->addRow(QStringLiteral("Start:"), _start);
			form->addRow(QStringLiteral("Line:"), _line);
			form->addRow(QStringLiteral("End:"), _end);
			form->addRow(QStringLiteral("Prefix:"), _prefix);
			form->addRow(QString(), _align);
			middle->addWidget(settingsBox);

			auto* formatBox = new QGroupBox(QStringLiteral("Format"));
			auto* formatLayout = new QVBoxLayout(formatBox);
			auto* radios = new QHBoxLayout;
			_function = new QRadioButton(QStringLiteral("Function"));
			_file = new QRadioButton(QStringLiteral("File"));
			_function->setChecked(true);
			radios->addWidget(_function);
			radios->addWidget(_file);
			radios->addStretch();
			formatLayout->addLayout(radios);
			_format = new QPlainTextEdit;
			_format->setObjectName(QStringLiteral("format"));
			_format->setLineWrapMode(QPlainTextEdit::NoWrap);
			formatLayout->addWidget(_format);
			middle->addWidget(formatBox, 1);
			layout->addLayout(middle);

			auto* previewBox = new QGroupBox(QStringLiteral("Preview"));
			auto* previewLayout = new QVBoxLayout(previewBox);
			_preview = new QPlainTextEdit;
			_preview->setObjectName(QStringLiteral("preview"));
			_preview->setReadOnly(true);
			_preview->setLineWrapMode(QPlainTextEdit::NoWrap);
			QFont mono(QStringLiteral("monospace"));
			mono.setStyleHint(QFont::TypeWriter);
			_preview->setFont(mono);
			_format->setFont(mono);
			previewLayout->addWidget(_preview);
			layout->addWidget(previewBox, 1);

			auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
			layout->addWidget(buttons);
			connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
			connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);

			for (const Parser& p : _parsers)
				_lang->addItem(QString::fromStdString(p.language_name));
			const Parser* current = getCurrentParser();
			_index = current ? static_cast<int>(current - parsers.data()) : 0;
			_lang->setCurrentIndex(_index);
			load();

			connect(_lang, &QComboBox::currentIndexChanged, this, [this](int i) {
				store();
				_index = i;
				load();
			});
			connect(_function, &QRadioButton::toggled, this, [this] {
				storeFormat(!_function->isChecked());
				loadFormat();
			});
			for (QLineEdit* e : { _start, _line, _end, _prefix })
				connect(e, &QLineEdit::textEdited, this, [this] { updatePreview(); });
			connect(_align, &QCheckBox::toggled, this, [this] { updatePreview(); });
			connect(_format, &QPlainTextEdit::textChanged, this, [this] { updatePreview(); });
			connect(add, &QPushButton::clicked, this, [this] {
				bool ok = false;
				const QString name = QInputDialog::getText(this, QStringLiteral("DoxyIt"), QStringLiteral("UDL Name:"), QLineEdit::Normal, QString(), &ok).trimmed();
				if (!ok || name.isEmpty() || _lang->findText(name) >= 0)
					return;
				Parser p;
				p.lang = p.language_name = name.toStdString();
				p.external = true;
				p.ps = { "/**", " *  ", " */", "\\", default_internal_function_format, default_file_format, false };
				_parsers.push_back(p);
				_lang->addItem(name);
				_lang->setCurrentIndex(_lang->count() - 1);
			});
			resize(760, 560);
		}

		void apply()
		{
			store();
			parsers = _parsers;
			getCurrentParser(true);
			configSave();
		}

	private:
		QLineEdit* edit(const QString& name)
		{
			auto* e = new QLineEdit;
			e->setObjectName(name);
			return e;
		}
		static QString toEdit(std::string s) { return QString::fromStdString(stringReplace(s, "\r\n", "\n")); }
		static std::string fromEdit(const QString& s)
		{
			std::string t = s.toStdString();
			stringReplace(t, "\r\n", "\n");
			return stringReplace(t, "\n", "\r\n");
		}
		void load()
		{
			if (_index < 0 || _index >= static_cast<int>(_parsers.size()))
				return;
			_loading = true;
			const ParserSettings& ps = _parsers[_index].ps;
			_start->setText(QString::fromStdString(ps.doc_start));
			_line->setText(QString::fromStdString(ps.doc_line));
			_end->setText(QString::fromStdString(ps.doc_end));
			_prefix->setText(QString::fromStdString(ps.command_prefix));
			_align->setChecked(ps.align);
			_align->setEnabled(!_parsers[_index].external);
			loadFormat();
			_loading = false;
			updatePreview();
		}
		void loadFormat()
		{
			const bool was = _loading;
			_loading = true;
			const ParserSettings& ps = _parsers[_index].ps;
			_format->setPlainText(toEdit(_function->isChecked() ? ps.function_format : ps.file_format));
			_loading = was;
			updatePreview();
		}
		void storeFormat(bool function)
		{
			ParserSettings& ps = _parsers[_index].ps;
			(function ? ps.function_format : ps.file_format) = fromEdit(_format->toPlainText());
		}
		void store()
		{
			if (_index < 0 || _index >= static_cast<int>(_parsers.size()))
				return;
			ParserSettings& ps = _parsers[_index].ps;
			ps.doc_start = _start->text().toStdString();
			ps.doc_line = _line->text().toStdString();
			ps.doc_end = _end->text().toStdString();
			ps.command_prefix = _prefix->text().toStdString();
			ps.align = _align->isChecked();
			storeFormat(_function->isChecked());
		}
		void updatePreview()
		{
			if (_loading || _index < 0 || _index >= static_cast<int>(_parsers.size()))
				return;
			store();
			const Parser& p = _parsers[_index];
			std::string block;
			if (_function->isChecked())
			{
				block = FormatFunctionBlock(&p, &p.ps, p.example.c_str(), "example", "\n");
				if (!p.external)
					block += "\n" + p.example;
			}
			else
				block = FormatFileBlock(&p.ps, "example", "\n");
			_preview->setPlainText(QString::fromStdString(block));
		}

		std::vector<Parser> _parsers;
		int _index = 0;
		bool _loading = false;
		QComboBox* _lang;
		QLineEdit *_start, *_line, *_end, *_prefix;
		QCheckBox* _align;
		QRadioButton *_function, *_file;
		QPlainTextEdit *_format, *_preview;
	};

	void showSettings()
	{
		SettingsDialog d;
		if (d.exec() == QDialog::Accepted)
			d.apply();
	}

	void showAbout()
	{
		nplx::showAbout(NPLX_PORT_INFO, "Doxygen comments for functions and files.\nLicensed under GPLv2.");
	}

	// ---- notifications
	void doxyItNewLine()
	{
		const ParserSettings* ps = getCurrentParserSettings();
		if (!ps)
			return;
		const std::string eol = getEolStr();
		const Pos curLine = sci(SCI_LINEFROMPOSITION, static_cast<WPARAM>(sci(SCI_GETCURRENTPOS)));
		const std::string previousLine = GetLine(curLine - 1);
		const std::string nextLine = GetLine(curLine + 1);
		std::string indentation;
		size_t found;

		// not the line's indentation: doc_start or doc_line may start with blanks
		if ((found = previousLine.find(ps->doc_line)) != std::string::npos)
		{
			indentation = previousLine.substr(0, found);
			if (isWhiteSpace(indentation)) // doc_line has only blanks in front of it
			{
				sci(SCI_BEGINUNDOACTION);
				sci(SCI_DELLINELEFT); // the automatic indentation goes
				ReplaceSel(indentation);
				ReplaceSel(ps->doc_line);
				sci(SCI_ENDUNDOACTION);
				sci(SCI_CHOOSECARETX);
			}
		}
		// the first 3 characters of doc_start are enough; with doc_end, a block was closed (/** inline comments */)
		else if ((found = previousLine.find(ps->doc_start.substr(0, 3))) != std::string::npos && previousLine.find(ps->doc_end) == std::string::npos)
		{
			indentation = previousLine.substr(0, found);
			if (!isWhiteSpace(indentation))
				return;
			if (!GetFunctionToParse(true).empty())
			{
				// above a function: its whole block
				sci(SCI_DELLINELEFT);
				sci(SCI_CHARLEFT); // back over the new line
				sci(SCI_LINEDELETE);
				doxyItFunction();
			}
			else if (nextLine.find(ps->doc_line) != std::string::npos)
			{
				// extend the block
				sci(SCI_BEGINUNDOACTION);
				sci(SCI_DELLINELEFT);
				ReplaceSel(indentation);
				ReplaceSel(ps->doc_line);
				sci(SCI_ENDUNDOACTION);
				sci(SCI_CHOOSECARETX);
			}
			else
			{
				// the characters in common: add the rest
				size_t i = 0;
				while (i < ps->doc_start.length() && found + i < previousLine.size() && previousLine.at(found + i) == ps->doc_start.at(i))
					++i;
				// a blank block
				sci(SCI_BEGINUNDOACTION);
				sci(SCI_DELLINELEFT);
				sci(SCI_DELETEBACK); // the new line
				ReplaceSel(ps->doc_start.substr(i));
				ReplaceSel(eol);
				ReplaceSel(indentation);
				ReplaceSel(ps->doc_line);
				const Pos pos = sci(SCI_GETCURRENTPOS);
				sci(SCI_LINEEND); // past the text carried to the next line
				ReplaceSel(eol);
				ReplaceSel(indentation);
				ReplaceSel(ps->doc_end);
				sci(SCI_ENDUNDOACTION);
				sci(SCI_CHOOSECARETX);
				sci(SCI_GOTOPOS, static_cast<WPARAM>(pos));
			}
		}
	}

	// Tab: the next jump location; Esc: no more jump locations (the keyboard hook of the original)
	class KeyFilter : public QObject
	{
	protected:
		bool eventFilter(QObject* watched, QEvent* event) override
		{
			const QEvent::Type t = event->type();
			if (t != QEvent::KeyPress && t != QEvent::ShortcutOverride)
				return false;
			const void* w = watched;
			if ((w != host().data()._scintillaMainHandle && w != host().data()._scintillaSecondHandle) || watched != QApplication::focusWidget())
				return false;
			auto* ke = static_cast<QKeyEvent*>(event);
			if (ke->modifiers() & (Qt::ShiftModifier | Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier))
				return false;
			if (ke->key() == Qt::Key_Tab)
			{
				if (t == QEvent::ShortcutOverride)
					return false;
				return GoToNextJumpLocation(sci(SCI_GETCURRENTPOS));
			}
			if (ke->key() == Qt::Key_Escape && t == QEvent::KeyPress)
				ClearJumpLocations();
			return false;
		}
	};

	struct Init
	{
		Init()
		{
			static ShortcutKey sk = { true, true, true, 'D' };
			const struct
			{
				const char* name;
				PFUNCPLUGINCMD fn;
			} items[nbFunc] = { { "Comment Function", doxyItFunction }, { "Comment File", doxyItFile }, { "", nullptr }, { "Active commenting", activeCommenting },
				{ "", nullptr }, { "Settings...", showSettings }, { "About...", showAbout } };
			for (int i = 0; i < nbFunc; ++i)
			{
				nplx::setItemName(funcItem[i], items[i].name);
				funcItem[i]._pFunc = items[i].fn;
			}
			funcItem[CmdFunction]._pShKey = &sk;
		}
	} init;

	bool g_newline = false;

	void notify(SCNotification* n)
	{
		switch (n->nmhdr.code)
		{
			case SCN_UPDATEUI:
				if (g_newline)
				{
					// NPLX: once NotePadLX's own new line handling (its indentation) is through
					g_newline = false;
					QTimer::singleShot(0, qApp, doxyItNewLine);
				}
				break;
			case SCN_CHARADDED:
				// all line endings can start the commenting
				if ((n->ch == '\r' || n->ch == '\n') && do_active_commenting)
					g_newline = true;
				break;
			case NPPN_READY:
			{
				InitializeParsers();
				configLoad();
				host().setMenuCheck(funcItem[CmdActive], do_active_commenting);
				getCurrentParser(true);
				int ind = -1;
				if (host().npp(NPPM_ALLOCATEINDICATOR, 1, reinterpret_cast<LPARAM>(&ind)) && ind >= 0)
					JUMPLOCATION_INDICATOR = ind;
				for (NppHandle v : { host().data()._scintillaMainHandle, host().data()._scintillaSecondHandle })
				{
					host().sciOn(v, SCI_INDICSETSTYLE, static_cast<WPARAM>(JUMPLOCATION_INDICATOR), INDIC_DOTBOX);
					host().sciOn(v, SCI_INDICSETALPHA, static_cast<WPARAM>(JUMPLOCATION_INDICATOR), 30);
					host().sciOn(v, SCI_INDICSETOUTLINEALPHA, static_cast<WPARAM>(JUMPLOCATION_INDICATOR), 180);
				}
				static KeyFilter* filter = new KeyFilter;
				qApp->installEventFilter(filter);
				break;
			}
			case NPPN_SHUTDOWN: configSave(); break;
			case NPPN_BUFFERACTIVATED:
			case NPPN_LANGCHANGED: getCurrentParser(true); break;
			default: break;
		}
	}

	LRESULT message(UINT, WPARAM, LPARAM) { return TRUE; }
}

// for the tests: the indicator of the jump locations
NPLX_PLUGIN_EXPORT int nplxDoxyItIndicator() { return JUMPLOCATION_INDICATOR; }

NPLX_PLUGIN_ENTRY_POINTS(NPP_PLUGIN_NAME, funcItem, nbFunc, notify, message)
