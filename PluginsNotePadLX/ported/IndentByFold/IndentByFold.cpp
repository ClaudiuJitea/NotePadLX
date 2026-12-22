/////////////////////////////////////////////////////////////////////////////
//                                                                         //
//  IndentByFold - Auto indent based on the fold level                     //
//  Copyright (C) 2011 Ben Bluemel   <ben1982@gmail.com>                   //
//  Copyright (C) 2013-2019 Frank Fesevur <fesevur@gmail.com>              //
//                                                                         //
//  This program is free software; you can redistribute it and/or modify   //
//  it under the terms of the GNU General Public License as published by   //
//  the Free Software Foundation; either version 2 of the License, or      //
//  (at your option) any later version.                                    //
//                                                                         //
//  This program is distributed in the hope that it will be useful,        //
//  but WITHOUT ANY WARRANTY; without even the implied warranty of         //
//  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the           //
//  GNU General Public License for more details.                           //
//                                                                         //
//  You should have received a copy of the GNU General Public License      //
//  along with this program; if not, write to the Free Software            //
//  Foundation, Inc., 675 Mass Ave, Cambridge, MA 02139, USA.              //
//                                                                         //
/////////////////////////////////////////////////////////////////////////////

// NPLX: the pending re-indent state is dropped when another document is activated.
// NPLX: IBFPlugin.cpp and IBFMenu.cpp, ported to NotePadLX (Linux) on the plugin kit. The logic is upstream's; the
// Win32 window subclassing (which did nothing) and the wait cursor are left out. The plugin asks for the fold-level
// notifications it works from (NPPM_ADDSCNMODIFIEDFLAGS SC_MOD_CHANGEFOLD): NotePadLX, like Notepad++ 8.7.7 and
// later, does not send them unless asked.

#include <QApplication>
#include <QGuiApplication>

#include <cstring>

#include "NplxPluginKit.h"

namespace
{
	constexpr int N_NBFUNCITEMS = 5;
	FuncItem arrFuncItems[N_NBFUNCITEMS];

	// upstream CSciMessager, on the current view
	struct CSciMessager
	{
		LRESULT SendSciMsg(UINT m, WPARAM w = 0, LPARAM l = 0) const { return nplx::host().sci(m, w, l); }
		int getCurrentPos() const { return static_cast<int>(SendSciMsg(SCI_GETCURRENTPOS)); }
		int getLineFromPos(int pos) const { return static_cast<int>(SendSciMsg(SCI_LINEFROMPOSITION, pos)); }
		int getFoldLevel(int line) const { return static_cast<int>(SendSciMsg(SCI_GETFOLDLEVEL, line)); }
		int getFoldParent(int line) const { return static_cast<int>(SendSciMsg(SCI_GETFOLDPARENT, line)); }
		int getLineIndentation(int line) const { return static_cast<int>(SendSciMsg(SCI_GETLINEINDENTATION, line)); }
		void setLineIndentation(int line, int indentation) const { SendSciMsg(SCI_SETLINEINDENTATION, line, indentation); }
		int getLineIndentPosition(int line) const { return static_cast<int>(SendSciMsg(SCI_GETLINEINDENTPOSITION, line)); }
		int getLineEndPos(int line) const { return static_cast<int>(SendSciMsg(SCI_GETLINEENDPOSITION, line)); }
		int getPosFromLine(int line) const { return static_cast<int>(SendSciMsg(SCI_POSITIONFROMLINE, line)); }
		int getLineCount() const { return static_cast<int>(SendSciMsg(SCI_GETLINECOUNT)); }
		int getTabWidth() const { return static_cast<int>(SendSciMsg(SCI_GETTABWIDTH)); }
		int getEOLMode() const { return static_cast<int>(SendSciMsg(SCI_GETEOLMODE)); }
		bool isAutoCActive() const { return SendSciMsg(SCI_AUTOCACTIVE) != 0; }
		void goToPos(int pos) const { SendSciMsg(SCI_GOTOPOS, pos); }
		void beginUndoAction() const { SendSciMsg(SCI_BEGINUNDOACTION); }
		void endUndoAction() const { SendSciMsg(SCI_ENDUNDOACTION); }
	};

