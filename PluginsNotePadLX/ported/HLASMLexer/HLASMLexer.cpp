// HLASM Lexer (https://github.com/Zaneham/hlasm-npp), ported to NotePadLX (Linux). Apache License 2.0.
// NPLX: the plugin glue of upstream src/hlasm_ilexer.cpp on the NotePadLX plugin kit. The lexer (upstream/) is
// loaded by NotePadLX through its Lexilla exports, its styles from HLASMLexer.xml (installed next to the .so;
// NotePadLX copies it to the plugins config folder), so the XML writer of upstream is not needed.

#include <cstring>
#include <strings.h>

#include "NplxPluginKit.h"
#include "hlasm_core.h"

namespace
{
	FuncItem g_funcItems[1];

	bool CurrentIsHLASM(NppHandle sci)
	{
		char name[32] = { 0 };
		nplx::host().sciOn(sci, SCI_GETLEXERLANGUAGE, 0, reinterpret_cast<LPARAM>(name));
		return strcasecmp(name, "HLASM") == 0;
	}

	// The card-boundary rulers the old plugin drew, shown only on HLASM buffers (cleared on everything else).
	void ApplyEdges(NppHandle sci, bool on)
	{
		const nplx::Host& h = nplx::host();
		h.sciOn(sci, SCI_MULTIEDGECLEARALL);
		if (on)
		{
			h.sciOn(sci, SCI_SETEDGEMODE, EDGE_MULTILINE);
			h.sciOn(sci, SCI_MULTIEDGEADDLINE, 71, 0xFF9050);
			h.sciOn(sci, SCI_MULTIEDGEADDLINE, 72, 0xFF9050);
			h.sciOn(sci, SCI_MULTIEDGEADDLINE, 80, 0x8080FF);
		}
	}

	void cmdAbout()
	{
		nplx::showAbout(NPLX_PORT_INFO, "HLASM Lexer is loaded.\nChoose Language > HLASM to highlight a file.");
	}

	struct Init
	{
		Init()
		{
			nplx::setItemName(g_funcItems[0], "About HLASM Lexer");
			g_funcItems[0]._pFunc = cmdAbout;
		}
	} init;

	bool edgesOn = false;

	void notify(SCNotification* n)
	{
		const unsigned code = n->nmhdr.code;
		if (code == NPPN_BUFFERACTIVATED || code == NPPN_FILEOPENED || code == NPPN_LANGCHANGED)
		{
			// the styles come from HLASMLexer.xml (upstream also set them in code for a missing XML; NotePadLX
			// always has it); only the rulers are drawn here
			nplx::post([]() {
				NppHandle sci = nplx::host().currentView();
				if (!sci)
					return;
				const bool hlasm = CurrentIsHLASM(sci);
				if (hlasm || edgesOn) // do not touch the edges of other documents unless we set them
					ApplyEdges(sci, hlasm);
				edgesOn = hlasm;
			});
		}
	}
	LRESULT message(UINT, WPARAM, LPARAM) { return TRUE; }
}

NPLX_PLUGIN_ENTRY_POINTS("HLASM Lexer", g_funcItems, 1, notify, message)
