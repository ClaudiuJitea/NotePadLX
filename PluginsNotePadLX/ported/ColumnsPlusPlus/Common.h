// This file is part of Columns++ for Notepad++.
// Copyright 2023, 2024 by Randall Joseph Fellmy <software@coises.com>, <http://www.coises.com/software/>
//
// This program is free software: you can redistribute it and/or modify it under the terms of the GNU General
// Public License as published by the Free Software Foundation, either version 3 of the License, or at your option
// any later version. See the file LICENSE.

// NPLX: replaces upstream's WindowsScintillaCommon.h: the standard and Scintilla includes, and the helper functions
// which are used throughout Columns++, with Qt in place of the Win32 API.

#pragma once

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <functional>
#include <limits>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include <QComboBox>
#include <QDialog>
#include <QString>

#include "NplxPluginKit.h"

#include "Host/ScintillaTypes.h"
#include "Host/ScintillaMessages.h"
#include "Host/ScintillaStructures.h"
#include "Host/ScintillaCall.h"

class QCheckBox;
class QDialogButtonBox;
class QLabel;
class QRadioButton;
class QSpinBox;

using std::isfinite;

typedef NppHandle       HWND;
typedef Sci_NotifyHeader NMHDR;

inline LRESULT SendMessage(HWND h, UINT msg, WPARAM w, LPARAM l) {
    return h == nplx::host().data()._nppHandle ? nplx::host().npp(msg, w, l) : nplx::host().sciOn(h, msg, w, l);
}

inline unsigned long long GetTickCount64() {
    return static_cast<unsigned long long>(std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count());
}


template< class T, class S > constexpr T clamp_cast(const S& v) {
    using s = std::numeric_limits<S>;
    using t = std::numeric_limits<T>;
    if constexpr (!s::is_integer || !t::is_integer) return v;
    else if constexpr (s::is_signed == t::is_signed)
        if constexpr (t::max() >= s::max()) return static_cast<T>(v);
        else return static_cast<T>(std::clamp(v, static_cast<S>(t::min()), static_cast<S>(t::max())));
    else if constexpr (s::is_signed)
        if constexpr (t::max() >= static_cast<uintmax_t>(s::max())) return static_cast<T>(std::max(v, static_cast<S>(0)));
        else return static_cast<T>(std::clamp(v, static_cast<S>(0), static_cast<S>(t::max())));
    else if constexpr (static_cast<uintmax_t>(t::max()) >= s::max()) return static_cast<T>(v);
    else return static_cast<T>(std::min(v, static_cast<S>(t::max())));
}


// NPLX: NotePadLX keeps its documents in UTF-8; a single byte code page is read as windows-1252.
std::string  fromWide(std::wstring_view s, unsigned int codepage);
std::wstring toWide(std::string_view s, unsigned int codepage);

inline QString      qs(const std::wstring& s) { return QString::fromStdWString(s); }
inline QString      qs(const char* s)         { return QString::fromUtf8(s); }
inline std::wstring ws(const QString& s)      { return s.toStdWString(); }

std::wstring lowerCase(const std::wstring& s);
int compareIgnoreCase(const std::wstring& a, const std::wstring& b);


// NPLX: the dialogs (upstream's are Win32 dialog templates and dialog procedures)

QWidget* mainWindow();                                                              // the parent of the plugin's dialogs
void showBalloonTip(QWidget* control, const std::wstring& text);                    // focus on the control and a tip under it
void fillComboHistory(QComboBox* combo, const std::vector<std::wstring>& history);  // latest entry first
std::wstring updateComboHistory(QComboBox* combo, std::vector<std::wstring>& history);
QComboBox* newHistoryCombo(QWidget* parent, const char* objectName, const std::vector<std::wstring>& history);
void showError(QWidget* parent, const std::wstring& text, const char* title = "Columns++");
bool askOkCancel(QWidget* parent, const std::wstring& text, const char* title = "Columns++");
// the OK, Cancel and Help buttons of a dialog; Help opens the help file at the anchor
QDialogButtonBox* dialogButtons(QDialog* dialog, const char* helpAnchor, std::function<bool()> accept);
void showHelp(const char* anchor);

// Runs step() until it returns false, in slices, behind a progress window with a Cancel button.
// step sets position and maximum. True is returned if the user cancelled.
bool progressDialog(const char* objectName, const QString& title, const std::function<bool(long long& position, long long& maximum)>& step);
QString portFile(const char* name);  // a file in the plugin's folder, or an empty string
