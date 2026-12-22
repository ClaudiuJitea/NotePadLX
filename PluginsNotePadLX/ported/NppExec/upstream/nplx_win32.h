// This file is part of the NotePadLX port of NppExec (GPL-3.0-or-later).
// NPLX: the Win32 API that NppExec's portable code (script engine, options, logger, helpers) uses, on Linux and Qt.
// base.h includes it in place of <windows.h> and <TCHAR.h>.
//   - TCHAR is wchar_t (UTF-32); _T("...") is L"...".
//   - HWND is a NotePadLX handle (NppHandle) or a window of this plugin registered with nplxRegisterWindow().
//   - SendMessage from a worker thread runs on the GUI thread, which blocks the worker until it is done: Win32's
//     sent-message rule. A GUI thread that waits (WaitForSingleObject...) runs those calls while it waits.
//   - Kernel objects (events, threads, files) are HANDLEs of this shim; WaitFor* waits on events and threads.
//   - HMENU is a QMenu* or the QMenuBar* (NPPM_GETMENUHANDLE); the items are QActions whose data() is the command ID.

#pragma once

#include <cerrno>
#include <cstdarg>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <cwchar>
#include <cwctype>
#include <functional>

#include "win32compat.h"

#undef _snwprintf_s
#undef swprintf_s
#undef sprintf_s

// --- types ---

#ifndef __int64
#define __int64 long long
#endif

using CHAR = char;
using WCHAR = wchar_t;
using TCHAR = wchar_t;
using SHORT = short;
using USHORT = unsigned short;
using INT = int;
using BOOLEAN = unsigned char;
using LONGLONG = long long;
using ULONGLONG = unsigned long long;
using LONG64 = long long;
using ULONG64 = unsigned long long;
using DWORD64 = unsigned long long;
using ULONG_PTR = uintptr_t;
using DWORD_PTR = uintptr_t;
using PDWORD_PTR = DWORD_PTR*;
using SIZE_T = size_t;
using SSIZE_T = ptrdiff_t;
using LPSTR = char*;
using LPCSTR = const char*;
using LPTSTR = wchar_t*;
using LPCTSTR = const wchar_t*;
using LPVOID = void*;
using LPCVOID = const void*;
using PVOID = void*;
using LPBYTE = BYTE*;
using PBYTE = BYTE*;
using LPDWORD = DWORD*;
using PDWORD = DWORD*;
using LPLONG = LONG*;
using LPBOOL = BOOL*;
using LPINT = int*;
using LPWORD = WORD*;
using UINT8 = uint8_t;
using UINT16 = uint16_t;
using UINT32 = uint32_t;
using UINT64 = uint64_t;
using INT32 = int32_t;
using INT64 = int64_t;
using ATOM = WORD;

using HANDLE = void*;
using HWND = void*;
using HMENU = void*;
using HINSTANCE = void*;
using HMODULE = void*;
using HFONT = void*;
using HBRUSH = void*;
using HICON = void*;
using HBITMAP = void*;
using HDC = void*;
using HGDIOBJ = void*;
using HGLOBAL = void*;
using HLOCAL = void*;
using HCURSOR = void*;
using HACCEL = void*;
using FARPROC = void (*)();
using LPHANDLE = HANDLE*;

#define INVALID_HANDLE_VALUE (reinterpret_cast<HANDLE>(static_cast<intptr_t>(-1)))

#define WINAPI
#define CALLBACK
#define APIENTRY
#define __stdcall
#define __cdecl
#define FAR
#define NEAR
#define CONST const
#define VOID void
#define UNREFERENCED_PARAMETER(P) (void)(P)

#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE


#endif

#define __T(x) L##x
#define _T(x) __T(x)
#define TEXT(x) __T(x)

struct SECURITY_ATTRIBUTES
{
	DWORD nLength;
	LPVOID lpSecurityDescriptor;
	BOOL bInheritHandle;
};
using LPSECURITY_ATTRIBUTES = SECURITY_ATTRIBUTES*;
using PSECURITY_ATTRIBUTES = SECURITY_ATTRIBUTES*;

using LPTHREAD_START_ROUTINE = DWORD (*)(LPVOID);
using TIMERPROC = void (*)(HWND, UINT, UINT_PTR, DWORD);
using WNDPROC = LRESULT (*)(HWND, UINT, WPARAM, LPARAM);
using DLGPROC = INT_PTR (*)(HWND, UINT, WPARAM, LPARAM);

struct SYSTEMTIME
{
	WORD wYear;
	WORD wMonth;
	WORD wDayOfWeek;
	WORD wDay;
	WORD wHour;
	WORD wMinute;
	WORD wSecond;
	WORD wMilliseconds;
};

struct WIN32_FIND_DATAW
{
	DWORD dwFileAttributes;
	FILETIME ftCreationTime;
	FILETIME ftLastAccessTime;
	FILETIME ftLastWriteTime;
	DWORD nFileSizeHigh;
	DWORD nFileSizeLow;
	DWORD dwReserved0;
	DWORD dwReserved1;
	WCHAR cFileName[MAX_PATH];
	WCHAR cAlternateFileName[14];
};
using WIN32_FIND_DATA = WIN32_FIND_DATAW;
using LPWIN32_FIND_DATA = WIN32_FIND_DATAW*;