	int lastFoldDownLine = -1;
	int toggleDownUpLine = -1;
	int newLine = -1;
	bool isNewLine = false;
	bool decrementAfterAutoC = false;
	bool decrementAfterPaint = false;
	int postoblame = 0;
	int foldleveltomatch = 0;
	int linetodecrement = 0;
	int indentationtouse = 0;
	bool useNextLine = false;
	int langType = L_TEXT;

	void OnLangChanged()
	{
		nplx::host().npp(NPPM_GETCURRENTLANGTYPE, 0, reinterpret_cast<LPARAM>(&langType));
		useNextLine = (langType == L_RUBY || langType == L_HTML || langType == L_LISP || langType == L_LUA || langType == L_PASCAL || langType == L_XML);
	}

	void indentLine(int line, bool doingwholefile)
	{
		CSciMessager sciMsgr;
		int getwidth = sciMsgr.getTabWidth();
		if (getwidth <= 0)
			getwidth = 4;
		int foldparentline = sciMsgr.getFoldParent(line);
		int foldlevellastline = sciMsgr.getFoldLevel(line - 1);
		int foldlevellast = foldlevellastline & SC_FOLDLEVELNUMBERMASK;
		int foldlevelcurline = sciMsgr.getFoldLevel(line);
		int foldlevel = foldlevelcurline & SC_FOLDLEVELNUMBERMASK;
		bool islastlinefoldparent = (foldlevellastline & SC_FOLDLEVELHEADERFLAG) ? true : false;
		int lastlinelength = sciMsgr.getLineEndPos(line - 1) - sciMsgr.getPosFromLine(line - 1);
		int lastlineindent = sciMsgr.getLineIndentation(line - 1) / getwidth;

		if (!islastlinefoldparent && toggleDownUpLine == line - 1)
			islastlinefoldparent = true;

		if (islastlinefoldparent && foldparentline != line && lastlinelength > lastlineindent)
		{
			int indent = sciMsgr.getLineIndentation(foldparentline);
			sciMsgr.setLineIndentation(line, indent + getwidth);
		}
		else if (doingwholefile && foldlevellast > foldlevel)
		{
			foldparentline = sciMsgr.getFoldParent(line - 1);
			int indent = sciMsgr.getLineIndentation(foldparentline);
			sciMsgr.setLineIndentation(line - 1, indent);
			sciMsgr.setLineIndentation(line, indent);
		}
		else
		{
			int indent = sciMsgr.getLineIndentation(line - 1);
			sciMsgr.setLineIndentation(line, indent);
		}
	}

	void OnSciCharAdded(int ch)
	{
		CSciMessager sciMsgr;
		int currentpos = sciMsgr.getCurrentPos();
		int line = sciMsgr.getLineFromPos(currentpos);
		int eol = sciMsgr.getEOLMode();
		if (ch == '\n' || (eol == SC_EOL_CR && ch == '\r'))
		{
			indentLine(line, false);
			isNewLine = true;
			newLine = line;
			int indentpos = sciMsgr.getLineIndentPosition(line);
			sciMsgr.goToPos(indentpos);
		}
		else
		{
			isNewLine = false;
			newLine = -1;
		}
	}

	void reindentFile()
	{
		if (langType == L_PYTHON)
			return;
		QGuiApplication::setOverrideCursor(Qt::WaitCursor);
		CSciMessager sciMsgr;
		sciMsgr.beginUndoAction();
		int linecount = sciMsgr.getLineCount();
		sciMsgr.setLineIndentation(0, 0);
		for (int line = 1; line <= linecount; line++)
			indentLine(line, true);
		sciMsgr.endUndoAction();
		QGuiApplication::restoreOverrideCursor();
	}

