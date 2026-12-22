/*
This file is part of NppExec
Copyright (C) 2013 DV <dvv81 (at) ukr (dot) net>

This program is free software: you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation, either version 3 of the License, or
(at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.

You should have received a copy of the GNU General Public License
along with this program.  If not, see <http://www.gnu.org/licenses/>.
*/

// NPLX: the dialog is Qt (NplxDialogs.cpp); this header keeps what the rest of NppExec uses.

#ifndef _advanced_options_dlg_h_
#define _advanced_options_dlg_h_

#include "base.h"
#include "resource.h"

extern const TCHAR* const cszUserMenuItemSep;
extern const TCHAR* const cszUserMenuSeparator;

class CAdvOptDlg
{
    public:
        enum eConst {
            CON_AUTO = 0,
            CON_YES  = 1,
            CON_NO   = 2
        };

        static INT_PTR Run(); // shows the dialog (on the GUI thread)
};

#endif
