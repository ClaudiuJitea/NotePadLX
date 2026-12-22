// This file is part of the NotePadLX port of NppTextFX2 (GPL-3.0).
// NPLX: the Win32 API that TextFX's code uses, on Linux and Qt. The headers <windows.h>, <shellapi.h>, <shlwapi.h>,
// <shlobj.h>, <tchar.h>, <commctrl.h> and <commdlg.h> of this folder include it.
//   - TextFX is an ANSI build: TCHAR is char, and its "ANSI" text is UTF-8 here.
//   - wchar_t is 4 bytes on Linux; TextFX's "UCS-2" buffers hold one UTF-16 code unit per wchar_t.
//   - HWND is a NotePadLX handle (the main window or a Scintilla view, as NppData gives them) or a QWidget* of this
//     plugin; SendMessage on a Scintilla view is SCI_* through the plugin kit, on the main window NPPM_*.
//   - HMENU is a QMenu* or the QMenuBar*; menu items are QActions whose data() is the command ID.

#pragma once

#include <cctype>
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
#include <strings.h>

#include "win32compat.h"

// --- types ---

using CHAR = char;
using WCHAR = wchar_t;
using TCHAR = char;
using SHORT = short;
using USHORT = unsigned short;
using INT = int;
using BOOLEAN = unsigned char;
using LONGLONG = long long;
using ULONGLONG = unsigned long long;
using ULONG_PTR = uintptr_t;
using DWORD_PTR = uintptr_t;
using SIZE_T = size_t;
using LPSTR = char*;
using LPCSTR = const char*;
using LPTSTR = char*;
using LPCTSTR = const char*;
using LPVOID = void*;
using LPCVOID = const void*;
using PVOID = void*;
using LPBYTE = BYTE*;
using LPDWORD = DWORD*;
using LPINT = int*;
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
using HGLOBAL = void*;
using HCURSOR = void*;
using HACCEL = void*;
using FARPROC = void (*)();
using WNDPROC = LRESULT (*)(HWND, UINT, WPARAM, LPARAM);
using DLGPROC = INT_PTR (*)(HWND, UINT, WPARAM, LPARAM);

#define INVALID_HANDLE_VALUE (reinterpret_cast<HANDLE>(static_cast<intptr_t>(-1)))

#define WINAPI
#define CALLBACK
#define APIENTRY
#define __stdcall
#define __cdecl
#define FAR
#define far
#define NEAR
#define CONST const
#define VOID void
#define UNREFERENCED_PARAMETER(P) (void)(P)

#define TEXT(x) x
#define _T(x) x
#define __TEXT(x) x

#define LOWORD(l) (static_cast<WORD>(static_cast<DWORD_PTR>(l) & 0xffff))
#define HIWORD(l) (static_cast<WORD>((static_cast<DWORD_PTR>(l) >> 16) & 0xffff))
#define LOBYTE(w) (static_cast<BYTE>(static_cast<DWORD_PTR>(w) & 0xff))
#define MAKEWORD(a, b) (static_cast<WORD>((static_cast<BYTE>(a)) | (static_cast<WORD>(static_cast<BYTE>(b)) << 8)))
#define MAKELONG(a, b) (static_cast<LONG>((static_cast<WORD>(a)) | (static_cast<DWORD>(static_cast<WORD>(b)) << 16)))
#define MAKEWPARAM(l, h) (static_cast<WPARAM>(static_cast<DWORD>(MAKELONG(l, h))))
#define MAKELPARAM(l, h) (static_cast<LPARAM>(static_cast<DWORD>(MAKELONG(l, h))))
#define MAKEINTRESOURCE(i) (reinterpret_cast<LPSTR>(static_cast<ULONG_PTR>(static_cast<WORD>(i))))
#define ZeroMemory(p, n) std::memset((p), 0, (n))
#define CopyMemory(d, s, n) std::memcpy((d), (s), (n))
#define MoveMemory(d, s, n) std::memmove((d), (s), (n))
#define FillMemory(d, n, c) std::memset((d), (c), (n))

