// NPLX: the few Win32 names the portable engine files use (DWORD, swprintf_s), for Linux.
#pragma once

#include <cstddef>
#include <cwchar>

#include <cstdint>
using DWORD = uint32_t; // as NotePadLX's win32compat.h

template <size_t N, class... Args>
int swprintf_s(wchar_t (&buffer)[N], const wchar_t *format, Args... args) {
  return std::swprintf(buffer, N, format, args...);
}
