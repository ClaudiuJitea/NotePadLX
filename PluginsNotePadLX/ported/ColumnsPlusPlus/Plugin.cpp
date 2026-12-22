// This file is part of Columns++ for Notepad++.
// Copyright 2023, 2024 by Randall Joseph Fellmy <software@coises.com>, <http://www.coises.com/software/>
//
// This program is free software: you can redistribute it and/or modify it under the terms of the GNU General
// Public License as published by the Free Software Foundation, either version 3 of the License, or at your option
// any later version. See the file LICENSE.

// NPLX: replaces upstream's WindowsScintillaCommon.h: the standard and Scintilla includes, and the helper functions
// which are used throughout Columns++, with Qt in place of the Win32 API.

// NPLX: ported to NotePadLX. Upstream's sources with the Win32 parts rewritten for Qt; what differs from Windows:
// NPLX: - the tabstops for a rectangular paste are set as the caret moves, not when the Paste command is sent;
// NPLX: - an elastic layout slow enough for the progress window is done after the Scintilla notification;
// NPLX: - the check for new releases of the original is off until the user turns it on in the options;
// NPLX: - locale sorting and the dates of a locale use Qt's locale data (CLDR) in place of Windows';
// NPLX: - the characters of a document which is not UTF-8 are read as windows-1252.

#include "ColumnsPlusPlus.h"

#include <QAction>
#include <QClipboard>
#include <QGuiApplication>
#include <QTimer>

// Made at its first use: ExprTk, which it needs, has tables that are initialized with the library
static ColumnsPlusPlusData& data() {
    static ColumnsPlusPlusData instance;
    return instance;
}

static bool bypassNotifications = false;
static bool fileIsOpening = false;
static bool startupOrShutdown = true;
static bool ready = false;

static bool getScintillaPointers() {
    int currentEdit = -1;
    SendMessage(data().nppData._nppHandle, NPPM_GETCURRENTSCINTILLA, 0, reinterpret_cast<LPARAM>(&currentEdit));
    if (currentEdit != 0 && currentEdit != 1) return false;
    data().activeScintilla = currentEdit ? data().nppData._scintillaSecondHandle : data().nppData._scintillaMainHandle;
    if (!data().activeScintilla) return false;
    data().pointerScintilla = SendMessage(data().activeScintilla, static_cast<UINT>(Scintilla::Message::GetDirectPointer), 0, 0);
    data().sci.SetFnPtr(data().directStatusScintilla, data().pointerScintilla);
    data().sci.SetStatus(Scintilla::Status::Ok);  // C-interface code can ignore an error status, which would cause the C++ interface to raise an exception 
    return true;
}

// Runs a command or an event with the notifications it causes bypassed; an exception must not reach the host.
template<class F> static void guarded(F&& function, bool report) {
    if (bypassNotifications) return;
    bypassNotifications = true;
    std::string failure;
    try { if (getScintillaPointers()) function(); }
    catch (const std::exception& e) { failure = e.what(); }
    if (report && !failure.empty()) showError(nullptr, L"The command could not be completed:\n\n" + toWide(failure, CP_UTF8));
    bypassNotifications = false;
}

static void cmdWrap(void (ColumnsPlusPlusData::* cmdFunction)()) {
    guarded([cmdFunction] { (data().*cmdFunction)(); }, true);
}

void ColumnsPlusPlusData::runCommand(const std::function<void()>& command) { guarded(command, true); }

void ColumnsPlusPlusData::selectionMouseUpTimer() {
    QTimer::singleShot(50, QGuiApplication::instance(), [this] {
        if ((QGuiApplication::mouseButtons() & Qt::LeftButton) || bypassNotifications) return selectionMouseUpTimer();
        guarded([this] { afterSelectionMouseUp(); }, false);
        selectionMouseUpTimerActive = false;
    });
}

void ColumnsPlusPlusData::postedLayout() {
    QTimer::singleShot(0, QGuiApplication::instance(), [this] {
        if (bypassNotifications) return postedLayout();
        guarded([this] {
            DocumentData* dd = documents.contains(sci.DocPointer()) ? getDocument() : nullptr;
            if (!dd || !dd->settings.elasticEnabled) return;
            if (dd->elasticAnalysisRequired) analyzeTabstops(*dd);
            reselectRectangularSelection(*dd);
            setTabstops(*dd);
        }, false);
        layoutPosted = false;
    });
}

static ShortcutKey SKUp      { true, true, false, VK_UP    };
static ShortcutKey SKLeft    { true, true, false, VK_LEFT  };
static ShortcutKey SKEnclose { true, true, false, VK_HOME  };
static ShortcutKey SKExtend  { true, true, false, VK_END   };
static ShortcutKey SKRight   { true, true, false, VK_RIGHT };
static ShortcutKey SKDown    { true, true, false, VK_DOWN  };

template<void (ColumnsPlusPlusData::* command)()> static void run() { cmdWrap(command); }

