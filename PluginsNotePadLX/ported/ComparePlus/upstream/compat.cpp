// This file is part of the NotePadLX port of ComparePlus (GPL-3.0-or-later).
// NPLX: see compat.h.

#include "compat.h"

#include <chrono>
#include <cstdarg>
#include <sys/stat.h>
#include <vector>


std::wstring msWideFormat(const wchar_t* format)
{
	std::wstring out;
	if (!format)
		return out;

	for (const wchar_t* p = format; *p; ++p)
	{
		out += *p;
		if (*p != L'%')
			continue;

		if (p[1] == L'%')
		{
			out += *++p;
			continue;
		}

		// flags, width, precision
		while (p[1] && std::wcschr(L"-+ #0123456789.*", p[1]))
			out += *++p;

		bool hasLength = false;
		while (p[1] && std::wcschr(L"hlLqjzt", p[1]))
		{
			out += *++p;
			hasLength = true;
		}

		// the MS I64 / I32 / I length prefixes
		if (p[1] == L'I')
		{
			++p;
			if (p[1] == L'6' && p[2] == L'4')
			{
				p += 2;
				out += L"ll";
			}
			else if (p[1] == L'3' && p[2] == L'2')
			{
				p += 2;
			}
			else
			{
				out += L"z";
			}
			hasLength = true;
		}

		if (p[1] == L's' || p[1] == L'c')
		{
			if (!hasLength)
				out += L'l';
			out += *++p;
		}
		else if (p[1] == L'S' || p[1] == L'C')
		{
			// the narrow string / character of an MS wide format
			out += static_cast<wchar_t>(std::towlower(*++p));
		}
	}

	return out;
}


int _snwprintf_s(wchar_t* buf, size_t bufSize, size_t count, const wchar_t* format, ...)
{
	if (!buf || bufSize == 0)
		return -1;

	const size_t limit = (count == _TRUNCATE || count >= bufSize) ? bufSize : count + 1;
	const std::wstring fmt = msWideFormat(format);

	va_list args;
	va_start(args, format);
	const int n = std::vswprintf(buf, limit, fmt.c_str(), args);
	va_end(args);

	if (n < 0)
	{
		// truncated (glibc returns -1 and leaves the buffer partly written)
		buf[limit - 1] = L'\0';
		return -1;
	}

	return n;
}


wchar_t* PathFindFileNameW(const wchar_t* path)
{
	if (!path)
		return nullptr;
	const wchar_t* slash = std::wcsrchr(path, L'/');
	return const_cast<wchar_t*>(slash ? slash + 1 : path);
}


wchar_t* PathFindExtensionW(const wchar_t* path)
{
	if (!path)
		return nullptr;
	wchar_t* name = PathFindFileNameW(path);
	wchar_t* dot = std::wcsrchr(name, L'.');
	return dot ? dot : name + std::wcslen(name);
}


void PathRemoveExtensionW(wchar_t* path)
{
	if (path)
		*PathFindExtensionW(path) = L'\0';
}


bool PathRemoveFileSpecW(wchar_t* path)
{
	if (!path || !*path)
		return false;
	wchar_t* slash = std::wcsrchr(path, L'/');
	if (!slash)
	{
		*path = L'\0';
		return true;
	}
	if (slash == path)
	{
		const bool changed = path[1] != L'\0';
		path[1] = L'\0';
		return changed;
	}
	*slash = L'\0';
	return true;
}


bool PathAppendW(wchar_t* path, const wchar_t* more)
{
	if (!path || !more)
		return false;
	while (*more == L'/')
		++more;
	size_t len = std::wcslen(path);
	if (len && path[len - 1] != L'/')
	{
		if (len + 1 >= MAX_PATH)
			return false;
		path[len++] = L'/';
		path[len] = L'\0';
	}
	if (len + std::wcslen(more) >= MAX_PATH)
		return false;
	return wcscat_s(path, MAX_PATH, more) == 0;
}


namespace
{

bool statWide(const wchar_t* path, struct stat* st)
{
	if (!path || !*path)
		return false;
	std::vector<char> utf8(std::wcslen(path) * 4 + 1);
	wideToCp(CP_UTF8, path, -1, utf8.data(), static_cast<int>(utf8.size()));
	return ::stat(utf8.data(), st) == 0;
}

} // anonymous namespace


bool PathFileExistsW(const wchar_t* path)
{
	struct stat st;
	return statWide(path, &st);
}


