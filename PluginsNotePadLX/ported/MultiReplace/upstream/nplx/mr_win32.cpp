// This file is part of the NotePadLX port of MultiReplace (GPL-3.0-or-later).
// NPLX: mr_win32.h without a user interface: code pages, locale, files.
#include "mr_win32.h"

#include "NplxPluginKit.h"

#include <QChar>
#include <QLocale>
#include <QString>

#include <chrono>
#include <ctime>
#include <dirent.h>
#include <fcntl.h>
#include <fnmatch.h>
#include <fstream>
#include <iconv.h>
#include <memory>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <sys/vfs.h>
#include <thread>
#include <unistd.h>
#include <vector>

namespace
{
thread_local DWORD g_error = 0;

// windows-1252, the ANSI code page of this layer; the five bytes it leaves open keep their value, as on Windows
constexpr char16_t CP1252[32] = {
	0x20AC, 0x81, 0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021, 0x02C6, 0x2030, 0x0160, 0x2039, 0x0152, 0x8D, 0x017D, 0x8F,
	0x90, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014, 0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0x9D, 0x017E, 0x0178 };

UINT realCodePage(UINT cp) { return cp == CP_ACP || cp == CP_OEMCP ? 1252 : cp; }

std::string iconvName(UINT cp)
{
	switch (cp)
	{
	case 20127: return "ASCII";
	case 20866: return "KOI8-R";
	case 21866: return "KOI8-U";
	case 932: return "CP932";
	case 936: return "CP936";
	case 949: return "CP949";
	case 950: return "CP950";
	case 54936: return "GB18030";
	default: break;
	}
	if (cp >= 28591 && cp <= 28606)
		return "ISO-8859-" + std::to_string(cp - 28590);
	return "CP" + std::to_string(cp);
}

// all of in, converted; bad: something could not be. A bad byte or character becomes subst
std::string convert(const char* to, const char* from, const char* in, size_t n, size_t unit, const std::string& subst, bool& bad)
{
	bad = false;
	const iconv_t cd = ::iconv_open(to, from);
	if (cd == reinterpret_cast<iconv_t>(-1))
	{
		bad = true;
		return {};
	}
	std::string out;
	std::vector<char> buf(16384);
	char* src = const_cast<char*>(in);
	size_t left = n;
	while (left > 0)
	{
		char* dst = buf.data();
		size_t room = buf.size();
		const size_t r = ::iconv(cd, &src, &left, &dst, &room);
		const int err = errno;
		out.append(buf.data(), buf.size() - room);
		if (r == static_cast<size_t>(-1) && err != E2BIG)
		{
			bad = true;
			out += subst;
			const size_t skip = std::min(left, unit);
			src += skip;
			left -= skip;
		}
	}
	::iconv_close(cd);
	return out;
}

std::wstring utf8ToWide(const char* s, size_t n, bool& bad)
{
	std::wstring out;
	out.reserve(n);
	bad = false;
	const auto* p = reinterpret_cast<const unsigned char*>(s);
	for (size_t i = 0; i < n;)
	{
		const unsigned char c = p[i];
		if (c < 0x80)
		{
			out += static_cast<wchar_t>(c);
			++i;
			continue;
		}
		const int more = c >= 0xC2 && c <= 0xDF ? 1 : c >= 0xE0 && c <= 0xEF ? 2 : c >= 0xF0 && c <= 0xF4 ? 3 : 0;
		uint32_t v = more == 1 ? c & 0x1F : more == 2 ? c & 0x0F : c & 0x07;
		int got = 0;
		while (got < more && i + 1 + got < n)
		{
			const unsigned char d = p[i + 1 + got];
			const unsigned char lo = got ? 0x80 : c == 0xE0 ? 0xA0 : c == 0xF0 ? 0x90 : 0x80;
			const unsigned char hi = got ? 0xBF : c == 0xED ? 0x9F : c == 0xF4 ? 0x8F : 0xBF;
			if (d < lo || d > hi)
				break;
			v = (v << 6) | (d & 0x3F);
			++got;
		}
		if (more == 0 || got < more)
		{
			bad = true;
			out += L'\xFFFD';
			i += 1 + static_cast<size_t>(got);
		}
		else
		{
			out += static_cast<wchar_t>(v);
			i += 1 + static_cast<size_t>(more);
		}
	}
	return out;
}

std::string wideToUtf8(const wchar_t* s, size_t n, bool& bad)
{
	std::string out;
	out.reserve(n);
	bad = false;
	for (size_t i = 0; i < n; ++i)
	{
		uint32_t c = static_cast<uint32_t>(s[i]);
		if (c >= 0xD800 && c <= 0xDBFF && i + 1 < n && s[i + 1] >= 0xDC00 && s[i + 1] <= 0xDFFF) // UTF-16 text widened by upstream
			c = 0x10000 + ((c - 0xD800) << 10) + (static_cast<uint32_t>(s[++i]) - 0xDC00);
		if ((c >= 0xD800 && c <= 0xDFFF) || c > 0x10FFFF)
		{
			bad = true;
			c = 0xFFFD;
		}
		if (c < 0x80)
			out += static_cast<char>(c);
		else if (c < 0x800)
		{
			out += static_cast<char>(0xC0 | (c >> 6));
			out += static_cast<char>(0x80 | (c & 0x3F));
		}
		else if (c < 0x10000)
		{
			out += static_cast<char>(0xE0 | (c >> 12));
			out += static_cast<char>(0x80 | ((c >> 6) & 0x3F));
			out += static_cast<char>(0x80 | (c & 0x3F));
		}
		else
		{
			out += static_cast<char>(0xF0 | (c >> 18));
			out += static_cast<char>(0x80 | ((c >> 12) & 0x3F));
			out += static_cast<char>(0x80 | ((c >> 6) & 0x3F));
			out += static_cast<char>(0x80 | (c & 0x3F));
		}
	}
	return out;
}

template <class C>
int give(const std::basic_string<C>& s, C* out, int size)
{
	if (size == 0 || !out)
		return static_cast<int>(s.size());
	if (s.size() > static_cast<size_t>(size))
	{
		g_error = ERANGE;
		return 0;
	}
	std::copy(s.begin(), s.end(), out);
	return static_cast<int>(s.size());
}

int fdOf(HANDLE f) { return static_cast<int>(reinterpret_cast<intptr_t>(f)) - 1; } // the handle is the descriptor + 1

FILETIME toFileTime(const timespec& t)
{
	const uint64_t v = (static_cast<uint64_t>(t.tv_sec) + 11644473600ull) * 10000000ull + static_cast<uint64_t>(t.tv_nsec) / 100;
	FILETIME f;
	f.dwLowDateTime = static_cast<DWORD>(v);
	f.dwHighDateTime = static_cast<DWORD>(v >> 32);
	return f;
}
} // namespace

