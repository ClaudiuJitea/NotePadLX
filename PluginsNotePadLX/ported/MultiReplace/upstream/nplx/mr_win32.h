// This file is part of the NotePadLX port of MultiReplace (GPL-3.0-or-later).
// NPLX: the part of the Win32 API that upstream's panel code uses, on Qt. A HWND is the QWidget* (or a view of
// NotePadLX); CreateWindowEx makes real Qt controls, their events reach the window and subclass procedures as WM_*
// messages, and SendMessage works on them. Messages to NotePadLX and its editor views are passed on to the host.
// Upstream's window layout, list handling and notifications therefore stay as they are; the Linux side is in
// mr_win32.cpp (strings, files, dispatch), mr_controls.cpp (the controls) and mr_gdi.cpp (drawing, menus, clipboard).
#pragma once

#include "win32compat.h"
#include "Sci_Position.h"
#include "VirtualKeys.h"

#include <cwchar>
#include <cmath>
#include <cstdlib>
#include <string>

// ---- types
using HANDLE = void*;
using HWND = void*;
using HMENU = void*;
using HINSTANCE = void*;
using HMODULE = void*;
using HDC = void*;
using HGDIOBJ = void*;
using HFONT = void*;
using HBRUSH = void*;
using HPEN = void*;
using HBITMAP = void*;
using HRGN = void*;
using HICON = void*;
using HCURSOR = void*;
using HMONITOR = void*;
using HGLOBAL = void*;
using HHOOK = void*;
using HDWP = void*;
using HTHEME = void*;
using HRESULT = int32_t;
using ATOM = WORD;
using LPVOID = void*;
using LPCVOID = const void*;
using LPSTR = char*;
using LPCSTR = const char*;
using TCHAR = wchar_t;
using WCHAR = wchar_t;
using LPTSTR = wchar_t*;
using LPCTSTR = const wchar_t*;
using PWSTR = wchar_t*;
using PCWSTR = const wchar_t*;
using INT = int;
using SHORT = short;
using LONGLONG = int64_t;
using ULONGLONG = uint64_t;
using DWORD64 = uint64_t;
using ULONG_PTR = uintptr_t;
using DWORD_PTR = uintptr_t;
using SIZE_T = size_t;
using LCID = DWORD;
using LPARAM_ = LPARAM;
using LPRECT = RECT*;
using LPCRECT = const RECT*;
using LPPOINT = POINT*;
using LPDWORD = DWORD*;
using HDROP = void*;

#define CALLBACK
#define WINAPI
#define APIENTRY
#define TEXT(x) L##x
#define CONST const
#define UNREFERENCED_PARAMETER(P) (void)(P)
#define ARRAYSIZE(a) (sizeof(a) / sizeof((a)[0]))
#define MAKEWPARAM(l, h) (static_cast<WPARAM>(static_cast<DWORD>(MAKELONG(static_cast<WORD>(l), static_cast<WORD>(h)))))
#define MAKELPARAM(l, h) (static_cast<LPARAM>(static_cast<DWORD>(MAKELONG(static_cast<WORD>(l), static_cast<WORD>(h)))))
#define GET_X_LPARAM(lp) (static_cast<int>(static_cast<short>(LOWORD(static_cast<uintptr_t>(lp)))))
#define GET_Y_LPARAM(lp) (static_cast<int>(static_cast<short>(HIWORD(static_cast<uintptr_t>(lp)))))
#define GET_WHEEL_DELTA_WPARAM(wp) (static_cast<short>(HIWORD(wp)))
#define ZeroMemory(p, n) std::memset((p), 0, (n))
#define SUCCEEDED(hr) (static_cast<HRESULT>(hr) >= 0)
#define FAILED(hr) (static_cast<HRESULT>(hr) < 0)
#define S_OK static_cast<HRESULT>(0)
#define E_FAIL static_cast<HRESULT>(0x80004005)

using WNDPROC = LRESULT (*)(HWND, UINT, WPARAM, LPARAM);
using DLGPROC = INT_PTR (*)(HWND, UINT, WPARAM, LPARAM);
using SUBCLASSPROC = LRESULT (*)(HWND, UINT, WPARAM, LPARAM, UINT_PTR, DWORD_PTR);
using HOOKPROC = LRESULT (*)(int, WPARAM, LPARAM);
using TIMERPROC = void (*)(HWND, UINT, UINT_PTR, DWORD);
using WNDENUMPROC = BOOL (*)(HWND, LPARAM);
using MONITORENUMPROC = BOOL (*)(HMONITOR, HDC, RECT*, LPARAM);

struct SYSTEMTIME { WORD wYear, wMonth, wDayOfWeek, wDay, wHour, wMinute, wSecond, wMilliseconds; };
struct CPINFO { UINT MaxCharSize; BYTE DefaultChar[2]; BYTE LeadByte[12]; };
struct MSG { HWND hwnd; UINT message; WPARAM wParam; LPARAM lParam; DWORD time; POINT pt; };
using LPMSG = MSG*;
struct NMHDR { HWND hwndFrom; UINT_PTR idFrom; UINT code; };
using LPNMHDR = NMHDR*;
struct MOUSEHOOKSTRUCT { POINT pt; HWND hwnd; UINT wHitTestCode; ULONG_PTR dwExtraInfo; };
struct MINMAXINFO { POINT ptReserved, ptMaxSize, ptMaxPosition, ptMinTrackSize, ptMaxTrackSize; };
using LPMINMAXINFO = MINMAXINFO*;
struct PAINTSTRUCT { HDC hdc; BOOL fErase; RECT rcPaint; };
struct DRAWITEMSTRUCT { UINT CtlType, CtlID, itemID, itemAction, itemState; HWND hwndItem; HDC hDC; RECT rcItem; ULONG_PTR itemData; };
using LPDRAWITEMSTRUCT = DRAWITEMSTRUCT*;
using PDRAWITEMSTRUCT = DRAWITEMSTRUCT*;
struct COMBOBOXINFO { DWORD cbSize; RECT rcItem, rcButton; DWORD stateButton; HWND hwndCombo, hwndItem, hwndList; };
struct MONITORINFO { DWORD cbSize; RECT rcMonitor, rcWork; DWORD dwFlags; };
struct WINDOWPOS { HWND hwnd, hwndInsertAfter; int x, y, cx, cy; UINT flags; };
struct FLASHWINFO { UINT cbSize; HWND hwnd; DWORD dwFlags; UINT uCount; DWORD dwTimeout; };
struct WNDCLASS
{
	UINT style; WNDPROC lpfnWndProc; int cbClsExtra, cbWndExtra; HINSTANCE hInstance; HICON hIcon; HCURSOR hCursor;
	HBRUSH hbrBackground; const wchar_t* lpszMenuName; const wchar_t* lpszClassName;
};
struct CREATESTRUCT { void* lpCreateParams; HINSTANCE hInstance; HMENU hMenu; HWND hwndParent; int cy, cx, y, x; LONG style; const wchar_t* lpszName; const wchar_t* lpszClass; DWORD dwExStyle; };
using LPCREATESTRUCT = CREATESTRUCT*;

