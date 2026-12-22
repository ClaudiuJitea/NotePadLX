// NotePadLX rewrite of BracketsCheck 1.2.2 by niccord (C#, The Unlicense).
//
// Checks that the brackets of the document, or of the selection, are balanced: (), [], {}, <>, each kind can be left
// out. An opening bracket that never closes, or is closed by another kind, is reported where it opens; a closing
// bracket without its opening one where it closes.
//
// NPLX: a rewrite in C++ of upstream's Main.cs; besides upstream's message, the unbalanced bracket is selected.

#include <string>
#include <vector>

#include "NplxPluginKit.h"

using nplx::host;

namespace
{
const char* const kSection = "WhichBracketTypeMustBeChecked";

enum Menu { MI_ALL, MI_SELECTED, MI_SEP, MI_ROUND, MI_SQUARE, MI_CURLY, MI_ANGLE, MI_COUNT };
FuncItem g_menu[MI_COUNT];
bool g_check[4] = { true, true, true, true }; // round, square, curly, angle
const char* const kKeys[4] = { "checkRound", "checkSquare", "checkCurly", "checkAngle" };
const char kOpen[] = "([{<";
const char kClose[] = ")]}>";

nplx::Settings& settings()
{
	static nplx::Settings s("BracketsCheck");
	return s;
}

struct Bracket
{
	char c;
	int row, column;
	Sci_Position pos;
};

// upstream displayError; the bracket selected
void reportError(const Bracket& b)
{
	host().sci(SCI_SETSEL, static_cast<WPARAM>(b.pos), b.pos + 1);
	host().sci(SCI_SCROLLCARET);
	nplx::messageBox("Brackets unbalanced",
		"Brackets unbalanced at row " + std::to_string(b.row) + " and character " + std::to_string(b.column));
}

// upstream checkBrackets: row and column of the first character given (a tab counts 4 columns, as upstream)
bool checkBrackets(const std::string& text, Sci_Position offset, int row, int column)
{
	std::vector<Bracket> stack;
	for (size_t i = 0; i < text.size(); ++i)
	{
		const char c = text[i];
		const Bracket here{ c, row, column, offset + static_cast<Sci_Position>(i) };
		// the columns count characters: the continuation bytes of UTF-8 none
		if ((static_cast<unsigned char>(c) & 0xC0) != 0x80)
			column += c == '\t' ? 4 : 1;
		if (c == '\n')
		{
			++row;
			column = 1;
			continue;
		}
		for (int k = 0; k < 4; ++k)
		{
			if (!g_check[k])
				continue;
			if (c == kOpen[k])
				stack.push_back(here);
			else if (c == kClose[k])
			{
				if (stack.empty())
				{
					reportError(here);
					return false;
				}
				const Bracket opened = stack.back();
				stack.pop_back();
				if (opened.c != kOpen[k])
				{
					reportError(opened);
					return false;
				}
			}
		}
	}
	if (!stack.empty())
	{
		reportError(stack.back());
		return false;
	}
	return true;
}

void checkAll()
{
	const Sci_Position length = host().sci(SCI_GETLENGTH);
	if (checkBrackets(host().textRange(0, length), 0, 1, 1))
		nplx::messageBox("Brackets balanced!", "All brackets in your file are balanced");
}

void checkSelected()
{
	const Sci_Position start = host().sci(SCI_GETSELECTIONSTART);
	const Sci_Position end = host().sci(SCI_GETSELECTIONEND);
	const Sci_Position line = host().sci(SCI_LINEFROMPOSITION, static_cast<WPARAM>(start));
	const Sci_Position lineStart = host().sci(SCI_POSITIONFROMLINE, static_cast<WPARAM>(line));
	int column = 1;
	const std::string before = host().textRange(lineStart, start);
	for (const char c : before)
		if ((static_cast<unsigned char>(c) & 0xC0) != 0x80)
			column += c == '\t' ? 4 : 1;
	if (checkBrackets(host().textRange(start, end), start, static_cast<int>(line) + 1, column))
		nplx::messageBox("Brackets balanced!", "Selected text in your file have brackets balanced");
}

void toggle(int k)
{
	g_check[k] = !g_check[k];
	host().setMenuCheck(g_menu[MI_ROUND + k], g_check[k]);
	settings().setBool(kSection, kKeys[k], g_check[k]);
	settings().save();
}

FuncItem* menuItems()
{
	static bool done = false;
	if (!done)
	{
		done = true;
		for (int k = 0; k < 4; ++k)
			g_check[k] = settings().getBool(kSection, kKeys[k], true);
		nplx::setItemName(g_menu[MI_ALL], "Check Brackets: All text");
		g_menu[MI_ALL]._pFunc = checkAll;
		nplx::setItemName(g_menu[MI_SELECTED], "Check Brackets: Selected text");
		g_menu[MI_SELECTED]._pFunc = checkSelected;
		const char* names[4] = { "Check round brackets", "Check square brackets", "Check curly brackets", "Check angle brackets" };
		static const PFUNCPLUGINCMD toggles[4] = { [] { toggle(0); }, [] { toggle(1); }, [] { toggle(2); }, [] { toggle(3); } };
		for (int k = 0; k < 4; ++k)
		{
			nplx::setItemName(g_menu[MI_ROUND + k], names[k]);
			g_menu[MI_ROUND + k]._pFunc = toggles[k];
			g_menu[MI_ROUND + k]._init2Check = g_check[k];
		}
	}
	return g_menu;
}

void onNotify(SCNotification*) {}
LRESULT onMessage(UINT, WPARAM, LPARAM) { return TRUE; }
} // namespace

NPLX_PLUGIN_ENTRY_POINTS("BracketsCheck", menuItems(), MI_COUNT, onNotify, onMessage)