// ---- strings

int MultiByteToWideChar(UINT codePage, DWORD flags, const char* str, int len, wchar_t* out, int outLen)
{
	if (!str || len == 0)
	{
		g_error = EINVAL;
		return 0;
	}
	const size_t n = len < 0 ? std::strlen(str) + 1 : static_cast<size_t>(len);
	const UINT cp = realCodePage(codePage);
	std::wstring w;
	bool bad = false;
	if (cp == CP_UTF8)
		w = utf8ToWide(str, n, bad);
	else if (cp == 1252 || cp == 28591)
	{
		w.resize(n);
		for (size_t i = 0; i < n; ++i)
		{
			const auto c = static_cast<unsigned char>(str[i]);
			w[i] = cp == 1252 && c >= 0x80 && c < 0xA0 ? static_cast<wchar_t>(CP1252[c - 0x80]) : static_cast<wchar_t>(c);
		}
	}
	else
	{
		const std::string bytes = convert("WCHAR_T", iconvName(cp).c_str(), str, n, 1, std::string(reinterpret_cast<const char*>(L"\xFFFD"), sizeof(wchar_t)), bad);
		w.resize(bytes.size() / sizeof(wchar_t));
		std::memcpy(w.data(), bytes.data(), w.size() * sizeof(wchar_t));
	}
	if ((bad && (flags & MB_ERR_INVALID_CHARS)) || w.empty())
	{
		g_error = ERROR_NO_UNICODE_TRANSLATION;
		return 0;
	}
	return give(w, out, outLen);
}

