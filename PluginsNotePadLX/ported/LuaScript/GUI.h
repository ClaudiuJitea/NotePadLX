// SciTE - Scintilla based Text Editor
/** @file GUI.h
 ** Interface to platform GUI facilities.
 **/
// Copyright 1998-2010 by Neil Hodgson <neilh@scintilla.org>
// The License.txt file describes the conditions under which this software may be distributed.
//
// NPLX: the LuaScript port's GUI.h. Upstream's (SciTE/GUI.h with GUIWin.cpp) wrapped Win32 windows; here only what
// LuaScript uses is kept: ScintillaWindow sends through the NotePadLX host (any Scintilla view, the editors' or the
// console's), and the UTF-8 / UTF-16 conversions, for the Notepad++ messages that still take wchar_t strings.

#ifndef GUI_H
#define GUI_H

#include <string>

#include "NplxPluginKit.h"
#include "Scintilla.h"

#define ELEMENTS(a) (sizeof(a) / sizeof(a[0]))

typedef std::wstring tstring;

namespace GUI {

typedef wchar_t gui_char;
typedef std::wstring gui_string;
#define GUI_TEXT(q) L##q

gui_string StringFromUTF8(const char *s);
gui_string StringFromUTF8(const std::string &s);
std::string UTF8FromString(const gui_string &s);

typedef void *WindowID;

class Window {
protected:
	WindowID wid;
public:
	Window() : wid(0) {
	}
	WindowID GetID() const {
		return wid;
	}
	void SetID(WindowID wid_) {
		wid = wid_;
	}
	bool Created() const {
		return wid != 0;
	}
};

struct ScintillaFailure {
	sptr_t status;
	explicit ScintillaFailure(sptr_t status_) : status(status_) {
	}
};

class ScintillaWindow : public Window {
	ScintillaWindow(const ScintillaWindow &source) = delete;
	ScintillaWindow &operator=(const ScintillaWindow &) = delete;
public:
	sptr_t status;
	ScintillaWindow() : status() {
	}
	bool CanCall() const {
		return wid != nullptr;
	}
	intptr_t Call(unsigned int msg, uptr_t wParam=0, sptr_t lParam=0) {
		switch (msg) {
		case SCI_CREATEDOCUMENT:
		case SCI_CREATELOADER:
		case SCI_PRIVATELEXERCALL:
		case SCI_GETDIRECTFUNCTION:
		case SCI_GETDIRECTPOINTER:
		case SCI_GETDOCPOINTER:
		case SCI_GETCHARACTERPOINTER:
			throw ScintillaFailure(SC_STATUS_FAILURE);
		}
		return CallReturnPointer(msg, wParam, lParam);
	}
	sptr_t CallReturnPointer(unsigned int msg, uptr_t wParam=0, sptr_t lParam=0) {
		if (!wid)
			throw ScintillaFailure(SC_STATUS_FAILURE);
		const sptr_t retVal = nplx::host().sciOn(wid, msg, wParam, lParam);
		status = nplx::host().sciOn(wid, SCI_GETSTATUS, 0, 0);
		if (status > 0 && status < SC_STATUS_WARN_START)
			throw ScintillaFailure(status);
		return retVal;
	}
	intptr_t CallPointer(unsigned int msg, uptr_t wParam, void *s) {
		return Call(msg, wParam, reinterpret_cast<sptr_t>(s));
	}
	intptr_t CallString(unsigned int msg, uptr_t wParam, const char *s) {
		return Call(msg, wParam, reinterpret_cast<sptr_t>(s));
	}
	sptr_t Send(unsigned int msg, uptr_t wParam=0, sptr_t lParam=0) {
		return wid ? nplx::host().sciOn(wid, msg, wParam, lParam) : 0;
	}
	sptr_t SendPointer(unsigned int msg, uptr_t wParam=0, void *lParam=0) {
		return Send(msg, wParam, reinterpret_cast<sptr_t>(lParam));
	}
};

bool IsDBCSLeadByte(int codePage, char ch);

}

#endif