// NPLX: the console font is kept in this Windows structure (with WCHAR = wchar_t, so a font blob saved by Windows'
// NppExec does not load: the default font is used then)
#define LF_FACESIZE 32
struct LOGFONTW
{
	LONG lfHeight;
	LONG lfWidth;
	LONG lfEscapement;
	LONG lfOrientation;
	LONG lfWeight;
	BYTE lfItalic;
	BYTE lfUnderline;
	BYTE lfStrikeOut;
	BYTE lfCharSet;
	BYTE lfOutPrecision;
	BYTE lfClipPrecision;
	BYTE lfQuality;
	BYTE lfPitchAndFamily;
	WCHAR lfFaceName[LF_FACESIZE];
};
using LOGFONT = LOGFONTW;
using LPLOGFONT = LOGFONTW*;
#define FW_NORMAL 400
#define FW_BOLD 700
#define DEFAULT_CHARSET 1
#define ANSI_CHARSET 0
#define OUT_DEFAULT_PRECIS 0
#define CLIP_DEFAULT_PRECIS 0
#define DEFAULT_QUALITY 0
#define DEFAULT_PITCH 0
#define FIXED_PITCH 1
#define FF_DONTCARE 0
#define FF_MODERN 0x30

// --- constants ---

#define INFINITE 0xFFFFFFFF
#define WAIT_OBJECT_0 0
#define WAIT_ABANDONED 0x80
#define WAIT_TIMEOUT 258
#define WAIT_FAILED 0xFFFFFFFF
#define STILL_ACTIVE 259
#define CREATE_SUSPENDED 0x00000004

#define ERROR_SUCCESS 0
#define ERROR_INVALID_FUNCTION 1
#define ERROR_PATH_NOT_FOUND 3
#define ERROR_INVALID_HANDLE 9
#define ERROR_NOT_ENOUGH_MEMORY 12
#define ERROR_ALREADY_EXISTS 183
#define ERROR_BROKEN_PIPE 109
#define ERROR_INSUFFICIENT_BUFFER 122
#define ERROR_NO_MORE_FILES 18
#define ERROR_ENVVAR_NOT_FOUND 203

#define GENERIC_READ 0x80000000
#define GENERIC_WRITE 0x40000000
#define FILE_SHARE_READ 0x00000001
#define FILE_SHARE_WRITE 0x00000002
#define FILE_SHARE_DELETE 0x00000004
#define CREATE_NEW 1
#define CREATE_ALWAYS 2
#define OPEN_EXISTING 3
#define OPEN_ALWAYS 4
#define TRUNCATE_EXISTING 5
#define FILE_BEGIN 0
#define FILE_CURRENT 1
#define FILE_END 2
#define INVALID_FILE_SIZE 0xFFFFFFFF
#define INVALID_SET_FILE_POINTER 0xFFFFFFFF
#define FILE_ATTRIBUTE_ARCHIVE 0x00000020
#define FILE_ATTRIBUTE_TEMPORARY 0x00000100
#define FILE_FLAG_SEQUENTIAL_SCAN 0x08000000
#define FILE_FLAG_BACKUP_SEMANTICS 0x02000000
#define FILE_FLAG_WRITE_THROUGH 0x80000000
#define MOVEFILE_REPLACE_EXISTING 0x1
#define MOVEFILE_COPY_ALLOWED 0x2

#define CF_TEXT 1
#define CF_UNICODETEXT 13
#define GMEM_MOVEABLE 0x0002
#define GMEM_ZEROINIT 0x0040
#define GHND (GMEM_MOVEABLE | GMEM_ZEROINIT)

#define CSTR_LESS_THAN 1
#define CSTR_EQUAL 2
#define CSTR_GREATER_THAN 3
#define LOCALE_USER_DEFAULT 0x0400
#define LOCALE_SYSTEM_DEFAULT 0x0800
#define LOCALE_INVARIANT 0x007f
#define NORM_IGNORECASE 0x00000001
#define SORT_STRINGSORT 0x00001000

#define MB_ERR_INVALID_CHARS 0x00000008
#define WC_NO_BEST_FIT_CHARS 0x00000400
#define CP_THREAD_ACP 3
#define CP_UTF7 65000

#define SW_HIDE 0
#define SW_SHOWNORMAL 1
#define SW_NORMAL 1
#define SW_SHOW 5
#define SW_MINIMIZE 6
#define SW_SHOWNA 8
#define SW_RESTORE 9

#define MF_BYCOMMAND 0x00000000L
#define MF_BYPOSITION 0x00000400L
#define MF_STRING 0x00000000L
#define MF_ENABLED 0x00000000L
#define MF_GRAYED 0x00000001L
#define MF_DISABLED 0x00000002L
#define MF_UNCHECKED 0x00000000L
#define MF_CHECKED 0x00000008L
#define MF_POPUP 0x00000010L
#define MF_SEPARATOR 0x00000800L
#define MFS_GRAYED 0x00000003L
#define MFS_DISABLED MFS_GRAYED
#define MFS_CHECKED MF_CHECKED
#define MFS_ENABLED MF_ENABLED
#define MFS_UNCHECKED MF_UNCHECKED
#define MFT_STRING MF_STRING
#define MFT_SEPARATOR MF_SEPARATOR
#define MIIM_STATE 0x00000001
#define MIIM_ID 0x00000002
#define MIIM_SUBMENU 0x00000004
#define MIIM_TYPE 0x00000010
#define MIIM_DATA 0x00000020
#define MIIM_STRING 0x00000040
#define MIIM_FTYPE 0x00000100

struct MENUITEMINFOW
{
	UINT cbSize;
	UINT fMask;
	UINT fType;
	UINT fState;
	UINT wID;
	HMENU hSubMenu;
	HBITMAP hbmpChecked;
	HBITMAP hbmpUnchecked;
	ULONG_PTR dwItemData;
	LPWSTR dwTypeData;
	UINT cch;
	HBITMAP hbmpItem;
};
using MENUITEMINFO = MENUITEMINFOW;
using LPMENUITEMINFO = MENUITEMINFOW*;

#define WM_NULL 0x0000
#define WM_DESTROY 0x0002
#define WM_SIZE 0x0005
#define WM_SETFOCUS 0x0007
#define WM_SETREDRAW 0x000B
#define WM_SETTEXT 0x000C
#define WM_GETTEXT 0x000D
#define WM_GETTEXTLENGTH 0x000E
#define WM_CLOSE 0x0010
#define WM_QUIT 0x0012
#define WM_SHOWWINDOW 0x0018
#define WM_NOTIFY 0x004E
#define WM_KEYDOWN 0x0100
#define WM_CHAR 0x0102
#define WM_INITDIALOG 0x0110
#define WM_SYSCOMMAND 0x0112
#define WM_TIMER 0x0113
#define WM_COPYDATA 0x004A
#define SC_CLOSE 0xF060