static struct MenuDefinition {
    FuncItem elasticEnabled          = {"Elastic tabstops", run<&ColumnsPlusPlusData::toggleElasticEnabled>, 0, false, nullptr};
    FuncItem elasticProfile          = {"Profile...", run<&ColumnsPlusPlusData::showElasticProfile>, 0, false, nullptr};
    FuncItem separatorElastic        = {"", nullptr, 0, false, nullptr};
    FuncItem search                  = {"Search...", run<&ColumnsPlusPlusData::showSearchDialog>, 0, false, nullptr};
    FuncItem addNumbers              = {"Add numbers...", run<&ColumnsPlusPlusData::addNumbers>, 0, false, nullptr};
    FuncItem averageNumbers          = {"Average numbers...", run<&ColumnsPlusPlusData::averageNumbers>, 0, false, nullptr};
    FuncItem calculate               = {"Calculate...", run<&ColumnsPlusPlusData::calculate>, 0, false, nullptr};
    FuncItem timestamps              = {"Timestamps...", run<&ColumnsPlusPlusData::convertTimestamps>, 0, false, nullptr};
    FuncItem separatorAlign          = {"", nullptr, 0, false, nullptr};
    FuncItem alignLeft               = {"Align left", run<&ColumnsPlusPlusData::alignLeft>, 0, false, nullptr};
    FuncItem alignRight              = {"Align right", run<&ColumnsPlusPlusData::alignRight>, 0, false, nullptr};
    FuncItem alignNumeric            = {"Align numeric", run<&ColumnsPlusPlusData::alignNumeric>, 0, false, nullptr};
    FuncItem alignCustom             = {"Align...", run<&ColumnsPlusPlusData::alignCustom>, 0, false, nullptr};
    FuncItem separatorSort           = {"", nullptr, 0, false, nullptr};
    FuncItem sortAscendingBinary     = {"Sort ascending (binary)", run<&ColumnsPlusPlusData::sortAscendingBinary>, 0, false, nullptr};
    FuncItem sortDescendingBinary    = {"Sort descending (binary)", run<&ColumnsPlusPlusData::sortDescendingBinary>, 0, false, nullptr};
    FuncItem sortAscendingLocale     = {"Sort ascending (locale)", run<&ColumnsPlusPlusData::sortAscendingLocale>, 0, false, nullptr};
    FuncItem sortDescendingLocale    = {"Sort descending (locale)", run<&ColumnsPlusPlusData::sortDescendingLocale>, 0, false, nullptr};
    FuncItem sortAscendingNumeric    = {"Sort ascending (numeric)", run<&ColumnsPlusPlusData::sortAscendingNumeric>, 0, false, nullptr};
    FuncItem sortDescendingNumeric   = {"Sort descending (numeric)", run<&ColumnsPlusPlusData::sortDescendingNumeric>, 0, false, nullptr};
    FuncItem sortCustom              = {"Sort...", run<&ColumnsPlusPlusData::sortCustom>, 0, false, nullptr};
    FuncItem separatorConvert        = {"", nullptr, 0, false, nullptr};
    FuncItem convertTabsToSpaces     = {"Convert tabs to spaces", run<&ColumnsPlusPlusData::tabsToSpaces>, 0, false, nullptr};
    FuncItem separatedValuesToTabs   = {"Convert separated values to tabs...", run<&ColumnsPlusPlusData::separatedValuesToTabs>, 0, false, nullptr};
    FuncItem tabsToSeparatedValues   = {"Convert tabs to separated values...", run<&ColumnsPlusPlusData::tabsToSeparatedValues>, 0, false, nullptr};
    FuncItem separatorSettings       = {"", nullptr, 0, false, nullptr};
    FuncItem decimalSeparatorIsComma = {"Decimal separator is comma", run<&ColumnsPlusPlusData::toggleDecimalSeparator>, 0, false, nullptr};
    FuncItem timeFormats             = {"Time formats...", run<&ColumnsPlusPlusData::showTimeFormatsDialog>, 0, false, nullptr};
    FuncItem options                 = {"Options...", run<&ColumnsPlusPlusData::showOptionsDialog>, 0, false, nullptr};
    FuncItem about                   = {"Help/About...", run<&ColumnsPlusPlusData::showAboutDialog>, 0, false, nullptr};
    FuncItem selectUp                = {"Select Up", run<&ColumnsPlusPlusData::selectUp>, 0, false, &SKUp     };
    FuncItem selectLeft              = {"Select Left", run<&ColumnsPlusPlusData::selectLeft>, 0, false, &SKLeft   };
    FuncItem selectRight             = {"Select Right", run<&ColumnsPlusPlusData::selectRight>, 0, false, &SKRight  };
    FuncItem selectDown              = {"Select Down", run<&ColumnsPlusPlusData::selectDown>, 0, false, &SKDown   };
    FuncItem selectEnclose           = {"Enclose Selection", run<&ColumnsPlusPlusData::selectEnclose>, 0, false, &SKEnclose};
    FuncItem selectExtend            = {"Extend Selection", run<&ColumnsPlusPlusData::selectExtend>, 0, false, &SKExtend };
} menuDefinition;