// ---- strings, files, locale
constexpr DWORD MB_ERR_INVALID_CHARS = 8;
constexpr DWORD WC_ERR_INVALID_CHARS = 0x80;
constexpr DWORD WC_NO_BEST_FIT_CHARS = 0x400;
int MultiByteToWideChar(UINT codePage, DWORD flags, const char* str, int len, wchar_t* out, int outLen);
int WideCharToMultiByte(UINT codePage, DWORD flags, const wchar_t* str, int len, char* out, int outLen, const char* def, BOOL* usedDef);
UINT GetACP();
BOOL GetCPInfo(UINT codePage, CPINFO* info);
BOOL IsDBCSLeadByteEx(UINT codePage, BYTE b);
constexpr const wchar_t* LOCALE_NAME_INVARIANT = L"";
constexpr LCID LOCALE_USER_DEFAULT = 0x0400;
constexpr DWORD LCMAP_LOWERCASE = 0x100, LCMAP_UPPERCASE = 0x200, LCMAP_LINGUISTIC_CASING = 0x01000000;
constexpr DWORD LOCALE_SLIST = 0x0C, LOCALE_STHOUSAND = 0x0F, LOCALE_SDECIMAL = 0x0E;
int LCMapStringEx(const wchar_t* locale, DWORD flags, const wchar_t* src, int srcLen, wchar_t* dst, int dstLen, void*, void*, LPARAM);
DWORD CharLowerBuffW(wchar_t* s, DWORD n);
int GetLocaleInfoW(LCID, DWORD type, wchar_t* out, int size);
#define GetLocaleInfo GetLocaleInfoW
void GetLocalTime(SYSTEMTIME* t);
ULONGLONG GetTickCount64();
DWORD GetTickCount();
void Sleep(DWORD ms);
DWORD GetLastError();
void SetLastError(DWORD e);
wchar_t* lstrcpynW(wchar_t* dst, const wchar_t* src, int n);
#define lstrcpyn lstrcpynW
#define lstrcmpiW lstrcmpi
#define lstrcmpW lstrcmp
#define lstrlenW lstrlen
BOOL PathMatchSpecW(const wchar_t* path, const wchar_t* spec);
wchar_t* PathFindFileNameW(const wchar_t* path);
constexpr int MulDiv(int a, int b, int c)
{
	if (c == 0) return -1;
	const int64_t p = static_cast<int64_t>(a) * b, half = (c < 0 ? -static_cast<int64_t>(c) : c) / 2;
	return static_cast<int>((p >= 0 ? p + half : p - half) / c);
}
template <class T> T InterlockedIncrement(T* v) { return __atomic_add_fetch(v, 1, __ATOMIC_SEQ_CST); }
template <class T> T InterlockedDecrement(T* v) { return __atomic_sub_fetch(v, 1, __ATOMIC_SEQ_CST); }

#define INVALID_HANDLE_VALUE (reinterpret_cast<HANDLE>(static_cast<intptr_t>(-1)))
constexpr DWORD GENERIC_READ = 0x80000000u, GENERIC_WRITE = 0x40000000u, FILE_READ_ATTRIBUTES = 0x80;
constexpr DWORD FILE_SHARE_READ = 1, FILE_SHARE_WRITE = 2, FILE_SHARE_DELETE = 4;
constexpr DWORD CREATE_NEW = 1, CREATE_ALWAYS = 2, OPEN_EXISTING = 3;
constexpr DWORD FILE_FLAG_BACKUP_SEMANTICS = 0x02000000, FILE_FLAG_SEQUENTIAL_SCAN = 0x08000000, FILE_FLAG_OPEN_REPARSE_POINT = 0x00200000;
#define FILE_ATTRIBUTE_REPARSE_POINT 0x00000400
#define FILE_ATTRIBUTE_OFFLINE 0x00001000
#define ERROR_SUCCESS 0
#define ERROR_FILE_EXISTS EEXIST
#define ERROR_ALREADY_EXISTS EEXIST
#define ERROR_PATH_NOT_FOUND ENOTDIR
#define ERROR_SHARING_VIOLATION EBUSY
#define ERROR_NO_MORE_FILES ENODATA
#define ERROR_INVALID_FLAGS EOPNOTSUPP
#define ERROR_NO_UNICODE_TRANSLATION EILSEQ
constexpr DWORD MOVEFILE_REPLACE_EXISTING = 1;
struct BY_HANDLE_FILE_INFORMATION
{
	DWORD dwFileAttributes; FILETIME ftCreationTime, ftLastAccessTime, ftLastWriteTime; DWORD dwVolumeSerialNumber;
	DWORD nFileSizeHigh, nFileSizeLow, nNumberOfLinks, nFileIndexHigh, nFileIndexLow;
};
struct WIN32_FIND_DATAW
{
	DWORD dwFileAttributes; FILETIME ftCreationTime, ftLastAccessTime, ftLastWriteTime; DWORD nFileSizeHigh, nFileSizeLow, dwReserved0;
	wchar_t cFileName[1024];
};
// a path argument: wide, or the native bytes of a std::filesystem::path
struct NplxPath
{
	NplxPath(const wchar_t* p);
	NplxPath(const char* p) : bytes(p ? p : "") {}
	std::string bytes;
	const char* c_str() const { return bytes.c_str(); }
};
HANDLE CreateFileW(const NplxPath& path, DWORD access, DWORD share, void*, DWORD disposition, DWORD flags, HANDLE);
BOOL ReadFile(HANDLE f, void* buf, DWORD n, DWORD* got, void*);
BOOL WriteFile(HANDLE f, const void* buf, DWORD n, DWORD* put, void*);
BOOL CloseHandle(HANDLE f);
BOOL GetFileSizeEx(HANDLE f, LARGE_INTEGER* size);
BOOL GetFileInformationByHandle(HANDLE f, BY_HANDLE_FILE_INFORMATION* info);
DWORD GetFileAttributesW(const NplxPath& path);
BOOL DeleteFileW(const NplxPath& path);
BOOL MoveFileExW(const NplxPath& from, const NplxPath& to, DWORD flags);
BOOL ReplaceFileW(const NplxPath& target, const NplxPath& source, const wchar_t*, DWORD, void*, void*);
constexpr DWORD IO_REPARSE_TAG_SYMLINK = 0xA000000Cu, IO_REPARSE_TAG_MOUNT_POINT = 0xA0000003u;
constexpr int FindExInfoBasic = 1, FindExSearchNameMatch = 0, FIND_FIRST_EX_LARGE_FETCH = 2;
HANDLE FindFirstFileExW(const NplxPath& spec, int, WIN32_FIND_DATAW* data, int, void*, DWORD); // the pattern "*" only
BOOL FindNextFileW(HANDLE find, WIN32_FIND_DATAW* data);
BOOL FindClose(HANDLE find);
constexpr int IS_TEXT_UNICODE_STATISTICS = 2;
BOOL IsTextUnicode(const void* data, int n, int* tests);
bool nplxSeekPenalty(const NplxPath& folder, bool* network); // a rotating disk; a network file system

// ---- window constants
constexpr UINT WM_NULL = 0, WM_CREATE = 1, WM_DESTROY = 2, WM_MOVE = 3, WM_SIZE = 5, WM_ACTIVATE = 6, WM_SETFOCUS = 7, WM_KILLFOCUS = 8,
	WM_ENABLE = 0x0A, WM_SETREDRAW = 0x0B, WM_SETTEXT = 0x0C, WM_GETTEXT = 0x0D, WM_GETTEXTLENGTH = 0x0E, WM_PAINT = 0x0F,
	WM_CLOSE = 0x10, WM_QUIT = 0x12, WM_ERASEBKGND = 0x14, WM_SHOWWINDOW = 0x18, WM_SETCURSOR = 0x20, WM_MOUSEACTIVATE = 0x21,
	WM_GETMINMAXINFO = 0x24, WM_NEXTDLGCTL = 0x28, WM_DRAWITEM = 0x2B, WM_MEASUREITEM = 0x2C, WM_SETFONT = 0x30, WM_GETFONT = 0x31,
	WM_WINDOWPOSCHANGING = 0x46, WM_WINDOWPOSCHANGED = 0x47, WM_NOTIFY = 0x4E, WM_CONTEXTMENU = 0x7B, WM_NCDESTROY = 0x82,
	WM_NCHITTEST = 0x84, WM_NCPAINT = 0x85, WM_GETDLGCODE = 0x87, WM_NCLBUTTONDOWN = 0xA1, WM_NCRBUTTONDOWN = 0xA4, WM_NCMBUTTONDOWN = 0xA7,
	WM_KEYDOWN = 0x100, WM_KEYUP = 0x101, WM_CHAR = 0x102, WM_SYSKEYDOWN = 0x104, WM_SYSKEYUP = 0x105, WM_SYSCHAR = 0x106,
	WM_INITDIALOG = 0x110, WM_SYSCOMMAND = 0x112, WM_TIMER = 0x113, WM_HSCROLL = 0x114, WM_VSCROLL = 0x115, WM_INITMENUPOPUP = 0x117,
	WM_CTLCOLOREDIT = 0x133, WM_CTLCOLORLISTBOX = 0x134, WM_CTLCOLORBTN = 0x135, WM_CTLCOLORSTATIC = 0x138,
	WM_MOUSEFIRST = 0x200, WM_MOUSEMOVE = 0x200, WM_LBUTTONDOWN = 0x201, WM_LBUTTONUP = 0x202, WM_LBUTTONDBLCLK = 0x203,
	WM_RBUTTONDOWN = 0x204, WM_RBUTTONUP = 0x205, WM_MBUTTONDOWN = 0x207, WM_MOUSELAST = 0x20E,
	WM_SIZING = 0x214, WM_CAPTURECHANGED = 0x215, WM_MOVING = 0x216, WM_ENTERSIZEMOVE = 0x231, WM_EXITSIZEMOVE = 0x232,
	WM_MOUSELEAVE = 0x2A3, WM_DPICHANGED = 0x2E0, WM_CUT = 0x300, WM_COPY = 0x301, WM_PASTE = 0x302, WM_CLIPBOARDUPDATE = 0x31D;