// the rich edit messages that NppExec sends to the console (see CAnyRichEdit.cpp)
#define EM_GETSEL 0x00B0
#define EM_SETSEL 0x00B1
#define EM_SCROLLCARET 0x00B7
#define EM_GETLINECOUNT 0x00BA
#define EM_LINEINDEX 0x00BB
#define EM_LINELENGTH 0x00C1
#define EM_REPLACESEL 0x00C2
#define EM_GETLINE 0x00C4
#define EM_LIMITTEXT 0x00C5
#define EM_SETREADONLY 0x00CF
#define EM_LINEFROMCHAR 0x00C9
#define EM_GETMODIFY 0x00B8
#define EM_SETMODIFY 0x00B9
#define EM_LINESCROLL 0x00B6
#define EM_EXGETSEL (WM_USER + 52)
#define EM_EXLIMITTEXT (WM_USER + 53)
#define EM_EXLINEFROMCHAR (WM_USER + 54)
#define EM_EXSETSEL (WM_USER + 55)
#define EM_GETCHARFORMAT (WM_USER + 58)
#define EM_GETEVENTMASK (WM_USER + 59)
#define EM_GETTEXTRANGE (WM_USER + 75)
#define EM_SETBKGNDCOLOR (WM_USER + 67)
#define EM_SETCHARFORMAT (WM_USER + 68)
#define EM_SETEVENTMASK (WM_USER + 69)
#define EM_STREAMOUT (WM_USER + 74)
#define EM_GETTEXTLENGTHEX (WM_USER + 95)
#define EM_SETLANGOPTIONS (WM_USER + 120)
#define EM_GETLANGOPTIONS (WM_USER + 121)
#define EM_SETTEXTMODE (WM_USER + 89)

#define SCF_DEFAULT 0x0000
#define SCF_SELECTION 0x0001
#define SCF_ALL 0x0004
#define CFM_BOLD 0x00000001
#define CFM_ITALIC 0x00000002
#define CFM_UNDERLINE 0x00000004
#define CFM_STRIKEOUT 0x00000008
#define CFM_PROTECTED 0x00000010
#define CFM_COLOR 0x40000000
#define CFM_SIZE 0x80000000
#define CFM_FACE 0x20000000
#define CFM_CHARSET 0x08000000
#define CFM_BACKCOLOR 0x04000000
#define CFE_PROTECTED 0x00000010
#define CFM_EFFECTS (CFM_BOLD | CFM_ITALIC | CFM_UNDERLINE | CFM_COLOR | CFM_STRIKEOUT)
#define CFE_BOLD 0x00000001
#define CFE_ITALIC 0x00000002
#define CFE_UNDERLINE 0x00000004
#define CFE_STRIKEOUT 0x00000008
#define CFE_AUTOCOLOR 0x40000000
#define GTL_DEFAULT 0
#define GTL_PRECISE 2
#define GTL_NUMCHARS 8
#define GTL_USECRLF 1
#define SF_TEXT 0x0001
#define SF_RTF 0x0002
#define SF_UNICODE 0x0010
#define IMF_AUTOFONT 0x0002
#define IMF_DUALFONT 0x0080
#define ENM_KEYEVENTS 0x00010000
#define ENM_MOUSEEVENTS 0x00020000
#define ENM_CHANGE 0x00000001
#define ENM_SELCHANGE 0x00080000

struct CHARRANGE
{
	LONG cpMin;
	LONG cpMax;
};

struct CHARFORMATW
{
	UINT cbSize;
	DWORD dwMask;
	DWORD dwEffects;
	LONG yHeight;
	LONG yOffset;
	COLORREF crTextColor;
	BYTE bCharSet;
	BYTE bPitchAndFamily;
	WCHAR szFaceName[LF_FACESIZE];
};
using CHARFORMAT = CHARFORMATW;
using CHARFORMAT2 = CHARFORMATW;

struct GETTEXTLENGTHEX
{
	DWORD flags;
	UINT codepage;
};

struct TEXTRANGEW
{
	CHARRANGE chrg;
	LPWSTR lpstrText;
};
using TEXTRANGE = TEXTRANGEW;

using EDITSTREAMCALLBACK = DWORD (*)(DWORD_PTR, LPBYTE, LONG, LONG*);
struct EDITSTREAM
{
	DWORD_PTR dwCookie;
	DWORD dwError;
	EDITSTREAMCALLBACK pfnCallback;
};

#define COLOR_WINDOW 5
#define COLOR_WINDOWTEXT 8
#define COLOR_HIGHLIGHT 13
#define COLOR_BTNFACE 15
#define COLOR_GRAYTEXT 17
#define COLOR_3DFACE COLOR_BTNFACE

// --- strings ---

int nplxMsFormatW(wchar_t* buf, size_t size, const wchar_t* fmt, va_list args); // MS %s/%c/%S/I64 in wide formats
int nplxMsFormatA(char* buf, size_t size, const char* fmt, va_list args);       // MS I64 in narrow formats

