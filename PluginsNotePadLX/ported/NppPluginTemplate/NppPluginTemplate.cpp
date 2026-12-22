// Notepad++ Plugin Template (https://github.com/npp-plugins/plugintemplate), ported to NotePadLX (Linux).
// Copyright (C)2022 Don HO <don.h@free.fr>. GPL v2 or later (see LICENSE).
// NPLX: the two demo commands of the template, through the UTF-8 plugin interface (ported/common/NplxPluginKit.h).

#include "NplxPluginKit.h"

namespace
{
	FuncItem funcItem[2];

	void hello()
	{
		// Open a new document
		nplx::host().npp(NPPM_MENUCOMMAND, 0, IDM_FILE_NEW);
		// Say hello now
		nplx::host().sci(SCI_SETTEXT, 0, reinterpret_cast<LPARAM>("Hello, Notepad++!"));
	}

	void helloDlg()
	{
		nplx::messageBox("Notepad++ Plugin Template", "Hello, Notepad++!");
	}

	struct Init
	{
		Init()
		{
			nplx::setItemName(funcItem[0], "Hello Notepad++");
			funcItem[0]._pFunc = hello;
			nplx::setItemName(funcItem[1], "Hello (with dialog)");
			funcItem[1]._pFunc = helloDlg;
		}
	} init;

	void notify(SCNotification*) {}
	LRESULT message(UINT, WPARAM, LPARAM) { return TRUE; }
}

NPLX_PLUGIN_ENTRY_POINTS("Notepad++ Plugin Template", funcItem, 2, notify, message)
