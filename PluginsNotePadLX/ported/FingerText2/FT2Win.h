// FingerText2 for NotePadLX (Linux): the few Win32 names upstream's engine (upstream/PluginDefinition.cpp) uses,
// in Linux/Qt terms. TCHAR stays wchar_t, as the NPPM_* path messages take wchar_t on NotePadLX too.
// MIT (upstream FingerText2, Jimmy Pautz).
//
// NPLX: SendMessage goes through NppData::_nppSend (see PluginInterface.h); HWND is the opaque NppHandle.
// NPLX: the private-profile calls read and write the same ini format as Windows (one [section], key=value).
// NPLX: MessageBox becomes a QMessageBox with the same buttons and the same ID* return values.
#pragma once

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <string>

#include "NplxPluginKit.h"

using HWND = NppHandle;
using HANDLE = void*;
using HMENU = void*;
using TCHAR = wchar_t;
using LPSTR = char*;
using LPCSTR = const char*;
#ifndef TEXT
#define FT2_WIDE(x) L##x
#define TEXT(x) FT2_WIDE(x) // two levels, so that TEXT(PLUGIN_NAME) expands the macro first
#endif
#define CALLBACK

extern NppData nppData;
#define SendMessage(h, m, w, l) nppData._nppSend((h), (m), static_cast<WPARAM>(w), (LPARAM)(l))

#ifndef MB_ABORTRETRYIGNORE
#define MB_ABORTRETRYIGNORE  0x00000002L
#endif
#ifndef MB_RETRYCANCEL
#define MB_RETRYCANCEL       0x00000005L
#endif
#ifndef MB_CANCELTRYCONTINUE
#define MB_CANCELTRYCONTINUE 0x00000006L
#endif
#ifndef IDABORT
#define IDABORT 3
#endif
#ifndef IDTRYAGAIN
#define IDTRYAGAIN 10
#endif
#ifndef IDCONTINUE
#define IDCONTINUE 11
#endif
#define MF_BYCOMMAND 0x0000
#define MF_GRAYED    0x0001

// MSVC CRT string helpers on wchar_t
inline wchar_t* _tcscpy(wchar_t* d, const wchar_t* s) { return std::wcscpy(d, s); }
inline wchar_t* _tcscat(wchar_t* d, const wchar_t* s) { return std::wcscat(d, s); }
inline size_t _tcslen(const wchar_t* s) { return std::wcslen(s); }
inline int _tcscmp(const wchar_t* a, const wchar_t* b) { return std::wcscmp(a, b); }
inline const wchar_t* _tcsstr(const wchar_t* a, const wchar_t* b) { return std::wcsstr(a, b); }
template <size_t N> wchar_t* _tcscpy_s(wchar_t (&d)[N], const wchar_t* s) { std::wcsncpy(d, s, N - 1); d[N - 1] = 0; return d; }
template <size_t N> wchar_t* _tcscat_s(wchar_t (&d)[N], const wchar_t* s) { std::wcsncat(d, s, N - std::wcslen(d) - 1); return d; }
inline void _itow_s(int v, wchar_t* buf, size_t n, int) { std::swprintf(buf, n, L"%d", v); }
inline char* _itoa(int v, char* buf, int) { std::sprintf(buf, "%d", v); return buf; }
inline char* _strupr(char* s) { for (char* p = s; *p; ++p) *p = static_cast<char>(std::toupper(static_cast<unsigned char>(*p))); return s; }
inline char* _strlwr(char* s) { for (char* p = s; *p; ++p) *p = static_cast<char>(std::tolower(static_cast<unsigned char>(*p))); return s; }

// files (wchar_t paths are UTF-8 on disk)
std::string nplxPath(const wchar_t* path);
bool PathFileExists(const wchar_t* path);
bool CreateDirectory(const wchar_t* path, void*);
bool CopyFile(const wchar_t* from, const wchar_t* to, bool failIfExists);

// GetPrivateProfileInt/String, WritePrivateProfileString
int GetPrivateProfileInt(const wchar_t* section, const wchar_t* key, int def, const wchar_t* path);
void GetPrivateProfileString(const wchar_t* section, const wchar_t* key, const wchar_t* def, wchar_t* out, int length, const wchar_t* path);
bool WritePrivateProfileString(const wchar_t* section, const wchar_t* key, const wchar_t* value, const wchar_t* path);

int MessageBox(HWND owner, const wchar_t* text, const wchar_t* title, int flags);

// the plugin menu: NPLX EnableMenuItem acts on the plugin's own QAction (hMenu is unused)
void EnableMenuItem(HMENU menu, int cmdID, int flags);

void Sleep(int ms);
void SetFocus(HWND window);
#define ZeroMemory(p, n) std::memset((p), 0, (n))
#define DATE_LONGDATE 0x00000002
