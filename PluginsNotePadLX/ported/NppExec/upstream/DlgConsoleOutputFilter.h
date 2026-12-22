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

#ifndef _console_output_filter_dlg_h_
#define _console_output_filter_dlg_h_

#include "base.h"
#include "WarningAnalyzer.h"
#include "cpp/CListT.h"
#include "cpp/CStrT.h"

class CConsoleOutputFilterDlg
{
public:
  static const int FILTER_ITEMS          = 5;
  static const int RECOGNITION_ITEMS     = WARN_MAX_FILTER;
  static const int HISTORY_ITEMS         = 16;
  static const int REPLACE_ITEMS         = 4;

  static const int FILTER_REC_ITALIC     = 0;
  static const int FILTER_REC_BOLD       = 1;
  static const int FILTER_REC_UNDERLINED = 2;
  static const int FILTER_REC_STYLE      = 3;

  int m_nLastTab = 2; // Highlight tab

  CListT<tstr> m_ExcludeHistory;
  CListT<tstr> m_IncludeHistory;
  CListT<tstr> m_RFindHistory;
  CListT<tstr> m_RRplcHistory;
  CListT<tstr> m_HighlightHistory;

  INT_PTR Run(); // shows the dialog (on the GUI thread)
};

#endif
