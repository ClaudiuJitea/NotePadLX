// NppPluginOpenHost (https://github.com/jejemorg/NppPluginOpenHost), ported to NotePadLX. Apache License 2.0.
// NPLX: opens the system hosts file: /etc/hosts on Linux (C:\Windows\System32\drivers\etc\hosts upstream).

#include "NplxPluginKit.h"

namespace
{
	FuncItem funcItem[1];

	void ouvrir()
	{
		nplx::host().npp(NPPM_DOOPEN_UTF8, 0, reinterpret_cast<LPARAM>("/etc/hosts"));
	}

	struct Init
	{
		Init()
		{
			nplx::setItemName(funcItem[0], "Open");
			funcItem[0]._pFunc = ouvrir;
		}
	} init;

	void notify(SCNotification*) {}
	LRESULT message(UINT, WPARAM, LPARAM) { return TRUE; }
}

NPLX_PLUGIN_ENTRY_POINTS("NppPluginOpenHost", funcItem, 1, notify, message)