	void onFoldChanged(const SCNotification* notifyCode)
	{
		int foldlevelNowMask = notifyCode->foldLevelNow;
		bool foldlevelnowishead = false;
		if (foldlevelNowMask & SC_FOLDLEVELWHITEFLAG)
			foldlevelNowMask = foldlevelNowMask & ~SC_FOLDLEVELWHITEFLAG;
		if (foldlevelNowMask & SC_FOLDLEVELHEADERFLAG)
		{
			foldlevelnowishead = true;
			foldlevelNowMask = foldlevelNowMask & ~SC_FOLDLEVELHEADERFLAG;
		}
		int foldlevelNowMask2 = foldlevelNowMask & SC_FOLDLEVELNUMBERMASK;
		int foldlevelPrevMask = notifyCode->foldLevelPrev;
		if (foldlevelPrevMask & SC_FOLDLEVELWHITEFLAG)
			foldlevelPrevMask = foldlevelPrevMask & ~SC_FOLDLEVELWHITEFLAG;
		if (foldlevelPrevMask & SC_FOLDLEVELHEADERFLAG)
			foldlevelPrevMask = foldlevelPrevMask & ~SC_FOLDLEVELHEADERFLAG;
		int foldlevelPrevMask2 = foldlevelPrevMask & SC_FOLDLEVELNUMBERMASK;
		bool shifted = false;
		if (foldlevelNowMask2 == foldlevelPrevMask2 && foldlevelNowMask != foldlevelPrevMask)
		{
			shifted = true;
			foldlevelNowMask = (notifyCode->foldLevelNow >> 16);
			foldlevelPrevMask = (notifyCode->foldLevelPrev >> 16);
		}
		else
		{
			foldlevelNowMask = foldlevelNowMask2;
			foldlevelPrevMask = foldlevelPrevMask2;
		}
		const int notifyLine = static_cast<int>(notifyCode->line);
		if (foldlevelNowMask < foldlevelPrevMask)
		{
			CSciMessager sciMsgr;
			int curline = sciMsgr.getLineFromPos(sciMsgr.getCurrentPos());
			if (curline == notifyLine || (useNextLine && curline == notifyLine - 1))
			{
				int actualline = notifyLine;
				if (curline == notifyLine - 1)
					actualline--;
				int foldparentline = sciMsgr.getFoldParent(actualline);
				toggleDownUpLine = -1;
				if (foldlevelnowishead)
					foldparentline = sciMsgr.getFoldParent(actualline - 1);
				int foldlevelparent = sciMsgr.getFoldLevel(foldparentline);
				if (shifted)
					foldlevelparent = foldlevelparent >> 16;
				else
					foldlevelparent = foldlevelparent & SC_FOLDLEVELNUMBERMASK;
				if (foldlevelparent == foldlevelPrevMask || (foldlevelNowMask == foldlevelparent && foldlevelnowishead)
					|| (actualline == notifyLine - 1 && foldlevelparent == foldlevelPrevMask - 1))
				{
					int indent = sciMsgr.getLineIndentation(foldparentline);
					if (sciMsgr.isAutoCActive())
					{
						foldleveltomatch = notifyCode->foldLevelNow;
						decrementAfterAutoC = true;
						linetodecrement = actualline;
						postoblame = sciMsgr.getCurrentPos();
						indentationtouse = indent;
					}
					else if (langType == L_HTML)
					{
						decrementAfterPaint = true;
						linetodecrement = actualline;
						postoblame = sciMsgr.getCurrentPos();
						indentationtouse = indent;
					}
					else
					{
						sciMsgr.setLineIndentation(actualline, indent);
						lastFoldDownLine = curline;
					}
				}
			}
		}
		else if (isNewLine && newLine == notifyLine && foldlevelNowMask > foldlevelPrevMask)
		{
			CSciMessager sciMsgr;
			isNewLine = false;
			newLine = -1;
			indentLine(notifyLine, false);
			int indentpos = sciMsgr.getLineIndentPosition(notifyLine);
			sciMsgr.goToPos(indentpos);
		}
		else if (!useNextLine && lastFoldDownLine > -1 && foldlevelNowMask > foldlevelPrevMask)
		{
			CSciMessager sciMsgr;
			int curline = sciMsgr.getLineFromPos(sciMsgr.getCurrentPos());
			if (curline == lastFoldDownLine)
				toggleDownUpLine = curline;
		}
	}

