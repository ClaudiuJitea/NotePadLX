// NotePadLX port of NppVim: the parts of <windows.h> the upstream sources use
#pragma once

#include <chrono>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <string>

#include "win32compat.h"
#include "PluginInterface.h"

#ifndef TEXT
#define TEXT(s) L##s
#endif
using HWND = void*;
using TCHAR = wchar_t;
using HKL = void*;
using HINSTANCE = void*;
using ULONGLONG = unsigned long long;

// ::SendMessage to the editor or to NotePadLX (NppVim.cpp)
LRESULT SendMessage(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);
inline bool IsWindow(HWND h) { return h != nullptr; }

inline DWORD GetTickCount()
{
	return static_cast<DWORD>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
}
inline ULONGLONG GetTickCount64()
{
	return static_cast<ULONGLONG>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
}

// sprintf_s in both forms (win32compat.h makes it snprintf, the three-argument one)
#undef sprintf_s
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wformat-security"
template <size_t N, typename... Args> int sprintf_s(char (&buf)[N], const char* fmt, Args... args) { return std::snprintf(buf, N, fmt, args...); }
template <typename... Args> int sprintf_s(char* buf, size_t n, const char* fmt, Args... args) { return std::snprintf(buf, n, fmt, args...); }
#pragma GCC diagnostic pop

#define VK_BACK 0x08
#define VK_TAB 0x09
#define VK_RETURN 0x0D
#define VK_SHIFT 0x10
#define VK_CONTROL 0x11
#define VK_ESCAPE 0x1B
#define VK_F1 0x70
#define VK_F12 0x7B
#define WM_KEYDOWN 0x0100
#define WM_CHAR 0x0102
#define WM_SETREDRAW 0x000B

#define SendMessageW SendMessage
inline void PathRemoveFileSpecW(wchar_t* path)
{
	if (wchar_t* slash = std::wcsrchr(path, L'/'))
		*(slash == path ? slash + 1 : slash) = L'\0';
}

inline bool PathIsRelativeW(const wchar_t* path) { return !path || path[0] != L'/'; }
inline wchar_t* PathCombineW(wchar_t* dest, const wchar_t* dir, const wchar_t* file)
{
	std::wstring r = dir ? dir : L"";
	if (!r.empty() && r.back() != L'/')
		r += L'/';
	r += file ? file : L"";
	std::wcsncpy(dest, r.c_str(), MAX_PATH - 1);
	dest[MAX_PATH - 1] = 0;
	return dest;
}
BOOL PathFileExistsW(const wchar_t* path);
BOOL SetCurrentDirectoryW(const wchar_t* path);
DWORD GetCurrentDirectoryW(DWORD size, wchar_t* buf);

// NppVim.cpp: what Windows did
std::string nplxPluginDir();
int nplxGetCharBlocking();
void nplxSetIme(HWND hwnd, bool enabled);
void nplxSetClipboard(const std::string& text);
std::string nplxGetClipboard();
void nplxOpenUrl(const wchar_t* url);
bool nplxRunShell(const std::string& cmd, const std::string& dir, const std::string& input, std::string& out, std::string& err, int& exitCode);
void nplxOpenFileNames(wchar_t** names, int count);
