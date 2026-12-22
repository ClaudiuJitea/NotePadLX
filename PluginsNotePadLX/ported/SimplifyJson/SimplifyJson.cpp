// Simplify Json (https://github.com/analystvipul/SimplifyJson), by Vipul Patil, ported to NotePadLX (Linux).
// GNU General Public License version 2 (LICENSE).
//
// NPLX: upstream PluginDefinition.cpp on the NotePadLX plugin kit; the JSON engine (upstream/JsonUtils.*) is unchanged.

#include <string>

#include "JsonUtils.h"
#include "NplxPluginKit.h"

namespace
{
	constexpr int nbFunc = 4;
	FuncItem funcItem[nbFunc];
	// Ctrl+Alt+J / Ctrl+Alt+U / Ctrl+Alt+B / Ctrl+Alt+M as convenient defaults.
	ShortcutKey skEscape = { true, true, false, 'J' };
	ShortcutKey skUnesc = { true, true, false, 'U' };
	ShortcutKey skBeautify = { true, true, false, 'B' };
	ShortcutKey skMinify = { true, true, false, 'M' };

	bool editorHasSelection()
	{
		return nplx::host().sci(SCI_GETSELECTIONEND) > nplx::host().sci(SCI_GETSELECTIONSTART);
	}

	// Replaces either the current selection or, if nothing is selected, the whole document - grouped as a single
	// undo action either way.
	void replaceEditorText(bool wasSelection, const std::string& newText)
	{
		const nplx::Host& h = nplx::host();
		h.sci(SCI_BEGINUNDOACTION);
		if (wasSelection)
			h.sci(SCI_REPLACESEL, 0, reinterpret_cast<LPARAM>(newText.c_str()));
		else
			h.sci(SCI_SETTEXT, 0, reinterpret_cast<LPARAM>(newText.c_str()));
		h.sci(SCI_ENDUNDOACTION);
	}

	void showError(const char* title, const std::string& message) { nplx::messageBox(title, message, true); }

	std::string input(bool sel) { return sel ? nplx::host().selectedText() : nplx::host().text(); }

	void escapeJsonStringCmd()
	{
		const bool sel = editorHasSelection();
		replaceEditorText(sel, jsonutils::escapeToJsonStringLiteral(input(sel)));
	}

	void unescapeJsonStringCmd()
	{
		const bool sel = editorHasSelection();
		std::string output, error;
		if (!jsonutils::unescapeJsonStringLiteral(input(sel), output, error))
		{
			showError("Unescape JSON String", "Could not unescape text:\n" + error);
			return;
		}
		replaceEditorText(sel, output);
	}

	void beautifyJsonCmd()
	{
		const bool sel = editorHasSelection();
		std::string output;
		jsonutils::ParseError err;
		if (!jsonutils::beautify(input(sel), 2, output, err))
		{
			showError("Beautify JSON", "Invalid JSON at byte offset " + std::to_string(err.pos) + ":\n" + err.message);
			return;
		}
		replaceEditorText(sel, output);
	}

	void minifyJsonCmd()
	{
		const bool sel = editorHasSelection();
		std::string output;
		jsonutils::ParseError err;
		if (!jsonutils::minify(input(sel), output, err))
		{
			showError("Minify JSON", "Invalid JSON at byte offset " + std::to_string(err.pos) + ":\n" + err.message);
			return;
		}
		replaceEditorText(sel, output);
	}

	void setCommand(int index, const char* name, PFUNCPLUGINCMD fn, ShortcutKey* sk)
	{
		nplx::setItemName(funcItem[index], name);
		funcItem[index]._pFunc = fn;
		funcItem[index]._pShKey = sk;
	}

	struct Init
	{
		Init()
		{
			setCommand(0, "Escape JSON String", escapeJsonStringCmd, &skEscape);
			setCommand(1, "Unescape JSON String", unescapeJsonStringCmd, &skUnesc);
			setCommand(2, "Beautify JSON", beautifyJsonCmd, &skBeautify);
			setCommand(3, "Minify JSON", minifyJsonCmd, &skMinify);
		}
	} init;

	void notify(SCNotification*) {}
	LRESULT message(UINT, WPARAM, LPARAM) { return TRUE; }
}
NPLX_PLUGIN_ENTRY_POINTS("Simplify JSON", funcItem, nbFunc, notify, message)
