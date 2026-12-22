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

#ifndef _popup_list_box_h_
#define _popup_list_box_h_

#include "base.h"
#include "cpp/CStrT.h"
#include <vector>

// NPLX: only the word list of the "Execute" dialog's completion popup; the popup itself is Qt
class CPopupListBox
{
  public:
    std::vector<tstr> m_items;

    void ShowWindow(int) { }
    void ResetContent() { m_items.clear(); }
    int  AddString(const TCHAR* s) { m_items.push_back(tstr(s)); return (int) m_items.size() - 1; }
    int  GetCount() const { return (int) m_items.size(); }

    bool FillPopupList(const TCHAR* szCurrentWord);
};

#endif