int WideCharToMultiByte(UINT codePage, DWORD flags, const wchar_t* str, int len, char* out, int outLen, const char* def, BOOL* usedDef)
{
	if (usedDef)
		*usedDef = FALSE;
	if (!str || len == 0)
	{
		g_error = EINVAL;
		return 0;
	}
	const size_t n = len < 0 ? std::wcslen(str) + 1 : static_cast<size_t>(len);
	const UINT cp = realCodePage(codePage);
	std::string s;
	bool bad = false;
	const std::string subst = def ? def : "?";
	if (cp == CP_UTF8)
		s = wideToUtf8(str, n, bad);
	else if (cp == 1252 || cp == 28591)
	{
		s.reserve(n);
		for (size_t i = 0; i < n; ++i)
		{
			const auto c = static_cast<uint32_t>(str[i]);
			if (c < 0x80 || (c >= 0xA0 && c < 0x100) || (cp == 28591 && c < 0x100))
			{
				s += static_cast<char>(c);
				continue;
			}
			const auto* at = cp == 1252 ? std::find(std::begin(CP1252), std::end(CP1252), static_cast<char16_t>(c)) : std::end(CP1252);
			if (c <= 0xFFFF && at != std::end(CP1252))
				s += static_cast<char>(0x80 + (at - std::begin(CP1252)));
			else
			{
				bad = true;
				s += subst;
			}
		}
	}
	else
		s = convert(iconvName(cp).c_str(), "WCHAR_T", reinterpret_cast<const char*>(str), n * sizeof(wchar_t), sizeof(wchar_t), subst, bad);
	if (bad && usedDef)
		*usedDef = TRUE;
	if (s.empty() || (bad && (flags & WC_ERR_INVALID_CHARS)))
	{
		g_error = ERROR_NO_UNICODE_TRANSLATION;
		return 0;
	}
	return give(s, out, outLen);
}

UINT GetACP() { return 1252; }

BOOL GetCPInfo(UINT codePage, CPINFO* info)
{
	*info = CPINFO{};
	const UINT cp = realCodePage(codePage);
	info->MaxCharSize = cp == CP_UTF8 || cp == 54936 ? 4 : cp == 932 || cp == 936 || cp == 949 || cp == 950 || cp == 1361 ? 2 : 1;
	info->DefaultChar[0] = '?';
	return TRUE;
}

BOOL IsDBCSLeadByteEx(UINT codePage, BYTE b)
{
	switch (codePage)
	{
	case 932: return (b >= 0x81 && b <= 0x9F) || (b >= 0xE0 && b <= 0xFC);
	case 936:
	case 949:
	case 950: return b >= 0x81 && b <= 0xFE;
	case 1361: return (b >= 0x84 && b <= 0xD3) || (b >= 0xD8 && b <= 0xDE) || (b >= 0xE0 && b <= 0xF9);
	default: return FALSE;
	}
}

// one character to one character, as LCMapStringEx without linguistic casing
int LCMapStringEx(const wchar_t*, DWORD flags, const wchar_t* src, int srcLen, wchar_t* dst, int dstLen, void*, void*, LPARAM)
{
	const size_t n = srcLen < 0 ? std::wcslen(src) + 1 : static_cast<size_t>(srcLen);
	if (dstLen == 0)
		return static_cast<int>(n);
	if (static_cast<size_t>(dstLen) < n)
		return 0;
	for (size_t i = 0; i < n; ++i)
	{
		const auto c = static_cast<char32_t>(src[i]);
		dst[i] = static_cast<wchar_t>((flags & LCMAP_UPPERCASE) ? QChar::toUpper(c) : (flags & LCMAP_LOWERCASE) ? QChar::toLower(c) : c);
	}
	return static_cast<int>(n);
}

DWORD CharLowerBuffW(wchar_t* s, DWORD n)
{
	for (DWORD i = 0; i < n; ++i)
		s[i] = static_cast<wchar_t>(QChar::toLower(static_cast<char32_t>(s[i])));
	return n;
}

int GetLocaleInfoW(LCID, DWORD type, wchar_t* out, int size)
{
	const QLocale loc = QLocale::system();
	std::wstring v;
	if (type == LOCALE_STHOUSAND)
		v = loc.groupSeparator().toStdWString();
	else if (type == LOCALE_SDECIMAL)
		v = loc.decimalPoint().toStdWString();
	else if (type == LOCALE_SLIST) // a semicolon where the comma is the decimal sign, as the regional settings of Windows
		v = loc.decimalPoint() == QStringLiteral(",") ? L";" : L",";
	v += L'\0';
	return give(v, out, size);
}