	void onAutoCOrPaint(const SCNotification* notifyCode)
	{
		const bool autocselection = notifyCode->nmhdr.code == SCN_AUTOCSELECTION;
		if ((notifyCode->nmhdr.code != SCN_PAINTED && decrementAfterAutoC) || (notifyCode->nmhdr.code == SCN_PAINTED && decrementAfterPaint))
		{
			if (decrementAfterPaint)
				decrementAfterPaint = false;
			else
				decrementAfterAutoC = false;
			CSciMessager sciMsgr;
			int curpos = sciMsgr.getCurrentPos();
			int curline = sciMsgr.getLineFromPos(curpos);
			int curFold = sciMsgr.getFoldLevel(curline + 1);
			if (postoblame == curpos && (curFold == foldleveltomatch || notifyCode->nmhdr.code == SCN_PAINTED))
			{
				if (autocselection && notifyCode->text && postoblame == static_cast<int>(notifyCode->position) + static_cast<int>(std::strlen(notifyCode->text)))
				{
					sciMsgr.SendSciMsg(SCI_AUTOCCANCEL);
					sciMsgr.setLineIndentation(curline, indentationtouse);
					lastFoldDownLine = curline;
				}
				else if (!autocselection)
				{
					sciMsgr.setLineIndentation(curline, indentationtouse);
					lastFoldDownLine = curline;
				}
			}
		}
	}

	void openOnlineManual() { nplx::openUrl("https://indentbyfold.readthedocs.io"); }

	void aboutDlg()
	{
		nplx::showAbout(NPLX_PORT_INFO, "Indents the lines by the fold levels.\nBy Ben Bluemel and Frank Fesevur.");
	}

	struct Init
	{
		Init()
		{
			nplx::setItemName(arrFuncItems[0], "Reindent File");
			arrFuncItems[0]._pFunc = reindentFile;
			nplx::setItemName(arrFuncItems[2], "Open Online Manual");
			arrFuncItems[2]._pFunc = openOnlineManual;
			nplx::setItemName(arrFuncItems[4], "About...");
			arrFuncItems[4]._pFunc = aboutDlg;
		}
	} init;

	void nppBeNotified(SCNotification* notifyCode)
	{
		const nplx::Host& h = nplx::host();
		switch (notifyCode->nmhdr.code)
		{
			case NPPN_BUFFERACTIVATED:
				// NPLX: the line numbers of the pending re-indent are the previous document's: dropped (upstream kept
				// them, and a fold change in the next document could re-indent one of its lines)
				lastFoldDownLine = toggleDownUpLine = newLine = -1;
				isNewLine = decrementAfterAutoC = decrementAfterPaint = false;
				[[fallthrough]];
			case NPPN_FILESAVED:
			case NPPN_LANGCHANGED:
				OnLangChanged();
				break;
			case NPPN_READY:
				h.npp(NPPM_ADDSCNMODIFIEDFLAGS, 0, SC_MOD_CHANGEFOLD);
				OnLangChanged();
				break;
			case SCN_CHARADDED:
				if (notifyCode->nmhdr.hwndFrom == h.currentView())
					OnSciCharAdded(notifyCode->ch);
				break;
			case SCN_AUTOCSELECTION:
			case SCN_PAINTED:
			case SCN_AUTOCCANCELLED:
				onAutoCOrPaint(notifyCode);
				break;
			case SCN_MODIFIED:
				if ((notifyCode->modificationType & SC_MOD_CHANGEFOLD) && notifyCode->nmhdr.hwndFrom == h.currentView())
					onFoldChanged(notifyCode);
				break;
			default:
				break;
		}
	}
	LRESULT message(UINT, WPARAM, LPARAM) { return TRUE; }
}

NPLX_PLUGIN_ENTRY_POINTS("&Indent By Fold", arrFuncItems, N_NBFUNCITEMS, nppBeNotified, message)
