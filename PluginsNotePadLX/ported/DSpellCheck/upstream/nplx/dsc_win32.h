// This file is part of the NotePadLX port of DSpellCheck (GPL-2.0-or-later).
// NPLX: the Win32 types and functions upstream's spell-checking core calls, in Linux terms (dsc_win32.cpp).
//   - wchar_t is UTF-32 on Linux: the wide strings stay wide, the files and libraries get UTF-8 paths, and '\' in a
//     wide path is turned into '/' (upstream builds its paths with "\\").
//   - Wide printf formats: MSVC's %s is a wide string in a wide format, glibc's is a narrow one; nplx_wfmt() turns
//     %s into %ls for the wstring_printf/_snwprintf calls of upstream.
//   - INI files: Get/WritePrivateProfileString on UTF-8 files (upstream: UTF-16 with a BOM); a UTF-16 file (copied
//     from Windows) is still read.
//   - Windows handles (HWND, HMENU...) are opaque pointers: a QWidget* for a window, a QMenu* for a menu.
#pragma once

#include "win32compat.h"

#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cwchar>
#include <strings.h>
#include <wctype.h>
#include <string>
#include <string_view>

#define NOMINMAX
#define WINAPI
#define CALLBACK
#define __cdecl
#define _In_
#define _Out_

using HWND = void*;
using HMENU = void*;
using HANDLE = void*;
using HINSTANCE = void*;
using HMODULE = void*;
using HBRUSH = void*;
using HICON = void*;
using HBITMAP = void*;
using HGLOBAL = void*;
using HKEY = void*;
using HFONT = void*;
using HDC = void*;
using CHAR = char;
using WCHAR = wchar_t;
using LPSTR = char*;
using LPCSTR = const char*;
using LPCTSTR = const wchar_t*;
using LPTSTR = wchar_t*;
using LCTYPE = DWORD;
using LCID = DWORD;
using LANGID = WORD;
using FARPROC = void (*)();
using SHORT = short;
using USHORT = unsigned short;
using DWORD_PTR = uintptr_t;
using ULONG_PTR = uintptr_t;
using LPVOID = void*;
using errno_t = int;

#define INVALID_HANDLE_VALUE (reinterpret_cast<HANDLE>(static_cast<intptr_t>(-1)))
#define ERROR_SUCCESS 0
#define ERROR_NO_MORE_FILES 18
#define MAKEWORD(a, b) (static_cast<WORD>((static_cast<BYTE>(a)) | (static_cast<WORD>(static_cast<BYTE>(b)) << 8)))
#define CP_THREAD_ACP 3

// MessageBox flags not in win32compat.h
#ifndef MB_ICONINFORMATION
#define MB_ICONINFORMATION 0x40L
#endif

struct WIN32_FIND_DATA
{
	DWORD dwFileAttributes = 0;
	wchar_t cFileName[MAX_PATH] = {};
};
using WIN32_FIND_DATAW = WIN32_FIND_DATA;

// ---- strings
std::string nplx_path(const wchar_t* path); // wide path -> UTF-8, '\' -> '/'
std::wstring nplx_wfmt(const wchar_t* format); // %s -> %ls (and %S -> %s), for glibc's wide printf
inline int _snwprintf_nplx(wchar_t* buf, size_t size, const wchar_t* format) { return std::swprintf(buf, size, nplx_wfmt(format).c_str()); }
template <typename... Args>
int _snwprintf(wchar_t* buf, size_t size, const wchar_t* format, Args... args)
{
	const std::wstring f = nplx_wfmt(format);
	if (!buf || size == 0)
	{
		// MSVC: the length the result needs; glibc's swprintf can't tell, so measure it in a growing buffer
		std::wstring tmp(256, L'\0');
		for (;;)
		{
			const int n = std::swprintf(tmp.data(), tmp.size(), f.c_str(), args...);
			if (n >= 0)
				return n;
			if (tmp.size() > (1u << 22))
				return -1;
			tmp.resize(tmp.size() * 2);
		}
	}
	return std::swprintf(buf, size, f.c_str(), args...);
}
int MultiByteToWideChar(UINT codePage, DWORD flags, const char* str, int len, wchar_t* out, int outLen);
int WideCharToMultiByte(UINT codePage, DWORD flags, const wchar_t* str, int len, char* out, int outLen, const char* defChar, BOOL* usedDef);
BOOL IsCharUpper(wchar_t c);
BOOL IsCharLower(wchar_t c);
BOOL IsCharAlpha(wchar_t c);
BOOL IsCharAlphaNumeric(wchar_t c);
wchar_t* CharUpper(wchar_t* s); // a character in the low word of the pointer, or a string, as Win32
wchar_t* CharLower(wchar_t* s);
inline int MulDiv(int a, int b, int c) { return c == 0 ? -1 : static_cast<int>((static_cast<int64_t>(a) * b) / c); }
inline int lstrcpy(wchar_t* d, const wchar_t* s) { std::wcscpy(d, s); return 1; }