constexpr DWORD WS_OVERLAPPED = 0, WS_POPUP = 0x80000000u, WS_CHILD = 0x40000000u, WS_VISIBLE = 0x10000000u, WS_DISABLED = 0x08000000u,
	WS_CLIPSIBLINGS = 0x04000000u, WS_CLIPCHILDREN = 0x02000000u, WS_CAPTION = 0x00C00000u, WS_BORDER = 0x00800000u, WS_VSCROLL = 0x00200000u,
	WS_HSCROLL = 0x00100000u, WS_SYSMENU = 0x00080000u, WS_THICKFRAME = 0x00040000u, WS_GROUP = 0x00020000u, WS_TABSTOP = 0x00010000u,
	WS_MINIMIZEBOX = 0x00020000u, WS_MAXIMIZEBOX = 0x00010000u, WS_OVERLAPPEDWINDOW = 0x00CF0000u;
constexpr DWORD WS_EX_TOPMOST = 8, WS_EX_TOOLWINDOW = 0x80, WS_EX_CLIENTEDGE = 0x200, WS_EX_LAYERED = 0x80000, WS_EX_NOACTIVATE = 0x08000000;
constexpr int CW_USEDEFAULT = static_cast<int>(0x80000000u);
constexpr int GWL_STYLE = -16, GWL_EXSTYLE = -20, GWLP_WNDPROC = -4, GWLP_HINSTANCE = -6, GWLP_HWNDPARENT = -8, GWLP_ID = -12, GWLP_USERDATA = -21, DWLP_MSGRESULT = 0;
constexpr int SW_HIDE = 0, SW_SHOWNORMAL = 1, SW_SHOWMINIMIZED = 2, SW_MAXIMIZE = 3, SW_SHOWNOACTIVATE = 4, SW_SHOW = 5, SW_SHOWNA = 8, SW_RESTORE = 9;
constexpr UINT SWP_NOSIZE = 1, SWP_NOMOVE = 2, SWP_NOZORDER = 4, SWP_NOREDRAW = 8, SWP_NOACTIVATE = 0x10, SWP_FRAMECHANGED = 0x20, SWP_SHOWWINDOW = 0x40, SWP_HIDEWINDOW = 0x80, SWP_NOCOPYBITS = 0x100, SWP_NOOWNERZORDER = 0x200;
#define HWND_TOP (static_cast<HWND>(nullptr))
#define HWND_BOTTOM (reinterpret_cast<HWND>(static_cast<intptr_t>(1)))
#define HWND_TOPMOST (reinterpret_cast<HWND>(static_cast<intptr_t>(-1)))
#define HWND_NOTOPMOST (reinterpret_cast<HWND>(static_cast<intptr_t>(-2)))
#define HWND_DESKTOP (static_cast<HWND>(nullptr))
constexpr UINT GW_HWNDFIRST = 0, GW_HWNDNEXT = 2, GW_HWNDPREV = 3, GW_OWNER = 4, GW_CHILD = 5;
constexpr UINT RDW_INVALIDATE = 1, RDW_ERASE = 4, RDW_NOERASE = 0x20, RDW_NOCHILDREN = 0x40, RDW_ALLCHILDREN = 0x80, RDW_UPDATENOW = 0x100, RDW_ERASENOW = 0x200, RDW_FRAME = 0x400;
constexpr int WA_INACTIVE = 0, WA_ACTIVE = 1, WA_CLICKACTIVE = 2;
constexpr int SIZE_RESTORED = 0, SIZE_MINIMIZED = 1, SIZE_MAXIMIZED = 2;
constexpr int WMSZ_LEFT = 1, WMSZ_RIGHT = 2, WMSZ_TOP = 3, WMSZ_TOPLEFT = 4, WMSZ_TOPRIGHT = 5, WMSZ_BOTTOM = 6, WMSZ_BOTTOMLEFT = 7, WMSZ_BOTTOMRIGHT = 8;
constexpr int HTERROR = -2, HTTRANSPARENT = -1, HTNOWHERE = 0, HTCLIENT = 1, HTCAPTION = 2, HTLEFT = 10, HTRIGHT = 11, HTTOP = 12, HTTOPLEFT = 13, HTTOPRIGHT = 14, HTBOTTOM = 15, HTBOTTOMLEFT = 16, HTBOTTOMRIGHT = 17, HTBORDER = 18;
constexpr int MK_SHIFT = 4, MK_CONTROL = 8;
constexpr int SIMPLEREGION = 2;
constexpr int MAXLONG = 0x7FFFFFFF;
constexpr int SC_SIZE = 0xF000, SC_MOVE = 0xF010, SC_MINIMIZE = 0xF020, SC_MAXIMIZE = 0xF030, SC_CLOSE = 0xF060, SC_RESTORE = 0xF120;
constexpr int DLGC_WANTARROWS = 1, DLGC_WANTTAB = 2, DLGC_WANTALLKEYS = 4, DLGC_WANTMESSAGE = 4, DLGC_HASSETSEL = 8, DLGC_WANTCHARS = 0x80;
constexpr int SM_CXSCREEN = 0, SM_CYSCREEN = 1, SM_CXVSCROLL = 2, SM_CYHSCROLL = 3, SM_CYCAPTION = 4, SM_CXBORDER = 5, SM_CYBORDER = 6, SM_CXSIZEFRAME = 32, SM_CYSIZEFRAME = 33, SM_CYSMCAPTION = 51, SM_CXDRAG = 68, SM_CYDRAG = 69, SM_CXMENUCHECK = 71, SM_CYMENUCHECK = 72, SM_XVIRTUALSCREEN = 76, SM_YVIRTUALSCREEN = 77, SM_CXVIRTUALSCREEN = 78, SM_CYVIRTUALSCREEN = 79, SM_CXPADDEDBORDER = 92;
constexpr DWORD MONITOR_DEFAULTTONULL = 0, MONITOR_DEFAULTTOPRIMARY = 1, MONITOR_DEFAULTTONEAREST = 2;
constexpr DWORD FLASHW_STOP = 0, FLASHW_CAPTION = 1, FLASHW_TRAY = 2, FLASHW_ALL = 3, FLASHW_TIMER = 4, FLASHW_TIMERNOFG = 12;
constexpr DWORD LWA_COLORKEY = 1, LWA_ALPHA = 2;
constexpr UINT PM_NOREMOVE = 0, PM_REMOVE = 1;
constexpr int WH_MSGFILTER = -1, WH_GETMESSAGE = 3, WH_MOUSE = 7, WH_KEYBOARD_LL = 13;
constexpr int MSGF_DIALOGBOX = 0, HC_ACTION = 0;
constexpr UINT CLR_INVALID = 0xFFFFFFFFu;
constexpr UINT CLR_NONE = 0xFFFFFFFFu, CLR_DEFAULT = 0xFF000000u;
constexpr int MK_LBUTTON = 1;
constexpr UINT MB_ICONWARNING_ = 0x30;
#define IDABORT 3
#define IDCLOSE 8