int wsprintfW(LPWSTR buf, LPCWSTR fmt, ...);
int wsprintfA(LPSTR buf, LPCSTR fmt, ...);
#define wsprintf wsprintfW
int wvsprintfW(LPWSTR buf, LPCWSTR fmt, va_list args);
#define wvsprintf wvsprintfW
int wvsprintfA(LPSTR buf, LPCSTR fmt, va_list args);
int swprintf_s(wchar_t* buf, size_t size, const wchar_t* fmt, ...);
template<size_t N> int swprintf_s(wchar_t (&buf)[N], const wchar_t* fmt, ...)
{
	va_list args;
	va_start(args, fmt);
	const int n = nplxMsFormatW(buf, N, fmt, args);
	va_end(args);
	return n;
}
int _snwprintf_s(wchar_t* buf, size_t size, size_t count, const wchar_t* fmt, ...);
int _vsnwprintf_s(wchar_t* buf, size_t size, size_t count, const wchar_t* fmt, va_list args);
int sprintf_s(char* buf, size_t size, const char* fmt, ...);
template<size_t N> int sprintf_s(char (&buf)[N], const char* fmt, ...)
{
	va_list args;
	va_start(args, fmt);
	const int n = nplxMsFormatA(buf, N, fmt, args);
	va_end(args);
	return n;
}
int _snprintf_s(char* buf, size_t size, size_t count, const char* fmt, ...);

inline LPWSTR lstrcpyW(LPWSTR dst, LPCWSTR src) { return ::wcscpy(dst, src); }
inline LPWSTR lstrcatW(LPWSTR dst, LPCWSTR src) { return ::wcscat(dst, src); }
inline LPWSTR lstrcpynW(LPWSTR dst, LPCWSTR src, int n)
{
	if (n <= 0)
		return dst;
	int i = 0;
	for (; i < n - 1 && src[i]; ++i)
		dst[i] = src[i];
	dst[i] = 0;
	return dst;
}
#define lstrcpy lstrcpyW
#define lstrcat lstrcatW
#define lstrcpyn lstrcpynW
#define lstrlenW lstrlen
#define lstrcmpiW lstrcmpi
#define lstrcmpW lstrcmp
inline int lstrlenA(LPCSTR s) { return s ? static_cast<int>(::strlen(s)) : 0; }
inline LPSTR lstrcpyA(LPSTR dst, LPCSTR src) { return ::strcpy(dst, src); }
inline LPSTR lstrcatA(LPSTR dst, LPCSTR src) { return ::strcat(dst, src); }
inline int lstrcmpA(LPCSTR a, LPCSTR b) { return ::strcmp(a, b); }
inline int lstrcmpiA(LPCSTR a, LPCSTR b) { return ::strcasecmp(a, b); }
inline LPSTR lstrcpynA(LPSTR dst, LPCSTR src, int n)
{
	if (n <= 0)
		return dst;
	int i = 0;
	for (; i < n - 1 && src[i]; ++i)
		dst[i] = src[i];
	dst[i] = 0;
	return dst;
}

inline LPWSTR CharUpper(LPWSTR s) { return CharUpperW(s); }
inline LPWSTR CharLower(LPWSTR s) { return CharLowerW(s); }
DWORD CharUpperBuffW(LPWSTR s, DWORD n);
DWORD CharLowerBuffW(LPWSTR s, DWORD n);
#define CharUpperBuff CharUpperBuffW
#define CharLowerBuff CharLowerBuffW
#define IsCharAlpha IsCharAlphaW
#define IsCharAlphaNumeric IsCharAlphaNumericW
#define IsCharLower IsCharLowerW
#define IsCharUpper IsCharUpperW
int CompareStringW(DWORD locale, DWORD flags, LPCWSTR a, int na, LPCWSTR b, int nb);
#define CompareString CompareStringW

#define _tcslen wcslen
#define _tcscpy wcscpy
#define _tcsncpy wcsncpy
#define _tcscat wcscat
#define _tcscmp wcscmp
#define _tcsncmp wcsncmp
#define _tcsicmp _wcsicmp
#define _tcsnicmp _wcsnicmp
#define _tcschr wcschr
#define _tcsrchr wcsrchr
#define _tcsstr wcsstr
#define _tcstol wcstol
#define _tcstoul wcstoul
#define _tcstod wcstod
#define _tcsftime wcsftime
#define _ttoi _wtoi
#define _ttoi64 _wtoi64
#define _ttof _wtof
#define _totupper towupper
#define _totlower towlower
#define _istspace iswspace
#define _istdigit iswdigit
#define _istalpha iswalpha
#define _istalnum iswalnum
#define _tprintf wprintf
#define _ftprintf fwprintf
wchar_t* _itow(int value, wchar_t* buf, int radix);
wchar_t* _ltow(long value, wchar_t* buf, int radix);
wchar_t* _ultow(unsigned long value, wchar_t* buf, int radix);
wchar_t* _i64tow(long long value, wchar_t* buf, int radix);
wchar_t* _ui64tow(unsigned long long value, wchar_t* buf, int radix);
char* _itoa(int value, char* buf, int radix);
#define _itot _itow
#define _ltot _ltow
#define _ultot _ultow
#define _i64tot _i64tow
#define _ui64tot _ui64tow

// code pages (iconv; CP_ACP and CP_OEMCP are UTF-8 on Linux)
int MultiByteToWideChar(UINT codePage, DWORD flags, LPCSTR src, int srcLen, LPWSTR dst, int dstLen);
int WideCharToMultiByte(UINT codePage, DWORD flags, LPCWSTR src, int srcLen, LPSTR dst, int dstLen,
		LPCSTR defaultChar, LPBOOL usedDefaultChar);
UINT GetACP();
UINT GetOEMCP();
BOOL IsValidCodePage(UINT codePage);

// --- memory ---

#define ZeroMemory(p, n) std::memset((p), 0, (n))
#define SecureZeroMemory(p, n) std::memset((p), 0, (n))
#define CopyMemory(d, s, n) std::memcpy((d), (s), (n))
#define MoveMemory(d, s, n) std::memmove((d), (s), (n))
#define FillMemory(d, n, v) std::memset((d), (v), (n))
HLOCAL LocalAlloc(UINT flags, SIZE_T bytes);
HLOCAL LocalFree(HLOCAL mem);
HGLOBAL GlobalAlloc(UINT flags, SIZE_T bytes);
HGLOBAL GlobalFree(HGLOBAL mem);
LPVOID GlobalLock(HGLOBAL mem);
BOOL GlobalUnlock(HGLOBAL mem);
SIZE_T GlobalSize(HGLOBAL mem);