bool PathIsDirectoryW(const wchar_t* path)
{
	struct stat st;
	return statWide(path, &st) && S_ISDIR(st.st_mode);
}


namespace
{

// decodes one character at s[i] (n bytes in all); returns its length in bytes
int decodeUtf8(const unsigned char* s, int i, int n, char32_t& cp)
{
	const unsigned char c = s[i];
	int len = 0;
	char32_t min = 0;

	if (c < 0x80)
	{
		cp = c;
		return 1;
	}
	else if ((c & 0xE0) == 0xC0)
	{
		len = 2;
		cp = c & 0x1F;
		min = 0x80;
	}
	else if ((c & 0xF0) == 0xE0)
	{
		len = 3;
		cp = c & 0x0F;
		min = 0x800;
	}
	else if ((c & 0xF8) == 0xF0)
	{
		len = 4;
		cp = c & 0x07;
		min = 0x10000;
	}
	else
	{
		cp = 0xDC00 + c;
		return 1;
	}

	if (i + len > n)
	{
		cp = 0xDC00 + c;
		return 1;
	}

	for (int k = 1; k < len; ++k)
	{
		const unsigned char cc = s[i + k];
		if ((cc & 0xC0) != 0x80)
		{
			cp = 0xDC00 + c;
			return 1;
		}
		cp = (cp << 6) | (cc & 0x3F);
	}

	if (cp < min || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF))
	{
		cp = 0xDC00 + c;
		return 1;
	}

	return len;
}


int encodeUtf8(char32_t cp, char* out)
{
	if (cp >= 0xDC80 && cp <= 0xDCFF)
	{
		// a byte that was not valid UTF-8
		if (out)
			out[0] = static_cast<char>(cp - 0xDC00);
		return 1;
	}
	if (cp < 0x80)
	{
		if (out)
			out[0] = static_cast<char>(cp);
		return 1;
	}
	if (cp < 0x800)
	{
		if (out)
		{
			out[0] = static_cast<char>(0xC0 | (cp >> 6));
			out[1] = static_cast<char>(0x80 | (cp & 0x3F));
		}
		return 2;
	}
	if (cp < 0x10000)
	{
		if (cp >= 0xD800 && cp <= 0xDFFF)
			cp = 0xFFFD;
		if (out)
		{
			out[0] = static_cast<char>(0xE0 | (cp >> 12));
			out[1] = static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
			out[2] = static_cast<char>(0x80 | (cp & 0x3F));
		}
		return 3;
	}
	if (cp > 0x10FFFF)
		return encodeUtf8(0xFFFD, out);
	if (out)
	{
		out[0] = static_cast<char>(0xF0 | (cp >> 18));
		out[1] = static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
		out[2] = static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
		out[3] = static_cast<char>(0x80 | (cp & 0x3F));
	}
	return 4;
}

} // anonymous namespace


int cpToWide(int codepage, const char* mb, int mbLen, wchar_t* wc, int wcLen)
{
	if (!mb)
		return 0;
	if (mbLen < 0)
		mbLen = static_cast<int>(std::strlen(mb)) + 1;

	const auto* s = reinterpret_cast<const unsigned char*>(mb);
	int count = 0;

	for (int i = 0; i < mbLen;)
	{
		char32_t cp;
		int len = 1;

		if (codepage == CP_UTF8)
			len = decodeUtf8(s, i, mbLen, cp);
		else
			cp = s[i];

		if (wc)
		{
			if (count >= wcLen)
				return 0;
			wc[count] = static_cast<wchar_t>(cp);
		}

		++count;
		i += len;
	}

	return count;
}


int wideToCp(int codepage, const wchar_t* wc, int wcLen, char* mb, int mbLen)
{
	if (!wc)
		return 0;
	if (wcLen < 0)
		wcLen = static_cast<int>(std::wcslen(wc)) + 1;

	int count = 0;
	char buf[4];

	for (int i = 0; i < wcLen; ++i)
	{
		const char32_t cp = static_cast<char32_t>(wc[i]);
		int len = 1;

		if (codepage == CP_UTF8)
			len = encodeUtf8(cp, buf);
		else
			buf[0] = (cp < 0x100) ? static_cast<char>(cp) : '?';

		if (mb)
		{
			if (count + len > mbLen)
				return 0;
			std::memcpy(mb + count, buf, len);
		}

		count += len;
	}

	return count;
}


uint32_t tickCountMs()
{
	using namespace std::chrono;
	return static_cast<uint32_t>(duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count());
}
