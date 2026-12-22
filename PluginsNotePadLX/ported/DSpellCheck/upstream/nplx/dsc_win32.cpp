// This file is part of the NotePadLX port of DSpellCheck (GPL-2.0-or-later).
// The Linux side of dsc_win32.h: POSIX files, a UTF-8 INI reader/writer, dlopen, Qt windows and message boxes, and
// the WinApi helpers of upstream/common/winapi.h that the reused code calls.
#include "dsc_win32.h"

#include "common/winapi.h"
#include "NplxPluginKit.h"

#include <QAbstractScrollArea>
#include <QApplication>
#include <QCursor>
#include <QLocale>
#include <QMessageBox>
#include <QWidget>

#include <dirent.h>
#include <dlfcn.h>
#include <fnmatch.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <fstream>
#include <memory>
#include <sstream>
#include <vector>

namespace {
thread_local DWORD g_last_error = 0;

std::wstring to_w(const std::string& s) { return nplx::widen(s); }
} // namespace

// ---- strings

std::string nplx_path(const wchar_t* path)
{
	if (!path)
		return {};
	std::wstring p(path);
	std::replace(p.begin(), p.end(), L'\\', L'/');
	return nplx::narrow(p);
}

std::wstring nplx_wfmt(const wchar_t* format)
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
		// flags, width, precision and length up to the conversion
		const wchar_t* q = p + 1;
		while (*q && std::wcschr(L"-+ #0123456789.*hlLIjzt", *q))
			++q;
		std::wstring spec(p + 1, q);
		if (*q == L's' || *q == L'c')
		{
			if (spec.find(L'h') != std::wstring::npos) // %hs: narrow
			{
				spec.erase(std::remove(spec.begin(), spec.end(), L'h'), spec.end());
				out += spec + *q;
			}
			else if (spec.find(L'l') == std::wstring::npos)
				out += spec + L'l' + *q; // MSVC's wide %s
			else
				out += spec + *q;
		}
		else if (*q == L'S' || *q == L'C')
			out += spec + static_cast<wchar_t>(*q == L'S' ? L's' : L'c'); // MSVC's narrow %S
		else
		{
			// %Id (MSVC's size_t/ptrdiff_t length)
			std::wstring fixed;
			for (wchar_t c : spec)
				fixed += c == L'I' ? std::wstring(L"z") : std::wstring(1, c);
			out += fixed;
			if (*q)
				out += *q;
		}
		p = *q ? q : q - 1;
	}
	return out;
}

int MultiByteToWideChar(UINT codePage, DWORD, const char* str, int len, wchar_t* out, int outLen)
{
	if (!str)
		return 0;
	const std::string in = len < 0 ? std::string(str) + '\0' : std::string(str, static_cast<size_t>(len));
	std::wstring w;
	if (codePage == CP_UTF8)
		w = to_w(in);
	else
		w = QString::fromLatin1(in.data(), static_cast<qsizetype>(in.size())).toStdWString();
	if (len < 0 && (w.empty() || w.back() != L'\0'))
		w += L'\0';
	if (!out || outLen == 0)
		return static_cast<int>(w.size());
	const int n = std::min<int>(outLen, static_cast<int>(w.size()));
	std::copy_n(w.data(), n, out);
	return n;
}

int WideCharToMultiByte(UINT codePage, DWORD, const wchar_t* str, int len, char* out, int outLen, const char*, BOOL* usedDef)
{
	if (usedDef)
		*usedDef = FALSE;
	if (!str)
		return 0;
	const std::wstring in = len < 0 ? std::wstring(str) + L'\0' : std::wstring(str, static_cast<size_t>(len));
	std::string s;
	if (codePage == CP_UTF8)
		s = nplx::narrow(in);
	else
		s = QString::fromStdWString(in).toLatin1().toStdString();
	if (len < 0 && (s.empty() || s.back() != '\0'))
		s += '\0';
	if (!out || outLen == 0)
		return static_cast<int>(s.size());
	const int n = std::min<int>(outLen, static_cast<int>(s.size()));
	std::copy_n(s.data(), n, out);
	return n;
}

