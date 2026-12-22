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

// NotePadLX port of LuaScript 0.12 (Justin Dailey): Lua 5.3 scripting with a console, a startup script, menu shortcuts,
// event callbacks and the whole Scintilla and Notepad++ message sets (editor, editor1, editor2, console, npp).
//
// NPLX: a rewrite of upstream's LuaScript.cpp. The Lua engine (SciTE's LuaExtension) and the IFace tables are
// upstream's, Lua 5.3 is built from upstream's copy; the console is a Qt panel (ConsoleDialog.cpp), timers are
// QTimers, "winfile" is a POSIX module (winfile.cpp). Paths are UTF-8. The toolbar button is left out.

#include <dlfcn.h>
#include <sys/stat.h>

#include <array>
#include <cstring>
#include <fstream>
#include <string>
#include <utility>
#include <vector>

#include <QFileInfo>
#include <QMessageBox>

#include "ConsoleDialog.h"
#include "LuaConsole.h"
#include "LuaExtension.h"
#include "Notepad_plus_msgs.h"
#include "NplxPluginKit.h"
#include "NppExtensionAPI.h"
#include "NppLuaScript.h"
#include "SciLexer.h"
#include "StyleWriter.h"

namespace
{
using nplx::host;

const char *const NPP_PLUGIN_NAME = "LuaScript";
constexpr int MaxShortcuts = 100;

LuaConsole *g_console = nullptr;
bool isReady = false;
bool initialised = false;
std::vector<FuncItem> funcItems;

// the menu commands of the shortcuts added by the startup script (upstream: 100 lambdas)
template <int N>
void callShortcut() { LuaExtension::Instance().CallShortcut(N + 1); }

template <int... N>
constexpr std::array<PFUNCPLUGINCMD, sizeof...(N)> makeWrappers(std::integer_sequence<int, N...>) {
	return { &callShortcut<N>... };
}

const std::array<PFUNCPLUGINCMD, MaxShortcuts> LuaShortcutWrappers = makeWrappers(std::make_integer_sequence<int, MaxShortcuts>());

std::string getStartupScriptFilePath() {
	return host().pluginsConfigDir() + "/startup.lua";
}

bool fileIsInConfigDir() {
	const std::string configDir = host().pluginsConfigDir();
	return host().currentPath().compare(0, configDir.size(), configDir) == 0;
}

std::string pluginDir() {
	Dl_info info;
	if (!::dladdr(reinterpret_cast<void *>(&pluginDir), &info) || !info.dli_fname)
		return std::string();
	return QFileInfo(QString::fromUtf8(info.dli_fname)).absolutePath().toStdString();
}

// --- Menu call backs ---

void showConsole() {
	if (g_console->mp_consoleDlg->isVisible())
		g_console->mp_consoleDlg->hide();
	else
		g_console->mp_consoleDlg->doDialog();

	// If the console is shown automatically at startup, don't give it focus
	if (isReady && g_console->mp_consoleDlg->isVisible()) g_console->mp_consoleDlg->giveInputFocus();
}

void editStartupScript() {
	const std::string path = getStartupScriptFilePath();
	struct stat st;
	if (::stat(path.c_str(), &st) != 0) {
		std::ofstream out(path, std::ios::binary);
		out << "-- Startup script\n-- Changes will take effect once NotePadLX is restarted\n\n";
	}
	host().npp(NPPM_DOOPEN_UTF8, 0, reinterpret_cast<LPARAM>(path.c_str()));
}

void executeCurrentFile() {
	const std::string doc = host().text();
	if (LuaExtension::Instance().RunString(doc.c_str()) == false) {
		g_console->mp_consoleDlg->doDialog();
	}
}

void showDocumentation() {
	// NPLX: the documentation installed with the plugin (upstream: https://dail8859.github.io/LuaScript/)
	const std::string index = pluginDir() + "/docs/index.html";
	struct stat st;
	if (!pluginDir().empty() && ::stat(index.c_str(), &st) == 0)
		nplx::openUrl("file://" + index);
	else
		nplx::openUrl("https://dail8859.github.io/LuaScript/");
}

void showAbout() {
	nplx::showAbout(NPLX_PORT_INFO, "Lua scripting, by Justin Dailey.\n" LUA_COPYRIGHT "\nGNU General Public License v2 or later.");
}

void addItem(const char *name, PFUNCPLUGINCMD fn, ShortcutKey *key = nullptr) {
	funcItems.emplace_back();
	nplx::setItemName(funcItems.back(), name);
	funcItems.back()._pFunc = fn;
	funcItems.back()._pShKey = key;
}

// upstream setInfo: runs once, after setInfo, when NotePadLX asks for the menu
int initialise() {
	if (initialised)
		return static_cast<int>(funcItems.size());
	initialised = true;

	NppData data = host().data();
	g_console = new LuaConsole(data._nppHandle);
	g_console->init(data);
	LuaExtension::Instance().Initialise(new NppExtensionAPI(g_console->mp_consoleDlg, &host().data()));

	// Set up the short cuts that we know of
	addItem("Show Console", showConsole);
	addItem("Edit Startup Script", editStartupScript);
	addItem("Execute Current File", executeCurrentFile);

	// Run the startup script
	if (LuaExtension::Instance().RunFile(getStartupScriptFilePath().c_str()) == true) {
		if (luaShortcuts.size() > 0) addItem("", nullptr);

		if (luaShortcuts.size() > static_cast<size_t>(MaxShortcuts)) {
			luaShortcuts.resize(MaxShortcuts);
			nplx::messageBox(NPP_PLUGIN_NAME, "Too many Lua shortcuts have been registered.\nThis is an arbitrary limit "
				"and can be increased if you ask nicely on Github.", true);
		}

		for (size_t i = 0; i < luaShortcuts.size(); ++i)
			addItem(luaShortcuts[i]._itemName, LuaShortcutWrappers[i], luaShortcuts[i]._pShKey);
		luaShortcuts.clear(); // No longer need anything from it
	}
	else {
		// Something went wrong :(
		const char *c = "Error occurred while loading startup script\n";
		g_console->mp_consoleDlg->doDialog();
		g_console->mp_consoleDlg->writeError(strlen(c), c);
	}

	addItem("", nullptr);
	addItem("Documentation...", showDocumentation);
	addItem("About...", showAbout);
	return static_cast<int>(funcItems.size());
}

std::string pathOf(uptr_t bufferId) { return host().pathOfBuffer(bufferId); }

void onNotify(SCNotification *notifyCode) {
	if (!initialised || !g_console)
		return;
	const Sci_NotifyHeader nh = notifyCode->nmhdr;
	LuaExtension &lua = LuaExtension::Instance();
	const NppData &nppData = host().data();

	// Handle these specific codes since nh.hwndFrom is not a window for them
	switch (nh.code) {
		case NPPN_READONLYCHANGED:
			// Note: hwndFrom is the bufferID
			lua.OnReadOnlyChanged(pathOf(reinterpret_cast<uptr_t>(nh.hwndFrom)).c_str(), reinterpret_cast<uptr_t>(nh.hwndFrom), static_cast<int>(nh.idFrom));
			return;
		case NPPN_DOCORDERCHANGED:
			lua.OnDocOrderChanged(pathOf(nh.idFrom).c_str(), nh.idFrom, static_cast<int>(reinterpret_cast<intptr_t>(nh.hwndFrom)));
			return;
		case NPPN_SNAPSHOTDIRTYFILELOADED:
			lua.OnSnapshotDirtyFileLoaded(pathOf(nh.idFrom).c_str(), nh.idFrom);
			return;
	}

	// We only want notifications from NotePadLX and its 2 Scintilla views
	if (nh.hwndFrom != nppData._nppHandle && nh.hwndFrom != nppData._scintillaMainHandle && nh.hwndFrom != nppData._scintillaSecondHandle)
		return;

	switch (nh.code) {
		case SCN_STYLENEEDED: {
			// Copied from SciTE
			GUI::ScintillaWindow wEditor;
			wEditor.SetID(nh.hwndFrom);
			intptr_t lineEndStyled = wEditor.Call(SCI_LINEFROMPOSITION, wEditor.Call(SCI_GETENDSTYLED));
			intptr_t endStyled = wEditor.Call(SCI_POSITIONFROMLINE, lineEndStyled);
			StyleWriter styler(wEditor);
			int styleStart = 0;
			if (endStyled > 0) styleStart = styler.StyleAt(endStyled - 1);
			styler.SetCodePage(static_cast<int>(wEditor.Call(SCI_GETCODEPAGE)));
			lua.OnStyle(endStyled, notifyCode->position - endStyled, styleStart, &styler);
			styler.Flush();
			break;
		}
		case SCN_CHARADDED: lua.OnChar(notifyCode); break;
		case SCN_SAVEPOINTREACHED: lua.OnSavePointReached(notifyCode); break;
		case SCN_SAVEPOINTLEFT: lua.OnSavePointLeft(notifyCode); break;
		case SCN_MODIFYATTEMPTRO: lua.OnModifyAttemptRO(notifyCode); break;
		case SCN_DOUBLECLICK: lua.OnDoubleClick(notifyCode); break;
		case SCN_UPDATEUI: lua.OnUpdateUI(notifyCode); break;
		case SCN_MODIFIED:
			if (notifyCode->modificationType & (SC_MOD_INSERTTEXT | SC_MOD_DELETETEXT))
				lua.OnModification(notifyCode);
			break;
		case SCN_MACRORECORD: break; // NOTE: do not call!
		case SCN_MARGINCLICK: lua.OnMarginClick(notifyCode); break;
		case SCN_NEEDSHOWN: lua.OnNeedShown(notifyCode); break;
		case SCN_PAINTED: lua.OnPainted(notifyCode); break;
		case SCN_USERLISTSELECTION: lua.OnUserListSelection(notifyCode); break;
		case SCN_DWELLSTART: lua.OnDwellStart(notifyCode); break;
		case SCN_DWELLEND: lua.OnDwellEnd(notifyCode); break;
		case SCN_ZOOM: lua.OnZoom(notifyCode); break;
		case SCN_HOTSPOTCLICK: lua.OnHotSpotClick(notifyCode); break;
		case SCN_HOTSPOTDOUBLECLICK: lua.OnHotSpotDoubleClick(notifyCode); break;
		case SCN_HOTSPOTRELEASECLICK: lua.OnHotSpotReleaseClick(notifyCode); break;
		case SCN_INDICATORCLICK: lua.OnIndicatorClick(notifyCode); break;
		case SCN_INDICATORRELEASE: lua.OnIndicatorRelease(notifyCode); break;
		case SCN_CALLTIPCLICK: lua.OnCallTipClick(notifyCode); break;
		case SCN_AUTOCSELECTION: lua.OnAutoCSelection(notifyCode); break;
		case SCN_AUTOCCANCELLED: lua.OnAutoCCancelled(notifyCode); break;
		case SCN_AUTOCCHARDELETED: lua.OnAutoCCharDeleted(notifyCode); break;
		case SCN_FOCUSIN: lua.OnFocusIn(notifyCode); break;
		case SCN_FOCUSOUT: lua.OnFocusOut(notifyCode); break;

		// NotePadLX messages
		case NPPN_READY: {
			const char *msg = LUA_COPYRIGHT "\n\n";
			g_console->mp_consoleDlg->writeText(strlen(msg), msg);
			g_console->mp_consoleDlg->setCommandID(&funcItems[0]._cmdID);
			isReady = true;
			lua.OnReady();
			break;
		}
		case NPPN_TBMODIFICATION:
			lua.OnToolBarModification();
			break;
		case NPPN_FILEBEFORECLOSE: lua.OnBeforeClose(pathOf(nh.idFrom).c_str(), nh.idFrom); break;
		case NPPN_FILEOPENED: lua.OnOpen(pathOf(nh.idFrom).c_str(), nh.idFrom); break;
		case NPPN_FILECLOSED:
			// Note: a valid BufferID is technically provided but it is not able to be used at all
			lua.OnClose();
			break;
		case NPPN_FILEBEFOREOPEN: lua.OnBeforeOpen(pathOf(nh.idFrom).c_str(), nh.idFrom); break;
		case NPPN_FILEBEFORESAVE: lua.OnBeforeSave(pathOf(nh.idFrom).c_str(), nh.idFrom); break;
		case NPPN_FILESAVED: lua.OnSave(pathOf(nh.idFrom).c_str(), nh.idFrom); break;
		case NPPN_SHUTDOWN:
			lua.OnShutdown();
			lua.Finalise();
			break;
		case NPPN_BUFFERACTIVATED:
			// If opening a Lua file of the config folder (the startup script), its constants are highlighted
			if (host().npp(NPPM_GETBUFFERLANGTYPE, nh.idFrom) == L_LUA && fileIsInConfigDir()) {
				host().sci(SCI_SETKEYWORDS, 4, reinterpret_cast<LPARAM>(g_console->getGlobalConstants().c_str()));
				host().sci(SCI_STYLESETFORE, SCE_LUA_WORD5, host().sci(SCI_STYLEGETFORE, SCE_LUA_PREPROCESSOR));
				host().sci(SCI_STYLESETBOLD, SCE_LUA_WORD5, true);
			}
			lua.OnSwitchFile(pathOf(nh.idFrom).c_str(), nh.idFrom);
			break;
		case NPPN_LANGCHANGED: lua.OnLangChange(); break;
		case NPPN_FILEBEFORELOAD: lua.OnFileBeforeLoad(); break;
		case NPPN_FILELOADFAILED: lua.OnFileLoadFailed(); break;
		case NPPN_BEFORESHUTDOWN: lua.OnBeforeShutdown(); break;
		case NPPN_CANCELSHUTDOWN: lua.OnCancelShutdown(); break;
		case NPPN_FILEBEFORERENAME: lua.OnFileBeforeRename(pathOf(nh.idFrom).c_str(), nh.idFrom); break;
		case NPPN_FILERENAMECANCEL: lua.OnFileRenameCancel(pathOf(nh.idFrom).c_str(), nh.idFrom); break;
		case NPPN_FILERENAMED: lua.OnFileRenamed(pathOf(nh.idFrom).c_str(), nh.idFrom); break;
		case NPPN_FILEBEFOREDELETE: lua.OnFileBeforeDelete(pathOf(nh.idFrom).c_str(), nh.idFrom); break;
		case NPPN_FILEDELETEFAILED: lua.OnFileDeleteFailed(pathOf(nh.idFrom).c_str(), nh.idFrom); break;
		case NPPN_FILEDELETED: lua.OnFileDeleted(); break;
	}
}

// other plugins run scripts and statements (NppLuaScript.h)
LRESULT onMessage(UINT message, WPARAM, LPARAM lParam) {
	if (message == NPPM_MSGTOPLUGIN && initialised) {
		auto ci = reinterpret_cast<const CommunicationInfo *>(lParam);
		auto lsi = reinterpret_cast<const LuaScriptInfo *>(ci->info);

		if (lsi && lsi->structVersion == 1) {
			if (ci->internalMsg == LS_EXECUTE_SCRIPT && lsi->script != nullptr) {
				LuaExtension::Instance().RunFile(lsi->script);
			}
			else if (ci->internalMsg == LS_EXECUTE_STATEMENT && lsi->script != nullptr) {
				LuaExtension::Instance().RunString(lsi->script);
			}
		}
	}
	return TRUE;
}
}

// NPLX: for the tests, a statement run as typed in the console, and the console's panel
NPLX_PLUGIN_EXPORT void nplxLuaScriptRun(const char *statement) {
	if (g_console)
		LuaExtension::Instance().OnExecute(statement);
}

NPLX_PLUGIN_EXPORT QWidget *nplxLuaScriptConsole() {
	return g_console ? g_console->mp_consoleDlg->panel() : nullptr;
}

NPLX_PLUGIN_ENTRY_POINTS(NPP_PLUGIN_NAME, funcItems.data(), initialise(), onNotify, onMessage)