// ---- files
FILE* _wfopen(const wchar_t* path, const wchar_t* mode);
errno_t _wfopen_s(FILE** fp, const wchar_t* path, const wchar_t* mode);
inline int _fseeki64(FILE* fp, int64_t off, int whence) { return fseeko(fp, off, whence); }
inline int64_t _ftelli64(FILE* fp) { return ftello(fp); }
BOOL PathFileExists(const wchar_t* path);
BOOL PathMatchSpec(const wchar_t* path, const wchar_t* spec); // ';'-separated masks, case-insensitive, on the file name
BOOL PathAppend(wchar_t* path, const wchar_t* more);
BOOL CreateDirectory(const wchar_t* path, void* security);
BOOL DeleteFile(const wchar_t* path);
BOOL MoveFile(const wchar_t* from, const wchar_t* to);
BOOL CopyFile(const wchar_t* from, const wchar_t* to, BOOL failIfExists);
DWORD GetFileAttributes(const wchar_t* path);
BOOL SetFileAttributes(const wchar_t* path, DWORD attributes);
HANDLE FindFirstFile(const wchar_t* spec, WIN32_FIND_DATA* data);
BOOL FindNextFile(HANDLE find, WIN32_FIND_DATA* data);
BOOL FindClose(HANDLE find);
DWORD GetLastError();
DWORD GetTempPath(DWORD size, wchar_t* buf);
wchar_t* _wtmpnam(wchar_t* buf);
bool nplx_same_file(const wchar_t* a, const wchar_t* b); // upstream's CreateFile/GetFileInformationByHandle comparison

// ---- INI
DWORD GetPrivateProfileString(const wchar_t* app, const wchar_t* key, const wchar_t* def, wchar_t* out, DWORD size, const wchar_t* file);
UINT GetPrivateProfileInt(const wchar_t* app, const wchar_t* key, int def, const wchar_t* file);
BOOL WritePrivateProfileString(const wchar_t* app, const wchar_t* key, const wchar_t* value, const wchar_t* file);

// ---- libraries (dlopen)
HMODULE LoadLibrary(const wchar_t* path);
FARPROC GetProcAddress(HMODULE module, const char* name);
BOOL FreeLibrary(HMODULE module);

// ---- UI (Qt; HWND = QWidget*)
int MessageBox(HWND parent, const wchar_t* text, const wchar_t* caption, UINT type);
BOOL GetWindowRect(HWND hwnd, RECT* r);
BOOL GetClientRect(HWND hwnd, RECT* r);
BOOL ClientToScreen(HWND hwnd, POINT* p);
BOOL ScreenToClient(HWND hwnd, POINT* p);
BOOL MoveWindow(HWND hwnd, int x, int y, int w, int h, BOOL repaint);
BOOL GetCursorPos(POINT* p);

// ---- the rest
#define NPLX_WIDE_ENCODING "WCHAR_T"
inline BOOL DeleteObject(void*) { return TRUE; }
#define LOCALE_SENGLISHDISPLAYNAME 0x00000072
#define LOCALE_SLOCALIZEDDISPLAYNAME 0x00000002
#define LOCALE_SNATIVEDISPLAYNAME 0x00000073
#ifndef URL_INDIC
#define URL_INDIC 8 // the host's URL indicator (ScintillaEditView.h)
#endif
#define stricmp strcasecmp
#define _stricmp strcasecmp
#define _wcsnicmp wcsncasecmp