BOOL IsCharUpper(wchar_t c) { return QChar::isUpper(static_cast<char32_t>(c)); }
BOOL IsCharLower(wchar_t c) { return QChar::isLower(static_cast<char32_t>(c)); }
BOOL IsCharAlpha(wchar_t c) { return QChar::isLetter(static_cast<char32_t>(c)); }
BOOL IsCharAlphaNumeric(wchar_t c) { return QChar::isLetterOrNumber(static_cast<char32_t>(c)); }

wchar_t* CharUpper(wchar_t* s)
{
	const auto v = reinterpret_cast<uintptr_t>(s);
	if (v <= 0xFFFF) // a character in the low word, as Win32
		return reinterpret_cast<wchar_t*>(static_cast<uintptr_t>(QChar::toUpper(static_cast<char32_t>(v))));
	for (wchar_t* p = s; *p; ++p)
		*p = static_cast<wchar_t>(QChar::toUpper(static_cast<char32_t>(*p)));
	return s;
}

wchar_t* CharLower(wchar_t* s)
{
	const auto v = reinterpret_cast<uintptr_t>(s);
	if (v <= 0xFFFF)
		return reinterpret_cast<wchar_t*>(static_cast<uintptr_t>(QChar::toLower(static_cast<char32_t>(v))));
	for (wchar_t* p = s; *p; ++p)
		*p = static_cast<wchar_t>(QChar::toLower(static_cast<char32_t>(*p)));
	return s;
}

// ---- files

FILE* _wfopen(const wchar_t* path, const wchar_t* mode)
{
	std::string m = nplx::narrow(mode ? mode : L"r");
	m.erase(std::remove_if(m.begin(), m.end(), [](char c) { return c == 't' || c == ','; }), m.end());
	if (const auto ccs = m.find("ccs"); ccs != std::string::npos)
		m.erase(ccs);
	return std::fopen(nplx_path(path).c_str(), m.c_str());
}

errno_t _wfopen_s(FILE** fp, const wchar_t* path, const wchar_t* mode)
{
	*fp = _wfopen(path, mode);
	return *fp ? 0 : errno;
}

BOOL PathFileExists(const wchar_t* path)
{
	struct stat st;
	return path && *path && ::stat(nplx_path(path).c_str(), &st) == 0;
}

BOOL PathMatchSpec(const wchar_t* path, const wchar_t* spec)
{
	if (!path || !spec)
		return FALSE;
	std::string name = nplx_path(path);
	if (const auto slash = name.rfind('/'); slash != std::string::npos)
		name.erase(0, slash + 1);
	std::stringstream masks(nplx::narrow(spec));
	std::string mask;
	while (std::getline(masks, mask, ';'))
	{
		mask.erase(0, mask.find_first_not_of(' '));
		mask.erase(mask.find_last_not_of(' ') + 1);
		if (mask.empty())
			continue;
		if (mask == "*.*") // Windows: everything, extension or not
			return TRUE;
		if (::fnmatch(mask.c_str(), name.c_str(), FNM_CASEFOLD) == 0)
			return TRUE;
	}
	return FALSE;
}

BOOL PathAppend(wchar_t* path, const wchar_t* more)
{
	std::wstring p(path);
	std::wstring m(more ? more : L"");
	while (!m.empty() && (m.front() == L'\\' || m.front() == L'/'))
		m.erase(0, 1);
	if (!p.empty() && p.back() != L'/' && p.back() != L'\\')
		p += L'/';
	p += m;
	if (p.size() >= MAX_PATH)
		return FALSE;
	std::wcscpy(path, p.c_str());
	return TRUE;
}

BOOL CreateDirectory(const wchar_t* path, void*)
{
	if (::mkdir(nplx_path(path).c_str(), 0755) == 0)
		return TRUE;
	g_last_error = errno == EEXIST ? 183 /* ERROR_ALREADY_EXISTS */ : static_cast<DWORD>(errno);
	return FALSE;
}