inline char* itoa(int v, char* buf, int radix)
{
	if (radix == 10)
		std::sprintf(buf, "%d", v);
	else
	{
		char tmp[40];
		unsigned u = static_cast<unsigned>(v);
		int n = 0;
		do
		{
			const unsigned d = u % static_cast<unsigned>(radix);
			tmp[n++] = static_cast<char>(d < 10 ? '0' + d : 'a' + d - 10);
			u /= static_cast<unsigned>(radix);
		} while (u);
		for (int i = 0; i < n; ++i)
			buf[i] = tmp[n - 1 - i];
		buf[n] = '\0';
	}
	return buf;
}
inline char* ultoa(unsigned long v, char* buf, int radix)
{
	char tmp[72];
	int n = 0;
	do
	{
		const unsigned long d = v % static_cast<unsigned long>(radix);
		tmp[n++] = static_cast<char>(d < 10 ? '0' + d : 'a' + d - 10);
		v /= static_cast<unsigned long>(radix);
	} while (v);
	for (int i = 0; i < n; ++i)
		buf[i] = tmp[n - 1 - i];
	buf[n] = '\0';
	return buf;
}
inline int memicmp(const void* a, const void* b, size_t n)
{
	const unsigned char* x = static_cast<const unsigned char*>(a);
	const unsigned char* y = static_cast<const unsigned char*>(b);
	for (size_t i = 0; i < n; ++i)
	{
		const int d = std::tolower(x[i]) - std::tolower(y[i]);
		if (d)
			return d;
	}
	return 0;
}
#define _memicmp memicmp
#define stricmp strcasecmp
#define strnicmp strncasecmp
#define _stricmp strcasecmp
#define _strnicmp strncasecmp
inline char* strupr(char* s)
{
	for (char* p = s; *p; ++p)
		*p = static_cast<char>(std::toupper(static_cast<unsigned char>(*p)));
	return s;
}
inline char* strlwr(char* s)
{
	for (char* p = s; *p; ++p)
		*p = static_cast<char>(std::tolower(static_cast<unsigned char>(*p)));
	return s;
}
#define _snprintf snprintf
#define _vsnprintf vsnprintf
#define _snwprintf swprintf
#define _vsnwprintf vswprintf
#define lstrcpy strcpy
#define lstrcat strcat
#define lstrcpyn(d, s, n) (std::strncpy((d), (s), (n) - 1), (d)[(n) - 1] = '\0', (d))
#define lstrlenA strlen
#define lstrlenW wcslen
#define wsprintf sprintf
#define wvsprintf vsprintf

// --- messages and constants ---

#define WM_NULL 0x0000
#define WM_DESTROY 0x0002
#define WM_SIZE 0x0005
#define WM_SETFOCUS 0x0007
#define WM_KILLFOCUS 0x0008
#define WM_SETTEXT 0x000C
#define WM_GETTEXT 0x000D
#define WM_GETTEXTLENGTH 0x000E
#define WM_CLOSE 0x0010
#define WM_SHOWWINDOW 0x0018
#define WM_ACTIVATE 0x0006
#define WM_NOTIFY 0x004E
#define WM_KEYDOWN 0x0100
#define WM_KEYUP 0x0101
#define WM_CHAR 0x0102
#define WM_SYSKEYDOWN 0x0104
#define WM_SYSCHAR 0x0106
#define WM_INITDIALOG 0x0110
#define WM_SYSCOMMAND 0x0112
#define WM_TIMER 0x0113
#define WM_INITMENU 0x0116
#define WM_INITMENUPOPUP 0x0117
#define WM_MENUSELECT 0x011F
#define WM_CTLCOLOREDIT 0x0133
#define WM_MOUSEMOVE 0x0200
#define WM_LBUTTONDOWN 0x0201
#define WM_LBUTTONUP 0x0202
#define WM_RBUTTONDOWN 0x0204
#define WM_GETDLGCODE 0x0087
#define WM_NCDESTROY 0x0082
#define WM_PASTE 0x0302
#define WM_COPY 0x0301
#define WM_CUT 0x0300
#define WM_CLEAR 0x0303
#define WM_UNDO 0x0304
#define WM_GETMINMAXINFO 0x0024
#define WM_WINDOWPOSCHANGED 0x0047
#define WM_HELP 0x0053
#define DLGC_WANTALLKEYS 0x0004

#define VK_BACK 0x08
#define VK_TAB 0x09
#define VK_RETURN 0x0D
#define VK_SHIFT 0x10
#define VK_CONTROL 0x11
#define VK_MENU 0x12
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
#define VK_F3 0x72
#define VK_F5 0x74
#define VK_CAPITAL 0x14
#define VK_LSHIFT 0xA0
#define VK_RSHIFT 0xA1

#define SW_HIDE 0
#define SW_SHOWNORMAL 1
#define SW_SHOW 5
#define SW_SHOWNA 8
#define SW_RESTORE 9

