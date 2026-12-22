// Python Indent for NotePadLX (Linux): an independent implementation of the Notepad++ plugin "Python Indent" by Derek
// Brown (https://sourceforge.net/projects/kered13-notepad-plugins/), whose source has no license. No upstream code is
// used.
//
// Copyright (C) 2026 the NotePadLX authors. GNU General Public License version 3 or later (LICENSE).
//
// As the original: with "Enable" checked (off at first; PythonIndent.ini [Settings] Enable), a new line in a Python
// document gets one more indentation level after a clause header (if, elif, else, for, async for, while, try, except,
// finally, with, async with, def, async def, class, match, case), and otherwise the previous line's indentation
// exactly (its tabs and spaces), after the editor's own auto-indentation.

#include <QTimer>

#include <string>

#include "NplxPluginKit.h"

namespace
{
	FuncItem funcItem[1];
	bool enable_ = false;
	bool fireEnter = false;

	nplx::Settings& ini()
	{
		static nplx::Settings s("PythonIndent.ini");
		return s;
	}

	bool isVarName(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_'; }

	std::string lineText(Sci_Position line)
	{
		const nplx::Host& h = nplx::host();
		return h.textRange(h.sci(SCI_POSITIONFROMLINE, static_cast<WPARAM>(line)), h.sci(SCI_GETLINEENDPOSITION, static_cast<WPARAM>(line)));
	}

	// a line's leading whitespace and the rest
	std::string indentOf(const std::string& s) { return s.substr(0, s.find_first_not_of(" \t") == std::string::npos ? s.size() : s.find_first_not_of(" \t")); }

	bool isClauseHeader(const std::string& line)
	{
		static const char* headers[] = { "if", "elif", "else", "for", "async for", "while", "try", "except", "finally",
			"with", "async with", "def", "async def", "class", "match", "case" };
		const std::string code = line.substr(indentOf(line).size());
		for (const char* header : headers)
		{
			const std::string hd(header);
			if (code.compare(0, hd.size(), hd) == 0 && (code.size() == hd.size() || !isVarName(code[hd.size()])))
				return true;
		}
		return false;
	}

	void pythonAutoIndent()
	{
		const nplx::Host& h = nplx::host();
		int lang = L_TEXT;
		h.npp(NPPM_GETCURRENTLANGTYPE, 0, reinterpret_cast<LPARAM>(&lang));
		if (!enable_ || lang != L_PYTHON)
			return;
		const Sci_Position line = h.sci(SCI_LINEFROMPOSITION, static_cast<WPARAM>(h.sci(SCI_GETCURRENTPOS)));
		if (line < 1)
			return;
		const std::string previous = lineText(line - 1);
		h.sci(SCI_BEGINUNDOACTION);
		if (isClauseHeader(previous))
		{
			const Sci_Position indent = h.sci(SCI_GETLINEINDENTATION, static_cast<WPARAM>(line - 1)) + h.sci(SCI_GETTABWIDTH);
			h.sci(SCI_SETLINEINDENTATION, static_cast<WPARAM>(line), indent);
			h.sci(SCI_GOTOPOS, static_cast<WPARAM>(h.sci(SCI_GETLINEINDENTPOSITION, static_cast<WPARAM>(line))));
			h.sci(SCI_CHOOSECARETX);
		}
		else
		{
			// the previous indentation exactly, changed only when different (as the original, for other plugins' sake)
			const std::string want = indentOf(previous);
			const Sci_Position start = h.sci(SCI_POSITIONFROMLINE, static_cast<WPARAM>(line));
			const Sci_Position indentEnd = h.sci(SCI_GETLINEINDENTPOSITION, static_cast<WPARAM>(line));
			if (h.textRange(start, indentEnd) != want)
			{
				h.sci(SCI_SETTARGETRANGE, static_cast<WPARAM>(start), indentEnd);
				h.sci(SCI_REPLACETARGET, want.size(), reinterpret_cast<LPARAM>(want.c_str()));
				h.sci(SCI_GOTOPOS, static_cast<WPARAM>(start + static_cast<Sci_Position>(want.size())));
				h.sci(SCI_CHOOSECARETX);
			}
		}
		h.sci(SCI_ENDUNDOACTION);
	}

	void toggleEnable()
	{
		enable_ = !enable_;
		nplx::host().setMenuCheck(funcItem[0], enable_);
		ini().setInt("Settings", "Enable", enable_ ? 1 : 0);
		ini().save();
	}

	struct Init
	{
		Init()
		{
			nplx::setItemName(funcItem[0], "Enable");
			funcItem[0]._pFunc = toggleEnable;
		}
	} init;

	void notify(SCNotification* n)
	{
		switch (n->nmhdr.code)
		{
			case SCN_CHARADDED:
				// the original waits for the next SCN_UPDATEUI, to come after the editor's own indentation; that may
				// come before the plugins see SCN_CHARADDED here, so the line is indented once the event is handled
				if (n->ch == '\n' && !fireEnter)
				{
					fireEnter = true;
					QTimer::singleShot(0, [] {
						fireEnter = false;
						pythonAutoIndent();
					});
				}
				break;
			case NPPN_READY:
				ini().load();
				enable_ = ini().getInt("Settings", "Enable", 0) != 0;
				nplx::host().setMenuCheck(funcItem[0], enable_);
				break;
			default:
				break;
		}
	}

	LRESULT message(UINT, WPARAM, LPARAM) { return TRUE; }
}

NPLX_PLUGIN_ENTRY_POINTS("Python Indent", funcItem, 1, notify, message)