void GetLocalTime(SYSTEMTIME* t)
{
	const auto now = std::chrono::system_clock::now();
	const std::time_t s = std::chrono::system_clock::to_time_t(now);
	std::tm tm{};
	::localtime_r(&s, &tm);
	const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count() % 1000;
	*t = SYSTEMTIME{ static_cast<WORD>(tm.tm_year + 1900), static_cast<WORD>(tm.tm_mon + 1), static_cast<WORD>(tm.tm_wday), static_cast<WORD>(tm.tm_mday),
		static_cast<WORD>(tm.tm_hour), static_cast<WORD>(tm.tm_min), static_cast<WORD>(tm.tm_sec), static_cast<WORD>(ms) };
}

ULONGLONG GetTickCount64()
{
	return static_cast<ULONGLONG>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
}
DWORD GetTickCount() { return static_cast<DWORD>(GetTickCount64()); }
void Sleep(DWORD ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }
DWORD GetLastError() { return g_error; }
void SetLastError(DWORD e) { g_error = e; }

wchar_t* lstrcpynW(wchar_t* dst, const wchar_t* src, int n)
{
	if (!dst || n <= 0)
		return dst;
	const size_t len = src ? ::wcsnlen(src, static_cast<size_t>(n - 1)) : 0;
	std::wmemmove(dst, src ? src : L"", len);
	dst[len] = L'\0';
	return dst;
}

BOOL PathMatchSpecW(const wchar_t* path, const wchar_t* spec)
{
	if (!path || !spec)
		return FALSE;
	const std::string name = nplx::narrow(path);
	const std::wstring all(spec);
	for (size_t a = 0; a <= all.size();)
	{
		const size_t b = std::min(all.find(L';', a), all.size());
		std::string mask = nplx::narrow(all.substr(a, b - a));
		mask.erase(0, std::min(mask.find_first_not_of(' '), mask.size()));
		a = b + 1;
		if (mask.empty())
			continue;
		if (mask == "*.*") // Windows: every name, with an extension or not
			return TRUE;
		std::string quoted; // only * and ? are special
		for (const char c : mask)
		{
			if (c == '[' || c == ']' || c == '\\')
				quoted += '\\';
			quoted += c;
		}
		if (::fnmatch(quoted.c_str(), name.c_str(), FNM_CASEFOLD) == 0)
			return TRUE;
	}
	return FALSE;
}

wchar_t* PathFindFileNameW(const wchar_t* path)
{
	const wchar_t* slash = std::wcsrchr(path, L'/');
	return const_cast<wchar_t*>(slash ? slash + 1 : path);
}

// ---- files

NplxPath::NplxPath(const wchar_t* p) : bytes(p ? nplx::narrow(p) : std::string()) {}

HANDLE CreateFileW(const NplxPath& path, DWORD access, DWORD, void*, DWORD disposition, DWORD, HANDLE)
{
	int flags = O_CLOEXEC | ((access & GENERIC_WRITE) ? ((access & GENERIC_READ) ? O_RDWR : O_WRONLY) : (access & GENERIC_READ) ? O_RDONLY : O_PATH);
	if (disposition == CREATE_NEW)
		flags |= O_CREAT | O_EXCL;
	else if (disposition == CREATE_ALWAYS)
		flags |= O_CREAT | O_TRUNC;
	struct stat st;
	if ((access & (GENERIC_READ | GENERIC_WRITE)) && ::stat(path.c_str(), &st) == 0 && !S_ISREG(st.st_mode)) // a folder or a pipe would block or make no sense
	{
		g_error = ERROR_ACCESS_DENIED;
		return INVALID_HANDLE_VALUE;
	}
	const int fd = ::open(path.c_str(), flags, 0644);
	if (fd < 0)
	{
		g_error = static_cast<DWORD>(errno);
		return INVALID_HANDLE_VALUE;
	}
	return reinterpret_cast<HANDLE>(static_cast<intptr_t>(fd) + 1);
}

BOOL ReadFile(HANDLE f, void* buf, DWORD n, DWORD* got, void*)
{
	DWORD done = 0;
	while (done < n)
	{
		const ssize_t r = ::read(fdOf(f), static_cast<char*>(buf) + done, n - done);
		if (r < 0 && errno == EINTR)
			continue;
		if (r < 0)
		{
			g_error = static_cast<DWORD>(errno);
			*got = done;
			return FALSE;
		}
		if (r == 0)
			break;
		done += static_cast<DWORD>(r);
	}
	*got = done;
	return TRUE;
}

