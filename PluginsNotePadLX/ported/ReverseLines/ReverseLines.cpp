/*
 * This file is part of qkNppReverseLines plugin for Notepad++
 * Copyright (C)2019 Query Kuma <querykuma@gmail.com>
 * Copyright (C)2014 Themistokle Benetatos <info@mrt-prodz.com>
 * Copyright (C)2003 Don HO <donho@altern.org>
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 */
// NPLX: ported to NotePadLX (Linux): upstream's reverseLines, the buffers are std::string.

#include <algorithm>
#include <cstring>
#include <string>

#include "NplxPluginKit.h"

namespace
{
	FuncItem funcItem[3];

	LRESULT sendScintilla(UINT msg, WPARAM w = 0, LPARAM l = 0) { return nplx::host().sci(msg, w, l); }

	void reverseLines(size_t bufLength, const char* selectedText, char* reversedText, size_t eol_mode)
	{
		size_t cpy_len = 0;
		const char eol = (eol_mode == SC_EOL_CR) ? '\r' : '\n';
		for (size_t i = 0; i <= bufLength - 1; i++)
		{
			size_t j = bufLength - 1 - i;
			size_t i_move = i;
			const char c = selectedText[i];
			if (c == eol)
			{
				i_move -= cpy_len;
				if (eol_mode == SC_EOL_CRLF)
				{
					reversedText[j++] = '\r';
					cpy_len -= 1;
				}
				reversedText[j++] = eol;
				std::memcpy(reversedText + j, selectedText + i_move, cpy_len);
				cpy_len = 0;
			}
			else
				cpy_len++;
		}
		if (cpy_len != 0)
			std::memcpy(reversedText, selectedText + bufLength - cpy_len, cpy_len);
	}

	void reverseSelection()
	{
		const size_t eol_mode = static_cast<size_t>(sendScintilla(SCI_GETEOLMODE));
		const std::string selectedText = nplx::host().selectedText();
		const size_t bufLength = selectedText.size();
		if (bufLength < 1)
			return;
		std::string reversedText(bufLength, '\0');
		reverseLines(bufLength, selectedText.data(), reversedText.data(), eol_mode);

		size_t selStart = static_cast<size_t>(sendScintilla(SCI_GETSELECTIONSTART));
		size_t selEnd = static_cast<size_t>(sendScintilla(SCI_GETSELECTIONEND));
		if (selEnd < selStart)
			std::swap(selStart, selEnd);
		sendScintilla(SCI_SETTARGETSTART, selStart);
		sendScintilla(SCI_SETTARGETEND, selEnd);
		sendScintilla(SCI_REPLACETARGET, bufLength, reinterpret_cast<LPARAM>(reversedText.c_str()));
		sendScintilla(SCI_SETSEL, selStart, static_cast<LPARAM>(selStart + bufLength));
	}

	void reverseDocument()
	{
		const size_t curPos = static_cast<size_t>(sendScintilla(SCI_GETCURRENTPOS));
		const size_t text_length = static_cast<size_t>(sendScintilla(SCI_GETTEXTLENGTH));
		sendScintilla(SCI_SELECTALL);
		reverseSelection();
		sendScintilla(SCI_SETSEL, static_cast<WPARAM>(-1), static_cast<LPARAM>(text_length - curPos));
	}

	void aboutDlg()
	{
		nplx::showAbout(NPLX_PORT_INFO, "Reverses the order of the selected lines.");
	}

	struct Init
	{
		Init()
		{
			nplx::setItemName(funcItem[0], "Selection");
			funcItem[0]._pFunc = reverseSelection;
			nplx::setItemName(funcItem[1], "Document");
			funcItem[1]._pFunc = reverseDocument;
			nplx::setItemName(funcItem[2], "About");
			funcItem[2]._pFunc = aboutDlg;
		}
	} init;

	void notify(SCNotification*) {}
	LRESULT message(UINT, WPARAM, LPARAM) { return TRUE; }
}

NPLX_PLUGIN_ENTRY_POINTS("Reverse Lines", funcItem, 3, notify, message)