// --- errors and time ---

DWORD GetLastError();
void SetLastError(DWORD err);
DWORD GetTickCount();
ULONGLONG GetTickCount64();
void GetLocalTime(SYSTEMTIME* st);
void GetSystemTime(SYSTEMTIME* st);
void Sleep(DWORD ms);
void OutputDebugStringW(LPCWSTR s);
void OutputDebugStringA(LPCSTR s);
#define OutputDebugString OutputDebugStringW
#define FORMAT_MESSAGE_ALLOCATE_BUFFER 0x00000100
#define FORMAT_MESSAGE_IGNORE_INSERTS 0x00000200
#define FORMAT_MESSAGE_FROM_SYSTEM 0x00001000
#define LANG_NEUTRAL 0x00
#define SUBLANG_DEFAULT 0x01
#define MAKELANGID(p, s) ((((WORD)(s)) << 10) | (WORD)(p))
DWORD FormatMessageW(DWORD flags, LPCVOID source, DWORD messageId, DWORD languageId, LPWSTR buffer, DWORD size,
		va_list* args);
#define FormatMessage FormatMessageW

// --- kernel objects ---

HANDLE CreateEventW(LPSECURITY_ATTRIBUTES sa, BOOL manualReset, BOOL initialState, LPCWSTR name);
#define CreateEvent CreateEventW
BOOL SetEvent(HANDLE event);
BOOL ResetEvent(HANDLE event);
HANDLE CreateThread(LPSECURITY_ATTRIBUTES sa, SIZE_T stackSize, LPTHREAD_START_ROUTINE start, LPVOID param,
		DWORD flags, LPDWORD threadId);
DWORD ResumeThread(HANDLE thread);
BOOL GetExitCodeThread(HANDLE thread, LPDWORD exitCode);
BOOL TerminateThread(HANDLE thread, DWORD exitCode);
DWORD GetThreadId(HANDLE thread);
DWORD GetCurrentThreadId();
DWORD GetCurrentProcessId();
HANDLE GetCurrentProcess();
BOOL CloseHandle(HANDLE handle);
BOOL DuplicateHandle(HANDLE srcProcess, HANDLE src, HANDLE dstProcess, LPHANDLE dst, DWORD access, BOOL inherit,
		DWORD options);
#define DUPLICATE_SAME_ACCESS 0x00000002
DWORD WaitForSingleObject(HANDLE handle, DWORD ms);
DWORD WaitForMultipleObjects(DWORD count, const HANDLE* handles, BOOL waitAll, DWORD ms);

// a kernel object that a plugin-side class signals (the child process of ChildProcess.cpp)
HANDLE nplxCreateWaitable();
void nplxSignal(HANDLE waitable, DWORD exitCode);

struct CRITICAL_SECTION
{
	void* impl;
};
using LPCRITICAL_SECTION = CRITICAL_SECTION*;
void InitializeCriticalSection(CRITICAL_SECTION* cs);
BOOL InitializeCriticalSectionAndSpinCount(CRITICAL_SECTION* cs, DWORD spin);
void DeleteCriticalSection(CRITICAL_SECTION* cs);
void EnterCriticalSection(CRITICAL_SECTION* cs);
BOOL TryEnterCriticalSection(CRITICAL_SECTION* cs);
void LeaveCriticalSection(CRITICAL_SECTION* cs);

