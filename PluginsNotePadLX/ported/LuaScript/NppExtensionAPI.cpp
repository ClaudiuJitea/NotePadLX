// This file is part of LuaScript.
// 
// Copyright (C)2016 Justin Dailey <dail8859@yahoo.com>
// 
// LuaScript is free software; you can redistribute it and/or
// modify it under the terms of the GNU General Public License
// as published by the Free Software Foundation; either
// version 2 of the License, or (at your option) any later version.
// 
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
// GNU General Public License for more details.
// 
// You should have received a copy of the GNU General Public License
// along with this program; if not, write to the Free Software
// Foundation, Inc., 675 Mass Ave, Cambridge, MA 02139, USA.

// NPLX: rewritten for NotePadLX (see NppExtensionAPI.h).

#include "NppExtensionAPI.h"

#include <cstdarg>
#include <cstdio>
#include <cstring>

#include <QWidget>

#include "Notepad_plus_msgs.h"

NppExtensionAPI::NppExtensionAPI(ConsoleDialog *cd_, const NppData *nppData) : cd(cd_), m_nppData(nppData) {
	scis[paneEditorMain].SetID(m_nppData->_scintillaMainHandle);
	scis[paneEditorSecondary].SetID(m_nppData->_scintillaSecondHandle);
	scis[paneOutput].SetID(cd->getSciOutputHwnd());
	scis[paneInput].SetID(cd->getSciInputHwnd());
}

NppExtensionAPI::~NppExtensionAPI() {}

NppExtensionAPI::Pane NppExtensionAPI::getCurrentPane() {
	int which = 0;
	nplx::host().npp(NPPM_GETCURRENTSCINTILLA, 0, reinterpret_cast<LPARAM>(&which));
	// Notepad++'s index matches up with the scis array, it will either be 0 or 1
	return which == 1 ? paneEditorSecondary : paneEditorMain;
}

sptr_t NppExtensionAPI::Send(NppExtensionAPI::Pane p, unsigned int msg, uptr_t wParam, sptr_t lParam) {
	if (p == NppExtensionAPI::application)
		return nplx::host().npp(msg, wParam, lParam);
	return scis[p].Call(msg, wParam, lParam);
}

char *NppExtensionAPI::Range(NppExtensionAPI::Pane p, intptr_t start, intptr_t end) {
	if (end <= start) return nullptr;

	char *dest = new char[end - start + 1];
	Sci_TextRangeFull tr;
	tr.chrg.cpMin = start;
	tr.chrg.cpMax = end;
	tr.lpstrText = dest;
	this->Send(p, SCI_GETTEXTRANGEFULL, 0, reinterpret_cast<LPARAM>(&tr));

	return dest;
}

void NppExtensionAPI::Remove(NppExtensionAPI::Pane p, intptr_t start, intptr_t end) {
	if (end <= start) return;
	this->Send(p, SCI_DELETERANGE, start, end - start);
}

void NppExtensionAPI::Insert(NppExtensionAPI::Pane p, intptr_t pos, const char *s) {
	this->Send(p, SCI_INSERTTEXT, pos, reinterpret_cast<LPARAM>(s));
}

void NppExtensionAPI::SetTextDirection(NppExtensionAPI::Pane p, bool rtl) {
	// NPLX: the view's layout direction (upstream: the window's WS_EX_LAYOUTRTL style)
	if (auto* w = static_cast<QWidget*>(scis[p].GetID()))
		w->setLayoutDirection(rtl ? Qt::RightToLeft : Qt::LeftToRight);

	// Toggle the wrap mode back and forth to fix the problem of mirrored characters (taken from N++)
	bool isWrapped = this->Send(p, SCI_GETWRAPMODE) == SC_WRAP_WORD;
	this->Send(p, SCI_SETWRAPMODE, !isWrapped);
	this->Send(p, SCI_SETWRAPMODE, isWrapped);
}

void NppExtensionAPI::Trace(const char *s) {
	cd->writeText(strlen(s), s);
}

void NppExtensionAPI::TraceError(const char *s) {
	cd->writeError(strlen(s), s);
}

void NppExtensionAPI::Tracef(const char *fmt, ...) {
	char buffer[512];
	va_list arg;

	va_start(arg, fmt);
	vsnprintf(buffer, 512, fmt, arg);
	va_end(arg);

	cd->writeText(strlen(buffer), buffer);
}

void NppExtensionAPI::ClearConsole() {
	cd->clearText();
}

std::string NppExtensionAPI::Property(const char *key) {
	if (strcmp(key, "ext.lua.debug.traceback") == 0) return std::string("1");

	this->Tracef("TODO: NppExtensionAPI::Property(%s)\n", key);
	return std::string("NppExtensionAPI::Property");
}

void NppExtensionAPI::SetProperty(const char *key, const char *val) {
	this->Tracef("TODO: NppExtensionAPI::SetProperty(%s, %s)\n", key, val);
}

void NppExtensionAPI::UnsetProperty(const char *key) {
	this->Tracef("TODO: NppExtensionAPI::UnsetProperty(%s)\n", key);
}

uptr_t NppExtensionAPI::GetInstance() {
	this->Trace("TODO: NppExtensionAPI::GetInstance()\n");
	return 0;
}

void NppExtensionAPI::ShutDown() {
	this->Trace("TODO: NppExtensionAPI::ShutDown()\n");
}

void NppExtensionAPI::DoMenuCommand(int cmdID) {
	nplx::host().npp(NPPM_MENUCOMMAND, 0, cmdID);
}