#define MB_ICONMASK 0x000000F0L
#define MB_TYPEMASK 0x0000000FL
#define MB_RETRYCANCEL 0x00000005L
#define MB_ABORTRETRYIGNORE 0x00000002L
#define MB_DEFBUTTON3 0x00000200L
#define MB_SYSTEMMODAL 0x00001000L
#define MB_TOPMOST 0x00040000L
#define IDABORT 3

#define MF_BYCOMMAND 0x0000
#define MF_BYPOSITION 0x0400
#define MF_ENABLED 0x0000
#define MF_GRAYED 0x0001
#define MF_DISABLED 0x0002
#define MF_UNCHECKED 0x0000
#define MF_CHECKED 0x0008
#define MF_STRING 0x0000
#define MF_POPUP 0x0010
#define MF_SEPARATOR 0x0800
#define MFT_STRING 0x0000
#define MFT_BITMAP 0x0004
#define MFT_MENUBARBREAK 0x0020
#define MFT_MENUBREAK 0x0040
#define MFT_OWNERDRAW 0x0100
#define MFT_RADIOCHECK 0x0200
#define MFT_SEPARATOR 0x0800
#define MFT_RIGHTJUSTIFY 0x4000
#define MFS_GRAYED 0x0003
#define MFS_DISABLED MFS_GRAYED
#define MFS_CHECKED MF_CHECKED
#define MFS_HILITE 0x0080
#define MFS_ENABLED 0x0000
#define MFS_UNCHECKED 0x0000
#define MFS_DEFAULT 0x1000
#define MIIM_STATE 0x0001
#define MIIM_ID 0x0002
#define MIIM_SUBMENU 0x0004
#define MIIM_CHECKMARKS 0x0008
#define MIIM_TYPE 0x0010
#define MIIM_DATA 0x0020
#define MIIM_STRING 0x0040

#define BST_UNCHECKED 0
#define BST_CHECKED 1
#define BM_GETCHECK 0x00F0
#define BM_SETCHECK 0x00F1
#define BN_CLICKED 0

#define CF_TEXT 1
#define CF_UNICODETEXT 13
#define GMEM_MOVEABLE 0x0002
#define GMEM_ZEROINIT 0x0040
#define GMEM_SHARE 0x2000
#define GMEM_DDESHARE GMEM_SHARE
#define GHND (GMEM_MOVEABLE | GMEM_ZEROINIT)

#define GENERIC_READ 0x80000000L
#define GENERIC_WRITE 0x40000000L
#define FILE_SHARE_READ 0x00000001
#define FILE_SHARE_WRITE 0x00000002
#define CREATE_NEW 1
#define CREATE_ALWAYS 2
#define OPEN_EXISTING 3
#define OPEN_ALWAYS 4
#define TRUNCATE_EXISTING 5
#define FILE_FLAG_SEQUENTIAL_SCAN 0x08000000
#define FILE_BEGIN 0
#define FILE_CURRENT 1
#define FILE_END 2
#define INVALID_SET_FILE_POINTER (static_cast<DWORD>(-1))
#define PAGE_READONLY 0x02
#define FILE_MAP_READ 0x0004

#define LOCALE_USER_DEFAULT 0x0400
#define LOCALE_SYSTEM_DEFAULT 0x0800
#define DATE_SHORTDATE 0x00000001
#define DATE_LONGDATE 0x00000002
#define TIME_NOSECONDS 0x00000002

#define SM_CXSCREEN 0
#define SM_CYSCREEN 1
#define SM_CXVSCROLL 2

#define CSIDL_PERSONAL 0x0005
#define CSIDL_FAVORITES 0x0006
#define CSIDL_DESKTOPDIRECTORY 0x0010
#define CSIDL_TEMPLATES 0x0015
#define CSIDL_COMMON_DESKTOPDIRECTORY 0x0019
#define CSIDL_APPDATA 0x001a
#define CSIDL_COMMON_FAVORITES 0x001f
#define CSIDL_INTERNET_CACHE 0x0020
#define CSIDL_COOKIES 0x0021
#define CSIDL_COMMON_APPDATA 0x0023
#define NOERROR 0

#define GWL_WNDPROC (-4)
#define GWLP_WNDPROC (-4)
#define GWL_USERDATA (-21)
#define GWLP_USERDATA (-21)
#define DWLP_USER 0x10

#define HWND_TOP (static_cast<HWND>(nullptr))
#define SWP_NOSIZE 0x0001
#define SWP_NOMOVE 0x0002
#define SWP_NOZORDER 0x0004

// --- structs ---

