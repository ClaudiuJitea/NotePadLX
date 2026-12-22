// NppS3 — Notepad++ plugin for S3-compatible object storage
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Exported plugin entry points, and the Qt helpers of S3Qt.h.
// NPLX: no DllMain (nothing to initialise before setInfo); the menu names are UTF-8.

#include "NppS3Plugin.h"
#include "S3Qt.h"

#include "NplxPluginKit.h"

#include <QApplication>
#include <QMessageBox>
#include <QMetaObject>
#include <QPushButton>
#include <QWidget>

#include <dlfcn.h>

#include <cwchar>
#include <iterator>
#include <vector>

namespace npps3 {

QWidget* MainWindow()
{
    return static_cast<QWidget*>(nplx::host().data()._nppHandle);
}

void PostUi(std::function<void()> fn)
{
    if (QCoreApplication* app = QCoreApplication::instance())
        QMetaObject::invokeMethod(app, std::move(fn), Qt::QueuedConnection);
}

std::string PluginDir()
{
    Dl_info info{};
    dladdr(reinterpret_cast<void*>(&PluginDir), &info);
    const std::string so = info.dli_fname ? info.dli_fname : "";
    const size_t slash = so.rfind('/');
    return slash == std::string::npos ? std::string(".") : so.substr(0, slash);
}

namespace {

// upstream's formats take wide strings with %s (MSVC); glibc's swprintf wants %ls
std::wstring LinuxFormat(const wchar_t* fmt)
{
    std::wstring out;
    for (const wchar_t* p = fmt; *p; ++p)
    {
        out.push_back(*p);
        if (*p != L'%')
            continue;
        if (p[1] == L'%')
        {
            out.push_back(*++p);
            continue;
        }
        if (p[1] == L's')
            out.push_back(L'l');
    }
    return out;
}

std::wstring Format(const wchar_t* fmt, ...)
{
    const std::wstring linuxFmt = LinuxFormat(fmt);
    std::vector<wchar_t> buf(4096);
    va_list args;
    va_start(args, fmt);
    const int n = std::vswprintf(buf.data(), buf.size(), linuxFmt.c_str(), args);
    va_end(args);
    return n < 0 ? std::wstring(fmt) : std::wstring(buf.data(), static_cast<size_t>(n));
}

void Box(QWidget* parent, QMessageBox::Icon icon, const std::wstring& title, const std::wstring& text)
{
    QMessageBox box(icon, Q(title), Q(text), QMessageBox::Ok, parent);
    box.setObjectName(QStringLiteral("NppS3Message"));
    box.exec();
}

} // namespace

std::wstring FormatMsg(const wchar_t* fmt, const std::wstring& arg)
{
    return Format(fmt, arg.c_str());
}

std::wstring FormatMsg(const wchar_t* fmt, const std::wstring& arg, int a, int b)
{
    return Format(fmt, arg.c_str(), a, b);
}

std::wstring FormatMsg(const wchar_t* fmt, int value)
{
    return Format(fmt, value);
}

void Info(QWidget* parent, const std::wstring& title, const std::wstring& text)
{
    Box(parent, QMessageBox::Information, title, text);
}

void Warn(QWidget* parent, const std::wstring& title, const std::wstring& text)
{
    Box(parent, QMessageBox::Warning, title, text);
}

void Error(QWidget* parent, const std::wstring& title, const std::wstring& text)
{
    Box(parent, QMessageBox::Critical, title, text);
}

bool Question(QWidget* parent, const std::wstring& title, const std::wstring& text, bool okCancel, bool defaultNo)
{
    const QMessageBox::StandardButton yes = okCancel ? QMessageBox::Ok : QMessageBox::Yes;
    const QMessageBox::StandardButton no = okCancel ? QMessageBox::Cancel : QMessageBox::No;
    QMessageBox box(okCancel ? QMessageBox::Question : QMessageBox::Warning, Q(title), Q(text), yes | no, parent);
    box.setObjectName(QStringLiteral("NppS3Message"));
    box.setDefaultButton(defaultNo ? no : yes);
    return box.exec() == yes;
}

} // namespace npps3

namespace {

npps3::NppS3Plugin& Plugin()
{
    return npps3::NppS3Plugin::Instance();
}

void CmdShowPanel() { Plugin().CmdShowPanel(); }
void CmdUploadCurrent() { Plugin().CmdUploadCurrent(); }
void CmdProfiles() { Plugin().CmdProfiles(); }
void CmdSettings() { Plugin().CmdSettings(); }
void CmdAbout() { Plugin().CmdAbout(); }

// Registered at load time in English; relabeled with the localized strings
// at NPPN_READY.
FuncItem g_funcItems[5];

} // namespace

NPLX_PLUGIN_EXPORT void setInfo(NppData nppData)
{
    nplx::host().setInfo(nppData);
    Plugin().SetNppData(nppData);
    const struct { const char* name; PFUNCPLUGINCMD fn; } items[] = {
        { "Show S3 Panel", CmdShowPanel },
        { "Upload Current File...", CmdUploadCurrent },
        { "Profiles...", CmdProfiles },
        { "Settings...", CmdSettings },
        { "About NppS3", CmdAbout },
    };
    for (size_t i = 0; i < std::size(items); ++i)
    {
        nplx::setItemName(g_funcItems[i], items[i].name);
        g_funcItems[i]._pFunc = items[i].fn;
    }
}

NPLX_PLUGIN_EXPORT const char* getName()
{
    return "NppS3";
}

NPLX_PLUGIN_EXPORT FuncItem* getFuncsArray(int* count)
{
    *count = static_cast<int>(std::size(g_funcItems));
    return g_funcItems;
}

NPLX_PLUGIN_EXPORT void beNotified(SCNotification* notification)
{
    // The cmd id is assigned after getFuncsArray; captured before READY needs it.
    Plugin().SetShowPanelCmdId(g_funcItems[0]._cmdID);
    Plugin().OnNotification(notification);
}

NPLX_PLUGIN_EXPORT LRESULT messageProc(UINT, WPARAM, LPARAM)
{
    return TRUE;
}

NPLX_PLUGIN_EXPORT int getAbiVersion()
{
    return NPLX_PLUGIN_ABI_VERSION;
}
