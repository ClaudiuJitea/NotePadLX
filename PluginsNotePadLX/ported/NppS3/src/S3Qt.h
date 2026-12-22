// NppS3 for NotePadLX: what the plugin and its Qt panel and dialogs share in place of Win32.
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QString>

#include <functional>
#include <string>

class QTreeWidgetItem;
class QWidget;

namespace npps3 {

// a tree node of the panel (upstream: a Win32 HTREEITEM)
using HTREEITEM = QTreeWidgetItem*;

// the NotePadLX main window, parent of the dialogs
QWidget* MainWindow();

// runs fn on the GUI thread; safe from the transfer workers (upstream: PostMessage to the panel)
void PostUi(std::function<void()> fn);

// the folder of NppS3.so, where its icons are
std::string PluginDir();

// upstream's printf-style message formats, where %s is a wide string: %s becomes %ls for Linux's swprintf
std::wstring FormatMsg(const wchar_t* fmt, const std::wstring& arg);
std::wstring FormatMsg(const wchar_t* fmt, const std::wstring& arg, int a, int b);
std::wstring FormatMsg(const wchar_t* fmt, int value);

inline QString Q(const std::wstring& s) { return QString::fromStdWString(s); }
inline QString Q(const wchar_t* s) { return QString::fromWCharArray(s); }
inline std::wstring W(const QString& s) { return s.toStdWString(); }

// message boxes with objectNames for the tests: "NppS3Message"; question() true for Yes / OK
void Info(QWidget* parent, const std::wstring& title, const std::wstring& text);
void Warn(QWidget* parent, const std::wstring& title, const std::wstring& text);
void Error(QWidget* parent, const std::wstring& title, const std::wstring& text);
bool Question(QWidget* parent, const std::wstring& title, const std::wstring& text, bool okCancel = false,
              bool defaultNo = true);

} // namespace npps3