BOOL DeleteFile(const wchar_t* path) { return ::unlink(nplx_path(path).c_str()) == 0; }
BOOL MoveFile(const wchar_t* from, const wchar_t* to) { return std::rename(nplx_path(from).c_str(), nplx_path(to).c_str()) == 0; }

BOOL CopyFile(const wchar_t* from, const wchar_t* to, BOOL failIfExists)
{
	if (failIfExists && PathFileExists(to))
		return FALSE;
	std::ifstream in(nplx_path(from), std::ios::binary);
	std::ofstream out(nplx_path(to), std::ios::binary | std::ios::trunc);
	if (!in || !out)
		return FALSE;
	out << in.rdbuf();
	return static_cast<bool>(out);
}

DWORD GetFileAttributes(const wchar_t* path)
{
	struct stat st;
	if (::stat(nplx_path(path).c_str(), &st) != 0)
		return INVALID_FILE_ATTRIBUTES;
	return S_ISDIR(st.st_mode) ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_NORMAL;
}

BOOL SetFileAttributes(const wchar_t* path, DWORD) { return PathFileExists(path); }

namespace {
struct FindState
{
	std::string dir;
	std::string pattern;
	DIR* d = nullptr;
};

bool next_entry(FindState* st, WIN32_FIND_DATA* data)
{
	while (dirent* e = ::readdir(st->d))
	{
		if (::fnmatch(st->pattern.c_str(), e->d_name, FNM_CASEFOLD) != 0 && st->pattern != "*.*")
			continue;
		struct stat s;
		const std::string full = st->dir + "/" + e->d_name;
		data->dwFileAttributes = (::stat(full.c_str(), &s) == 0 && S_ISDIR(s.st_mode)) ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_NORMAL;
		const std::wstring name = nplx::widen(e->d_name);
		const size_t n = std::min<size_t>(name.size(), MAX_PATH - 1);
		std::copy_n(name.data(), n, data->cFileName);
		data->cFileName[n] = L'\0';
		return true;
	}
	g_last_error = ERROR_NO_MORE_FILES;
	return false;
}
} // namespace

HANDLE FindFirstFile(const wchar_t* spec, WIN32_FIND_DATA* data)
{
	const std::string s = nplx_path(spec);
	auto st = std::make_unique<FindState>();
	const auto slash = s.rfind('/');
	st->dir = slash == std::string::npos ? "." : (slash == 0 ? "/" : s.substr(0, slash));
	st->pattern = slash == std::string::npos ? s : s.substr(slash + 1);
	st->d = ::opendir(st->dir.c_str());
	if (!st->d)
	{
		g_last_error = 3; // ERROR_PATH_NOT_FOUND
		return INVALID_HANDLE_VALUE;
	}
	if (!next_entry(st.get(), data))
	{
		::closedir(st->d);
		g_last_error = 2; // ERROR_FILE_NOT_FOUND
		return INVALID_HANDLE_VALUE;
	}
	return st.release();
}

BOOL FindNextFile(HANDLE find, WIN32_FIND_DATA* data) { return next_entry(static_cast<FindState*>(find), data); }

BOOL FindClose(HANDLE find)
{
	auto* st = static_cast<FindState*>(find);
	if (!st || find == INVALID_HANDLE_VALUE)
		return FALSE;
	::closedir(st->d);
	delete st;
	return TRUE;
}

DWORD GetLastError() { return g_last_error; }

DWORD GetTempPath(DWORD size, wchar_t* buf)
{
	const char* t = std::getenv("TMPDIR");
	const std::wstring p = nplx::widen(t && *t ? t : "/tmp") + L"/";
	if (p.size() + 1 > size)
		return static_cast<DWORD>(p.size() + 1);
	std::wcscpy(buf, p.c_str());
	return static_cast<DWORD>(p.size());
}

wchar_t* _wtmpnam(wchar_t* buf)
{
	static thread_local wchar_t name[MAX_PATH];
	wchar_t* out = buf ? buf : name;
	wchar_t tmp[MAX_PATH];
	GetTempPath(MAX_PATH, tmp);
	std::string templ = nplx::narrow(tmp) + "DSpellCheck_XXXXXX";
	const int fd = ::mkstemp(templ.data());
	if (fd >= 0)
		::close(fd);
	const std::wstring w = nplx::widen(templ);
	std::wcsncpy(out, w.c_str(), MAX_PATH - 1);
	out[MAX_PATH - 1] = L'\0';
	return out;
}

