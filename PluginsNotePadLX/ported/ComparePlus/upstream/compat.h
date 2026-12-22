// This file is part of the NotePadLX port of ComparePlus (GPL-3.0-or-later).
// NPLX: the portable pieces upstream's code takes from the Windows headers and the MS C runtime that the SDK's
// win32compat.h does not have: _snwprintf_s with the MS meaning of %s in wide formats (a wide string; %ls on Linux), the
// path helpers of shlwapi on '/' paths, and the text conversions of a Scintilla code page (MultiByteToWideChar).
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <cwchar>
#include <iterator>
#include <string>

#include "win32compat.h" // the NotePadLX SDK: MAX_PATH, _countof, wcscpy_s, CharLowerW, MB_*...

// the MS wide printf: %s and %c take wide arguments (win32compat.h maps _snwprintf_s to swprintf, where %s is narrow)
#undef _snwprintf_s
std::wstring msWideFormat(const wchar_t* format);
int _snwprintf_s(wchar_t* buf, size_t bufSize, size_t count, const wchar_t* format, ...);

// --- shlwapi path helpers, for '/' separated paths ---

wchar_t* PathFindFileNameW(const wchar_t* path);
wchar_t* PathFindExtensionW(const wchar_t* path);
void PathRemoveExtensionW(wchar_t* path);
bool PathRemoveFileSpecW(wchar_t* path);
bool PathAppendW(wchar_t* path, const wchar_t* more); // path holds MAX_PATH characters
bool PathFileExistsW(const wchar_t* path);
bool PathIsDirectoryW(const wchar_t* path);

// --- text of a Scintilla code page <-> wchar_t (UTF-32 on Linux) ---

// as MultiByteToWideChar(codepage, 0, mb, mbLen, wc, wcLen): wc == nullptr gives the length needed. UTF-8 for
// CP_UTF8 (SC_CP_UTF8), otherwise one character per byte (Latin-1). Bytes that are not valid UTF-8 become
// U+DC80..U+DCFF and go back to the same byte, so byte positions stay exact. mbLen < 0: up to and with the NUL.
int cpToWide(int codepage, const char* mb, int mbLen, wchar_t* wc, int wcLen);
// as WideCharToMultiByte(codepage, 0, wc, wcLen, mb, mbLen, NULL, NULL)
int wideToCp(int codepage, const wchar_t* wc, int wcLen, char* mb, int mbLen);

// GetTickCount: milliseconds of a monotonic clock
uint32_t tickCountMs();