struct SYSTEMTIME
{
	WORD wYear, wMonth, wDayOfWeek, wDay, wHour, wMinute, wSecond, wMilliseconds;
};

struct WIN32_FIND_DATA
{
	DWORD dwFileAttributes;
	DWORD nFileSizeHigh;
	DWORD nFileSizeLow;
	char cFileName[MAX_PATH];
};
using WIN32_FIND_DATAA = WIN32_FIND_DATA;

struct MENUITEMINFOA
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
	LPSTR dwTypeData;
	UINT cch;
	HBITMAP hbmpItem;
};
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
	wchar_t* dwTypeData;
	UINT cch;
	HBITMAP hbmpItem;
};
using MENUITEMINFO = MENUITEMINFOA;

struct NMHDR
{
	HWND hwndFrom;
	UINT_PTR idFrom;
	UINT code;
};

struct OSVERSIONINFO
{
	DWORD dwOSVersionInfoSize, dwMajorVersion, dwMinorVersion, dwBuildNumber, dwPlatformId;
	char szCSDVersion[128];
};
#define VER_PLATFORM_WIN32_NT 2

struct ITEMIDLIST
{
	int unused;
};

struct INITCOMMONCONTROLSEX
{
	DWORD dwSize, dwICC;
};
#define ICC_WIN95_CLASSES 0x000000FF
#define ICC_USEREX_CLASSES 0x00000200
#define ICC_UPDOWN_CLASS 0x00000010

// --- functions (nplx_win32.cpp) ---

int MessageBox(HWND hWnd, const char* text, const char* caption, UINT type);
int MessageBoxW(HWND hWnd, const wchar_t* text, const wchar_t* caption, UINT type);
#define MessageBoxA MessageBox
BOOL MessageBeep(UINT type);