bool nplx_same_file(const wchar_t* a, const wchar_t* b)
{
	struct stat sa, sb;
	if (::stat(nplx_path(a).c_str(), &sa) != 0 || ::stat(nplx_path(b).c_str(), &sb) != 0)
		return false;
	return sa.st_dev == sb.st_dev && sa.st_ino == sb.st_ino;
}

// ---- INI: [section] and key=value lines, UTF-8; a UTF-16 LE file (from Windows) is read as well

namespace {
std::vector<std::wstring> ini_read_lines(const wchar_t* file)
{
	std::ifstream in(nplx_path(file), std::ios::binary);
	std::string bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
	QString text;
	if (bytes.size() >= 2 && static_cast<unsigned char>(bytes[0]) == 0xFF && static_cast<unsigned char>(bytes[1]) == 0xFE)
		text = QString::fromUtf16(reinterpret_cast<const char16_t*>(bytes.data() + 2), static_cast<qsizetype>((bytes.size() - 2) / 2));
	else
	{
		if (bytes.size() >= 3 && bytes.compare(0, 3, "\xEF\xBB\xBF") == 0)
			bytes.erase(0, 3);
		text = QString::fromUtf8(bytes.data(), static_cast<qsizetype>(bytes.size()));
	}
	std::vector<std::wstring> lines;
	for (QString line : text.split(QLatin1Char('\n')))
	{
		if (line.endsWith(QLatin1Char('\r')))
			line.chop(1);
		lines.push_back(line.toStdWString());
	}
	while (!lines.empty() && lines.back().empty())
		lines.pop_back();
	return lines;
}

std::wstring trimmed(const std::wstring& s)
{
	const auto b = s.find_first_not_of(L" \t");
	if (b == std::wstring::npos)
		return {};
	return s.substr(b, s.find_last_not_of(L" \t") - b + 1);
}

bool ieq(const std::wstring& a, const std::wstring& b)
{
	return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](wchar_t x, wchar_t y) { return std::towlower(x) == std::towlower(y); });
}

bool is_section(const std::wstring& line, std::wstring* name)
{
	const auto t = trimmed(line);
	if (t.size() < 2 || t.front() != L'[' || t.back() != L']')
		return false;
	*name = t.substr(1, t.size() - 2);
	return true;
}
} // namespace

DWORD GetPrivateProfileString(const wchar_t* app, const wchar_t* key, const wchar_t* def, wchar_t* out, DWORD size, const wchar_t* file)
{
	std::wstring value = def ? def : L"";
	bool in_app = false;
	for (const auto& line : ini_read_lines(file))
	{
		std::wstring sec;
		if (is_section(line, &sec))
		{
			in_app = ieq(sec, app);
			continue;
		}
		const auto eq = line.find(L'=');
		if (in_app && eq != std::wstring::npos && ieq(trimmed(line.substr(0, eq)), key))
		{
			value = trimmed(line.substr(eq + 1));
			if (value.size() >= 2 && (value.front() == L'"' || value.front() == L'\'') && value.back() == value.front())
				value = value.substr(1, value.size() - 2);
			break;
		}
	}
	if (size == 0)
		return 0;
	const size_t n = std::min<size_t>(value.size(), size - 1);
	std::copy_n(value.data(), n, out);
	out[n] = L'\0';
	return static_cast<DWORD>(n);
}

UINT GetPrivateProfileInt(const wchar_t* app, const wchar_t* key, int def, const wchar_t* file)
{
	wchar_t buf[64];
	if (GetPrivateProfileString(app, key, L"", buf, 64, file) == 0)
		return static_cast<UINT>(def);
	return static_cast<UINT>(std::wcstol(buf, nullptr, 10));
}