// ---- windows
HWND CreateWindowExW(DWORD ex, const wchar_t* cls, const wchar_t* text, DWORD style, int x, int y, int w, int h, HWND parent, HMENU id, HINSTANCE, void* param);
#define CreateWindowEx CreateWindowExW
#define CreateWindowW(cls, text, style, x, y, w, h, parent, id, inst, param) CreateWindowExW(0, cls, text, style, x, y, w, h, parent, id, inst, param)
BOOL DestroyWindow(HWND h);
ATOM RegisterClass(const WNDCLASS* wc);
// A dialog: a tool window over NotePadLX whose messages go to proc; WM_INITDIALOG is sent before it returns
HWND nplxCreateDialog(HWND owner, const char* objectName, const wchar_t* title, int w, int h, bool resizable, DLGPROC proc, LPARAM param);
HWND nplxTrack(void* widget); // a widget this layer did not make, so that its handle counts as a window
void nplxDockContent(HWND h);  // a dialog or class window that goes into a dock widget
HWND GetDlgItem(HWND dlg, int id);
int GetDlgCtrlID(HWND h);
LRESULT SendMessageW(HWND h, UINT msg, WPARAM w, LPARAM l);
template <class H> LRESULT SendMessage(H h, UINT msg, WPARAM w, LPARAM l) { return SendMessageW(h, msg, w, l); }
inline LRESULT SendDlgItemMessage(HWND dlg, int id, UINT msg, WPARAM w, LPARAM l) { return SendMessageW(GetDlgItem(dlg, id), msg, w, l); }
BOOL PostMessage(HWND h, UINT msg, WPARAM w, LPARAM l);
#define PostMessageW PostMessage
#define SendDlgItemMessageW SendDlgItemMessage
BOOL PeekMessage(MSG* msg, HWND h, UINT min, UINT max, UINT remove);
inline BOOL TranslateMessage(const MSG*) { return TRUE; }
inline LRESULT DispatchMessage(const MSG*) { return 0; }
inline BOOL IsDialogMessage(HWND, MSG*) { return FALSE; }
BOOL WaitMessage();
inline void PostQuitMessage(int) {}
UINT RegisterWindowMessageW(const wchar_t* name);
#define RegisterWindowMessage RegisterWindowMessageW
LRESULT DefWindowProc(HWND h, UINT msg, WPARAM w, LPARAM l);
LRESULT CallWindowProc(WNDPROC p, HWND h, UINT msg, WPARAM w, LPARAM l);
#define CallWindowProcW CallWindowProc
#define DefWindowProcW DefWindowProc
BOOL SetWindowSubclass(HWND h, SUBCLASSPROC p, UINT_PTR id, DWORD_PTR ref);
BOOL RemoveWindowSubclass(HWND h, SUBCLASSPROC p, UINT_PTR id);
LRESULT DefSubclassProc(HWND h, UINT msg, WPARAM w, LPARAM l);
HHOOK SetWindowsHookEx(int type, HOOKPROC p, HINSTANCE, DWORD);
#define SetWindowsHookExW SetWindowsHookEx
BOOL UnhookWindowsHookEx(HHOOK h);
inline LRESULT CallNextHookEx(HHOOK, int, WPARAM, LPARAM) { return 0; }
UINT_PTR SetTimer(HWND h, UINT_PTR id, UINT ms, TIMERPROC p);
BOOL KillTimer(HWND h, UINT_PTR id);
LONG_PTR SetWindowLongPtr(HWND h, int index, LONG_PTR v);
LONG_PTR GetWindowLongPtr(HWND h, int index);
#define SetWindowLongPtrW SetWindowLongPtr
#define GetWindowLongPtrW GetWindowLongPtr
inline LONG GetWindowLong(HWND h, int index) { return static_cast<LONG>(GetWindowLongPtr(h, index)); }
inline LONG SetWindowLong(HWND h, int index, LONG v) { return static_cast<LONG>(SetWindowLongPtr(h, index, static_cast<LONG_PTR>(static_cast<DWORD>(v)))); }
BOOL IsWindow(HWND h);
BOOL IsWindowVisible(HWND h);
BOOL IsWindowEnabled(HWND h);
BOOL IsChild(HWND parent, HWND h);
BOOL IsIconic(HWND h);
BOOL IsZoomed(HWND h);
BOOL EnableWindow(HWND h, BOOL on);
BOOL ShowWindow(HWND h, int cmd);
HWND GetParent(HWND h);
HWND SetParent(HWND h, HWND parent);
HWND GetWindow(HWND h, UINT what);
HWND FindWindowExW(HWND parent, HWND after, const wchar_t* cls, const wchar_t* text);
#define FindWindowEx FindWindowExW
int GetClassNameW(HWND h, wchar_t* out, int n);
#define GetClassName GetClassNameW
BOOL EnumThreadWindows(DWORD, WNDENUMPROC p, LPARAM l);
HWND SetFocus(HWND h);
HWND GetFocus();
HWND GetActiveWindow();
HWND GetForegroundWindow();
BOOL SetForegroundWindow(HWND h);
BOOL BringWindowToTop(HWND h);
HWND SetCapture(HWND h);
HWND GetCapture();
BOOL ReleaseCapture();
BOOL SetWindowTextW(HWND h, const wchar_t* s);
int GetWindowTextW(HWND h, wchar_t* out, int n);
int GetWindowTextLengthW(HWND h);
#define SetWindowText SetWindowTextW
#define GetWindowText GetWindowTextW
#define GetWindowTextLength GetWindowTextLengthW
inline BOOL SetDlgItemTextW(HWND d, int id, const wchar_t* s) { return SetWindowTextW(GetDlgItem(d, id), s); }
UINT GetDlgItemTextW(HWND d, int id, wchar_t* out, int n);
#define SetDlgItemText SetDlgItemTextW
#define GetDlgItemText GetDlgItemTextW
inline BOOL SetDlgItemInt(HWND d, int id, UINT v, BOOL sign) { return SetDlgItemTextW(d, id, (sign ? std::to_wstring(static_cast<int>(v)) : std::to_wstring(v)).c_str()); }
BOOL CheckDlgButton(HWND d, int id, UINT state);
UINT IsDlgButtonChecked(HWND d, int id);
BOOL CheckRadioButton(HWND d, int first, int last, int id);
BOOL SetWindowPos(HWND h, HWND after, int x, int y, int w, int hgt, UINT flags);
BOOL MoveWindow(HWND h, int x, int y, int w, int hgt, BOOL redraw);
HDWP BeginDeferWindowPos(int n);
HDWP DeferWindowPos(HDWP d, HWND h, HWND after, int x, int y, int w, int hgt, UINT flags);
BOOL EndDeferWindowPos(HDWP d);
BOOL GetWindowRect(HWND h, RECT* r);
BOOL GetClientRect(HWND h, RECT* r);
BOOL ClientToScreen(HWND h, POINT* p);
BOOL ScreenToClient(HWND h, POINT* p);
int MapWindowPoints(HWND from, HWND to, POINT* p, UINT n);
BOOL InvalidateRect(HWND h, const RECT* r, BOOL erase);
BOOL RedrawWindow(HWND h, const RECT* r, HRGN, UINT flags);
BOOL UpdateWindow(HWND h);
BOOL SetLayeredWindowAttributes(HWND h, COLORREF, BYTE alpha, DWORD flags);
int SetWindowRgn(HWND h, HRGN rgn, BOOL redraw);
int GetWindowRgnBox(HWND h, RECT* r);
#ifndef ERROR
#define ERROR 0
#endif
BOOL AdjustWindowRectEx(RECT* r, DWORD style, BOOL menu, DWORD ex);
BOOL GetComboBoxInfo(HWND h, COMBOBOXINFO* info);
BOOL FlashWindowEx(const FLASHWINFO* i);
HMONITOR MonitorFromWindow(HWND h, DWORD flags);
HMONITOR MonitorFromPoint(POINT p, DWORD flags);
HMONITOR MonitorFromRect(const RECT* r, DWORD flags);
BOOL GetMonitorInfo(HMONITOR m, MONITORINFO* info);
BOOL EnumDisplayMonitors(HDC, const RECT*, MONITORENUMPROC p, LPARAM l);
int GetSystemMetrics(int i);
BOOL GetCursorPos(POINT* p);
#define IDC_ARROW (reinterpret_cast<const wchar_t*>(static_cast<uintptr_t>(32512)))
#define IDC_WAIT (reinterpret_cast<const wchar_t*>(static_cast<uintptr_t>(32514)))
#define IDC_SIZEWE (reinterpret_cast<const wchar_t*>(static_cast<uintptr_t>(32644)))
#define IDC_HAND (reinterpret_cast<const wchar_t*>(static_cast<uintptr_t>(32649)))
HCURSOR LoadCursor(HINSTANCE, const wchar_t* id);
HCURSOR SetCursor(HCURSOR c);
SHORT GetKeyState(int vk);
inline SHORT GetAsyncKeyState(int vk) { return GetKeyState(vk); }
inline DWORD GetCurrentThreadId() { return 1; }
inline HMODULE GetModuleHandle(const wchar_t*) { return nullptr; }
BOOL MessageBeep(UINT type);
int MessageBoxW(HWND owner, const wchar_t* text, const wchar_t* caption, UINT type);
#define MessageBox MessageBoxW
HINSTANCE ShellExecuteW(HWND, const wchar_t* op, const wchar_t* file, const wchar_t* args, const wchar_t* dir, int show);
#define ShellExecute ShellExecuteW
inline HRESULT SetWindowTheme(HWND, const wchar_t*, const wchar_t*) { return S_OK; } // Qt's palette and style sheet

