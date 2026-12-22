// NPLX: the Win32 names the upstream parser (Highlighter.cpp) uses, for NotePadLX: a Scintilla handle, and
// ::SendMessage to it (implemented by SQLColumnHighlighter.cpp with the NotePadLX plugin interface).
#pragma once

#include "PluginInterface.h"

typedef NppHandle HWND;

LRESULT SendMessage(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);

#ifndef RGB
#define RGB(r, g, b) (static_cast<int>((r) | ((g) << 8) | ((b) << 16)))
#endif