inline LONG InterlockedIncrement(volatile LONG* p) { return __atomic_add_fetch(p, 1, __ATOMIC_SEQ_CST); }
inline LONG InterlockedDecrement(volatile LONG* p) { return __atomic_sub_fetch(p, 1, __ATOMIC_SEQ_CST); }
inline LONG InterlockedExchange(volatile LONG* p, LONG v) { return __atomic_exchange_n(p, v, __ATOMIC_SEQ_CST); }
inline LONG InterlockedExchangeAdd(volatile LONG* p, LONG v) { return __atomic_fetch_add(p, v, __ATOMIC_SEQ_CST); }
inline LONG InterlockedCompareExchange(volatile LONG* p, LONG exchange, LONG comparand)
{
	__atomic_compare_exchange_n(p, &comparand, exchange, false, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
	return comparand;
}
template<typename T> inline T* InterlockedCompareExchangePointer(T* volatile* p, T* exchange, T* comparand)
{
	__atomic_compare_exchange_n(p, &comparand, exchange, false, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
	return comparand;
}

// --- timers (on the GUI thread) ---

UINT_PTR SetTimer(HWND hwnd, UINT_PTR id, UINT ms, TIMERPROC proc);
BOOL KillTimer(HWND hwnd, UINT_PTR id);

// --- files and folders ---

HANDLE CreateFileW(LPCWSTR name, DWORD access, DWORD share, LPSECURITY_ATTRIBUTES sa, DWORD creation, DWORD flags,
		HANDLE templateFile);
#define CreateFile CreateFileW
BOOL ReadFile(HANDLE file, LPVOID buf, DWORD toRead, LPDWORD read, void* overlapped);
BOOL WriteFile(HANDLE file, LPCVOID buf, DWORD toWrite, LPDWORD written, void* overlapped);
BOOL FlushFileBuffers(HANDLE file);
DWORD GetFileSize(HANDLE file, LPDWORD high);
DWORD SetFilePointer(HANDLE file, LONG distance, LONG* distanceHigh, DWORD method);
BOOL SetEndOfFile(HANDLE file);
BOOL GetFileTime(HANDLE file, FILETIME* creation, FILETIME* access, FILETIME* write);
BOOL SetFileTime(HANDLE file, const FILETIME* creation, const FILETIME* access, const FILETIME* write);
DWORD GetFileAttributesW(LPCWSTR name);
#define GetFileAttributes GetFileAttributesW
BOOL SetFileAttributesW(LPCWSTR name, DWORD attributes);
#define SetFileAttributes SetFileAttributesW
BOOL CopyFileW(LPCWSTR src, LPCWSTR dst, BOOL failIfExists);
#define CopyFile CopyFileW
BOOL MoveFileW(LPCWSTR src, LPCWSTR dst);
#define MoveFile MoveFileW
BOOL MoveFileExW(LPCWSTR src, LPCWSTR dst, DWORD flags);
#define MoveFileEx MoveFileExW
BOOL DeleteFileW(LPCWSTR name);
#define DeleteFile DeleteFileW
BOOL CreateDirectoryW(LPCWSTR name, LPSECURITY_ATTRIBUTES sa);
#define CreateDirectory CreateDirectoryW
BOOL RemoveDirectoryW(LPCWSTR name);
#define RemoveDirectory RemoveDirectoryW
HANDLE FindFirstFileW(LPCWSTR pattern, WIN32_FIND_DATAW* data);
#define FindFirstFile FindFirstFileW
BOOL FindNextFileW(HANDLE find, WIN32_FIND_DATAW* data);
#define FindNextFile FindNextFileW
BOOL FindClose(HANDLE find);
DWORD GetTempPathW(DWORD size, LPWSTR buf);
#define GetTempPath GetTempPathW
DWORD GetCurrentDirectoryW(DWORD size, LPWSTR buf);
#define GetCurrentDirectory GetCurrentDirectoryW
BOOL SetCurrentDirectoryW(LPCWSTR dir);
#define SetCurrentDirectory SetCurrentDirectoryW
DWORD GetFullPathNameW(LPCWSTR name, DWORD size, LPWSTR buf, LPWSTR* filePart);
#define GetFullPathName GetFullPathNameW
DWORD SearchPathW(LPCWSTR path, LPCWSTR name, LPCWSTR ext, DWORD size, LPWSTR buf, LPWSTR* filePart);
#define SearchPath SearchPathW
DWORD GetModuleFileNameW(HMODULE module, LPWSTR buf, DWORD size);
#define GetModuleFileName GetModuleFileNameW
HMODULE GetModuleHandleW(LPCWSTR name);
#define GetModuleHandle GetModuleHandleW
DWORD GetEnvironmentVariableW(LPCWSTR name, LPWSTR buf, DWORD size);
#define GetEnvironmentVariable GetEnvironmentVariableW
BOOL SetEnvironmentVariableW(LPCWSTR name, LPCWSTR value);
#define SetEnvironmentVariable SetEnvironmentVariableW
DWORD ExpandEnvironmentStringsW(LPCWSTR src, LPWSTR dst, DWORD size);
#define ExpandEnvironmentStrings ExpandEnvironmentStringsW

LPWSTR PathFindFileNameW(LPCWSTR path);
#define PathFindFileName PathFindFileNameW
LPWSTR PathFindExtensionW(LPCWSTR path);
#define PathFindExtension PathFindExtensionW
BOOL PathIsRootW(LPCWSTR path);
#define PathIsRoot PathIsRootW
BOOL PathIsDirectoryW(LPCWSTR path);
#define PathIsDirectory PathIsDirectoryW
BOOL PathFileExistsW(LPCWSTR path);
#define PathFileExists PathFileExistsW
int PathGetDriveNumberW(LPCWSTR path);
#define PathGetDriveNumber PathGetDriveNumberW
BOOL PathIsRelativeW(LPCWSTR path);
#define PathIsRelative PathIsRelativeW

// private-profile INI files (UTF-8; a UTF-16 file written by Windows is read too)
DWORD GetPrivateProfileStringW(LPCWSTR section, LPCWSTR key, LPCWSTR def, LPWSTR buf, DWORD size, LPCWSTR file);
#define GetPrivateProfileString GetPrivateProfileStringW
UINT GetPrivateProfileIntW(LPCWSTR section, LPCWSTR key, INT def, LPCWSTR file);
#define GetPrivateProfileInt GetPrivateProfileIntW
BOOL WritePrivateProfileStringW(LPCWSTR section, LPCWSTR key, LPCWSTR value, LPCWSTR file);
#define WritePrivateProfileString WritePrivateProfileStringW
DWORD GetPrivateProfileSectionW(LPCWSTR section, LPWSTR buf, DWORD size, LPCWSTR file);
#define GetPrivateProfileSection GetPrivateProfileSectionW

// --- clipboard ---

BOOL OpenClipboard(HWND owner);
BOOL CloseClipboard();
BOOL EmptyClipboard();
HANDLE GetClipboardData(UINT format);
HANDLE SetClipboardData(UINT format, HANDLE mem);
BOOL IsClipboardFormatAvailable(UINT format);

// --- windows, messages and menus ---

LRESULT SendMessageW(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
#define SendMessage SendMessageW
#define SendMessageA SendMessageW
BOOL PostMessageW(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
#define PostMessage PostMessageW
LRESULT SendMessageTimeoutW(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam, UINT flags, UINT timeout,
		PDWORD_PTR result);
#define SendMessageTimeout SendMessageTimeoutW
#define SMTO_NORMAL 0
#define SMTO_ABORTIFHUNG 2

// a window of this plugin: its messages go to the handler (on the GUI thread)
void nplxRegisterWindow(HWND hwnd, std::function<LRESULT(UINT, WPARAM, LPARAM)> handler);
void nplxUnregisterWindow(HWND hwnd);
// runs f on the GUI thread and waits for it (directly when called on the GUI thread)
void nplxCallOnGui(const std::function<void()>& f);
// runs f on the GUI thread later
void nplxPostToGui(std::function<void()> f);
bool nplxIsGuiThread();
// runs the calls that worker threads wait for (the GUI thread does it when it waits)
void nplxRunSentCalls();

BOOL IsWindow(HWND hwnd);
BOOL IsWindowVisible(HWND hwnd);
BOOL IsWindowEnabled(HWND hwnd);
BOOL EnableWindow(HWND hwnd, BOOL enable);
BOOL ShowWindow(HWND hwnd, int cmd);
HWND SetFocus(HWND hwnd);
HWND GetFocus();
HWND GetForegroundWindow();
BOOL SetForegroundWindow(HWND hwnd);
HWND GetParent(HWND hwnd);
BOOL IsChild(HWND parent, HWND hwnd);
BOOL InvalidateRect(HWND hwnd, const RECT* rect, BOOL erase);
BOOL UpdateWindow(HWND hwnd);
int GetWindowTextW(HWND hwnd, LPWSTR buf, int size);
#define GetWindowText GetWindowTextW
BOOL SetWindowTextW(HWND hwnd, LPCWSTR text);
#define SetWindowText SetWindowTextW
int GetWindowTextLengthW(HWND hwnd);
#define GetWindowTextLength GetWindowTextLengthW
BOOL IsWindowUnicode(HWND hwnd);
BOOL GetWindowRect(HWND hwnd, RECT* rect);
BOOL GetClientRect(HWND hwnd, RECT* rect);
BOOL MoveWindow(HWND hwnd, int x, int y, int width, int height, BOOL repaint);
BOOL BringWindowToTop(HWND hwnd);
HWND SetParent(HWND hwnd, HWND parent);
DWORD GetWindowThreadProcessId(HWND hwnd, LPDWORD processId);

int MessageBoxW(HWND hwnd, LPCWSTR text, LPCWSTR caption, UINT type);
#define MessageBox MessageBoxW
BOOL MessageBeep(UINT type);

HINSTANCE ShellExecuteW(HWND hwnd, LPCWSTR verb, LPCWSTR file, LPCWSTR params, LPCWSTR dir, INT show);
#define ShellExecute ShellExecuteW

HMENU GetSubMenu(HMENU menu, int pos);
int GetMenuItemCount(HMENU menu);
UINT GetMenuItemID(HMENU menu, int pos);
UINT GetMenuState(HMENU menu, UINT id, UINT flags);
int GetMenuStringW(HMENU menu, UINT item, LPWSTR buf, int size, UINT flags);
#define GetMenuString GetMenuStringW
BOOL GetMenuItemInfoW(HMENU menu, UINT item, BOOL byPosition, MENUITEMINFOW* info);
#define GetMenuItemInfo GetMenuItemInfoW
BOOL SetMenuItemInfoW(HMENU menu, UINT item, BOOL byPosition, const MENUITEMINFOW* info);
#define SetMenuItemInfo SetMenuItemInfoW
DWORD CheckMenuItem(HMENU menu, UINT id, UINT check);
BOOL EnableMenuItem(HMENU menu, UINT id, UINT enable);
BOOL ModifyMenuW(HMENU menu, UINT position, UINT flags, UINT_PTR newId, LPCWSTR newItem);
#define ModifyMenu ModifyMenuW
BOOL InsertMenuItemW(HMENU menu, UINT item, BOOL byPosition, const MENUITEMINFOW* info);
#define InsertMenuItem InsertMenuItemW
BOOL AppendMenuW(HMENU menu, UINT flags, UINT_PTR id, LPCWSTR item);
#define AppendMenu AppendMenuW
BOOL RemoveMenu(HMENU menu, UINT position, UINT flags);
BOOL DeleteMenu(HMENU menu, UINT position, UINT flags);
BOOL IsMenu(HMENU menu);
HMENU GetMenu(HWND hwnd);
BOOL DrawMenuBar(HWND hwnd);
// the command a menu item added by InsertMenuItem/AppendMenu runs (NppExec's Macros-menu scripts)
void nplxSetMenuCommandHandler(std::function<void(UINT id)> handler);

COLORREF GetSysColor(int index);

// --- dynamic libraries ---

HMODULE LoadLibraryW(LPCWSTR name);
#define LoadLibrary LoadLibraryW
FARPROC GetProcAddress(HMODULE module, LPCSTR name);
BOOL FreeLibrary(HMODULE module);

// ===== NPLX: dialogs, controls and keys (the console dock and NppExec.cpp) =====

struct NMHDR
{
	HWND hwndFrom;
	UINT_PTR idFrom;
	UINT code;
};
using LPNMHDR = NMHDR*;

struct MSGFILTER
{
	NMHDR nmhdr;
	UINT msg;
	WPARAM wParam;
	LPARAM lParam;
};

struct FINDTEXTW
{
	CHARRANGE chrg;
	LPCWSTR lpstrText;
};
using FINDTEXT = FINDTEXTW;

#define EN_MSGFILTER 0x0700
#define EM_FINDTEXT (WM_USER + 56)
#define EM_FINDTEXTW (WM_USER + 123)
#define EM_SETTARGETDEVICE (WM_USER + 72)
#define EM_GETFIRSTVISIBLELINE 0x00CE
#define FR_DOWN 0x00000001
#define FR_WHOLEWORD 0x00000002
#define FR_MATCHCASE 0x00000004

#define WM_KEYUP 0x0101
#define WM_SYSKEYDOWN 0x0104
#define WM_SYSKEYUP 0x0105
#define WM_SYSCHAR 0x0106
#define WM_LBUTTONDOWN 0x0201
#define WM_LBUTTONUP 0x0202
#define WM_LBUTTONDBLCLK 0x0203
#define WM_MOUSEMOVE 0x0200
#define WM_KILLFOCUS 0x0008
#define WM_SETFONT 0x0030
#define WM_GETFONT 0x0031
#define WM_ACTIVATE 0x0006
#define WM_CTLCOLOREDIT 0x0133
#define WM_CTLCOLORSTATIC 0x0138

#define BM_GETCHECK 0x00F0
#define BM_SETCHECK 0x00F1
#define BST_UNCHECKED 0
#define BST_CHECKED 1
#define BN_CLICKED 0

#define VK_LBUTTON 0x01
#define VK_BACK 0x08
#define VK_TAB 0x09
#define VK_CLEAR 0x0C
#define VK_RETURN 0x0D
#define VK_SHIFT 0x10
#define VK_CONTROL 0x11
#define VK_MENU 0x12
#define VK_PAUSE 0x13
#define VK_CAPITAL 0x14
#define VK_ESCAPE 0x1B
#define VK_SPACE 0x20
#define VK_PRIOR 0x21
#define VK_NEXT 0x22
#define VK_END 0x23
#define VK_HOME 0x24
#define VK_LEFT 0x25
#define VK_UP 0x26
#define VK_RIGHT 0x27
#define VK_DOWN 0x28
#define VK_INSERT 0x2D
#define VK_DELETE 0x2E
#define VK_F1 0x70
#define VK_F2 0x71
#define VK_F3 0x72
#define VK_F4 0x73
#define VK_F5 0x74
#define VK_F6 0x75
#define VK_F7 0x76
#define VK_F8 0x77
#define VK_F9 0x78
#define VK_F10 0x79
#define VK_F11 0x7A
#define VK_F12 0x7B

#define DWLP_MSGRESULT 0
#define GWLP_USERDATA (-21)

// the controls of a window (GetDlgItem)
HWND GetDlgItem(HWND hDlg, int id);
void nplxSetDlgItem(HWND hDlg, int id, HWND hwnd);

// pressed keys and mouse buttons: VK_CONTROL, VK_SHIFT, VK_MENU, VK_LBUTTON (0x8000 when down)
SHORT GetKeyState(int vk);

// per-window values (DWLP_MSGRESULT, GWLP_USERDATA)
LONG_PTR GetWindowLongPtrW(HWND hwnd, int index);
LONG_PTR SetWindowLongPtrW(HWND hwnd, int index, LONG_PTR value);
#define GetWindowLongPtr GetWindowLongPtrW
#define SetWindowLongPtr SetWindowLongPtrW

// a font is its LOGFONTW (HFONT points to a copy)
HFONT CreateFontIndirectW(const LOGFONTW* lf);
#define CreateFontIndirect CreateFontIndirectW
BOOL DeleteObject(void* object);

// ChooseFont as QFontDialog
struct CHOOSEFONTW
{
	DWORD lStructSize;
	HWND hwndOwner;
	void* hDC;
	LOGFONTW* lpLogFont;
	INT iPointSize;
	DWORD Flags;
	COLORREF rgbColors;
	LPARAM lCustData;
	void* lpfnHook;
	LPCWSTR lpTemplateName;
	HINSTANCE hInstance;
	LPWSTR lpszStyle;
	WORD nFontType;
	INT nSizeMin;
	INT nSizeMax;
};
using CHOOSEFONT = CHOOSEFONTW;
#define CF_SCREENFONTS 0x00000001
#define CF_INITTOLOGFONTSTRUCT 0x00000040
#define CF_EFFECTS 0x00000100
#define CF_FIXEDPITCHONLY 0x00004000
BOOL ChooseFontW(CHOOSEFONTW* cf);
#define ChooseFont ChooseFontW

// docking notifications (Notepad++'s Docking.h)
#ifndef DMN_FIRST
#define DMN_FIRST 1050
#define DMN_CLOSE (DMN_FIRST + 1)
#define DMN_DOCK (DMN_FIRST + 2)
#define DMN_FLOAT (DMN_FIRST + 3)
#endif

#ifndef MAKEWPARAM
#define MAKEWPARAM(l, h) (static_cast<WPARAM>(static_cast<DWORD>((static_cast<WORD>(l)) | (static_cast<DWORD>(static_cast<WORD>(h)) << 16))))
#endif

// change notifications of a directory (inotify): a manual-reset event set on a change
#define FILE_NOTIFY_CHANGE_FILE_NAME 0x00000001
#define FILE_NOTIFY_CHANGE_DIR_NAME 0x00000002
#define FILE_NOTIFY_CHANGE_ATTRIBUTES 0x00000004
#define FILE_NOTIFY_CHANGE_SIZE 0x00000008
#define FILE_NOTIFY_CHANGE_LAST_WRITE 0x00000010
HANDLE FindFirstChangeNotificationW(LPCWSTR path, BOOL watchSubtree, DWORD filter);
#define FindFirstChangeNotification FindFirstChangeNotificationW
BOOL FindNextChangeNotification(HANDLE change);
BOOL FindCloseChangeNotification(HANDLE change);
BOOL GetFileSizeEx(HANDLE file, LARGE_INTEGER* size);

// MS swprintf without a size (as upstream's _t_sprintf)
int nplxSwprintf(wchar_t* buf, const wchar_t* fmt, ...);

// ShellExecute's results
#define ERROR_BAD_FORMAT 11
#define SE_ERR_SHARE 26
#define SE_ERR_ASSOCINCOMPLETE 27
#define SE_ERR_DDETIMEOUT 28
#define SE_ERR_DDEFAIL 29
#define SE_ERR_DDEBUSY 30
#define SE_ERR_NOASSOC 31
#define SE_ERR_ACCESSDENIED 5
#define SE_ERR_OOM 8
#define SE_ERR_DLLNOTFOUND 32

// GDI objects: fonts are LOGFONTW copies, brushes COLORREF copies (DeleteObject frees both)
#define ANSI_FIXED_FONT 11
#define SYSTEM_FIXED_FONT 16
#define DEFAULT_GUI_FONT 17
#define CF_FORCEFONTEXIST 0x00010000
#define VK_OEM_3 0xC0
HGDIOBJ GetStockObject(int index);
int GetObjectW(HGDIOBJ object, int size, void* out);
#define GetObject GetObjectW
HBRUSH CreateSolidBrush(COLORREF color);