BOOL WriteFile(HANDLE f, const void* buf, DWORD n, DWORD* put, void*)
{
	DWORD done = 0;
	while (done < n)
	{
		const ssize_t r = ::write(fdOf(f), static_cast<const char*>(buf) + done, n - done);
		if (r < 0 && errno == EINTR)
			continue;
		if (r <= 0)
		{
			g_error = static_cast<DWORD>(errno);
			*put = done;
			return FALSE;
		}
		done += static_cast<DWORD>(r);
	}
	*put = done;
	return TRUE;
}

BOOL CloseHandle(HANDLE f) { return f && f != INVALID_HANDLE_VALUE && ::close(fdOf(f)) == 0; }

BOOL GetFileSizeEx(HANDLE f, LARGE_INTEGER* size)
{
	struct stat st;
	if (::fstat(fdOf(f), &st) != 0)
		return FALSE;
	size->QuadPart = st.st_size;
	return TRUE;
}

BOOL GetFileInformationByHandle(HANDLE f, BY_HANDLE_FILE_INFORMATION* info)
{
	struct stat st;
	if (::fstat(fdOf(f), &st) != 0)
	{
		g_error = static_cast<DWORD>(errno);
		return FALSE;
	}
	*info = BY_HANDLE_FILE_INFORMATION{};
	info->dwFileAttributes = S_ISDIR(st.st_mode) ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_NORMAL;
	info->ftCreationTime = toFileTime(st.st_ctim);
	info->ftLastAccessTime = toFileTime(st.st_atim);
	info->ftLastWriteTime = toFileTime(st.st_mtim);
	info->dwVolumeSerialNumber = static_cast<DWORD>(st.st_dev);
	info->nFileSizeHigh = static_cast<DWORD>(static_cast<uint64_t>(st.st_size) >> 32);
	info->nFileSizeLow = static_cast<DWORD>(st.st_size);
	info->nNumberOfLinks = static_cast<DWORD>(st.st_nlink);
	info->nFileIndexHigh = static_cast<DWORD>(static_cast<uint64_t>(st.st_ino) >> 32);
	info->nFileIndexLow = static_cast<DWORD>(st.st_ino);
	return TRUE;
}

DWORD GetFileAttributesW(const NplxPath& path)
{
	struct stat st;
	if (::stat(path.c_str(), &st) != 0)
	{
		g_error = static_cast<DWORD>(errno);
		return INVALID_FILE_ATTRIBUTES;
	}
	DWORD a = S_ISDIR(st.st_mode) ? FILE_ATTRIBUTE_DIRECTORY : 0;
	if (::access(path.c_str(), W_OK) != 0)
		a |= FILE_ATTRIBUTE_READONLY;
	const auto slash = path.bytes.rfind('/');
	if (path.bytes.compare(slash == std::string::npos ? 0 : slash + 1, 1, ".") == 0)
		a |= FILE_ATTRIBUTE_HIDDEN;
	return a ? a : FILE_ATTRIBUTE_NORMAL;
}

BOOL DeleteFileW(const NplxPath& path)
{
	if (::unlink(path.c_str()) == 0)
		return TRUE;
	g_error = static_cast<DWORD>(errno);
	return FALSE;
}

BOOL MoveFileExW(const NplxPath& from, const NplxPath& to, DWORD flags)
{
	if (!(flags & MOVEFILE_REPLACE_EXISTING) && ::access(to.c_str(), F_OK) == 0)
	{
		g_error = ERROR_ALREADY_EXISTS;
		return FALSE;
	}
	if (std::rename(from.c_str(), to.c_str()) == 0)
		return TRUE;
	g_error = static_cast<DWORD>(errno);
	return FALSE;
}

// the target keeps its mode and, where allowed, its owner
BOOL ReplaceFileW(const NplxPath& target, const NplxPath& source, const wchar_t*, DWORD, void*, void*)
{
	struct stat st;
	if (::stat(target.c_str(), &st) != 0)
	{
		g_error = static_cast<DWORD>(errno);
		return FALSE;
	}
	if (st.st_uid != ::geteuid() || st.st_gid != ::getegid())
		(void)!::chown(source.c_str(), st.st_uid, st.st_gid);
	(void)!::chmod(source.c_str(), st.st_mode & 07777);
	return MoveFileExW(source, target, MOVEFILE_REPLACE_EXISTING);
}