struct TASKDIALOG_BUTTON { int nButtonID; const wchar_t* pszButtonText; };
struct TASKDIALOGCONFIG
{
	UINT cbSize; HWND hwndParent; HINSTANCE hInstance; DWORD dwFlags; DWORD dwCommonButtons; const wchar_t* pszWindowTitle;
	const wchar_t* pszMainIcon; const wchar_t* pszMainInstruction; const wchar_t* pszContent; UINT cButtons; const TASKDIALOG_BUTTON* pButtons; int nDefaultButton;
	const wchar_t* pszVerificationText; const wchar_t* pszFooter;
};
constexpr DWORD TDF_ALLOW_DIALOG_CANCELLATION = 8, TDF_POSITION_RELATIVE_TO_WINDOW = 0x1000, TDF_SIZE_TO_CONTENT = 0x01000000, TDF_USE_COMMAND_LINKS = 0x10;
constexpr DWORD TDCBF_OK_BUTTON = 1, TDCBF_YES_BUTTON = 2, TDCBF_NO_BUTTON = 4, TDCBF_CANCEL_BUTTON = 8;
#define TD_WARNING_ICON (reinterpret_cast<const wchar_t*>(static_cast<uintptr_t>(1)))
#define TD_ERROR_ICON (reinterpret_cast<const wchar_t*>(static_cast<uintptr_t>(2)))
#define TD_INFORMATION_ICON (reinterpret_cast<const wchar_t*>(static_cast<uintptr_t>(3)))
HRESULT TaskDialogIndirect(const TASKDIALOGCONFIG* c, int* button, int* radio, BOOL* verified);

// ---- swprintf_s, with the size taken from the array as well
#undef swprintf_s
template <class... A> inline int swprintf_s(wchar_t* b, size_t n, const wchar_t* f, A... a) { return std::swprintf(b, n, f, a...); }
template <size_t N, class... A> inline int swprintf_s(wchar_t (&b)[N], const wchar_t* f, A... a) { return std::swprintf(b, N, f, a...); }

// ---- rectangles
inline BOOL SetRectEmpty(RECT* r) { *r = RECT{}; return TRUE; }
inline BOOL SetRect(RECT* r, int a, int b, int c, int d) { *r = RECT{ a, b, c, d }; return TRUE; }
inline BOOL IsRectEmpty(const RECT* r) { return r->right <= r->left || r->bottom <= r->top; }
inline BOOL PtInRect(const RECT* r, POINT p) { return p.x >= r->left && p.x < r->right && p.y >= r->top && p.y < r->bottom; }
inline BOOL InflateRect(RECT* r, int x, int y) { r->left -= x; r->right += x; r->top -= y; r->bottom += y; return TRUE; }
inline BOOL OffsetRect(RECT* r, int x, int y) { r->left += x; r->right += x; r->top += y; r->bottom += y; return TRUE; }
inline BOOL EqualRect(const RECT* a, const RECT* b) { return a->left == b->left && a->top == b->top && a->right == b->right && a->bottom == b->bottom; }
inline BOOL IntersectRect(RECT* o, const RECT* a, const RECT* b)
{
	const RECT r{ std::max(a->left, b->left), std::max(a->top, b->top), std::min(a->right, b->right), std::min(a->bottom, b->bottom) };
	*o = IsRectEmpty(&r) ? RECT{} : r;
	return !IsRectEmpty(&r);
}
inline BOOL UnionRect(RECT* o, const RECT* a, const RECT* b)
{
	if (IsRectEmpty(a)) *o = *b;
	else if (IsRectEmpty(b)) *o = *a;
	else *o = RECT{ std::min(a->left, b->left), std::min(a->top, b->top), std::max(a->right, b->right), std::max(a->bottom, b->bottom) };
	return !IsRectEmpty(o);
}

// ---- drawing
struct TEXTMETRICW { LONG tmHeight, tmAscent, tmDescent, tmInternalLeading, tmExternalLeading, tmAveCharWidth, tmMaxCharWidth, tmWeight; };
using TEXTMETRIC = TEXTMETRICW;
struct LOGFONTW { LONG lfHeight, lfWidth, lfEscapement, lfOrientation, lfWeight; BYTE lfItalic, lfUnderline, lfStrikeOut, lfCharSet, lfOutPrecision, lfClipPrecision, lfQuality, lfPitchAndFamily; wchar_t lfFaceName[128]; };
using LOGFONT = LOGFONTW;
constexpr int FW_NORMAL = 400, FW_SEMIBOLD = 600, FW_BOLD = 700;
constexpr int DEFAULT_CHARSET = 1, OUT_DEFAULT_PRECIS = 0, CLIP_DEFAULT_PRECIS = 0, DEFAULT_QUALITY = 0, CLEARTYPE_QUALITY = 5, DEFAULT_PITCH = 0, FIXED_PITCH = 1, FF_DONTCARE = 0, FF_MODERN = 48;
constexpr UINT DT_TOP = 0, DT_LEFT = 0, DT_CENTER = 1, DT_RIGHT = 2, DT_VCENTER = 4, DT_BOTTOM = 8, DT_WORDBREAK = 0x10, DT_SINGLELINE = 0x20, DT_CALCRECT = 0x400, DT_NOPREFIX = 0x800, DT_END_ELLIPSIS = 0x8000;
constexpr int TRANSPARENT = 1, OPAQUE = 2;
constexpr int WHITE_BRUSH = 0, BLACK_BRUSH = 4, NULL_BRUSH = 5, DEFAULT_GUI_FONT = 17, DC_BRUSH = 18;
constexpr int COLOR_WINDOW = 5, COLOR_WINDOWTEXT = 8, COLOR_HIGHLIGHT = 13, COLOR_HIGHLIGHTTEXT = 14, COLOR_BTNFACE = 15, COLOR_3DFACE = 15, COLOR_GRAYTEXT = 17, COLOR_BTNTEXT = 18, COLOR_HOTLIGHT = 26;
constexpr int LOGPIXELSX = 88, LOGPIXELSY = 90;
constexpr UINT ODT_COMBOBOX = 3, ODT_BUTTON = 4, ODT_STATIC = 5, ODS_SELECTED = 1, ODS_DISABLED = 4, ODS_FOCUS = 0x10, ODS_COMBOBOXEDIT = 0x1000, ODA_DRAWENTIRE = 1;
HDC GetDC(HWND h);
int ReleaseDC(HWND h, HDC dc);
HDC BeginPaint(HWND h, PAINTSTRUCT* ps);
BOOL EndPaint(HWND h, const PAINTSTRUCT* ps);
int SaveDC(HDC dc);
BOOL RestoreDC(HDC dc, int n);
HGDIOBJ SelectObject(HDC dc, HGDIOBJ o);
BOOL DeleteObject(HGDIOBJ o);
HGDIOBJ GetStockObject(int i);
int GetObject(HGDIOBJ o, int size, void* out); // fonts only
HFONT CreateFontW(int h, int, int, int, int weight, DWORD italic, DWORD underline, DWORD strike, DWORD, DWORD, DWORD, DWORD, DWORD, const wchar_t* face);
#define CreateFont CreateFontW
HFONT CreateFontIndirect(const LOGFONTW* lf);
HBRUSH CreateSolidBrush(COLORREF c);
HRGN CreateRectRgnIndirect(const RECT* r);
COLORREF GetSysColor(int i);
HBRUSH GetSysColorBrush(int i);
int FillRect(HDC dc, const RECT* r, HBRUSH b);
int FrameRect(HDC dc, const RECT* r, HBRUSH b);
BOOL DrawFocusRect(HDC dc, const RECT* r);
int DrawTextW(HDC dc, const wchar_t* s, int n, RECT* r, UINT fmt);
#define DrawText DrawTextW
COLORREF SetTextColor(HDC dc, COLORREF c);
COLORREF GetTextColor(HDC dc);
COLORREF SetBkColor(HDC dc, COLORREF c);
COLORREF GetBkColor(HDC dc);
int SetBkMode(HDC dc, int m);
COLORREF SetDCBrushColor(HDC dc, COLORREF c);
BOOL GetTextExtentPoint32W(HDC dc, const wchar_t* s, int n, SIZE* sz);
#define GetTextExtentPoint32 GetTextExtentPoint32W
BOOL GetTextMetricsW(HDC dc, TEXTMETRICW* tm);
#define GetTextMetrics GetTextMetricsW
int GetDeviceCaps(HDC dc, int i);

