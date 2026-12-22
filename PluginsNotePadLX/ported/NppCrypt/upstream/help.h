/*
This file is part of nppcrypt
(http://www.github.com/jeanpaulrichter/nppcrypt)
a plugin for notepad++ [ Copyright (C)2003 Don HO <don.h@free.fr> ]
(https://notepad-plus-plus.org)

This program is free software; you can redistribute it and/or
modify it under the terms of the GNU General Public License
as published by the Free Software Foundation; either version 2
of the License, or (at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.
*/
// NPLX: Linux replacement for upstream's help.h. Only the text conversions that preferences.cpp
// needs remain here; the Scintilla, buffer and clipboard helpers moved to the Qt side (src/).
#ifndef HELP_H_DEF
#define HELP_H_DEF

#include <string>
#include "crypt.h"

namespace help
{
    namespace windows
    {
        void wchar_to_utf8(const wchar_t* i, int i_len, std::string& o);
        void utf8_to_wchar(const char* i, int i_len, std::wstring& o);
    };
};

#endif