namespace
{
struct Listing
{
	DIR* dir = nullptr;
	std::string folder;
};

BOOL nextEntry(Listing* l, WIN32_FIND_DATAW* data)
{
	errno = 0;
	const dirent* e = ::readdir(l->dir);
	if (!e)
	{
		g_error = errno ? static_cast<DWORD>(errno) : ERROR_NO_MORE_FILES;
		return FALSE;
	}
	unsigned char type = e->d_type;
	if (type == DT_UNKNOWN)
	{
		struct stat st;
		if (::lstat((l->folder + e->d_name).c_str(), &st) == 0)
			type = S_ISDIR(st.st_mode) ? DT_DIR : S_ISLNK(st.st_mode) ? DT_LNK : DT_REG;
	}
	data->dwFileAttributes = (type == DT_DIR ? FILE_ATTRIBUTE_DIRECTORY : type == DT_LNK ? FILE_ATTRIBUTE_REPARSE_POINT : FILE_ATTRIBUTE_NORMAL)
		| (e->d_name[0] == '.' ? FILE_ATTRIBUTE_HIDDEN : 0);
	data->dwReserved0 = type == DT_LNK ? IO_REPARSE_TAG_SYMLINK : 0;
	lstrcpynW(data->cFileName, nplx::widen(e->d_name).c_str(), static_cast<int>(_countof(data->cFileName)));
	return TRUE;
}
} // namespace

HANDLE FindFirstFileExW(const NplxPath& spec, int, WIN32_FIND_DATAW* data, int, void*, DWORD)
{
	auto l = std::make_unique<Listing>();
	l->folder = spec.bytes.substr(0, spec.bytes.rfind('/') + 1);
	l->dir = ::opendir(l->folder.empty() ? "." : l->folder.c_str());
	if (!l->dir)
	{
		g_error = static_cast<DWORD>(errno);
		if (g_error == ERROR_FILE_NOT_FOUND) // of the folder; "file not found" would mean an empty one
			g_error = ERROR_PATH_NOT_FOUND;
		return INVALID_HANDLE_VALUE;
	}
	if (!nextEntry(l.get(), data))
	{
		::closedir(l->dir);
		if (g_error == ERROR_NO_MORE_FILES)
			g_error = ERROR_FILE_NOT_FOUND;
		return INVALID_HANDLE_VALUE;
	}
	return l.release();
}

BOOL FindNextFileW(HANDLE find, WIN32_FIND_DATAW* data) { return nextEntry(static_cast<Listing*>(find), data); }

BOOL FindClose(HANDLE find)
{
	auto* l = static_cast<Listing*>(find);
	::closedir(l->dir);
	delete l;
	return TRUE;
}

// the statistical test only: most UTF-16 units of a western text have a zero high byte
BOOL IsTextUnicode(const void* data, int n, int* tests)
{
	const auto* p = static_cast<const unsigned char*>(data);
	int low = 0;
	const int units = n / 2;
	for (int i = 0; i < units; ++i)
		if (p[2 * i + 1] == 0 && p[2 * i] != 0)
			++low;
	const bool yes = units > 0 && low > units / 2;
	*tests = yes ? IS_TEXT_UNICODE_STATISTICS : 0;
	return yes;
}

bool nplxSeekPenalty(const NplxPath& folder, bool* network)
{
	struct statfs fs;
	*network = false;
	if (::statfs(folder.c_str(), &fs) == 0)
	{
		switch (static_cast<unsigned long>(fs.f_type) & 0xFFFFFFFFul)
		{
		case 0x6969: // NFS
		case 0xFF534D42: // CIFS
		case 0xFE534D42: // SMB2
		case 0x517B: // SMB
		case 0x65735546: // FUSE: sshfs, gvfs
		case 0x01021997: // 9p
		case 0x00C36400: // Ceph
		case 0x5346414F: // AFS
			*network = true;
			return false;
		default: break;
		}
	}
	struct stat st;
	if (::stat(folder.c_str(), &st) != 0)
		return false;
	const std::string dev = "/sys/dev/block/" + std::to_string(major(st.st_dev)) + ":" + std::to_string(minor(st.st_dev));
	for (const char* sub : { "/queue/rotational", "/../queue/rotational" }) // a disk, or a partition of one
	{
		std::ifstream in(dev + sub);
		char c = 0;
		if (in.get(c))
			return c == '1';
	}
	return false;
}
