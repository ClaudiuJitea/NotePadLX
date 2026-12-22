// NPLX: the few Win32 names the Markdown Features core and controllers use, for the NotePadLX port. MIT.
//
// A handle is a NotePadLX object (the main window or a Scintilla view), and ::SendMessage sends through the host to it
// (nmf_win.cpp). The host's message headers are not included here: upstream's NppApi.h defines the message numbers it
// uses itself (they match NotePadLX's).

#pragma once

#include <cstddef>
#include <cstdint>
#include <wchar.h>

#include "win32compat.h"

using HWND = void*;
using HANDLE = void*;
using HICON = void*;
using HBITMAP = void*;

struct NMHDR
{
	void* hwndFrom;
	uintptr_t idFrom;
	unsigned int code;
};

LRESULT SendMessage(HWND window, UINT message, WPARAM wParam, LPARAM lParam);

inline size_t wcsnlen_s(const wchar_t* s, size_t max) { return s ? ::wcsnlen(s, max) : 0; }