BOOL WritePrivateProfileString(const wchar_t* app, const wchar_t* key, const wchar_t* value, const wchar_t* file)
{
	auto lines = ini_read_lines(file);
	int sec_start = -1, sec_end = -1;
	for (int i = 0; i < static_cast<int>(lines.size()); ++i)
	{
		std::wstring sec;
		if (is_section(lines[i], &sec))
		{
			if (sec_start >= 0 && sec_end < 0)
				sec_end = i;
			if (ieq(sec, app) && sec_start < 0)
				sec_start = i;
		}
	}
	if (sec_start >= 0 && sec_end < 0)
		sec_end = static_cast<int>(lines.size());
	if (sec_start < 0)
	{
		if (!key)
			return TRUE;
		lines.push_back(L"[" + std::wstring(app) + L"]");
		sec_start = static_cast<int>(lines.size()) - 1;
		sec_end = static_cast<int>(lines.size());
	}
	if (!key) // remove the section
		lines.erase(lines.begin() + sec_start, lines.begin() + sec_end);
	else
	{
		int found = -1;
		for (int i = sec_start + 1; i < sec_end; ++i)
		{
			const auto eq = lines[i].find(L'=');
			if (eq != std::wstring::npos && ieq(trimmed(lines[i].substr(0, eq)), key))
			{
				found = i;
				break;
			}
		}
		if (!value)
		{
			if (found >= 0)
				lines.erase(lines.begin() + found);
		}
		else if (found >= 0)
			lines[found] = std::wstring(key) + L"=" + value;
		else
		{
			// after the section's last key (before trailing blank lines)
			int at = sec_end;
			while (at > sec_start + 1 && trimmed(lines[at - 1]).empty())
				--at;
			lines.insert(lines.begin() + at, std::wstring(key) + L"=" + value);
		}
	}
	std::ofstream out(nplx_path(file), std::ios::binary | std::ios::trunc);
	if (!out)
		return FALSE;
	for (const auto& l : lines)
		out << nplx::narrow(l) << '\n';
	return static_cast<bool>(out);
}

// ---- libraries

HMODULE LoadLibrary(const wchar_t* path)
{
	const std::string p = nplx_path(path);
	return p.empty() ? nullptr : ::dlopen(p.c_str(), RTLD_NOW | RTLD_LOCAL);
}

FARPROC GetProcAddress(HMODULE module, const char* name)
{
	return module ? reinterpret_cast<FARPROC>(::dlsym(module, name)) : nullptr;
}

BOOL FreeLibrary(HMODULE module) { return module && ::dlclose(module) == 0; }

// ---- UI

namespace {
QWidget* widget(HWND hwnd) { return static_cast<QWidget*>(hwnd); }

// the client area: the viewport of a scroll area (the Scintilla views), the widget itself otherwise
QWidget* client(HWND hwnd)
{
	QWidget* w = widget(hwnd);
	if (auto* area = qobject_cast<QAbstractScrollArea*>(w))
		return area->viewport();
	return w;
}
} // namespace

int MessageBox(HWND parent, const wchar_t* text, const wchar_t* caption, UINT type)
{
	QWidget* p = widget(parent);
	if (!p)
		p = QApplication::activeWindow();
	QMessageBox box(p);
	box.setObjectName(QStringLiteral("DSpellCheckMessage"));
	box.setWindowTitle(QString::fromStdWString(caption ? caption : L"DSpellCheck"));
	box.setText(QString::fromStdWString(text ? text : L""));
	switch (type & 0xF0)
	{
	case MB_ICONHAND: box.setIcon(QMessageBox::Critical); break;
	case MB_ICONQUESTION: box.setIcon(QMessageBox::Question); break;
	case MB_ICONEXCLAMATION: box.setIcon(QMessageBox::Warning); break;
	case MB_ICONINFORMATION: box.setIcon(QMessageBox::Information); break;
	default: break;
	}
	switch (type & 0x0F)
	{
	case MB_OKCANCEL: box.setStandardButtons(QMessageBox::Ok | QMessageBox::Cancel); break;
	case MB_YESNO: box.setStandardButtons(QMessageBox::Yes | QMessageBox::No); break;
	case MB_YESNOCANCEL: box.setStandardButtons(QMessageBox::Yes | QMessageBox::No | QMessageBox::Cancel); break;
	default: box.setStandardButtons(QMessageBox::Ok); break;
	}
	switch (box.exec())
	{
	case QMessageBox::Ok: return IDOK;
	case QMessageBox::Cancel: return IDCANCEL;
	case QMessageBox::Yes: return IDYES;
	case QMessageBox::No: return IDNO;
	default: return IDCANCEL;
	}
}

