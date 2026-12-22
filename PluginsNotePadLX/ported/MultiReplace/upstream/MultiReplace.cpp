// This file is part of the MultiReplace plugin for Notepad++.
// Copyright (C) 2023 Thomas Knoefel
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.
//
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
// GNU General Public License for more details.
//
// You should have received a copy of the GNU General Public License
// along with this program. If not, see <https://www.gnu.org/licenses/>.

#include "PluginDefinition.h"
#include "MultiReplacePanel.h"
#include "MultiReplaceConfigDialog.h"
#include "NplxPluginKit.h"   // NPLX
#include "NplxIcons.h"
#include <windows.h>
#include "ResultDock.h"
#include <dlfcn.h>

extern FuncItem g_funcItem[NB_FUNC];
extern NppData g_nppData;
extern MultiReplaceConfigDialog g_multiReplaceConfig;
extern void refreshPluginMenu();


static std::string nplxPluginFolder()
{
    Dl_info info{};
    ::dladdr(reinterpret_cast<const void*>(&nplxPluginFolder), &info);
    const std::string file = info.dli_fname ? info.dli_fname : "";
    return file.substr(0, file.rfind('/'));
}

// NPLX: the entry points of NotePadLX
NPLX_PLUGIN_EXPORT int getAbiVersion() { return NPLX_PLUGIN_ABI_VERSION; }

NPLX_PLUGIN_EXPORT void setInfo(NppData notepadPlusData)
{
    nplx::host().setInfo(notepadPlusData);
    g_nppData = notepadPlusData;
    pluginInit(nullptr);
    MultiReplace::loadLanguageGlobal();  // loading language Information for Plugin
    MultiReplace::loadConfigOnce();   // Load INI into cache once at plugin start
    MultiReplace::initEditorIndicators();   // Notepad++ hands them out on their first use
    commandMenuInit();
}

NPLX_PLUGIN_EXPORT const char* getName()
{
    return "MultiReplace";
}

NPLX_PLUGIN_EXPORT FuncItem* getFuncsArray(int* nbF)
{
    *nbF = NB_FUNC;
    return g_funcItem;
}


NPLX_PLUGIN_EXPORT void beNotified(SCNotification* notifyCode)
{
    switch (notifyCode->nmhdr.code)
    {
    case NPPN_TBMODIFICATION:
    {
        nplx::addToolbarIcon(g_funcItem[MenuPos::Open]._cmdID, QStringLiteral("replace")); // NPLX: an icon of our own
    }
    break;


    case NPPN_READY:
    {
        // Auto-reopen MR if the user opted in AND the panel was
        // visible when N++ was last closed. Deferred via PostMessage
        // because opening the panel synchronously inside NPPN_READY
        // can race with N++'s own final layout pass and leave MR
        // created-but-not-shown. Posting gives N++ one message-pump
        // turn to settle before we call into multiReplace().
        if (MultiReplace::shouldReopenPanelOnStartup()) {
            ::PostMessage(g_nppData._nppHandle, WM_COMMAND,
                MAKEWPARAM(g_funcItem[MenuPos::Open]._cmdID, 0), 0);
        }

        // NPLX: the commands for the marks are grayed when the menu shows, see nplx/HostHooks.cpp
    }
    break;


    case NPPN_SHUTDOWN:
    {
        MultiReplace::signalShutdown();
        commandMenuCleanUp();
    }
    break;
    case SCN_UPDATEUI:
    {
        if (notifyCode->updated & SC_UPDATE_SELECTION)
        {
            MultiReplace::onSelectionChanged();
            MultiReplace::onCaretPositionChanged();
        }
        if (notifyCode->updated & (SC_UPDATE_CONTENT | SC_UPDATE_SELECTION))
        {
            MultiReplace::onViewUpdated(static_cast<HWND>(notifyCode->nmhdr.hwndFrom));
        }
    }
    break;
    case SCN_MODIFIED:
    {
        if (notifyCode->modificationType & (SC_MOD_BEFOREDELETE | SC_MOD_INSERTTEXT)) {
            MultiReplace::processScopeFrameEdit(notifyCode);
        }
        if (notifyCode->modificationType & (SC_MOD_INSERTTEXT | SC_MOD_BEFOREDELETE | SC_MOD_DELETETEXT | SC_MOD_CONTAINER)) {
            MultiReplace::processReplaceMarksEdit(notifyCode);
        }
        if (notifyCode->modificationType & (SC_MOD_BEFOREDELETE | SC_MOD_INSERTTEXT | SC_MOD_DELETETEXT)) {
            MultiReplace::processFlowTabsEdit(notifyCode);
        }
        // A document in both views reports each change twice: the change log takes it once
        if ((notifyCode->modificationType & (SC_MOD_INSERTTEXT | SC_MOD_DELETETEXT))
            && !MultiReplace::isRepeatedChange(notifyCode)) {
            MultiReplace::onTextChanged();
            MultiReplace::processTextChange(notifyCode);
            MultiReplace::processLog();
        }
        if (notifyCode->modificationType & SC_MOD_CONTAINER) {
            MultiReplace::processContainerUndo(notifyCode);
        }
    }
    break;

    case SCN_ZOOM:
        MultiReplace::onZoom(notifyCode);
        break;
    case SCN_DWELLSTART:
        MultiReplace::onDwellStart(notifyCode);
        break;
    case SCN_DWELLEND:
        MultiReplace::onDwellEnd(notifyCode);
        break;
    case SCN_CALLTIPCLICK:
        MultiReplace::onCallTipClick(notifyCode);
        break;

    case NPPN_FILEBEFORESAVE:
        MultiReplace::onFileBeforeSave(notifyCode->nmhdr.idFrom);
        break;

    case NPPN_FILESAVED:
        MultiReplace::onFileSaved(notifyCode->nmhdr.idFrom);
        break;

    case NPPN_FILEBEFORECLOSE:
        MultiReplace::onFileBeforeClose(notifyCode->nmhdr.idFrom);
        break;

    case NPPN_BEFORESHUTDOWN:
        MultiReplace::onBeforeShutdown();
        break;

    case NPPN_CANCELSHUTDOWN:
        MultiReplace::onCancelShutdown();
        break;

    case NPPN_BUFFERACTIVATED:
    {
        MultiReplace::onDocumentSwitched();
        MultiReplace::pointerToScintilla();
    }
    break;

    case NPPN_DARKMODECHANGED:
    {
        MultiReplace::onThemeChanged();
        ResultDock::instance().onThemeChanged();
        g_multiReplaceConfig.onThemeChanged();
        g_multiReplace.applyNppDarkModeTheme(NppDarkMode::dmfHandleChange);
        ::SetWindowPos(g_multiReplace.getHSelf(), nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_FRAMECHANGED);
        break;
    }
    case NPPN_WORDSTYLESUPDATED:
        MultiReplace::onWordStylesUpdated();
        ResultDock::instance().onThemeChanged();
        break;

    case NPPN_NATIVELANGCHANGED:
    {
        MultiReplace::loadLanguageGlobal();
        refreshPluginMenu();
        MultiReplace::refreshUILanguage();
        g_multiReplaceConfig.refreshUILanguage();
        break;
    }
    default:
        return;
    }
}


NPLX_PLUGIN_EXPORT LRESULT messageProc(UINT /*Message*/, WPARAM /*wParam*/, LPARAM /*lParam*/)
{
    return TRUE;
}
