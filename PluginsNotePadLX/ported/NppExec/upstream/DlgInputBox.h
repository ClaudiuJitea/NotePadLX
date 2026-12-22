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

// NPLX: the dialog is Qt (NplxDialogs.cpp); this header keeps the data the engine uses.

#ifndef _input_box_dlg_h_
#define _input_box_dlg_h_

#include "base.h"
#include "resource.h"
#include "cpp/CListT.h"
#include "cpp/CStrT.h"

class CInputBoxDlg
{
    public:
        static const int HISTORY_ITEMS = 16;

        enum eInputBoxType {
            IBT_INPUTBOX = 0,
            IBT_EXITPROCESS,

            IBT_TOTAL
        };

        enum eReturnResult {
            RET_CANCEL    = 0,
            RET_OK        = 1,
            RET_KILL      = 2
        };

    protected:
        int m_type;

    public:
        int          m_nInputIndex[IBT_TOTAL];
        tstr         m_InputMessage;
        tstr         m_InputVarName;
        tstr         m_OutputValue;
        CListT<tstr> m_InputHistory[IBT_TOTAL];

    public:
        CInputBoxDlg();

        void OnBtOK(const tstr& value);
        INT_PTR Run(); // shows the dialog (on the GUI thread)

        int  getInputBoxType() const  { return m_type; }
        void setInputBoxType(eInputBoxType type)  { m_type = type; }
};

#endif
