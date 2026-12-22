// SelectToClipboard (https://github.com/KubaDee/SelectToClipboard), by Jakub Dvorak, ported to NotePadLX (Linux).
//
// This program is free software; you can redistribute it and/or modify it under the terms of the GNU General Public
// License as published by the Free Software Foundation; either version 2 of the License, or (at your option) any later
// version.
//
// NPLX: upstream gathers the selected lines itself and puts them on the Win32 clipboard (CF_UNICODETEXT, plus
// MSDEVColumnSelect for a rectangle). SCI_COPYRANGE / SCI_COPY do exactly that on NotePadLX (Scintilla's Qt clipboard
// marks a rectangular copy too). The copy waits until the selection stops changing (a drag selects many times).

#include <QApplication>
#include <QTimer>

#include "NplxPluginKit.h"

namespace
{
	FuncItem funcItem[2];
	bool bCopySelected = false;
	const char sectionSelect[] = "SelectToClipboard";
	const char keyCopySelected[] = "CopySelected";

	struct SelPos
	{
		Sci_Position selBeg = 0;
		Sci_Position selEnd = 0;
		UINT_PTR currentTabId = 0;
	} selPos;

	nplx::Settings& settings()
	{
		static nplx::Settings s("SelectToClipboard");
		return s;
	}

	void CopyRoutine()
	{
		const nplx::Host& h = nplx::host();
		if (h.sci(SCI_GETSELECTIONEMPTY))
			return;
		h.sci(SCI_COPY); // all selections, rectangular ones included
	}

	QTimer* copyTimer()
	{
		static QTimer* t = nullptr;
		if (!t)
		{
			t = new QTimer(qApp);
			t->setSingleShot(true);
			t->setInterval(120);
			QObject::connect(t, &QTimer::timeout, t, []() {
				if (bCopySelected && !(QApplication::mouseButtons() & Qt::LeftButton))
					CopyRoutine();
				else if (bCopySelected)
					copyTimer()->start(); // still dragging
			});
		}
		return t;
	}

	void doCopySelection()
	{
		const nplx::Host& h = nplx::host();
		const Sci_Position p1 = h.sci(SCI_GETSELECTIONSTART);
		const Sci_Position p2 = h.sci(SCI_GETSELECTIONEND);
		const UINT_PTR tab = static_cast<UINT_PTR>(h.npp(NPPM_GETCURRENTBUFFERID));
		if (selPos.currentTabId != tab) // 1.0.1: not copying to the clipboard when switching between tabs
		{
			selPos.selBeg = p1;
			selPos.selEnd = p2;
		}
		if (bCopySelected && (selPos.selBeg != p1 || selPos.selEnd != p2) && p2 > p1)
			copyTimer()->start();
		selPos.selBeg = p1;
		selPos.selEnd = p2;
		selPos.currentTabId = tab;
	}

	void doUpdateCopySelected()
	{
		bCopySelected = !bCopySelected;
		nplx::host().setMenuCheck(funcItem[0], bCopySelected);
		settings().set(sectionSelect, keyCopySelected, bCopySelected ? "1" : "0");
		settings().save();
	}

	void doAboutDlg()
	{
		nplx::showAbout(NPLX_PORT_INFO, "License: GPL");
	}

	struct Init
	{
		Init()
		{
			nplx::setItemName(funcItem[0], "Auto copy selection to clipboard");
			funcItem[0]._pFunc = doUpdateCopySelected;
			nplx::setItemName(funcItem[1], "About");
			funcItem[1]._pFunc = doAboutDlg;
		}
	} init;

	void notify(SCNotification* n)
	{
		switch (n->nmhdr.code)
		{
			case NPPN_READY:
				bCopySelected = settings().getInt(sectionSelect, keyCopySelected, 0) != 0;
				nplx::host().setMenuCheck(funcItem[0], bCopySelected);
				// the selection at start is not copied
				selPos.selBeg = nplx::host().sci(SCI_GETSELECTIONSTART);
				selPos.selEnd = nplx::host().sci(SCI_GETSELECTIONEND);
				selPos.currentTabId = static_cast<UINT_PTR>(nplx::host().npp(NPPM_GETCURRENTBUFFERID));
				break;
			case SCN_UPDATEUI:
				// NPLX: the selection is followed while the copy is off too, so the first selection after turning it on
				// is copied even in another tab (upstream compares with the last selection seen while it was on)
				if ((n->updated & SC_UPDATE_SELECTION) && n->nmhdr.hwndFrom == nplx::host().currentView())
					doCopySelection();
				break;
			default:
				break;
		}
	}
	LRESULT message(UINT, WPARAM, LPARAM) { return TRUE; }
}

NPLX_PLUGIN_ENTRY_POINTS("SelectToClipboard", funcItem, 2, notify, message)