LRESULT SendMessage(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);
#define SendMessageA SendMessage
#define SendMessageW SendMessage
BOOL PostMessage(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

UINT GetPrivateProfileInt(const char* app, const char* key, int def, const char* file);
DWORD GetPrivateProfileString(const char* app, const char* key, const char* def, char* out, DWORD size, const char* file);
BOOL WritePrivateProfileString(const char* app, const char* key, const char* value, const char* file);

DWORD GetEnvironmentVariable(const char* name, char* buf, DWORD size);
DWORD GetModuleFileName(HMODULE module, char* buf, DWORD size);
DWORD GetTickCount();
void GetLocalTime(SYSTEMTIME* st);
int GetDateFormat(DWORD locale, DWORD flags, const SYSTEMTIME* st, const char* format, char* out, int size);
int GetTimeFormat(DWORD locale, DWORD flags, const SYSTEMTIME* st, const char* format, char* out, int size);
BOOL GetVersionEx(OSVERSIONINFO* vi);
DWORD GetLastError();
HINSTANCE ShellExecute(HWND hwnd, const char* op, const char* file, const char* params, const char* dir, int show);
int GetSystemMetrics(int index);
SHORT GetKeyState(int key);
SHORT GetAsyncKeyState(int key);

// files
HANDLE CreateFile(const char* name, DWORD access, DWORD share, void* security, DWORD disposition, DWORD flags, HANDLE templ);
BOOL ReadFile(HANDLE h, void* buf, DWORD len, DWORD* read, void* overlapped);
BOOL WriteFile(HANDLE h, const void* buf, DWORD len, DWORD* written, void* overlapped);
BOOL CloseHandle(HANDLE h);
DWORD GetFileSize(HANDLE h, DWORD* high);
DWORD SetFilePointer(HANDLE h, LONG dist, LONG* high, DWORD method);
BOOL SetEndOfFile(HANDLE h);
BOOL DeleteFile(const char* name);
HANDLE FindFirstFile(const char* name, WIN32_FIND_DATA* data);
BOOL FindClose(HANDLE h);

// memory
HGLOBAL GlobalAlloc(UINT flags, SIZE_T bytes);
void* GlobalLock(HGLOBAL h);
BOOL GlobalUnlock(HGLOBAL h);
SIZE_T GlobalSize(HGLOBAL h);
HGLOBAL GlobalFree(HGLOBAL h);
BOOL IsBadReadPtr(const void* p, UINT_PTR n);
BOOL IsBadWritePtr(void* p, UINT_PTR n);

// characters (the Unicode-aware towupper/towlower for code points; "ANSI" is ASCII here)
char* CharUpperA(char* s);
char* CharLowerA(char* s);
BOOL IsCharUpperA(char c);
BOOL IsCharLowerA(char c);
BOOL IsCharAlphaA(char c);
BOOL IsCharAlphaNumericA(char c);
#define CharUpper CharUpperA
#define CharLower CharLowerA
#define IsCharUpper IsCharUpperA
#define IsCharLower IsCharLowerA
#define IsCharAlpha IsCharAlphaA
#define IsCharAlphaNumeric IsCharAlphaNumericA
DWORD CharUpperBuffA(char* s, DWORD n);
DWORD CharLowerBuffA(char* s, DWORD n);
DWORD CharUpperBuffW(wchar_t* s, DWORD n);
DWORD CharLowerBuffW(wchar_t* s, DWORD n);
int MultiByteToWideChar(UINT cp, DWORD flags, const char* s, int n, wchar_t* out, int size);
int WideCharToMultiByte(UINT cp, DWORD flags, const wchar_t* s, int n, char* out, int size, const char* def, BOOL* used);
BOOL IsTextUnicode(const void* buf, int len, int* result);

// windows (QWidget*), dialogs and controls
HWND GetDlgItem(HWND dlg, int id);
LRESULT SendDlgItemMessage(HWND dlg, int id, UINT msg, WPARAM w, LPARAM l);
BOOL EnableWindow(HWND hwnd, BOOL enable);
BOOL IsWindowEnabled(HWND hwnd);
BOOL ShowWindow(HWND hwnd, int cmd);
BOOL IsWindowVisible(HWND hwnd);
BOOL SetWindowText(HWND hwnd, const char* text);
#define SetWindowTextA SetWindowText
int GetWindowText(HWND hwnd, char* buf, int size);
#define GetWindowTextA GetWindowText
int GetWindowTextLength(HWND hwnd);
HWND SetFocus(HWND hwnd);
HWND GetFocus();
BOOL SetForegroundWindow(HWND hwnd);
BOOL DestroyWindow(HWND hwnd);
HWND GetParent(HWND hwnd);
BOOL InvalidateRect(HWND hwnd, const RECT* rc, BOOL erase);
BOOL GetWindowRect(HWND hwnd, RECT* rc);
BOOL GetClientRect(HWND hwnd, RECT* rc);
BOOL MoveWindow(HWND hwnd, int x, int y, int w, int h, BOOL repaint);
BOOL ClientToScreen(HWND hwnd, POINT* pt);
BOOL SetRect(RECT* rc, int l, int t, int r, int b);
BOOL CheckRadioButton(HWND dlg, int first, int last, int check);
UINT IsDlgButtonChecked(HWND dlg, int id);
BOOL CheckDlgButton(HWND dlg, int id, UINT check);
HWND GetNextDlgTabItem(HWND dlg, HWND ctl, BOOL previous);
BOOL InitCommonControlsEx(const INITCOMMONCONTROLSEX* icc);
LONG_PTR SetWindowLongPtr(HWND hwnd, int index, LONG_PTR value);
LONG_PTR GetWindowLongPtr(HWND hwnd, int index);
#define SetWindowLong(h, i, v) static_cast<LONG>(SetWindowLongPtr((h), (i), static_cast<LONG_PTR>(v)))
#define GetWindowLong(h, i) static_cast<LONG>(GetWindowLongPtr((h), (i)))
LRESULT CallWindowProc(WNDPROC proc, HWND hwnd, UINT msg, WPARAM w, LPARAM l);
using WNDENUMPROC = BOOL (*)(HWND, LPARAM);
BOOL EnumChildWindows(HWND parent, WNDENUMPROC proc, LPARAM l);

// menus
HMENU GetMenu(HWND hwnd);
DWORD CheckMenuItem(HMENU menu, UINT id, UINT flags);
BOOL EnableMenuItem(HMENU menu, UINT id, UINT flags);
UINT GetMenuState(HMENU menu, UINT id, UINT flags);
int GetMenuItemCount(HMENU menu);
UINT GetMenuItemID(HMENU menu, int pos);
BOOL DrawMenuBar(HWND hwnd);

// clipboard
BOOL OpenClipboard(HWND hwnd);
BOOL CloseClipboard();
BOOL EmptyClipboard();
BOOL IsClipboardFormatAvailable(UINT format);
HANDLE GetClipboardData(UINT format);
HANDLE SetClipboardData(UINT format, HANDLE mem);
UINT RegisterClipboardFormat(const char* name);
UINT EnumClipboardFormats(UINT format);
int GetClipboardFormatName(UINT format, char* buf, int size);
int CountClipboardFormats();

// open and save dialogs (commdlg.h)
using LPOFNHOOKPROC = UINT_PTR (*)(HWND, UINT, WPARAM, LPARAM);
struct OPENFILENAME
{
	DWORD lStructSize;
	HWND hwndOwner;
	HINSTANCE hInstance;
	const char* lpstrFilter;
	char* lpstrCustomFilter;
	DWORD nMaxCustFilter;
	DWORD nFilterIndex;
	char* lpstrFile;
	DWORD nMaxFile;
	char* lpstrFileTitle;
	DWORD nMaxFileTitle;
	const char* lpstrInitialDir;
	const char* lpstrTitle;
	DWORD Flags;
	WORD nFileOffset;
	WORD nFileExtension;
	const char* lpstrDefExt;
	LPARAM lCustData;
	LPOFNHOOKPROC lpfnHook;
	const char* lpTemplateName;
};
using OPENFILENAMEA = OPENFILENAME;
#define OPENFILENAME_SIZE_VERSION_400 sizeof(OPENFILENAME)
#define OFN_READONLY 0x00000001
#define OFN_OVERWRITEPROMPT 0x00000002
#define OFN_HIDEREADONLY 0x00000004
#define OFN_PATHMUSTEXIST 0x00000800
#define OFN_FILEMUSTEXIST 0x00001000
#define OFN_EXPLORER 0x00080000
BOOL GetOpenFileName(OPENFILENAME* ofn);
BOOL GetSaveFileName(OPENFILENAME* ofn);

// shell folders
long SHGetSpecialFolderLocation(HWND hwnd, int folder, ITEMIDLIST** pidl);
BOOL SHGetPathFromIDList(const ITEMIDLIST* pidl, char* path);

// NPLX: the plugin's module handle (GetModuleFileName(g_hInstance))
extern HINSTANCE g_nplxModule;

// --- dialogs (dlgs.h, commctrl.h): the Qt dialogs of nplx_findreplace.cpp give their controls these IDs ---

#define psh1 0x0400
#define chx1 0x0410
#define rad1 0x0420
#define stc1 0x0440
#define cmb1 0x0470
#define edt1 0x0480

#define WM_SETREDRAW 0x000B
#define WM_MOVE 0x0003
#define SIZE_RESTORED 0
#define SIZE_MAXIMIZED 2
#define SW_MAXIMIZE 3
#define EN_CHANGE 0x0300
#define CBN_SELENDOK 9
#define EM_LIMITTEXT 0x00C5
#define CB_GETCURSEL 0x0147
#define CB_SETCURSEL 0x014E
#define CB_ADDSTRING 0x0143
#define CB_RESETCONTENT 0x014B
#define CB_GETLBTEXT 0x0148
#define CB_GETLBTEXTLEN 0x0149
#define UDM_SETBUDDY (WM_USER + 105)
#define UDM_SETRANGE32 (WM_USER + 111)
#define OFN_NOCHANGEDIR 0x00000008

struct MINMAXINFO
{
	POINT ptReserved, ptMaxSize, ptMaxPosition, ptMinTrackSize, ptMaxTrackSize;
};
using LPMINMAXINFO = MINMAXINFO*;

// a dialog made by the builder registered for its template name (nplx_findreplace.cpp: "REPLACEDLG1"); the dialog
// procedure gets WM_INITDIALOG, WM_COMMAND (BN_CLICKED, EN_CHANGE, CBN_SELENDOK), WM_NOTIFY (its Scintilla edits)
// and WM_DESTROY
HWND CreateDialogParamA(HINSTANCE inst, const char* templ, HWND owner, DLGPROC proc, LPARAM param);

// ComboBoxEx: only in code that NPLX does not run (g_fISNT is FALSE in Popfind.cpp)
struct COMBOBOXEXITEMA
{
	UINT mask;
	INT_PTR iItem;
	char* pszText;
	int cchTextMax, iImage, iSelectedImage, iOverlay, iIndent;
	LPARAM lParam;
};
struct COMBOBOXEXITEMW
{
	UINT mask;
	INT_PTR iItem;
	wchar_t* pszText;
	int cchTextMax, iImage, iSelectedImage, iOverlay, iIndent;
	LPARAM lParam;
};
#define CBEIF_TEXT 0x00000001
#define CBEM_INSERTITEMA (WM_USER + 1)
#define CBEM_INSERTITEMW (WM_USER + 11)
#define CBEM_INSERTITEM CBEM_INSERTITEMA
#define snwprintf swprintf
