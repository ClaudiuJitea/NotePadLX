// NPLX: NotePadLX's PluginInterface.h, with what upstream's own copy of it added for TextFX (ANSI build).
#pragma once

#include "nplx_win32.h"
#include_next "PluginInterface.h"

#define NPPTEXT(quote) quote
#define NPPCHAR char
#define QSORT_FCMP
#undef PFUNCPLUGINCMD
#define PFUNCPLUGINCMD void
typedef void(PFUNCPLUGINCMD_MSC)(void);
#define __declspec(x) __attribute__((visibility("default"))) /* only dllexport is used */
const int nbChar = menuItemSize;

// Scintilla 5: the 64-bit ranges replace the removed messages
#define SCI_GETTEXTRANGE SCI_GETTEXTRANGEFULL
#define SCI_FINDTEXT SCI_FINDTEXTFULL
#define TextRange Sci_TextRangeFull
#define TextToFind Sci_TextToFindFull
#define CharacterRange Sci_CharacterRangeFull

// Notepad++'s old language name
#define L_JS L_JAVASCRIPT

// the kit's Host gets NppData from the NPLX side (nplx_menu.cpp)
extern "C" void nplx_kit_setInfo(NppData data);
