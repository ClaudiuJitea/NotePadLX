#ifndef _base_h_
#define _base_h_
//----------------------------------------------------------------------------
// NPLX: in place of <windows.h> and <TCHAR.h>: TCHAR is wchar_t (upstream's Unicode build); a window handle is a
// NotePadLX handle, ::SendMessage sends through the host (base.cpp)

#include <cstdint>
#include <cstring>
#include <cwchar>
#include <cwctype>
#include <string>

#include "win32compat.h"

typedef void* HWND;
typedef wchar_t TCHAR;
#ifndef _T
#define _T(x) L##x
#endif
#ifndef TEXT
#define TEXT(x) L##x
#endif
#ifndef NULL
#define NULL nullptr
#endif

LRESULT SendMessage(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam);

#ifndef WM_SETREDRAW
#define WM_SETREDRAW 0x000B // not sent to the editor (base.cpp)
#endif
#ifndef VK_RETURN
#define VK_RETURN 0x0D
#endif

// UTF-8 and wide strings (base.cpp, with Qt)
std::string nplxToUtf8(const std::wstring& s);
std::wstring nplxFromUtf8(const std::string& s);

inline char* lstrcpyA(char* d, const char* s) { return std::strcpy(d, s); }
#define wsprintfA std::sprintf

inline size_t _tcslen(const wchar_t* s) { return std::wcslen(s); }
inline const wchar_t* _tcschr(const wchar_t* s, wchar_t c) { return std::wcschr(s, c); }
inline const wchar_t* _tcsrchr(const wchar_t* s, wchar_t c) { return std::wcsrchr(s, c); }
inline int _tcscmp(const wchar_t* a, const wchar_t* b) { return std::wcscmp(a, b); }
inline int _tcsicmp(const wchar_t* a, const wchar_t* b) { return ::wcscasecmp(a, b); }
inline int _tcsnicmp(const wchar_t* a, const wchar_t* b, size_t n) { return ::wcsncasecmp(a, b, n); }
inline wchar_t _totlower(wchar_t c) { return static_cast<wchar_t>(std::towlower(c)); }
inline wchar_t _totupper(wchar_t c) { return static_cast<wchar_t>(std::towupper(c)); }
inline wchar_t* CharLower(wchar_t* s) { for (wchar_t* p = s; p && *p; ++p) *p = static_cast<wchar_t>(std::towlower(*p)); return s; }
inline wchar_t* CharUpper(wchar_t* s) { for (wchar_t* p = s; p && *p; ++p) *p = static_cast<wchar_t>(std::towupper(*p)); return s; }

//----------------------------------------------------------------------------
#endif