// ---- menus: a HMENU is a QMenu* or, from NPPM_GETMENUHANDLE, a QMenuBar*
constexpr UINT MF_STRING = 0, MF_ENABLED = 0, MF_BYCOMMAND = 0, MF_UNCHECKED = 0, MF_GRAYED = 1, MF_DISABLED = 2, MF_CHECKED = 8, MF_POPUP = 0x10, MF_BYPOSITION = 0x400, MF_SEPARATOR = 0x800, MF_OWNERDRAW = 0x100;
constexpr UINT TPM_LEFTALIGN = 0, TPM_TOPALIGN = 0, TPM_LEFTBUTTON = 0, TPM_RIGHTBUTTON = 2, TPM_RIGHTALIGN = 8, TPM_NONOTIFY = 0x80, TPM_RETURNCMD = 0x100;
HMENU CreatePopupMenu();
BOOL DestroyMenu(HMENU m);
BOOL AppendMenuW(HMENU m, UINT flags, UINT_PTR id, const wchar_t* text);
#define AppendMenu AppendMenuW
BOOL InsertMenuW(HMENU m, UINT pos, UINT flags, UINT_PTR id, const wchar_t* text);
BOOL TrackPopupMenu(HMENU m, UINT flags, int x, int y, int, HWND owner, const RECT*);
DWORD CheckMenuItem(HMENU m, UINT id, UINT flags);
BOOL CheckMenuRadioItem(HMENU m, UINT first, UINT last, UINT check, UINT flags);
BOOL EnableMenuItem(HMENU m, UINT id, UINT flags);
UINT GetMenuState(HMENU m, UINT id, UINT flags);
int GetMenuStringW(HMENU m, UINT id, wchar_t* out, int n, UINT flags);
BOOL nplxSetMenuText(HMENU m, UINT id, const wchar_t* text);

// ---- clipboard
constexpr UINT CF_TEXT = 1, CF_UNICODETEXT = 13, CF_HDROP = 15;
constexpr UINT GMEM_MOVEABLE = 2, GMEM_ZEROINIT = 0x40;
BOOL OpenClipboard(HWND h);
BOOL CloseClipboard();
BOOL EmptyClipboard();
HANDLE GetClipboardData(UINT f);
HANDLE SetClipboardData(UINT f, HANDLE mem);
BOOL IsClipboardFormatAvailable(UINT f);
UINT RegisterClipboardFormatW(const wchar_t* name);
HWND GetClipboardOwner();
DWORD GetClipboardSequenceNumber();
BOOL AddClipboardFormatListener(HWND h);
BOOL RemoveClipboardFormatListener(HWND h);
HGLOBAL GlobalAlloc(UINT flags, size_t n);
void* GlobalLock(HGLOBAL m);
BOOL GlobalUnlock(HGLOBAL m);
HGLOBAL GlobalFree(HGLOBAL m);
size_t GlobalSize(HGLOBAL m);

// ---- controls
#define WC_BUTTON L"Button"
#define WC_BUTTONW L"Button"
#define WC_COMBOBOX L"ComboBox"
#define WC_COMBOBOXW L"ComboBox"
#define WC_EDIT L"Edit"
#define WC_EDITW L"Edit"
#define WC_STATIC L"Static"
#define WC_STATICW L"Static"
#define WC_LISTBOX L"ListBox"
#define WC_LISTVIEW L"SysListView32"
#define WC_LISTVIEWW L"SysListView32"
#define WC_TABCONTROL L"SysTabControl32"
#define WC_TABCONTROLW L"SysTabControl32"
#define WC_HEADER L"SysHeader32"
#define WC_HEADERW L"SysHeader32"
#define TRACKBAR_CLASS L"msctls_trackbar32"
#define TOOLTIPS_CLASS L"tooltips_class32"
#define TOOLTIPS_CLASSW L"tooltips_class32"
#define UPDOWN_CLASS L"msctls_updown32"

constexpr DWORD BS_PUSHBUTTON = 0, BS_DEFPUSHBUTTON = 1, BS_CHECKBOX = 2, BS_AUTOCHECKBOX = 3, BS_RADIOBUTTON = 4, BS_GROUPBOX = 7, BS_AUTORADIOBUTTON = 9, BS_OWNERDRAW = 0xB, BS_SPLITBUTTON = 0xC, BS_DEFSPLITBUTTON = 0xD, BS_TYPEMASK = 0xF, BS_CENTER = 0x300, BS_VCENTER = 0xC00, BS_FLAT = 0x8000, BS_LEFT = 0x100, BS_TOP = 0x400, BS_MULTILINE = 0x2000, BS_NOTIFY = 0x4000;
constexpr UINT BM_GETCHECK = 0xF0, BM_SETCHECK = 0xF1, BM_CLICK = 0xF5, BST_UNCHECKED = 0, BST_CHECKED = 1, BN_CLICKED = 0;
constexpr UINT BCN_FIRST = 0u - 1250u, BCN_DROPDOWN = BCN_FIRST + 2;
struct NMBCDROPDOWN { NMHDR hdr; RECT rcButton; };
constexpr DWORD CBS_SIMPLE = 1, CBS_DROPDOWN = 2, CBS_DROPDOWNLIST = 3, CBS_OWNERDRAWFIXED = 0x10, CBS_AUTOHSCROLL = 0x40, CBS_HASSTRINGS = 0x200;
constexpr int CB_ERR = -1, CB_GETEDITSEL = 0x140, CB_LIMITTEXT = 0x141, CB_SETEDITSEL = 0x142, CB_ADDSTRING = 0x143, CB_DELETESTRING = 0x144, CB_GETCOUNT = 0x146, CB_GETCURSEL = 0x147, CB_GETLBTEXT = 0x148, CB_GETLBTEXTLEN = 0x149, CB_INSERTSTRING = 0x14A, CB_RESETCONTENT = 0x14B, CB_SETCURSEL = 0x14E, CB_SHOWDROPDOWN = 0x14F, CB_SETITEMHEIGHT = 0x153, CB_GETITEMHEIGHT = 0x154, CB_GETDROPPEDSTATE = 0x157, CB_FINDSTRINGEXACT = 0x158, CB_SETDROPPEDWIDTH = 0x160;
constexpr UINT CBN_SELCHANGE = 1, CBN_DBLCLK = 2, CBN_SETFOCUS = 3, CBN_KILLFOCUS = 4, CBN_EDITCHANGE = 5, CBN_EDITUPDATE = 6, CBN_DROPDOWN = 7, CBN_CLOSEUP = 8;
constexpr DWORD ES_LEFT = 0, ES_CENTER = 1, ES_RIGHT = 2, ES_MULTILINE = 4, ES_AUTOVSCROLL = 0x40, ES_AUTOHSCROLL = 0x80, ES_NOHIDESEL = 0x100, ES_READONLY = 0x800, ES_WANTRETURN = 0x1000, ES_NUMBER = 0x2000;
constexpr UINT EM_GETSEL = 0xB0, EM_SETSEL = 0xB1, EM_SCROLLCARET = 0xB7, EM_REPLACESEL = 0xC2, EM_LIMITTEXT = 0xC5, EM_SETLIMITTEXT = 0xC5, EM_SETREADONLY = 0xCF;
constexpr UINT EN_SETFOCUS = 0x100, EN_KILLFOCUS = 0x200, EN_CHANGE = 0x300, EN_UPDATE = 0x400;
constexpr DWORD SS_LEFT = 0, SS_CENTER = 1, SS_RIGHT = 2, SS_OWNERDRAW = 0xD, SS_TYPEMASK = 0x1F, SS_NOPREFIX = 0x80, SS_NOTIFY = 0x100, SS_CENTERIMAGE = 0x200, SS_ENDELLIPSIS = 0x4000;
constexpr UINT STN_CLICKED = 0, STN_DBLCLK = 1;
constexpr DWORD LBS_NOTIFY = 1, LBS_NOINTEGRALHEIGHT = 0x100;
constexpr UINT LB_ADDSTRING = 0x180, LB_RESETCONTENT = 0x184, LB_SETCURSEL = 0x186, LB_GETCURSEL = 0x188, LBN_SELCHANGE = 1;
constexpr int LB_ERR = -1;
constexpr DWORD TBS_HORZ = 0, TBS_BOTTOM = 0, TBS_AUTOTICKS = 1, TBS_NOTICKS = 0x10;
constexpr UINT TBM_GETPOS = WM_USER, TBM_SETTIC = WM_USER + 4, TBM_SETPOS = WM_USER + 5, TBM_SETRANGE = WM_USER + 6, TBM_SETTICFREQ = WM_USER + 20, TBM_SETPAGESIZE = WM_USER + 21, TBM_SETLINESIZE = WM_USER + 23;
constexpr int SB_LINEUP = 0, SB_LINEDOWN = 1, SB_THUMBPOSITION = 4, SB_THUMBTRACK = 5, SB_ENDSCROLL = 8, TB_THUMBPOSITION = 4, TB_ENDTRACK = 8;

