// NPLX: the Win32 names the upstream TidyText sources (NonPrintingChars.cpp) use, for NotePadLX. SendMessage goes to
// NotePadLX or to a Scintilla view through the plugin interface; MessageBox is a Qt message box.
#pragma once

#include <cwchar>

#include "PluginInterface.h"

typedef NppHandle HWND;
typedef wchar_t TCHAR;
#ifndef TEXT
#define TEXT(s) L##s
#endif

LRESULT SendMessage(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
int MessageBox(HWND parent, const wchar_t* text, const wchar_t* caption, unsigned int type);
void tidySetStatus(const wchar_t* text);

template <size_t N, typename... Args>
int wsprintf(wchar_t (&buf)[N], const wchar_t* format, Args... args)
{
	return std::swprintf(buf, N, format, args...);
}