BOOL GetWindowRect(HWND hwnd, RECT* r)
{
	QWidget* w = client(hwnd);
	if (!w)
		return FALSE;
	const QPoint tl = w->mapToGlobal(QPoint(0, 0));
	*r = RECT{tl.x(), tl.y(), tl.x() + w->width(), tl.y() + w->height()};
	return TRUE;
}

BOOL GetClientRect(HWND hwnd, RECT* r)
{
	QWidget* w = client(hwnd);
	if (!w)
		return FALSE;
	*r = RECT{0, 0, w->width(), w->height()};
	return TRUE;
}

BOOL ClientToScreen(HWND hwnd, POINT* p)
{
	QWidget* w = client(hwnd);
	if (!w)
		return FALSE;
	const QPoint g = w->mapToGlobal(QPoint(p->x, p->y));
	*p = POINT{g.x(), g.y()};
	return TRUE;
}

BOOL ScreenToClient(HWND hwnd, POINT* p)
{
	QWidget* w = client(hwnd);
	if (!w)
		return FALSE;
	const QPoint l = w->mapFromGlobal(QPoint(p->x, p->y));
	*p = POINT{l.x(), l.y()};
	return TRUE;
}

// screen coordinates for a top-level widget, as Win32 does for a popup; a child widget gets them mapped to its parent
BOOL MoveWindow(HWND hwnd, int x, int y, int w, int h, BOOL)
{
	QWidget* wd = widget(hwnd);
	if (!wd)
		return FALSE;
	QPoint pos(x, y);
	if (!wd->isWindow() && wd->parentWidget())
		pos = wd->parentWidget()->mapFromGlobal(pos);
	wd->setGeometry(pos.x(), pos.y(), w, h);
	return TRUE;
}

BOOL GetCursorPos(POINT* p)
{
	const QPoint g = QCursor::pos();
	*p = POINT{g.x(), g.y()};
	return TRUE;
}

// ---- WinApi (upstream/common/winapi.h)

namespace WinApi {
bool delete_file(const wchar_t* path) { return DeleteFile(path) != FALSE; }

bool move_file_and_reset_security_descriptor(const wchar_t* from, const wchar_t* to) { return MoveFile(from, to) != FALSE; }

std::optional<int> library_bitness(const wchar_t*) { return 64; }

bool is_locale_info_available() { return true; }

// "en_US" -> "English (United States)" (English), its own language (native); the localized name is the English one
std::wstring get_locale_info(const wchar_t* locale_name, LCTYPE type)
{
	const QString name = QString::fromStdWString(locale_name).replace(QLatin1Char('-'), QLatin1Char('_'));
	const QLocale loc(name);
	if (loc.language() == QLocale::C || loc.language() == QLocale::AnyLanguage)
		return {};
	// QLocale falls back to a default for names it doesn't know: require the language code to match
	if (!name.startsWith(QLocale::languageToCode(loc.language()), Qt::CaseInsensitive))
		return {};
	QString lang, terr;
	if (type == LOCALE_SNATIVEDISPLAYNAME)
	{
		lang = loc.nativeLanguageName();
		terr = name.contains(QLatin1Char('_')) ? loc.nativeTerritoryName() : QString();
	}
	else
	{
		lang = QLocale::languageToString(loc.language());
		terr = name.contains(QLatin1Char('_')) ? QLocale::territoryToString(loc.territory()) : QString();
	}
	if (lang.isEmpty())
		return {};
	if (!lang.isEmpty())
		lang[0] = lang[0].toUpper();
	return (terr.isEmpty() ? lang : lang + QStringLiteral(" (") + terr + QLatin1Char(')')).toStdWString();
}
} // namespace WinApi