constexpr UINT NM_FIRST = 0u;
constexpr UINT NM_CLICK = NM_FIRST - 2, NM_DBLCLK = NM_FIRST - 3, NM_RETURN = NM_FIRST - 4, NM_RCLICK = NM_FIRST - 5, NM_SETFOCUS = NM_FIRST - 7, NM_KILLFOCUS = NM_FIRST - 8, NM_CUSTOMDRAW = NM_FIRST - 12;
constexpr DWORD CDDS_PREPAINT = 1, CDDS_POSTPAINT = 2, CDDS_ITEM = 0x10000, CDDS_ITEMPREPAINT = 0x10001, CDDS_ITEMPOSTPAINT = 0x10002, CDDS_SUBITEM = 0x20000;
constexpr LRESULT CDRF_DODEFAULT = 0, CDRF_NEWFONT = 2, CDRF_SKIPDEFAULT = 4, CDRF_NOTIFYPOSTPAINT = 0x10, CDRF_NOTIFYITEMDRAW = 0x20, CDRF_NOTIFYSUBITEMDRAW = 0x20;
struct NMCUSTOMDRAW { NMHDR hdr; DWORD dwDrawStage; HDC hdc; RECT rc; DWORD_PTR dwItemSpec; UINT uItemState; LPARAM lItemlParam; };
using LPNMCUSTOMDRAW = NMCUSTOMDRAW*;
struct NMLVCUSTOMDRAW { NMCUSTOMDRAW nmcd; COLORREF clrText, clrTextBk; int iSubItem; };
using LPNMLVCUSTOMDRAW = NMLVCUSTOMDRAW*;
constexpr UINT CDIS_SELECTED = 1, CDIS_FOCUS = 0x10;

// list view
constexpr DWORD LVS_REPORT = 1, LVS_SINGLESEL = 4, LVS_SHOWSELALWAYS = 8, LVS_OWNERDATA = 0x1000, LVS_NOCOLUMNHEADER = 0x4000;
constexpr DWORD LVS_EX_GRIDLINES = 1, LVS_EX_CHECKBOXES = 4, LVS_EX_HEADERDRAGDROP = 0x10, LVS_EX_FULLROWSELECT = 0x20, LVS_EX_INFOTIP = 0x400, LVS_EX_LABELTIP = 0x4000, LVS_EX_DOUBLEBUFFER = 0x10000;
constexpr UINT LVIF_TEXT = 1, LVIF_STATE = 8, LVIF_PARAM = 4, LVIS_FOCUSED = 1, LVIS_SELECTED = 2, LVNI_ALL = 0, LVNI_FOCUSED = 1, LVNI_SELECTED = 2;
constexpr UINT LVCF_FMT = 1, LVCF_WIDTH = 2, LVCF_TEXT = 4, LVCF_SUBITEM = 8;
constexpr int LVCFMT_LEFT = 0, LVCFMT_RIGHT = 1, LVCFMT_CENTER = 2, LVCFMT_FIXED_WIDTH = 0x100;
constexpr int LVIR_BOUNDS = 0, LVIR_ICON = 1, LVIR_LABEL = 2, LVSCW_AUTOSIZE = -1, LVSCW_AUTOSIZE_USEHEADER = -2;
constexpr DWORD LVSICF_NOINVALIDATEALL = 1, LVSICF_NOSCROLL = 2;
constexpr UINT LVHT_NOWHERE = 1, LVHT_ONITEM = 0xE;
struct LVITEM { UINT mask; int iItem, iSubItem; UINT state, stateMask; wchar_t* pszText; int cchTextMax; int iImage; LPARAM lParam; };
using LVITEMW = LVITEM;
struct LVCOLUMN { UINT mask; int fmt, cx; wchar_t* pszText; int cchTextMax, iSubItem; };
struct LVHITTESTINFO { POINT pt; UINT flags; int iItem, iSubItem; };
struct NMITEMACTIVATE { NMHDR hdr; int iItem, iSubItem; UINT uNewState, uOldState, uChanged; POINT ptAction; LPARAM lParam; UINT uKeyFlags; };
struct NMLISTVIEW { NMHDR hdr; int iItem, iSubItem; UINT uNewState, uOldState, uChanged; POINT ptAction; LPARAM lParam; };
struct NMLVDISPINFO { NMHDR hdr; LVITEM item; };
struct NMLVKEYDOWN { NMHDR hdr; WORD wVKey; UINT flags; };
using LPNMLVKEYDOWN = NMLVKEYDOWN*;
using LPNMITEMACTIVATE = NMITEMACTIVATE*;
struct HDITEM { UINT mask; int cxy; wchar_t* pszText; int cchTextMax, fmt; LPARAM lParam; };
struct NMHEADER { NMHDR hdr; int iItem, iButton; HDITEM* pitem; };
struct HDHITTESTINFO { POINT pt; UINT flags; int iItem; };
constexpr UINT LVN_FIRST = 0u - 100u;
constexpr UINT LVN_ITEMCHANGED = LVN_FIRST - 1, LVN_COLUMNCLICK = LVN_FIRST - 8, LVN_KEYDOWN = LVN_FIRST - 55, LVN_GETDISPINFO = LVN_FIRST - 77;
constexpr UINT HDN_FIRST = 0u - 300u;
constexpr int HDN_ITEMCHANGED = -321, HDN_ITEMCLICKA = -302, HDN_ITEMCLICKW = -322, HDN_DIVIDERDBLCLICKA = -305, HDN_DIVIDERDBLCLICKW = -325, HDN_DIVIDERDBLCLICK = -325,
	HDN_BEGINTRACKA = -306, HDN_BEGINTRACKW = -326, HDN_BEGINDRAG = -310, HDN_ENDDRAG = -311;
constexpr UINT HDM_HITTEST = 0x1206;
constexpr UINT LVM_GETITEMTEXTW = 0x1000 + 115;

