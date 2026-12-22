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

#ifndef _do_exec_dlg_h_
#define _do_exec_dlg_h_

#include "base.h"
#include "resource.h"

#define MAX_SCRIPTNAME 256

extern const TCHAR TEMP_SCRIPT_NAME[];

INT_PTR RunDoExecDlg(); // shows the dialog (on the GUI thread)

#endif