static void setInfoProc(const NppData& nppData) {
    data().nppData = nppData;
    data().directStatusScintilla = reinterpret_cast<Scintilla::FunctionDirect>
        (SendMessage(data().nppData._scintillaMainHandle, static_cast<UINT>(Scintilla::Message::GetDirectStatusFunction), 0, 0));
    data().initializeBuiltinElasticTabstopsProfiles();
    data().loadConfiguration();
}

static void onReady() {
    data().aboutMenuItem            = menuDefinition.about                  ._cmdID;
    data().decimalSeparatorMenuItem = menuDefinition.decimalSeparatorIsComma._cmdID;
    data().elasticEnabledMenuItem   = menuDefinition.elasticEnabled         ._cmdID;
    data().buildSelectionMenu(static_cast<int>((&menuDefinition.about - &menuDefinition.elasticEnabled) + 1),
                            static_cast<int>((&menuDefinition.search - &menuDefinition.elasticEnabled)));
    data().getReleases();
    if (data().showOnMenuBar) data().moveMenuToMenuBar();
    startupOrShutdown = false;
    if (!SendMessage(data().nppData._nppHandle, NPPM_ALLOCATEINDICATOR, 1, reinterpret_cast<LPARAM>(&data().searchData.allocatedIndicator)))
        data().searchData.allocatedIndicator = 0;
    data().searchData.customIndicator = data().searchData.forceUserIndicator || !data().searchData.allocatedIndicator ? data().searchData.userIndicator
                                                                                                                : data().searchData.allocatedIndicator;
    if (data().searchData.indicator < 21) data().searchData.indicator = data().searchData.customIndicator;
    QObject::connect(QGuiApplication::clipboard(), &QClipboard::dataChanged, QGuiApplication::instance(), [] { data().clipboardChanged(); });
    data().clipboardChanged();
    // Delaying the initial bufferActivated call avoids too many layout changes at once
    nplx::post([] {
        ready = true;
        guarded([] { data().bufferActivated(); }, false);
    });
}

static void notified(SCNotification* np) {

    if (bypassNotifications) return;

    bypassNotifications = true;

    const auto* scnp  = reinterpret_cast<const Scintilla::NotificationData*>(np);
    const auto* nmhdr = &np->nmhdr;
    const bool fromView = nmhdr->hwndFrom == data().nppData._scintillaMainHandle || nmhdr->hwndFrom == data().nppData._scintillaSecondHandle;

    try {
        switch (nmhdr->code) {

        case SCN_MODIFIED:
        case SCN_UPDATEUI:
        case SCN_ZOOM:
            if (!fromView || !ready) break;
            data().inNotification = true;
            if      (nmhdr->code == SCN_MODIFIED) data().scnModified(scnp);
            else if (nmhdr->code == SCN_UPDATEUI) data().scnUpdateUI(scnp);
            else                                  data().scnZoom(scnp);
            break;

        case NPPN_BEFORESHUTDOWN:
            startupOrShutdown = true;
            break;

        case NPPN_BUFFERACTIVATED:
            if (!startupOrShutdown && !fileIsOpening && ready && getScintillaPointers()) data().bufferActivated();
            break;

        case NPPN_CANCELSHUTDOWN:
            startupOrShutdown = false;
            break;

        case NPPN_FILEBEFOREOPEN:
            fileIsOpening = true;
            break;

        case NPPN_FILECLOSED:
            data().fileClosed(nmhdr);
            break;

        case NPPN_FILEOPENED:
            fileIsOpening = false;
            data().fileOpened(nmhdr);
            break;

        case NPPN_GLOBALMODIFIED:
            data().modifyAll(nmhdr);
            break;

        case NPPN_READY:
            onReady();
            break;

        case NPPN_SHUTDOWN:
            data().saveConfiguration();
            break;

        }
    }
    catch (const std::exception&) {}

    data().inNotification = false;
    bypassNotifications = false;

}

static LRESULT message(UINT, WPARAM, LPARAM) { return TRUE; }

NPLX_PLUGIN_EXPORT int         getAbiVersion()                            { return NPLX_PLUGIN_ABI_VERSION; }
NPLX_PLUGIN_EXPORT void        setInfo(NppData nppData)                   { nplx::host().setInfo(nppData); setInfoProc(nppData); }
NPLX_PLUGIN_EXPORT const char* getName()                                  { return "Columns++"; }
NPLX_PLUGIN_EXPORT FuncItem*   getFuncsArray(int* n)                      { *n = sizeof(MenuDefinition) / sizeof(FuncItem); return &menuDefinition.elasticEnabled; }
NPLX_PLUGIN_EXPORT void        beNotified(SCNotification* np)             { notified(np); }
NPLX_PLUGIN_EXPORT LRESULT     messageProc(UINT m, WPARAM w, LPARAM l)    { return message(m, w, l); }