// what the list control does behind the ListView_* macros
struct NplxList
{
	virtual ~NplxList() = default;
	virtual int count() const = 0;
	virtual void setCount(int n) = 0;
	virtual int columnCount() const = 0;
	virtual int insertColumn(int at, const LVCOLUMN& c) = 0;
	virtual void setColumn(int at, const LVCOLUMN& c) = 0;
	virtual void deleteColumn(int at) = 0;
	virtual int columnWidth(int c) const = 0;
	virtual void setColumnWidth(int c, int w) = 0;
	virtual void order(int n, int* out) const = 0;
	virtual void clear() = 0;
	virtual int insertItem(const LVITEM& it) = 0;
	virtual void setItemText(int row, int col, const wchar_t* s) = 0;
	virtual std::wstring itemText(int row, int col) const = 0;
	virtual void setState(int row, UINT state, UINT mask) = 0;
	virtual UINT state(int row, UINT mask) const = 0;
	virtual int next(int from, UINT flags) const = 0;
	virtual int selectedCount() const = 0;
	virtual void ensureVisible(int row, bool partialOk) = 0;
	virtual void scrollBy(int dy) = 0;
	virtual int topIndex() const = 0;
	virtual int rowHeight() const = 0;
	virtual bool itemRect(int row, RECT* r) const = 0;
	virtual bool subItemRect(int row, int col, RECT* r) const = 0;
	virtual int hitTest(LVHITTESTINFO* i) const = 0;
	virtual void redraw(int from, int to) = 0;
	virtual HWND header() const = 0;
	virtual DWORD exStyle() const = 0;
	virtual void setExStyle(DWORD ex) = 0;
	virtual COLORREF textColor() const = 0;
	virtual COLORREF backColor() const = 0;
};
NplxList* nplxList(HWND h); // an inert list for a handle that isn't one (never null)
inline int ListView_GetItemCount(HWND h) { return nplxList(h)->count(); }
inline void ListView_SetItemCountEx(HWND h, int n, DWORD) { nplxList(h)->setCount(n); }
inline void ListView_SetItemCount(HWND h, int n) { nplxList(h)->setCount(n); }
inline int ListView_InsertColumn(HWND h, int i, const LVCOLUMN* c) { return nplxList(h)->insertColumn(i, *c); }
inline BOOL ListView_SetColumn(HWND h, int i, const LVCOLUMN* c) { nplxList(h)->setColumn(i, *c); return TRUE; }
inline BOOL ListView_DeleteColumn(HWND h, int i) { nplxList(h)->deleteColumn(i); return TRUE; }
inline int ListView_GetColumnWidth(HWND h, int i) { return nplxList(h)->columnWidth(i); }
inline BOOL ListView_SetColumnWidth(HWND h, int i, int w) { nplxList(h)->setColumnWidth(i, w); return TRUE; }
inline BOOL ListView_GetColumnOrderArray(HWND h, int n, int* out) { nplxList(h)->order(n, out); return TRUE; }
inline BOOL ListView_DeleteAllItems(HWND h) { nplxList(h)->clear(); return TRUE; }
inline int ListView_InsertItem(HWND h, const LVITEM* it) { return nplxList(h)->insertItem(*it); }
inline void ListView_SetItemText(HWND h, int row, int col, const wchar_t* s) { nplxList(h)->setItemText(row, col, s); }
inline void ListView_SetItemState(HWND h, int row, UINT state, UINT mask) { nplxList(h)->setState(row, state, mask); }
inline UINT ListView_GetItemState(HWND h, int row, UINT mask) { return nplxList(h)->state(row, mask); }
inline int ListView_GetNextItem(HWND h, int from, UINT flags) { return nplxList(h)->next(from, flags); }
inline int ListView_GetSelectedCount(HWND h) { return nplxList(h)->selectedCount(); }
inline BOOL ListView_EnsureVisible(HWND h, int row, BOOL partial) { nplxList(h)->ensureVisible(row, partial != FALSE); return TRUE; }
inline BOOL ListView_Scroll(HWND h, int, int dy) { nplxList(h)->scrollBy(dy); return TRUE; }
inline int ListView_GetTopIndex(HWND h) { return nplxList(h)->topIndex(); }
inline DWORD ListView_GetItemSpacing(HWND h, BOOL) { return static_cast<DWORD>(nplxList(h)->rowHeight()) << 16; }
inline BOOL ListView_GetItemRect(HWND h, int row, RECT* r, int) { return nplxList(h)->itemRect(row, r); }
inline BOOL ListView_GetSubItemRect(HWND h, int row, int col, int, RECT* r) { return nplxList(h)->subItemRect(row, col, r); }
inline int ListView_HitTest(HWND h, LVHITTESTINFO* i) { return nplxList(h)->hitTest(i); }
inline int ListView_SubItemHitTest(HWND h, LVHITTESTINFO* i) { return nplxList(h)->hitTest(i); }
inline BOOL ListView_RedrawItems(HWND h, int a, int b) { nplxList(h)->redraw(a, b); return TRUE; }
inline HWND ListView_GetHeader(HWND h) { return nplxList(h)->header(); }
inline DWORD ListView_GetExtendedListViewStyle(HWND h) { return nplxList(h)->exStyle(); }
inline void ListView_SetExtendedListViewStyle(HWND h, DWORD ex) { nplxList(h)->setExStyle(ex); }
inline COLORREF ListView_GetTextColor(HWND h) { return nplxList(h)->textColor(); }
inline COLORREF ListView_GetBkColor(HWND h) { return nplxList(h)->backColor(); }
int Header_GetItemCount(HWND header);
BOOL Header_GetItemRect(HWND header, int i, RECT* r);

// tab control
constexpr DWORD TCS_BOTTOM = 2, TCS_SINGLELINE = 0, TCS_FOCUSNEVER = 0x8000;
constexpr UINT TCIF_TEXT = 1, TCIF_PARAM = 8;
struct TCITEM { UINT mask; wchar_t* pszText; int cchTextMax, iImage; LPARAM lParam; };
struct TCHITTESTINFO { POINT pt; UINT flags; };
constexpr UINT TCN_SELCHANGE = 0u - 551u, TCN_SELCHANGING = 0u - 552u;
struct NplxTabs
{
	virtual ~NplxTabs() = default;
	virtual int count() const = 0;
	virtual int current() const = 0;
	virtual void setCurrent(int i) = 0;
	virtual int insert(int at, const std::wstring& text) = 0;
	virtual void setText(int i, const std::wstring& text) = 0;
	virtual void clear() = 0;
	virtual bool rect(int i, RECT* r) const = 0;
	virtual int hit(POINT p) const = 0;
	virtual void setPadding(int x, int y) = 0;
	virtual int setMinWidth(int w) = 0;
};
NplxTabs* nplxTabs(HWND h); // never null
inline int TabCtrl_GetItemCount(HWND h) { return nplxTabs(h)->count(); }
inline int TabCtrl_GetCurSel(HWND h) { return nplxTabs(h)->current(); }
inline int TabCtrl_SetCurSel(HWND h, int i) { nplxTabs(h)->setCurrent(i); return i; }
inline int TabCtrl_InsertItem(HWND h, int i, const TCITEM* it) { return nplxTabs(h)->insert(i, it->pszText ? it->pszText : L""); }
inline BOOL TabCtrl_SetItem(HWND h, int i, const TCITEM* it) { nplxTabs(h)->setText(i, it->pszText ? it->pszText : L""); return TRUE; }
inline BOOL TabCtrl_DeleteAllItems(HWND h) { nplxTabs(h)->clear(); return TRUE; }
inline BOOL TabCtrl_GetItemRect(HWND h, int i, RECT* r) { return nplxTabs(h)->rect(i, r); }
inline int TabCtrl_HitTest(HWND h, TCHITTESTINFO* i) { return nplxTabs(h)->hit(i->pt); }
inline void TabCtrl_SetPadding(HWND h, int x, int y) { nplxTabs(h)->setPadding(x, y); }
inline int TabCtrl_SetMinTabWidth(HWND h, int w) { return nplxTabs(h)->setMinWidth(w); }

// tooltips
constexpr DWORD TTS_ALWAYSTIP = 1, TTS_NOPREFIX = 2, TTS_BALLOON = 0x40;
constexpr UINT TTF_IDISHWND = 1, TTF_SUBCLASS = 0x10;
constexpr UINT TTM_ACTIVATE = WM_USER + 1, TTM_SETDELAYTIME = WM_USER + 3, TTM_GETTOOLCOUNT = WM_USER + 13, TTM_SETMAXTIPWIDTH = WM_USER + 24, TTM_POP = WM_USER + 28, TTM_ADDTOOL = WM_USER + 50, TTM_DELTOOL = WM_USER + 51, TTM_UPDATETIPTEXT = WM_USER + 57, TTM_ENUMTOOLS = WM_USER + 58;
constexpr UINT TTN_GETDISPINFOW = 0u - 530u, TTN_GETDISPINFO = TTN_GETDISPINFOW;
#define LPSTR_TEXTCALLBACK (reinterpret_cast<wchar_t*>(static_cast<intptr_t>(-1)))
#define LPSTR_TEXTCALLBACKW LPSTR_TEXTCALLBACK
struct TOOLINFO { UINT cbSize, uFlags; HWND hwnd; UINT_PTR uId; RECT rect; HINSTANCE hinst; wchar_t* lpszText; LPARAM lParam; };
struct NMTTDISPINFOW { NMHDR hdr; wchar_t* lpszText; wchar_t szText[80]; HINSTANCE hinst; UINT uFlags; LPARAM lParam; };
using LPNMTTDISPINFO = NMTTDISPINFOW*;
using LPNMTTDISPINFOW = NMTTDISPINFOW*;
using NMTTDISPINFO = NMTTDISPINFOW;
