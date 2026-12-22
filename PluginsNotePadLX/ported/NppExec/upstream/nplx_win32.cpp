// This file is part of the NotePadLX port of NppExec (GPL-3.0-or-later).
// NPLX: the Win32 shim of nplx_win32.h, on POSIX, iconv and Qt.

#include "nplx_win32.h"

#include <atomic>
#include <condition_variable>
#include <deque>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#include <dirent.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <fnmatch.h>
#include <iconv.h>
#include <poll.h>
#include <sys/inotify.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/time.h>
#include <unistd.h>

#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFontDatabase>
#include <QFontDialog>
#include <QGuiApplication>
#include <QMainWindow>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QPalette>
#include <QProcess>
#include <QPushButton>
#include <QThread>
#include <QTimer>
#include <QUrl>
#include <QWidget>

#include "NplxPluginKit.h"
#include "Notepad_plus_msgs.h"
#include "nplx_qt.h"


namespace
{

// --- the GUI thread and the calls worker threads wait for ---

std::mutex g_mutex;					// kernel objects and the sent calls
std::condition_variable g_cond;

struct SentCall
{
	const std::function<void()>* f;
	bool done;
};

std::deque<SentCall*> g_sent;

thread_local DWORD t_lastError = 0;


std::string narrowOf(const wchar_t* s, int len = -1)
{
	if (!s)
		return std::string();
	return QString::fromWCharArray(s, len).toStdString();
}


std::wstring wideOf(const std::string& s)
{
	return QString::fromStdString(s).toStdWString();
}


// NPLX: NppExec builds Windows paths: '\\' is a separator in every path it gives
QString qpathOf(const wchar_t* s)
{
	QString q = QString::fromWCharArray(s);
	q.replace(QLatin1Char('\\'), QLatin1Char('/'));
	return q;
}


std::string pathOf(const wchar_t* s)
{
	return QFile::encodeName(qpathOf(s)).toStdString();
}


DWORD errorOf(int err)
{
	switch (err)
	{
		case 0: return ERROR_SUCCESS;
		case ENOENT: return ERROR_FILE_NOT_FOUND;
		case ENOTDIR: return ERROR_PATH_NOT_FOUND;
		case EACCES:
		case EPERM: return ERROR_ACCESS_DENIED;
		case EEXIST: return ERROR_ALREADY_EXISTS;
		case ENOMEM: return ERROR_NOT_ENOUGH_MEMORY;
		case EBADF: return ERROR_INVALID_HANDLE;
		case EPIPE: return ERROR_BROKEN_PIPE;
		default: return static_cast<DWORD>(err);
	}
}


void setErrno()
{
	t_lastError = errorOf(errno);
}


// --- kernel objects ---

enum KType
{
	KEvent = 1,
	KThread,
	KFile,
	KFind,
	KWaitable
};

constexpr uint32_t cKMagic = 0x4e504c58; // "NPLX"

struct KObj
{
	uint32_t magic = cKMagic;
	KType type;
	std::atomic<int> refs {1};

	// events, threads and waitables
	bool signaled = false;
	bool manualReset = true;
	DWORD exitCode = STILL_ACTIVE;

	// threads
	DWORD tid = 0;
	bool suspended = false;
	LPTHREAD_START_ROUTINE start = nullptr;
	LPVOID param = nullptr;

	// files
	int fd = -1;

	// finds
	std::string findDir;
	std::vector<std::string> findNames;
	size_t findPos = 0;

	explicit KObj(KType t) : type(t) {}
};


KObj* kobj(HANDLE h)
{
	if (!h || h == INVALID_HANDLE_VALUE)
		return nullptr;
	auto* o = static_cast<KObj*>(h);
	return o->magic == cKMagic ? o : nullptr;
}


void release(KObj* o)
{
	if (--o->refs == 0)
	{
		if (o->fd >= 0)
			::close(o->fd);
		o->magic = 0;
		delete o;
	}
}


std::atomic<DWORD> g_nextThreadId {1000};
thread_local DWORD t_threadId = 0;


// is the wait satisfied? (under g_mutex)
bool satisfied(KObj* o)
{
	return o && o->signaled;
}


void consume(KObj* o)
{
	if (o && o->type == KEvent && !o->manualReset)
		o->signaled = false;
}


// --- code pages ---

std::string codePageName(UINT cp)
{
	switch (cp)
	{
		case CP_ACP:
		case CP_OEMCP:
		case CP_THREAD_ACP:
		case CP_UTF8: return "UTF-8";
		case CP_UTF7: return "UTF-7";
		case 1200: return "UTF-16LE";
		case 1201: return "UTF-16BE";
		case 12000: return "UTF-32LE";
		case 12001: return "UTF-32BE";
		case 20866: return "KOI8-R";
		case 21866: return "KOI8-U";
		case 20127: return "ASCII";
		case 932: return "SHIFT_JIS";
		case 936: return "GBK";
		case 949: return "EUC-KR";
		case 950: return "BIG5";
		case 54936: return "GB18030";
		case 51932: return "EUC-JP";
		default:
			if (cp >= 28591 && cp <= 28606)
				return "ISO-8859-" + std::to_string(cp - 28590);
			return "CP" + std::to_string(cp);
	}
}


// converts with iconv; invalid input becomes U+FFFD / '?'
bool convert(const char* to, const char* from, const char* src, size_t srcBytes, std::string& out)
{
	iconv_t cd = ::iconv_open(to, from);
	if (cd == reinterpret_cast<iconv_t>(-1))
		return false;

	out.clear();
	char buf[4096];
	char* in = const_cast<char*>(src);
	size_t inLeft = srcBytes;

	while (inLeft > 0)
	{
		char* o = buf;
		size_t oLeft = sizeof(buf);
		const size_t r = ::iconv(cd, &in, &inLeft, &o, &oLeft);
		out.append(buf, sizeof(buf) - oLeft);

		if (r == static_cast<size_t>(-1))
		{
			if (errno == E2BIG)
				continue;

			// skip a bad input byte (or a unit the target cannot show)
			const bool toWide = std::strcmp(to, "WCHAR_T") == 0;
			if (toWide)
			{
				const wchar_t repl = 0xFFFD;
				out.append(reinterpret_cast<const char*>(&repl), sizeof(repl));
			}
			else
			{
				out.push_back('?');
			}

			const size_t unit = std::strcmp(from, "WCHAR_T") == 0 ? sizeof(wchar_t) : 1;
			in += std::min(unit, inLeft);
			inLeft -= std::min(unit, inLeft);
		}
	}

	char* o = buf;
	size_t oLeft = sizeof(buf);
	::iconv(cd, nullptr, nullptr, &o, &oLeft);
	out.append(buf, sizeof(buf) - oLeft);

	::iconv_close(cd);
	return true;
}


// --- MS printf formats ---

template<typename Ch>
std::basic_string<Ch> msFormat(const Ch* fmt, bool wide)
{
	std::basic_string<Ch> out;

	for (const Ch* p = fmt; *p; ++p)
	{
		if (*p != '%')
		{
			out.push_back(*p);
			continue;
		}

		out.push_back(*p++);

		if (*p == '%')
		{
			out.push_back(*p);
			continue;
		}

		// flags, width, precision
		while (*p && std::strchr("-+ #0123456789.*", static_cast<int>(*p)))
			out.push_back(*p++);

		// size prefixes
		bool sizeGiven = false;
		bool narrowArg = false;
		bool wideArg = false;

		for (;;)
		{
			if (p[0] == 'I' && p[1] == '6' && p[2] == '4')
			{
				out.push_back('l');
				out.push_back('l');
				p += 3;
				sizeGiven = true;
			}
			else if (p[0] == 'I' && p[1] == '3' && p[2] == '2')
			{
				p += 3;
				sizeGiven = true;
			}
			else if (p[0] == 'I')
			{
				out.push_back('z');
				++p;
				sizeGiven = true;
			}
			else if (p[0] == 'h' && (p[1] == 's' || p[1] == 'S' || p[1] == 'c' || p[1] == 'C'))
			{
				narrowArg = true;
				++p;
			}
			else if (p[0] == 'l' && (p[1] == 's' || p[1] == 'S' || p[1] == 'c' || p[1] == 'C'))
			{
				wideArg = true;
				++p;
			}
			else if (p[0] == 'w' && (p[1] == 's' || p[1] == 'S' || p[1] == 'c' || p[1] == 'C'))
			{
				wideArg = true;
				++p;
			}
			else if (*p && std::strchr("hlLzjt", static_cast<int>(*p)))
			{
				out.push_back(*p++);
				sizeGiven = true;
			}
			else
			{
				break;
			}
		}
		(void)sizeGiven;

		if (!*p)
			break;

		const Ch conv = *p;

		if (conv == 's' || conv == 'S' || conv == 'c' || conv == 'C')
		{
			// MS: in a wide format %s is wide and %S narrow; in a narrow one %s is narrow and %S wide
			bool argWide;
			if (wideArg)
				argWide = true;
			else if (narrowArg)
				argWide = false;
			else
				argWide = wide ? (conv == 's' || conv == 'c') : (conv == 'S' || conv == 'C');

			if (argWide)
				out.push_back('l');
			out.push_back((conv == 's' || conv == 'S') ? 's' : 'c');
		}
		else
		{
			out.push_back(conv);
		}
	}

	return out;
}


// --- INI files ---

struct IniLine
{
	std::wstring text;
};


std::vector<std::wstring> readIniLines(const wchar_t* file)
{
	std::vector<std::wstring> lines;

	QFile f(qpathOf(file));
	if (!f.open(QIODevice::ReadOnly))
		return lines;

	const QByteArray bytes = f.readAll();
	QString text;

	if (bytes.startsWith("\xFF\xFE"))
		text = QString::fromUtf16(reinterpret_cast<const char16_t*>(bytes.constData() + 2), (bytes.size() - 2) / 2);
	else if (bytes.startsWith("\xEF\xBB\xBF"))
		text = QString::fromUtf8(bytes.mid(3));
	else
		text = QString::fromUtf8(bytes);

	for (const QString& line : text.split(QLatin1Char('\n')))
	{
		QString l = line;
		if (l.endsWith(QLatin1Char('\r')))
			l.chop(1);
		lines.push_back(l.toStdWString());
	}

	if (!lines.empty() && lines.back().empty())
		lines.pop_back();

	return lines;
}


bool writeIniLines(const wchar_t* file, const std::vector<std::wstring>& lines)
{
	QString text;
	for (const std::wstring& l : lines)
	{
		text += QString::fromStdWString(l);
		text += QLatin1Char('\n');
	}

	const QString path = qpathOf(file);
	QDir().mkpath(QFileInfo(path).absolutePath());

	QFile f(path);
	if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate))
		return false;

	return f.write(text.toUtf8()) >= 0;
}


std::wstring trimmed(const std::wstring& s)
{
	size_t b = 0;
	size_t e = s.size();
	while (b < e && (s[b] == L' ' || s[b] == L'\t'))
		++b;
	while (e > b && (s[e - 1] == L' ' || s[e - 1] == L'\t'))
		--e;
	return s.substr(b, e - b);
}


bool sameName(const std::wstring& a, const wchar_t* b)
{
	return ::wcscasecmp(a.c_str(), b) == 0;
}


// "[name]" -> name, else empty
bool sectionOf(const std::wstring& line, std::wstring& name)
{
	const std::wstring t = trimmed(line);
	if (t.size() >= 2 && t.front() == L'[' && t.back() == L']')
	{
		name = trimmed(t.substr(1, t.size() - 2));
		return true;
	}
	return false;
}


bool keyOf(const std::wstring& line, std::wstring& key, std::wstring& value)
{
	const size_t eq = line.find(L'=');
	if (eq == std::wstring::npos)
		return false;
	key = trimmed(line.substr(0, eq));
	value = trimmed(line.substr(eq + 1));
	return !key.empty() && key[0] != L';';
}


DWORD copyOut(const std::wstring& s, LPWSTR buf, DWORD size)
{
	if (!buf || size == 0)
		return 0;
	const DWORD n = static_cast<DWORD>(std::min<size_t>(s.size(), size - 1));
	std::wmemcpy(buf, s.data(), n);
	buf[n] = 0;
	return n;
}


// a double-NUL list
DWORD copyListOut(const std::vector<std::wstring>& items, LPWSTR buf, DWORD size)
{
	if (!buf || size < 2)
		return 0;

	DWORD pos = 0;
	for (const std::wstring& it : items)
	{
		if (pos + it.size() + 2 > size)
		{
			buf[pos] = 0;
			buf[pos + 1 <= size - 1 ? pos + 1 : pos] = 0;
			return size - 2;
		}
		std::wmemcpy(buf + pos, it.data(), it.size());
		pos += static_cast<DWORD>(it.size());
		buf[pos++] = 0;
	}

	buf[pos] = 0;
	return pos;
}


// --- memory blocks (HGLOBAL / HLOCAL) ---

struct MemHeader
{
	uint32_t magic;
	size_t size;
};

constexpr uint32_t cMemMagic = 0x4d454d58;


void* memAlloc(SIZE_T bytes, bool zero)
{
	auto* h = static_cast<MemHeader*>(zero ? std::calloc(1, sizeof(MemHeader) + bytes)
			: std::malloc(sizeof(MemHeader) + bytes));
	if (!h)
		return nullptr;
	h->magic = cMemMagic;
	h->size = bytes;
	return h + 1;
}


MemHeader* memHeader(void* p)
{
	if (!p)
		return nullptr;
	auto* h = static_cast<MemHeader*>(p) - 1;
	return h->magic == cMemMagic ? h : nullptr;
}


void memFree(void* p)
{
	if (MemHeader* h = memHeader(p))
	{
		h->magic = 0;
		std::free(h);
	}
}


// --- windows ---

std::unordered_map<HWND, std::function<LRESULT(UINT, WPARAM, LPARAM)>>& windows()
{
	static std::unordered_map<HWND, std::function<LRESULT(UINT, WPARAM, LPARAM)>> w;
	return w;
}


bool isNpp(HWND h)
{
	return h && h == nplx::host().data()._nppHandle;
}


bool isSci(HWND h)
{
	const NppData& d = nplx::host().data();
	return h && (h == d._scintillaMainHandle || h == d._scintillaSecondHandle);
}


QWidget* mainWindow()
{
	for (QWidget* w : QApplication::topLevelWidgets())
	{
		if (qobject_cast<QMainWindow*>(w))
			return w;
	}
	return QApplication::activeWindow();
}


// the QWidget of a handle (NotePadLX's main window for its handle), or nullptr
QWidget* widgetOf(HWND h)
{
	if (!h)
		return nullptr;
	if (isNpp(h))
		return mainWindow();
	if (isSci(h) || windows().count(h))
		return static_cast<QWidget*>(h);
	return nullptr;
}


// --- menus ---

std::function<void(UINT)>& menuCommandHandler()
{
	static std::function<void(UINT)> h;
	return h;
}


QList<QAction*> menuActions(HMENU menu)
{
	if (!menu)
		return {};
	return static_cast<QWidget*>(menu)->actions();
}


QAction* menuItem(HMENU menu, UINT item, bool byPosition)
{
	const QList<QAction*> actions = menuActions(menu);

	if (byPosition)
		return item < static_cast<UINT>(actions.size()) ? actions[static_cast<int>(item)] : nullptr;

	for (QAction* a : actions)
	{
		if (a->menu())
		{
			if (QAction* found = menuItem(a->menu(), item, false))
				return found;
		}
		else if (!a->isSeparator() && a->data().isValid() && a->data().toUInt() == item)
		{
			return a;
		}
	}

	return nullptr;
}


UINT stateOf(const QAction* a)
{
	UINT s = 0;
	if (a->isChecked())
		s |= MF_CHECKED;
	if (!a->isEnabled())
		s |= MF_GRAYED;
	if (a->isSeparator())
		s |= MF_SEPARATOR;
	if (a->menu())
		s |= MF_POPUP;
	return s;
}


QString menuTextOf(const QAction* a)
{
	QString t = a->menu() ? a->menu()->title() : a->text();
	if (!a->shortcut().isEmpty())
		t += QLatin1Char('\t') + a->shortcut().toString(QKeySequence::NativeText);
	return t;
}


QAction* newMenuAction(QWidget* menu, UINT_PTR id, const QString& text)
{
	auto* a = new QAction(text, menu);
	a->setData(static_cast<uint>(id));
	QObject::connect(a, &QAction::triggered, a, [id] {
		if (menuCommandHandler())
			menuCommandHandler()(static_cast<UINT>(id));
	});
	return a;
}


// --- timers ---

std::map<UINT_PTR, QTimer*>& timers()
{
	static std::map<UINT_PTR, QTimer*> t;
	return t;
}

std::atomic<UINT_PTR> g_nextTimerId {1};


// --- module ---

std::string modulePath()
{
	Dl_info info {};
	if (::dladdr(reinterpret_cast<void*>(&modulePath), &info) && info.dli_fname)
		return info.dli_fname;
	return std::string();
}

} // anonymous namespace


// ===== GUI thread =====

bool nplxIsGuiThread()
{
	return !qApp || QThread::currentThread() == qApp->thread();
}


void nplxRunSentCalls()
{
	for (;;)
	{
		SentCall* call;
		{
			std::lock_guard<std::mutex> lock(g_mutex);
			if (g_sent.empty())
				return;
			call = g_sent.front();
			g_sent.pop_front();
		}

		(*call->f)();

		{
			std::lock_guard<std::mutex> lock(g_mutex);
			call->done = true;
		}
		g_cond.notify_all();
	}
}


void nplxCallOnGui(const std::function<void()>& f)
{
	if (nplxIsGuiThread())
	{
		f();
		return;
	}

	SentCall call {&f, false};
	{
		std::lock_guard<std::mutex> lock(g_mutex);
		g_sent.push_back(&call);
	}
	g_cond.notify_all();

	QMetaObject::invokeMethod(qApp, [] { nplxRunSentCalls(); }, Qt::QueuedConnection);

	std::unique_lock<std::mutex> lock(g_mutex);
	g_cond.wait(lock, [&call] { return call.done; });
}


void nplxPostToGui(std::function<void()> f)
{
	QMetaObject::invokeMethod(qApp, std::move(f), Qt::QueuedConnection);
}


// ===== strings =====

int nplxMsFormatW(wchar_t* buf, size_t size, const wchar_t* fmt, va_list args)
{
	if (!buf || size == 0)
		return -1;
	const std::wstring f = msFormat<wchar_t>(fmt, true);
	const int n = std::vswprintf(buf, size, f.c_str(), args);
	if (n < 0)
		buf[size - 1] = 0; // truncated: vswprintf leaves the buffer unterminated
	return n < 0 ? static_cast<int>(::wcslen(buf)) : n;
}


int nplxMsFormatA(char* buf, size_t size, const char* fmt, va_list args)
{
	if (!buf || size == 0)
		return -1;
	const std::string f = msFormat<char>(fmt, false);
	const int n = std::vsnprintf(buf, size, f.c_str(), args);
	return n < 0 ? -1 : std::min<int>(n, static_cast<int>(size) - 1);
}


// wsprintf: at most 1024 characters, as Win32's
int wsprintfW(LPWSTR buf, LPCWSTR fmt, ...)
{
	va_list args;
	va_start(args, fmt);
	const int n = nplxMsFormatW(buf, 1025, fmt, args);
	va_end(args);
	return n;
}


int wvsprintfW(LPWSTR buf, LPCWSTR fmt, va_list args)
{
	return nplxMsFormatW(buf, 1025, fmt, args);
}


int wsprintfA(LPSTR buf, LPCSTR fmt, ...)
{
	va_list args;
	va_start(args, fmt);
	const int n = nplxMsFormatA(buf, 1025, fmt, args);
	va_end(args);
	return n;
}


int wvsprintfA(LPSTR buf, LPCSTR fmt, va_list args)
{
	return nplxMsFormatA(buf, 1025, fmt, args);
}


int swprintf_s(wchar_t* buf, size_t size, const wchar_t* fmt, ...)
{
	va_list args;
	va_start(args, fmt);
	const int n = nplxMsFormatW(buf, size, fmt, args);
	va_end(args);
	return n;
}


int _snwprintf_s(wchar_t* buf, size_t size, size_t count, const wchar_t* fmt, ...)
{
	va_list args;
	va_start(args, fmt);
	const int n = _vsnwprintf_s(buf, size, count, fmt, args);
	va_end(args);
	return n;
}


int _vsnwprintf_s(wchar_t* buf, size_t size, size_t count, const wchar_t* fmt, va_list args)
{
	if (count != _TRUNCATE && count + 1 < size)
		size = count + 1;
	return nplxMsFormatW(buf, size, fmt, args);
}


int sprintf_s(char* buf, size_t size, const char* fmt, ...)
{
	va_list args;
	va_start(args, fmt);
	const int n = nplxMsFormatA(buf, size, fmt, args);
	va_end(args);
	return n;
}


int _snprintf_s(char* buf, size_t size, size_t count, const char* fmt, ...)
{
	if (count != _TRUNCATE && count + 1 < size)
		size = count + 1;
	va_list args;
	va_start(args, fmt);
	const int n = nplxMsFormatA(buf, size, fmt, args);
	va_end(args);
	return n;
}


DWORD CharUpperBuffW(LPWSTR s, DWORD n)
{
	for (DWORD i = 0; i < n; ++i)
		s[i] = static_cast<wchar_t>(::towupper(static_cast<wint_t>(s[i])));
	return n;
}


DWORD CharLowerBuffW(LPWSTR s, DWORD n)
{
	for (DWORD i = 0; i < n; ++i)
		s[i] = static_cast<wchar_t>(::towlower(static_cast<wint_t>(s[i])));
	return n;
}


int CompareStringW(DWORD, DWORD flags, LPCWSTR a, int na, LPCWSTR b, int nb)
{
	const QString qa = QString::fromWCharArray(a, na < 0 ? static_cast<int>(::wcslen(a)) : na);
	const QString qb = QString::fromWCharArray(b, nb < 0 ? static_cast<int>(::wcslen(b)) : nb);
	const int r = QString::compare(qa, qb, (flags & NORM_IGNORECASE) ? Qt::CaseInsensitive : Qt::CaseSensitive);
	return r < 0 ? CSTR_LESS_THAN : (r > 0 ? CSTR_GREATER_THAN : CSTR_EQUAL);
}


namespace
{

template<typename Ch, typename V>
Ch* toRadix(V value, Ch* buf, int radix, bool negative)
{
	Ch tmp[72];
	int n = 0;
	do
	{
		const int d = static_cast<int>(value % static_cast<V>(radix));
		tmp[n++] = static_cast<Ch>(d < 10 ? '0' + d : 'a' + d - 10);
		value /= static_cast<V>(radix);
	} while (value && n < 70);

	int i = 0;
	if (negative)
		buf[i++] = '-';
	while (n)
		buf[i++] = tmp[--n];
	buf[i] = 0;
	return buf;
}

} // anonymous namespace


wchar_t* _itow(int value, wchar_t* buf, int radix)
{
	if (radix == 10 && value < 0)
		return toRadix<wchar_t, unsigned long long>(0ULL - static_cast<unsigned long long>(static_cast<long long>(value)),
				buf, radix, true);
	return toRadix<wchar_t, unsigned int>(static_cast<unsigned int>(value), buf, radix, false);
}


wchar_t* _ltow(long value, wchar_t* buf, int radix)
{
	if (radix == 10 && value < 0)
		return toRadix<wchar_t, unsigned long long>(0ULL - static_cast<unsigned long long>(value), buf, radix, true);
	return toRadix<wchar_t, unsigned long>(static_cast<unsigned long>(value), buf, radix, false);
}


wchar_t* _ultow(unsigned long value, wchar_t* buf, int radix)
{
	return toRadix<wchar_t, unsigned long>(value, buf, radix, false);
}


wchar_t* _i64tow(long long value, wchar_t* buf, int radix)
{
	if (radix == 10 && value < 0)
		return toRadix<wchar_t, unsigned long long>(0ULL - static_cast<unsigned long long>(value), buf, radix, true);
	return toRadix<wchar_t, unsigned long long>(static_cast<unsigned long long>(value), buf, radix, false);
}


wchar_t* _ui64tow(unsigned long long value, wchar_t* buf, int radix)
{
	return toRadix<wchar_t, unsigned long long>(value, buf, radix, false);
}


char* _itoa(int value, char* buf, int radix)
{
	if (radix == 10 && value < 0)
		return toRadix<char, unsigned long long>(0ULL - static_cast<unsigned long long>(static_cast<long long>(value)),
				buf, radix, true);
	return toRadix<char, unsigned int>(static_cast<unsigned int>(value), buf, radix, false);
}


int MultiByteToWideChar(UINT codePage, DWORD, LPCSTR src, int srcLen, LPWSTR dst, int dstLen)
{
	if (!src)
		return 0;

	// srcLen -1: with the terminating NUL (counted in the result)
	const size_t bytes = srcLen < 0 ? std::strlen(src) + 1 : static_cast<size_t>(srcLen);

	std::string out;
	if (!convert("WCHAR_T", codePageName(codePage).c_str(), src, bytes, out))
	{
		t_lastError = ERROR_INVALID_PARAMETER;
		return 0;
	}

	const int n = static_cast<int>(out.size() / sizeof(wchar_t));
	if (dstLen == 0)
		return n;
	if (n > dstLen)
	{
		t_lastError = ERROR_INSUFFICIENT_BUFFER;
		return 0;
	}
	std::memcpy(dst, out.data(), static_cast<size_t>(n) * sizeof(wchar_t));
	return n;
}


int WideCharToMultiByte(UINT codePage, DWORD, LPCWSTR src, int srcLen, LPSTR dst, int dstLen, LPCSTR,
		LPBOOL usedDefaultChar)
{
	if (usedDefaultChar)
		*usedDefaultChar = FALSE;
	if (!src)
		return 0;

	const size_t chars = srcLen < 0 ? ::wcslen(src) + 1 : static_cast<size_t>(srcLen);

	std::string out;
	if (!convert(codePageName(codePage).c_str(), "WCHAR_T", reinterpret_cast<const char*>(src),
			chars * sizeof(wchar_t), out))
	{
		t_lastError = ERROR_INVALID_PARAMETER;
		return 0;
	}

	const int n = static_cast<int>(out.size());
	if (dstLen == 0)
		return n;
	if (n > dstLen)
	{
		t_lastError = ERROR_INSUFFICIENT_BUFFER;
		return 0;
	}
	std::memcpy(dst, out.data(), static_cast<size_t>(n));
	return n;
}


UINT GetACP()
{
	return CP_UTF8;
}


UINT GetOEMCP()
{
	return CP_UTF8;
}


BOOL IsValidCodePage(UINT codePage)
{
	iconv_t cd = ::iconv_open("WCHAR_T", codePageName(codePage).c_str());
	if (cd == reinterpret_cast<iconv_t>(-1))
		return FALSE;
	::iconv_close(cd);
	return TRUE;
}


// ===== memory =====

HLOCAL LocalAlloc(UINT flags, SIZE_T bytes)
{
	return memAlloc(bytes, flags & GMEM_ZEROINIT);
}


HLOCAL LocalFree(HLOCAL mem)
{
	memFree(mem);
	return nullptr;
}


HGLOBAL GlobalAlloc(UINT flags, SIZE_T bytes)
{
	return memAlloc(bytes, flags & GMEM_ZEROINIT);
}


HGLOBAL GlobalFree(HGLOBAL mem)
{
	memFree(mem);
	return nullptr;
}


LPVOID GlobalLock(HGLOBAL mem)
{
	return memHeader(mem) ? mem : nullptr;
}


BOOL GlobalUnlock(HGLOBAL)
{
	return TRUE;
}


SIZE_T GlobalSize(HGLOBAL mem)
{
	MemHeader* h = memHeader(mem);
	return h ? h->size : 0;
}


// ===== errors and time =====

DWORD GetLastError()
{
	return t_lastError;
}


void SetLastError(DWORD err)
{
	t_lastError = err;
}


DWORD GetTickCount()
{
	return static_cast<DWORD>(GetTickCount64());
}


ULONGLONG GetTickCount64()
{
	timespec ts {};
	::clock_gettime(CLOCK_MONOTONIC, &ts);
	return static_cast<ULONGLONG>(ts.tv_sec) * 1000ULL + static_cast<ULONGLONG>(ts.tv_nsec / 1000000);
}


namespace
{

void systemTimeOf(const tm& t, long ms, SYSTEMTIME* st)
{
	st->wYear = static_cast<WORD>(t.tm_year + 1900);
	st->wMonth = static_cast<WORD>(t.tm_mon + 1);
	st->wDayOfWeek = static_cast<WORD>(t.tm_wday);
	st->wDay = static_cast<WORD>(t.tm_mday);
	st->wHour = static_cast<WORD>(t.tm_hour);
	st->wMinute = static_cast<WORD>(t.tm_min);
	st->wSecond = static_cast<WORD>(t.tm_sec);
	st->wMilliseconds = static_cast<WORD>(ms);
}

} // anonymous namespace


void GetLocalTime(SYSTEMTIME* st)
{
	timeval tv {};
	::gettimeofday(&tv, nullptr);
	tm t {};
	::localtime_r(&tv.tv_sec, &t);
	systemTimeOf(t, tv.tv_usec / 1000, st);
}


void GetSystemTime(SYSTEMTIME* st)
{
	timeval tv {};
	::gettimeofday(&tv, nullptr);
	tm t {};
	::gmtime_r(&tv.tv_sec, &t);
	systemTimeOf(t, tv.tv_usec / 1000, st);
}


void Sleep(DWORD ms)
{
	if (nplxIsGuiThread())
	{
		// the GUI thread keeps running the calls of the workers (a sent message is delivered in Win32's Sleep too)
		const ULONGLONG end = GetTickCount64() + ms;
		do
		{
			nplxRunSentCalls();
			std::unique_lock<std::mutex> lock(g_mutex);
			const ULONGLONG now = GetTickCount64();
			if (now >= end)
				break;
			g_cond.wait_for(lock, std::chrono::milliseconds(std::min<ULONGLONG>(end - now, 10)),
					[] { return !g_sent.empty(); });
		} while (GetTickCount64() < end);
		nplxRunSentCalls();
		return;
	}

	std::this_thread::sleep_for(std::chrono::milliseconds(ms));
}


void OutputDebugStringW(LPCWSTR)
{
}


void OutputDebugStringA(LPCSTR)
{
}


DWORD FormatMessageW(DWORD flags, LPCVOID, DWORD messageId, DWORD, LPWSTR buffer, DWORD size, va_list*)
{
	const std::wstring text = wideOf(std::strerror(static_cast<int>(messageId))) + L"\r\n";

	if (flags & FORMAT_MESSAGE_ALLOCATE_BUFFER)
	{
		auto* p = static_cast<wchar_t*>(LocalAlloc(0, (text.size() + 1) * sizeof(wchar_t)));
		if (!p)
			return 0;
		std::wmemcpy(p, text.c_str(), text.size() + 1);
		*reinterpret_cast<LPWSTR*>(buffer) = p;
		return static_cast<DWORD>(text.size());
	}

	return copyOut(text, buffer, size);
}


// ===== kernel objects =====

HANDLE CreateEventW(LPSECURITY_ATTRIBUTES, BOOL manualReset, BOOL initialState, LPCWSTR)
{
	auto* o = new KObj(KEvent);
	o->manualReset = manualReset;
	o->signaled = initialState;
	return o;
}


BOOL SetEvent(HANDLE event)
{
	KObj* o = kobj(event);
	if (!o)
		return FALSE;
	{
		std::lock_guard<std::mutex> lock(g_mutex);
		o->signaled = true;
	}
	g_cond.notify_all();
	return TRUE;
}


BOOL ResetEvent(HANDLE event)
{
	KObj* o = kobj(event);
	if (!o)
		return FALSE;
	std::lock_guard<std::mutex> lock(g_mutex);
	o->signaled = false;
	return TRUE;
}


HANDLE nplxCreateWaitable()
{
	auto* o = new KObj(KWaitable);
	return o;
}


void nplxSignal(HANDLE waitable, DWORD exitCode)
{
	KObj* o = kobj(waitable);
	if (!o)
		return;
	{
		std::lock_guard<std::mutex> lock(g_mutex);
		o->signaled = true;
		o->exitCode = exitCode;
	}
	g_cond.notify_all();
}


DWORD GetCurrentThreadId()
{
	if (!t_threadId)
		t_threadId = g_nextThreadId++;
	return t_threadId;
}


DWORD GetCurrentProcessId()
{
	return static_cast<DWORD>(::getpid());
}


HANDLE GetCurrentProcess()
{
	return reinterpret_cast<HANDLE>(static_cast<intptr_t>(-2));
}


HANDLE CreateThread(LPSECURITY_ATTRIBUTES, SIZE_T, LPTHREAD_START_ROUTINE start, LPVOID param, DWORD flags,
		LPDWORD threadId)
{
	auto* o = new KObj(KThread);
	o->refs = 2; // the handle and the thread
	o->tid = g_nextThreadId++;
	o->suspended = (flags & CREATE_SUSPENDED) != 0;
	o->start = start;
	o->param = param;

	if (threadId)
		*threadId = o->tid;

	try
	{
		std::thread([o] {
			t_threadId = o->tid;
			{
				std::unique_lock<std::mutex> lock(g_mutex);
				g_cond.wait(lock, [o] { return !o->suspended; });
			}

			const DWORD r = o->start(o->param);

			{
				std::lock_guard<std::mutex> lock(g_mutex);
				o->exitCode = r;
				o->signaled = true;
			}
			g_cond.notify_all();
			release(o);
		}).detach();
	}
	catch (...)
	{
		delete o;
		return nullptr;
	}

	return o;
}


DWORD ResumeThread(HANDLE thread)
{
	KObj* o = kobj(thread);
	if (!o || o->type != KThread)
		return static_cast<DWORD>(-1);
	DWORD prev;
	{
		std::lock_guard<std::mutex> lock(g_mutex);
		prev = o->suspended ? 1 : 0;
		o->suspended = false;
	}
	g_cond.notify_all();
	return prev;
}


BOOL GetExitCodeThread(HANDLE thread, LPDWORD exitCode)
{
	KObj* o = kobj(thread);
	if (!o || !exitCode)
		return FALSE;
	std::lock_guard<std::mutex> lock(g_mutex);
	*exitCode = o->exitCode;
	return TRUE;
}


BOOL TerminateThread(HANDLE, DWORD)
{
	// NPLX: a thread cannot be killed safely on Linux; the callers' threads stop on their abort flags
	return FALSE;
}


DWORD GetThreadId(HANDLE thread)
{
	KObj* o = kobj(thread);
	return o ? o->tid : 0;
}


BOOL CloseHandle(HANDLE handle)
{
	KObj* o = kobj(handle);
	if (!o)
		return FALSE;
	release(o);
	return TRUE;
}


BOOL DuplicateHandle(HANDLE, HANDLE src, HANDLE, LPHANDLE dst, DWORD, BOOL, DWORD)
{
	KObj* o = kobj(src);
	if (!o || !dst)
		return FALSE;
	++o->refs;
	*dst = o;
	return TRUE;
}


DWORD WaitForSingleObject(HANDLE handle, DWORD ms)
{
	return WaitForMultipleObjects(1, &handle, TRUE, ms);
}


DWORD WaitForMultipleObjects(DWORD count, const HANDLE* handles, BOOL waitAll, DWORD ms)
{
	std::vector<KObj*> objs;
	for (DWORD i = 0; i < count; ++i)
	{
		KObj* o = kobj(handles[i]);
		if (!o)
			return WAIT_FAILED;
		objs.push_back(o);
	}

	const bool gui = qApp && nplxIsGuiThread();
	const ULONGLONG end = ms == INFINITE ? 0 : GetTickCount64() + ms;

	std::unique_lock<std::mutex> lock(g_mutex);

	for (;;)
	{
		if (waitAll)
		{
			bool all = true;
			for (KObj* o : objs)
				all = all && satisfied(o);
			if (all)
			{
				for (KObj* o : objs)
					consume(o);
				return WAIT_OBJECT_0;
			}
		}
		else
		{
			for (size_t i = 0; i < objs.size(); ++i)
			{
				if (satisfied(objs[i]))
				{
					consume(objs[i]);
					return static_cast<DWORD>(WAIT_OBJECT_0 + i);
				}
			}
		}

		if (gui && !g_sent.empty())
		{
			lock.unlock();
			nplxRunSentCalls();
			lock.lock();
			continue;
		}

		if (ms == 0)
			return WAIT_TIMEOUT;

		if (ms == INFINITE)
		{
			g_cond.wait_for(lock, std::chrono::milliseconds(gui ? 10 : 100));
		}
		else
		{
			const ULONGLONG now = GetTickCount64();
			if (now >= end)
				return WAIT_TIMEOUT;
			g_cond.wait_for(lock, std::chrono::milliseconds(std::min<ULONGLONG>(end - now, gui ? 10 : 100)));
		}
	}
}


namespace
{

struct CsImpl
{
	std::recursive_mutex m;
};

} // anonymous namespace


void InitializeCriticalSection(CRITICAL_SECTION* cs)
{
	cs->impl = new CsImpl;
}


BOOL InitializeCriticalSectionAndSpinCount(CRITICAL_SECTION* cs, DWORD)
{
	InitializeCriticalSection(cs);
	return TRUE;
}


void DeleteCriticalSection(CRITICAL_SECTION* cs)
{
	delete static_cast<CsImpl*>(cs->impl);
	cs->impl = nullptr;
}


void EnterCriticalSection(CRITICAL_SECTION* cs)
{
	auto* impl = static_cast<CsImpl*>(cs->impl);

	if (qApp && nplxIsGuiThread())
	{
		// the GUI thread runs the workers' calls while it waits: a worker holding the lock may wait for one
		while (!impl->m.try_lock())
		{
			nplxRunSentCalls();
			std::this_thread::sleep_for(std::chrono::microseconds(200));
		}
		return;
	}

	impl->m.lock();
}


BOOL TryEnterCriticalSection(CRITICAL_SECTION* cs)
{
	return static_cast<CsImpl*>(cs->impl)->m.try_lock() ? TRUE : FALSE;
}


void LeaveCriticalSection(CRITICAL_SECTION* cs)
{
	static_cast<CsImpl*>(cs->impl)->m.unlock();
}


// ===== timers =====

UINT_PTR SetTimer(HWND hwnd, UINT_PTR id, UINT ms, TIMERPROC proc)
{
	UINT_PTR timerId = (hwnd && id) ? id : g_nextTimerId++;

	nplxCallOnGui([&] {
		QTimer*& t = timers()[timerId];
		if (!t)
			t = new QTimer(qApp);
		t->disconnect();
		t->setInterval(static_cast<int>(ms));
		QObject::connect(t, &QTimer::timeout, t, [hwnd, timerId, proc] {
			if (proc)
				proc(hwnd, WM_TIMER, timerId, GetTickCount());
			else if (windows().count(hwnd))
				windows()[hwnd](WM_TIMER, timerId, 0);
		});
		t->start();
	});

	return timerId;
}


BOOL KillTimer(HWND, UINT_PTR id)
{
	BOOL found = FALSE;
	nplxCallOnGui([&] {
		auto it = timers().find(id);
		if (it != timers().end())
		{
			it->second->stop();
			it->second->deleteLater();
			timers().erase(it);
			found = TRUE;
		}
	});
	return found;
}


// ===== files =====

HANDLE CreateFileW(LPCWSTR name, DWORD access, DWORD, LPSECURITY_ATTRIBUTES, DWORD creation, DWORD flags, HANDLE)
{
	int oflags = O_CLOEXEC;

	if ((access & GENERIC_READ) && (access & GENERIC_WRITE))
		oflags |= O_RDWR;
	else if (access & GENERIC_WRITE)
		oflags |= O_WRONLY;
	else
		oflags |= O_RDONLY;

	switch (creation)
	{
		case CREATE_NEW: oflags |= O_CREAT | O_EXCL; break;
		case CREATE_ALWAYS: oflags |= O_CREAT | O_TRUNC; break;
		case OPEN_ALWAYS: oflags |= O_CREAT; break;
		case TRUNCATE_EXISTING: oflags |= O_TRUNC; break;
		default: break;
	}

	const std::string path = pathOf(name);

	// a folder opened for its times (FILE_FLAG_BACKUP_SEMANTICS)
	struct stat st {};
	if ((flags & FILE_FLAG_BACKUP_SEMANTICS) && ::stat(path.c_str(), &st) == 0 && S_ISDIR(st.st_mode))
		oflags = O_RDONLY | O_DIRECTORY | O_CLOEXEC;

	const int fd = ::open(path.c_str(), oflags, 0666);
	if (fd < 0)
	{
		setErrno();
		return INVALID_HANDLE_VALUE;
	}

	if (creation == OPEN_ALWAYS || creation == CREATE_ALWAYS)
		t_lastError = 0;

	auto* o = new KObj(KFile);
	o->fd = fd;
	return o;
}


BOOL ReadFile(HANDLE file, LPVOID buf, DWORD toRead, LPDWORD read, void*)
{
	KObj* o = kobj(file);
	if (read)
		*read = 0;
	if (!o || o->fd < 0)
	{
		t_lastError = ERROR_INVALID_HANDLE;
		return FALSE;
	}

	ssize_t n;
	do
	{
		n = ::read(o->fd, buf, toRead);
	} while (n < 0 && errno == EINTR);

	if (n < 0)
	{
		setErrno();
		return FALSE;
	}

	if (read)
		*read = static_cast<DWORD>(n);
	return TRUE;
}


BOOL WriteFile(HANDLE file, LPCVOID buf, DWORD toWrite, LPDWORD written, void*)
{
	KObj* o = kobj(file);
	if (written)
		*written = 0;
	if (!o || o->fd < 0)
	{
		t_lastError = ERROR_INVALID_HANDLE;
		return FALSE;
	}

	const char* p = static_cast<const char*>(buf);
	DWORD done = 0;
	while (done < toWrite)
	{
		const ssize_t n = ::write(o->fd, p + done, toWrite - done);
		if (n < 0)
		{
			if (errno == EINTR)
				continue;
			setErrno();
			if (written)
				*written = done;
			return FALSE;
		}
		done += static_cast<DWORD>(n);
	}

	if (written)
		*written = done;
	return TRUE;
}


BOOL FlushFileBuffers(HANDLE file)
{
	KObj* o = kobj(file);
	return (o && o->fd >= 0 && ::fsync(o->fd) == 0) ? TRUE : FALSE;
}


DWORD GetFileSize(HANDLE file, LPDWORD high)
{
	KObj* o = kobj(file);
	struct stat st {};
	if (!o || o->fd < 0 || ::fstat(o->fd, &st) != 0)
		return INVALID_FILE_SIZE;
	const auto size = static_cast<unsigned long long>(st.st_size);
	if (high)
		*high = static_cast<DWORD>(size >> 32);
	return static_cast<DWORD>(size & 0xFFFFFFFFULL);
}


DWORD SetFilePointer(HANDLE file, LONG distance, LONG* distanceHigh, DWORD method)
{
	KObj* o = kobj(file);
	if (!o || o->fd < 0)
		return INVALID_SET_FILE_POINTER;

	long long off = distance;
	if (distanceHigh)
		off = (static_cast<long long>(*distanceHigh) << 32) | static_cast<uint32_t>(distance);

	const int whence = method == FILE_CURRENT ? SEEK_CUR : (method == FILE_END ? SEEK_END : SEEK_SET);
	const off_t r = ::lseek(o->fd, static_cast<off_t>(off), whence);
	if (r < 0)
	{
		setErrno();
		return INVALID_SET_FILE_POINTER;
	}

	if (distanceHigh)
		*distanceHigh = static_cast<LONG>(static_cast<unsigned long long>(r) >> 32);
	return static_cast<DWORD>(static_cast<unsigned long long>(r) & 0xFFFFFFFFULL);
}


BOOL SetEndOfFile(HANDLE file)
{
	KObj* o = kobj(file);
	if (!o || o->fd < 0)
		return FALSE;
	const off_t pos = ::lseek(o->fd, 0, SEEK_CUR);
	return (pos >= 0 && ::ftruncate(o->fd, pos) == 0) ? TRUE : FALSE;
}


namespace
{

constexpr unsigned long long cEpochDiff = 116444736000000000ULL; // 1601-01-01 to 1970-01-01, in 100 ns


FILETIME fileTimeOf(const timespec& ts)
{
	const unsigned long long t = static_cast<unsigned long long>(ts.tv_sec) * 10000000ULL +
			static_cast<unsigned long long>(ts.tv_nsec / 100) + cEpochDiff;
	FILETIME ft;
	ft.dwLowDateTime = static_cast<DWORD>(t & 0xFFFFFFFFULL);
	ft.dwHighDateTime = static_cast<DWORD>(t >> 32);
	return ft;
}


timespec timespecOf(const FILETIME& ft)
{
	const unsigned long long t = ((static_cast<unsigned long long>(ft.dwHighDateTime) << 32) | ft.dwLowDateTime) -
			cEpochDiff;
	timespec ts;
	ts.tv_sec = static_cast<time_t>(t / 10000000ULL);
	ts.tv_nsec = static_cast<long>((t % 10000000ULL) * 100);
	return ts;
}


DWORD attributesOf(const struct stat& st, const std::string& name)
{
	DWORD a = 0;
	if (S_ISDIR(st.st_mode))
		a |= FILE_ATTRIBUTE_DIRECTORY;
	if (!(st.st_mode & (S_IWUSR | S_IWGRP | S_IWOTH)))
		a |= FILE_ATTRIBUTE_READONLY;
	const size_t slash = name.find_last_of('/');
	const std::string base = slash == std::string::npos ? name : name.substr(slash + 1);
	if (base.size() > 1 && base[0] == '.' && base != "..")
		a |= FILE_ATTRIBUTE_HIDDEN;
	return a ? a : FILE_ATTRIBUTE_NORMAL;
}

} // anonymous namespace


BOOL GetFileTime(HANDLE file, FILETIME* creation, FILETIME* access, FILETIME* write)
{
	KObj* o = kobj(file);
	struct stat st {};
	if (!o || o->fd < 0 || ::fstat(o->fd, &st) != 0)
		return FALSE;
	if (creation)
		*creation = fileTimeOf(st.st_ctim);
	if (access)
		*access = fileTimeOf(st.st_atim);
	if (write)
		*write = fileTimeOf(st.st_mtim);
	return TRUE;
}


BOOL SetFileTime(HANDLE file, const FILETIME*, const FILETIME* access, const FILETIME* write)
{
	KObj* o = kobj(file);
	if (!o || o->fd < 0)
		return FALSE;
	timespec ts[2];
	ts[0].tv_nsec = UTIME_OMIT;
	ts[1].tv_nsec = UTIME_OMIT;
	ts[0].tv_sec = 0;
	ts[1].tv_sec = 0;
	if (access)
		ts[0] = timespecOf(*access);
	if (write)
		ts[1] = timespecOf(*write);
	return ::futimens(o->fd, ts) == 0 ? TRUE : FALSE;
}


DWORD GetFileAttributesW(LPCWSTR name)
{
	const std::string path = pathOf(name);
	struct stat st {};
	if (::stat(path.c_str(), &st) != 0)
	{
		setErrno();
		return INVALID_FILE_ATTRIBUTES;
	}
	return attributesOf(st, path);
}


BOOL SetFileAttributesW(LPCWSTR name, DWORD attributes)
{
	const std::string path = pathOf(name);
	struct stat st {};
	if (::stat(path.c_str(), &st) != 0)
		return FALSE;
	mode_t mode = st.st_mode & 07777;
	if (attributes & FILE_ATTRIBUTE_READONLY)
		mode &= static_cast<mode_t>(~(S_IWUSR | S_IWGRP | S_IWOTH));
	else
		mode |= S_IWUSR;
	return ::chmod(path.c_str(), mode) == 0 ? TRUE : FALSE;
}


BOOL CopyFileW(LPCWSTR src, LPCWSTR dst, BOOL failIfExists)
{
	const QString s = qpathOf(src);
	const QString d = qpathOf(dst);
	if (QFileInfo::exists(d))
	{
		if (failIfExists)
		{
			t_lastError = ERROR_ALREADY_EXISTS;
			return FALSE;
		}
		QFile::remove(d);
	}
	return QFile::copy(s, d) ? TRUE : FALSE;
}


BOOL MoveFileW(LPCWSTR src, LPCWSTR dst)
{
	return MoveFileExW(src, dst, MOVEFILE_COPY_ALLOWED);
}


BOOL MoveFileExW(LPCWSTR src, LPCWSTR dst, DWORD flags)
{
	const std::string s = pathOf(src);
	const std::string d = pathOf(dst);
	struct stat st {};
	if (!(flags & MOVEFILE_REPLACE_EXISTING) && ::stat(d.c_str(), &st) == 0)
	{
		t_lastError = ERROR_ALREADY_EXISTS;
		return FALSE;
	}
	if (::rename(s.c_str(), d.c_str()) == 0)
		return TRUE;
	if (errno == EXDEV && (flags & MOVEFILE_COPY_ALLOWED))
	{
		if (CopyFileW(src, dst, FALSE) && ::unlink(s.c_str()) == 0)
			return TRUE;
	}
	setErrno();
	return FALSE;
}


BOOL DeleteFileW(LPCWSTR name)
{
	if (::unlink(pathOf(name).c_str()) == 0)
		return TRUE;
	setErrno();
	return FALSE;
}


BOOL CreateDirectoryW(LPCWSTR name, LPSECURITY_ATTRIBUTES)
{
	if (::mkdir(pathOf(name).c_str(), 0777) == 0)
		return TRUE;
	setErrno();
	return FALSE;
}


BOOL RemoveDirectoryW(LPCWSTR name)
{
	if (::rmdir(pathOf(name).c_str()) == 0)
		return TRUE;
	setErrno();
	return FALSE;
}


namespace
{

bool fillFindData(KObj* o, WIN32_FIND_DATAW* data)
{
	while (o->findPos < o->findNames.size())
	{
		const std::string& name = o->findNames[o->findPos++];
		const std::string full = o->findDir + name;

		struct stat st {};
		if (::stat(full.c_str(), &st) != 0 && ::lstat(full.c_str(), &st) != 0)
			continue;

		*data = WIN32_FIND_DATAW {};
		data->dwFileAttributes = attributesOf(st, full);
		data->ftCreationTime = fileTimeOf(st.st_ctim);
		data->ftLastAccessTime = fileTimeOf(st.st_atim);
		data->ftLastWriteTime = fileTimeOf(st.st_mtim);
		const auto size = static_cast<unsigned long long>(st.st_size);
		data->nFileSizeHigh = static_cast<DWORD>(size >> 32);
		data->nFileSizeLow = static_cast<DWORD>(size & 0xFFFFFFFFULL);
		const std::wstring wname = QFile::decodeName(QByteArray::fromStdString(name)).toStdWString();
		wcsncpy_s(data->cFileName, MAX_PATH, wname.c_str(), _TRUNCATE);
		return true;
	}

	return false;
}

} // anonymous namespace


HANDLE FindFirstFileW(LPCWSTR pattern, WIN32_FIND_DATAW* data)
{
	std::string pat = pathOf(pattern);
	std::string dir;
	std::string mask = pat;

	const size_t slash = pat.find_last_of('/');
	if (slash != std::string::npos)
	{
		dir = pat.substr(0, slash + 1);
		mask = pat.substr(slash + 1);
	}

	if (mask == "*.*")
		mask = "*";

	DIR* d = ::opendir(dir.empty() ? "." : dir.c_str());
	if (!d)
	{
		setErrno();
		return INVALID_HANDLE_VALUE;
	}

	auto* o = new KObj(KFind);
	o->findDir = dir;

	while (dirent* e = ::readdir(d))
	{
		if (::fnmatch(mask.c_str(), e->d_name, FNM_PERIOD) == 0 ||
				(mask == "*" && (std::strcmp(e->d_name, ".") == 0 || std::strcmp(e->d_name, "..") == 0)))
			o->findNames.push_back(e->d_name);
	}
	::closedir(d);

	if (!fillFindData(o, data))
	{
		release(o);
		t_lastError = ERROR_FILE_NOT_FOUND;
		return INVALID_HANDLE_VALUE;
	}

	return o;
}


BOOL FindNextFileW(HANDLE find, WIN32_FIND_DATAW* data)
{
	KObj* o = kobj(find);
	if (!o || o->type != KFind)
		return FALSE;
	if (fillFindData(o, data))
		return TRUE;
	t_lastError = ERROR_NO_MORE_FILES;
	return FALSE;
}


BOOL FindClose(HANDLE find)
{
	return CloseHandle(find);
}


DWORD GetTempPathW(DWORD size, LPWSTR buf)
{
	const std::wstring t = (QDir::tempPath() + QLatin1Char('/')).toStdWString();
	if (size <= t.size())
		return static_cast<DWORD>(t.size() + 1);
	return copyOut(t, buf, size);
}


DWORD GetCurrentDirectoryW(DWORD size, LPWSTR buf)
{
	char cwd[PATH_MAX];
	if (!::getcwd(cwd, sizeof(cwd)))
		return 0;
	const std::wstring w = QFile::decodeName(cwd).toStdWString();
	if (!buf || size <= w.size())
		return static_cast<DWORD>(w.size() + 1);
	return copyOut(w, buf, size);
}


BOOL SetCurrentDirectoryW(LPCWSTR dir)
{
	if (::chdir(pathOf(dir).c_str()) == 0)
		return TRUE;
	setErrno();
	return FALSE;
}


DWORD GetFullPathNameW(LPCWSTR name, DWORD size, LPWSTR buf, LPWSTR* filePart)
{
	const std::wstring full = QDir::cleanPath(QFileInfo(qpathOf(name)).absoluteFilePath()).toStdWString();
	if (!buf || size <= full.size())
		return static_cast<DWORD>(full.size() + 1);
	const DWORD n = copyOut(full, buf, size);
	if (filePart)
		*filePart = PathFindFileNameW(buf);
	return n;
}


DWORD SearchPathW(LPCWSTR path, LPCWSTR name, LPCWSTR ext, DWORD size, LPWSTR buf, LPWSTR* filePart)
{
	QString file = qpathOf(name);
	if (ext && *ext && QFileInfo(file).suffix().isEmpty())
		file += QString::fromWCharArray(ext);

	QStringList dirs;
	if (path && *path)
		dirs = QString::fromWCharArray(path).split(QLatin1Char(':'), Qt::SkipEmptyParts);
	else
		dirs = QString::fromLocal8Bit(qgetenv("PATH")).split(QLatin1Char(':'), Qt::SkipEmptyParts);

	if (file.contains(QLatin1Char('/')))
	{
		if (!QFileInfo::exists(file))
			return 0;
		dirs = QStringList {QString()};
	}
	else
	{
		dirs.prepend(QDir::currentPath());
	}

	for (const QString& d : dirs)
	{
		const QString candidate = d.isEmpty() ? file : QDir(d).filePath(file);
		if (QFileInfo(candidate).isFile())
		{
			const std::wstring w = QFileInfo(candidate).absoluteFilePath().toStdWString();
			if (!buf || size <= w.size())
				return static_cast<DWORD>(w.size() + 1);
			const DWORD n = copyOut(w, buf, size);
			if (filePart)
				*filePart = PathFindFileNameW(buf);
			return n;
		}
	}

	t_lastError = ERROR_FILE_NOT_FOUND;
	return 0;
}


DWORD GetModuleFileNameW(HMODULE module, LPWSTR buf, DWORD size)
{
	std::string path;
	if (!module)
	{
		char exe[PATH_MAX];
		const ssize_t n = ::readlink("/proc/self/exe", exe, sizeof(exe) - 1);
		if (n > 0)
			path.assign(exe, static_cast<size_t>(n));
	}
	else
	{
		path = modulePath();
	}
	return copyOut(QFile::decodeName(QByteArray::fromStdString(path)).toStdWString(), buf, size);
}


namespace
{
int g_selfModule; // NPLX: the plugin itself (GetModuleFileName gives the path of NppExec.so)
}


HMODULE GetModuleHandleW(LPCWSTR name)
{
	// NPLX: Windows' system DLLs (user32, kernel32) are not there
	if (name && *name)
		return nullptr;
	return &g_selfModule;
}


DWORD GetEnvironmentVariableW(LPCWSTR name, LPWSTR buf, DWORD size)
{
	const char* v = ::getenv(narrowOf(name).c_str());
	if (!v)
	{
		t_lastError = ERROR_ENVVAR_NOT_FOUND;
		if (buf && size)
			buf[0] = 0;
		return 0;
	}
	const std::wstring w = wideOf(v);
	if (!buf || size <= w.size())
		return static_cast<DWORD>(w.size() + 1);
	return copyOut(w, buf, size);
}


BOOL SetEnvironmentVariableW(LPCWSTR name, LPCWSTR value)
{
	const std::string n = narrowOf(name);
	if (n.empty() || n.find('=') != std::string::npos)
		return FALSE;
	if (!value)
		return ::unsetenv(n.c_str()) == 0 ? TRUE : FALSE;
	return ::setenv(n.c_str(), narrowOf(value).c_str(), 1) == 0 ? TRUE : FALSE;
}


DWORD ExpandEnvironmentStringsW(LPCWSTR src, LPWSTR dst, DWORD size)
{
	// %NAME% as Windows; $NAME and ${NAME} are left to the shell
	std::wstring out;
	const std::wstring s = src ? src : L"";
	for (size_t i = 0; i < s.size(); ++i)
	{
		if (s[i] == L'%')
		{
			const size_t j = s.find(L'%', i + 1);
			if (j != std::wstring::npos && j > i + 1)
			{
				const char* v = ::getenv(narrowOf(s.substr(i + 1, j - i - 1).c_str()).c_str());
				if (v)
				{
					out += wideOf(v);
					i = j;
					continue;
				}
			}
		}
		out.push_back(s[i]);
	}
	if (!dst || size <= out.size())
		return static_cast<DWORD>(out.size() + 1);
	copyOut(out, dst, size);
	return static_cast<DWORD>(out.size() + 1);
}


LPWSTR PathFindFileNameW(LPCWSTR path)
{
	const wchar_t* p = ::wcsrchr(path, L'/');
	const wchar_t* b = ::wcsrchr(path, L'\\');
	if (b && (!p || b > p))
		p = b;
	return const_cast<LPWSTR>(p ? p + 1 : path);
}


LPWSTR PathFindExtensionW(LPCWSTR path)
{
	const wchar_t* name = PathFindFileNameW(path);
	const wchar_t* dot = ::wcsrchr(name, L'.');
	return const_cast<LPWSTR>(dot ? dot : name + ::wcslen(name));
}


BOOL PathIsRootW(LPCWSTR path)
{
	return (path && path[0] == L'/' && path[1] == 0) ? TRUE : FALSE;
}


BOOL PathIsDirectoryW(LPCWSTR path)
{
	struct stat st {};
	return (::stat(pathOf(path).c_str(), &st) == 0 && S_ISDIR(st.st_mode)) ? TRUE : FALSE;
}


BOOL PathFileExistsW(LPCWSTR path)
{
	struct stat st {};
	return ::stat(pathOf(path).c_str(), &st) == 0 ? TRUE : FALSE;
}


int PathGetDriveNumberW(LPCWSTR)
{
	return -1; // no drive letters
}


BOOL PathIsRelativeW(LPCWSTR path)
{
	return (path && (path[0] == L'/' || path[0] == L'\\')) ? FALSE : TRUE;
}


// ===== INI files =====

DWORD GetPrivateProfileStringW(LPCWSTR section, LPCWSTR key, LPCWSTR def, LPWSTR buf, DWORD size, LPCWSTR file)
{
	const std::vector<std::wstring> lines = readIniLines(file);

	if (!section)
	{
		std::vector<std::wstring> names;
		std::wstring name;
		for (const std::wstring& l : lines)
		{
			if (sectionOf(l, name))
				names.push_back(name);
		}
		return copyListOut(names, buf, size);
	}

	bool inSection = false;
	std::vector<std::wstring> keys;
	std::wstring name;
	std::wstring k;
	std::wstring v;

	for (const std::wstring& l : lines)
	{
		if (sectionOf(l, name))
		{
			inSection = sameName(name, section);
			continue;
		}
		if (!inSection || !keyOf(l, k, v))
			continue;
		if (!key)
		{
			keys.push_back(k);
			continue;
		}
		if (sameName(k, key))
		{
			// a value in quotes loses them, as Windows'
			if (v.size() >= 2 && ((v.front() == L'"' && v.back() == L'"') || (v.front() == L'\'' && v.back() == L'\'')))
				v = v.substr(1, v.size() - 2);
			return copyOut(v, buf, size);
		}
	}

	if (!key)
		return copyListOut(keys, buf, size);

	return copyOut(def ? def : L"", buf, size);
}


UINT GetPrivateProfileIntW(LPCWSTR section, LPCWSTR key, INT def, LPCWSTR file)
{
	wchar_t buf[64];
	if (!GetPrivateProfileStringW(section, key, L"", buf, 64, file) || !buf[0])
		return static_cast<UINT>(def);
	return static_cast<UINT>(::wcstol(buf, nullptr, 10));
}


DWORD GetPrivateProfileSectionW(LPCWSTR section, LPWSTR buf, DWORD size, LPCWSTR file)
{
	const std::vector<std::wstring> lines = readIniLines(file);
	std::vector<std::wstring> items;
	bool inSection = false;
	std::wstring name;
	for (const std::wstring& l : lines)
	{
		if (sectionOf(l, name))
		{
			inSection = sameName(name, section);
			continue;
		}
		if (inSection && !trimmed(l).empty() && trimmed(l)[0] != L';')
			items.push_back(trimmed(l));
	}
	return copyListOut(items, buf, size);
}


BOOL WritePrivateProfileStringW(LPCWSTR section, LPCWSTR key, LPCWSTR value, LPCWSTR file)
{
	if (!section)
		return FALSE;

	std::vector<std::wstring> lines = readIniLines(file);
	std::vector<std::wstring> out;

	bool inSection = false;
	bool sectionFound = false;
	bool done = false;
	std::wstring name;
	std::wstring k;
	std::wstring v;

	for (size_t i = 0; i < lines.size(); ++i)
	{
		const std::wstring& l = lines[i];

		if (sectionOf(l, name))
		{
			if (inSection && !done && key && value)
			{
				// the key is new: at the end of its section (before the blank lines)
				size_t at = out.size();
				while (at > 0 && trimmed(out[at - 1]).empty())
					--at;
				out.insert(out.begin() + static_cast<ptrdiff_t>(at), std::wstring(key) + L"=" + value);
				done = true;
			}
			inSection = sameName(name, section);
			if (inSection)
			{
				sectionFound = true;
				if (!key)
					continue; // the section is deleted
			}
			out.push_back(l);
			continue;
		}

		if (inSection)
		{
			if (!key)
				continue;
			if (keyOf(l, k, v) && sameName(k, key))
			{
				if (value && !done)
					out.push_back(std::wstring(key) + L"=" + value);
				done = true;
				continue;
			}
		}

		out.push_back(l);
	}

	if (key && value && !done)
	{
		if (inSection)
		{
			out.push_back(std::wstring(key) + L"=" + value);
		}
		else if (!sectionFound)
		{
			if (!out.empty() && !trimmed(out.back()).empty())
				out.push_back(std::wstring());
			out.push_back(L"[" + std::wstring(section) + L"]");
			out.push_back(std::wstring(key) + L"=" + value);
		}
	}

	return writeIniLines(file, out) ? TRUE : FALSE;
}


// ===== clipboard =====

namespace
{

std::vector<HGLOBAL>& clipboardData()
{
	static std::vector<HGLOBAL> d;
	return d;
}

} // anonymous namespace


BOOL OpenClipboard(HWND)
{
	return TRUE;
}


BOOL CloseClipboard()
{
	for (HGLOBAL m : clipboardData())
		memFree(m);
	clipboardData().clear();
	return TRUE;
}


BOOL EmptyClipboard()
{
	return TRUE;
}


HANDLE GetClipboardData(UINT format)
{
	QString text;
	nplxCallOnGui([&] { text = QApplication::clipboard()->text(); });

	if (format == CF_UNICODETEXT)
	{
		const std::wstring w = text.toStdWString();
		auto* p = static_cast<wchar_t*>(memAlloc((w.size() + 1) * sizeof(wchar_t), false));
		std::wmemcpy(p, w.c_str(), w.size() + 1);
		clipboardData().push_back(p);
		return p;
	}

	if (format == CF_TEXT)
	{
		const QByteArray b = text.toUtf8();
		auto* p = static_cast<char*>(memAlloc(static_cast<size_t>(b.size()) + 1, false));
		std::memcpy(p, b.constData(), static_cast<size_t>(b.size()) + 1);
		clipboardData().push_back(p);
		return p;
	}

	return nullptr;
}


HANDLE SetClipboardData(UINT format, HANDLE mem)
{
	if (!memHeader(mem))
		return nullptr;

	QString text;
	if (format == CF_UNICODETEXT)
		text = QString::fromWCharArray(static_cast<const wchar_t*>(mem));
	else if (format == CF_TEXT)
		text = QString::fromUtf8(static_cast<const char*>(mem));
	else
		return nullptr;

	nplxCallOnGui([&] { QApplication::clipboard()->setText(text); });
	memFree(mem); // the clipboard owns the memory, as in Windows
	return mem;
}


BOOL IsClipboardFormatAvailable(UINT format)
{
	bool has = false;
	nplxCallOnGui([&] { has = !QApplication::clipboard()->text().isEmpty(); });
	return (has && (format == CF_TEXT || format == CF_UNICODETEXT)) ? TRUE : FALSE;
}


// ===== windows and messages =====

void nplxRegisterWindow(HWND hwnd, std::function<LRESULT(UINT, WPARAM, LPARAM)> handler)
{
	windows()[hwnd] = std::move(handler);
}


void nplxUnregisterWindow(HWND hwnd)
{
	windows().erase(hwnd);
}


namespace
{

LRESULT dispatch(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
	const NppData& d = nplx::host().data();

	if (isNpp(hwnd))
	{
		if (msg == WM_CLOSE)
		{
			// NPLX: closing NotePadLX's window: its File > Exit
			QWidget* w = mainWindow();
			if (w)
				w->close();
			return 0;
		}
		if (msg == WM_SETFOCUS)
		{
			if (QWidget* w = mainWindow())
				w->activateWindow();
			return 0;
		}
		switch (msg)
		{
			case NPPM_DOOPEN:
			case NPPM_SWITCHTOFILE:
			case NPPM_RELOADFILE:
			case NPPM_SAVECURRENTFILEAS:
			case NPPM_LOADSESSION:
			case NPPM_SAVECURRENTSESSION:
				if (lParam)
				{
					// NPLX: the path as NppExec wrote it, with '\\' for '/'
					std::wstring path(reinterpret_cast<const wchar_t*>(lParam));
					if (path.find(L'\\') != std::wstring::npos)
					{
						for (wchar_t& c : path)
						{
							if (c == L'\\')
								c = L'/';
						}
						return d._nppSend(d._nppHandle, msg, wParam, reinterpret_cast<LPARAM>(path.c_str()));
					}
				}
				break;
			default:
				break;
		}
		return d._nppSend(d._nppHandle, msg, wParam, lParam);
	}

	if (isSci(hwnd))
	{
		if (msg == WM_SETFOCUS)
		{
			static_cast<QWidget*>(hwnd)->setFocus();
			return 0;
		}
		if (msg == WM_SETREDRAW)
		{
			static_cast<QWidget*>(hwnd)->setUpdatesEnabled(wParam != 0);
			return 0;
		}
		return d._sciSend(hwnd, msg, wParam, lParam);
	}

	auto it = windows().find(hwnd);
	if (it != windows().end())
	{
		// a copy: the handler may unregister its window
		const std::function<LRESULT(UINT, WPARAM, LPARAM)> handler = it->second;
		return handler(msg, wParam, lParam);
	}

	return 0;
}

} // anonymous namespace


LRESULT SendMessageW(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
	LRESULT r = 0;
	nplxCallOnGui([&] { r = dispatch(hwnd, msg, wParam, lParam); });
	return r;
}


BOOL PostMessageW(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
	if (!qApp)
		return FALSE;
	nplxPostToGui([hwnd, msg, wParam, lParam] { dispatch(hwnd, msg, wParam, lParam); });
	return TRUE;
}


LRESULT SendMessageTimeoutW(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam, UINT, UINT, PDWORD_PTR result)
{
	const LRESULT r = SendMessageW(hwnd, msg, wParam, lParam);
	if (result)
		*result = static_cast<DWORD_PTR>(r);
	return TRUE;
}


BOOL IsWindow(HWND hwnd)
{
	return (isNpp(hwnd) || isSci(hwnd) || windows().count(hwnd)) ? TRUE : FALSE;
}


BOOL IsWindowVisible(HWND hwnd)
{
	BOOL r = FALSE;
	nplxCallOnGui([&] {
		if (QWidget* w = widgetOf(hwnd))
			r = w->isVisible() ? TRUE : FALSE;
	});
	return r;
}


BOOL IsWindowEnabled(HWND hwnd)
{
	BOOL r = FALSE;
	nplxCallOnGui([&] {
		if (QWidget* w = widgetOf(hwnd))
			r = w->isEnabled() ? TRUE : FALSE;
	});
	return r;
}


BOOL EnableWindow(HWND hwnd, BOOL enable)
{
	BOOL wasDisabled = FALSE;
	nplxCallOnGui([&] {
		if (QWidget* w = widgetOf(hwnd))
		{
			wasDisabled = w->isEnabled() ? FALSE : TRUE;
			w->setEnabled(enable);
		}
	});
	return wasDisabled;
}


BOOL ShowWindow(HWND hwnd, int cmd)
{
	BOOL wasVisible = FALSE;
	nplxCallOnGui([&] {
		if (QWidget* w = widgetOf(hwnd))
		{
			wasVisible = w->isVisible() ? TRUE : FALSE;
			if (cmd == SW_HIDE)
				w->hide();
			else if (cmd == SW_MINIMIZE)
				w->showMinimized();
			else if (cmd == SW_RESTORE)
				w->showNormal();
			else
				w->show();
		}
	});
	return wasVisible;
}


HWND SetFocus(HWND hwnd)
{
	HWND prev = nullptr;
	nplxCallOnGui([&] {
		prev = GetFocus();
		if (isNpp(hwnd))
		{
			if (QWidget* w = mainWindow())
				w->activateWindow();
		}
		else if (QWidget* w = widgetOf(hwnd))
		{
			w->setFocus();
		}
	});
	return prev;
}


HWND GetFocus()
{
	HWND r = nullptr;
	nplxCallOnGui([&] {
		QWidget* f = QApplication::focusWidget();
		if (!f)
			return;
		const NppData& d = nplx::host().data();
		// a known handle when the focus is in one of them
		for (HWND h : {d._scintillaMainHandle, d._scintillaSecondHandle})
		{
			if (h && (f == static_cast<QWidget*>(h) || static_cast<QWidget*>(h)->isAncestorOf(f)))
			{
				r = h;
				return;
			}
		}
		for (const auto& w : windows())
		{
			if (f == static_cast<QWidget*>(w.first))
			{
				r = w.first;
				return;
			}
		}
		for (const auto& w : windows())
		{
			if (static_cast<QWidget*>(w.first)->isAncestorOf(f))
			{
				r = w.first;
				return;
			}
		}
		r = f;
	});
	return r;
}


HWND GetForegroundWindow()
{
	HWND r = nullptr;
	nplxCallOnGui([&] {
		QWidget* a = QApplication::activeWindow();
		if (a && a == mainWindow())
			r = nplx::host().data()._nppHandle;
		else
			r = a;
	});
	return r;
}


BOOL SetForegroundWindow(HWND hwnd)
{
	nplxCallOnGui([&] {
		if (QWidget* w = widgetOf(hwnd))
		{
			w->window()->raise();
			w->window()->activateWindow();
		}
	});
	return TRUE;
}


HWND GetParent(HWND hwnd)
{
	HWND r = nullptr;
	nplxCallOnGui([&] {
		if (QWidget* w = widgetOf(hwnd))
		{
			for (QWidget* p = w->parentWidget(); p; p = p->parentWidget())
			{
				if (IsWindow(p) || p == mainWindow())
				{
					r = p == mainWindow() ? nplx::host().data()._nppHandle : p;
					return;
				}
			}
		}
	});
	return r;
}


BOOL IsChild(HWND parent, HWND hwnd)
{
	BOOL r = FALSE;
	nplxCallOnGui([&] {
		QWidget* p = widgetOf(parent);
		QWidget* w = widgetOf(hwnd);
		r = (p && w && p != w && p->isAncestorOf(w)) ? TRUE : FALSE;
	});
	return r;
}


BOOL InvalidateRect(HWND hwnd, const RECT*, BOOL)
{
	nplxCallOnGui([&] {
		if (QWidget* w = widgetOf(hwnd))
			w->update();
	});
	return TRUE;
}


BOOL UpdateWindow(HWND hwnd)
{
	nplxCallOnGui([&] {
		if (QWidget* w = widgetOf(hwnd))
			w->update();
	});
	return TRUE;
}


int GetWindowTextW(HWND hwnd, LPWSTR buf, int size)
{
	if (windows().count(hwnd))
		return static_cast<int>(SendMessageW(hwnd, WM_GETTEXT, static_cast<WPARAM>(size), reinterpret_cast<LPARAM>(buf)));

	int n = 0;
	nplxCallOnGui([&] {
		if (QWidget* w = widgetOf(hwnd))
			n = static_cast<int>(copyOut(w->windowTitle().toStdWString(), buf, static_cast<DWORD>(size)));
	});
	return n;
}


int GetWindowTextLengthW(HWND hwnd)
{
	if (windows().count(hwnd))
		return static_cast<int>(SendMessageW(hwnd, WM_GETTEXTLENGTH, 0, 0));

	int n = 0;
	nplxCallOnGui([&] {
		if (QWidget* w = widgetOf(hwnd))
			n = static_cast<int>(w->windowTitle().toStdWString().size());
	});
	return n;
}


BOOL SetWindowTextW(HWND hwnd, LPCWSTR text)
{
	if (windows().count(hwnd))
		return SendMessageW(hwnd, WM_SETTEXT, 0, reinterpret_cast<LPARAM>(text)) ? TRUE : FALSE;

	nplxCallOnGui([&] {
		if (QWidget* w = widgetOf(hwnd))
			w->setWindowTitle(QString::fromWCharArray(text));
	});
	return TRUE;
}


BOOL IsWindowUnicode(HWND)
{
	return TRUE;
}


DWORD GetWindowThreadProcessId(HWND, LPDWORD processId)
{
	if (processId)
		*processId = GetCurrentProcessId();
	static DWORD guiThreadId = 0;
	nplxCallOnGui([&] { guiThreadId = GetCurrentThreadId(); });
	return guiThreadId;
}


BOOL GetWindowRect(HWND hwnd, RECT* rect)
{
	BOOL ok = FALSE;
	nplxCallOnGui([&] {
		if (QWidget* w = widgetOf(hwnd))
		{
			const QRect g = w->isWindow() ? w->frameGeometry() : QRect(w->mapToGlobal(QPoint(0, 0)), w->size());
			rect->left = g.left();
			rect->top = g.top();
			rect->right = g.left() + g.width();
			rect->bottom = g.top() + g.height();
			ok = TRUE;
		}
	});
	return ok;
}


BOOL GetClientRect(HWND hwnd, RECT* rect)
{
	BOOL ok = FALSE;
	nplxCallOnGui([&] {
		if (QWidget* w = widgetOf(hwnd))
		{
			rect->left = 0;
			rect->top = 0;
			rect->right = w->width();
			rect->bottom = w->height();
			ok = TRUE;
		}
	});
	return ok;
}


BOOL MoveWindow(HWND hwnd, int x, int y, int width, int height, BOOL)
{
	nplxCallOnGui([&] {
		if (QWidget* w = widgetOf(hwnd))
		{
			if (w->isWindow())
			{
				w->move(x, y);
				w->resize(width, height);
			}
			else
			{
				const QPoint p = w->parentWidget() ? w->parentWidget()->mapFromGlobal(QPoint(x, y)) : QPoint(x, y);
				w->setGeometry(p.x(), p.y(), width, height);
			}
		}
	});
	return TRUE;
}


BOOL BringWindowToTop(HWND hwnd)
{
	nplxCallOnGui([&] {
		if (QWidget* w = widgetOf(hwnd))
			w->window()->raise();
	});
	return TRUE;
}


HWND SetParent(HWND hwnd, HWND parent)
{
	HWND prev = GetParent(hwnd);
	nplxCallOnGui([&] {
		QWidget* w = widgetOf(hwnd);
		QWidget* p = widgetOf(parent);
		if (w)
			w->setParent(p);
	});
	return prev;
}


int MessageBoxW(HWND, LPCWSTR text, LPCWSTR caption, UINT type)
{
	int result = IDCANCEL;

	nplxCallOnGui([&] {
		QMessageBox box(QApplication::activeWindow() ? QApplication::activeWindow() : mainWindow());
		box.setObjectName(QStringLiteral("NppExecMessage"));
		box.setWindowTitle(QString::fromWCharArray(caption ? caption : L""));
		box.setText(QString::fromWCharArray(text ? text : L""));

		switch (type & 0xF0)
		{
			case MB_ICONHAND: box.setIcon(QMessageBox::Critical); break;
			case MB_ICONQUESTION: box.setIcon(QMessageBox::Question); break;
			case MB_ICONEXCLAMATION: box.setIcon(QMessageBox::Warning); break;
			case MB_ICONASTERISK: box.setIcon(QMessageBox::Information); break;
			default: break;
		}

		QAbstractButton* def = nullptr;
		switch (type & 0x0F)
		{
			case MB_OKCANCEL:
				box.setStandardButtons(QMessageBox::Ok | QMessageBox::Cancel);
				def = box.button((type & MB_DEFBUTTON2) ? QMessageBox::Cancel : QMessageBox::Ok);
				break;
			case MB_YESNO:
				box.setStandardButtons(QMessageBox::Yes | QMessageBox::No);
				def = box.button((type & MB_DEFBUTTON2) ? QMessageBox::No : QMessageBox::Yes);
				break;
			case MB_YESNOCANCEL:
				box.setStandardButtons(QMessageBox::Yes | QMessageBox::No | QMessageBox::Cancel);
				def = box.button((type & MB_DEFBUTTON2) ? QMessageBox::No : QMessageBox::Yes);
				break;
			default:
				box.setStandardButtons(QMessageBox::Ok);
				break;
		}
		if (auto* b = qobject_cast<QPushButton*>(def))
			box.setDefaultButton(b);

		switch (box.exec())
		{
			case QMessageBox::Ok: result = IDOK; break;
			case QMessageBox::Yes: result = IDYES; break;
			case QMessageBox::No: result = IDNO; break;
			default: result = (type & 0x0F) == MB_OK ? IDOK : IDCANCEL; break;
		}
	});

	return result;
}


BOOL MessageBeep(UINT)
{
	nplxCallOnGui([] { QApplication::beep(); });
	return TRUE;
}


HINSTANCE ShellExecuteW(HWND, LPCWSTR verb, LPCWSTR file, LPCWSTR params, LPCWSTR dir, INT)
{
	const QString f = qpathOf(file ? file : L"");
	const QString p = QString::fromWCharArray(params ? params : L"");
	const QString d = qpathOf(dir ? dir : L"");
	(void)verb;

	bool ok = false;
	nplxCallOnGui([&] {
		const QFileInfo fi(QDir(d.isEmpty() ? QDir::currentPath() : d), f);
		if (p.isEmpty() && (f.contains(QLatin1String("://")) || !fi.isExecutable() || fi.isDir()))
		{
			// a document, a folder or a URL: the desktop's application for it
			const QUrl url = f.contains(QLatin1String("://")) ? QUrl(f) : QUrl::fromLocalFile(fi.absoluteFilePath());
			ok = QDesktopServices::openUrl(url);
		}
		else
		{
			ok = QProcess::startDetached(fi.isExecutable() ? fi.absoluteFilePath() : f, QProcess::splitCommand(p), d);
		}
	});

	return reinterpret_cast<HINSTANCE>(static_cast<intptr_t>(ok ? 42 : 2)); // > 32: success
}


// ===== menus =====

void nplxSetMenuCommandHandler(std::function<void(UINT id)> handler)
{
	menuCommandHandler() = std::move(handler);
}


HMENU GetSubMenu(HMENU menu, int pos)
{
	HMENU r = nullptr;
	nplxCallOnGui([&] {
		const QList<QAction*> actions = menuActions(menu);
		if (pos >= 0 && pos < actions.size())
			r = actions[pos]->menu();
	});
	return r;
}


int GetMenuItemCount(HMENU menu)
{
	int n = -1;
	nplxCallOnGui([&] {
		if (menu)
			n = static_cast<int>(menuActions(menu).size());
	});
	return n;
}


UINT GetMenuItemID(HMENU menu, int pos)
{
	UINT id = static_cast<UINT>(-1);
	nplxCallOnGui([&] {
		const QList<QAction*> actions = menuActions(menu);
		if (pos >= 0 && pos < actions.size() && !actions[pos]->menu())
			id = actions[pos]->isSeparator() ? 0 : actions[pos]->data().toUInt();
	});
	return id;
}


UINT GetMenuState(HMENU menu, UINT id, UINT flags)
{
	UINT s = static_cast<UINT>(-1);
	nplxCallOnGui([&] {
		if (QAction* a = menuItem(menu, id, flags & MF_BYPOSITION))
		{
			s = stateOf(a);
			if (a->menu())
				s |= static_cast<UINT>(a->menu()->actions().size()) << 8;
		}
	});
	return s;
}


int GetMenuStringW(HMENU menu, UINT item, LPWSTR buf, int size, UINT flags)
{
	int n = 0;
	nplxCallOnGui([&] {
		if (QAction* a = menuItem(menu, item, flags & MF_BYPOSITION))
		{
			const std::wstring t = menuTextOf(a).toStdWString();
			n = (buf && size > 0) ? static_cast<int>(copyOut(t, buf, static_cast<DWORD>(size))) : static_cast<int>(t.size());
		}
	});
	return n;
}


BOOL GetMenuItemInfoW(HMENU menu, UINT item, BOOL byPosition, MENUITEMINFOW* info)
{
	BOOL ok = FALSE;
	nplxCallOnGui([&] {
		QAction* a = menuItem(menu, item, byPosition);
		if (!a)
			return;
		if (info->fMask & (MIIM_STATE))
			info->fState = stateOf(a) & (MF_CHECKED | MF_GRAYED);
		if (info->fMask & MIIM_ID)
			info->wID = a->menu() ? 0 : a->data().toUInt();
		if (info->fMask & MIIM_SUBMENU)
			info->hSubMenu = a->menu();
		if (info->fMask & (MIIM_FTYPE | MIIM_TYPE))
			info->fType = a->isSeparator() ? MFT_SEPARATOR : MFT_STRING;
		if (info->fMask & (MIIM_STRING | MIIM_TYPE))
		{
			const std::wstring t = a->isSeparator() ? std::wstring() : menuTextOf(a).toStdWString();
			if (info->dwTypeData && info->cch > 0)
				info->cch = copyOut(t, info->dwTypeData, info->cch);
			else
				info->cch = static_cast<UINT>(t.size());
		}
		ok = TRUE;
	});
	return ok;
}


BOOL SetMenuItemInfoW(HMENU menu, UINT item, BOOL byPosition, const MENUITEMINFOW* info)
{
	BOOL ok = FALSE;
	nplxCallOnGui([&] {
		QAction* a = menuItem(menu, item, byPosition);
		if (!a)
			return;
		if ((info->fMask & (MIIM_STRING | MIIM_TYPE)) && info->dwTypeData)
		{
			QString t = QString::fromWCharArray(info->dwTypeData);
			const qsizetype tab = t.indexOf(QLatin1Char('\t'));
			if (tab >= 0)
				t.truncate(tab);
			if (a->menu())
				a->menu()->setTitle(t);
			else
				a->setText(t);
		}
		if (info->fMask & MIIM_STATE)
		{
			if (info->fState & MF_CHECKED)
				a->setCheckable(true);
			if (a->isCheckable())
				a->setChecked(info->fState & MF_CHECKED);
			a->setEnabled(!(info->fState & MF_GRAYED));
		}
		if (info->fMask & MIIM_ID)
			a->setData(info->wID);
		ok = TRUE;
	});
	return ok;
}


DWORD CheckMenuItem(HMENU menu, UINT id, UINT check)
{
	DWORD prev = static_cast<DWORD>(-1);
	nplxCallOnGui([&] {
		if (QAction* a = menuItem(menu, id, check & MF_BYPOSITION))
		{
			prev = a->isChecked() ? MF_CHECKED : MF_UNCHECKED;
			a->setCheckable(true);
			a->setChecked(check & MF_CHECKED);
		}
	});
	return prev;
}


BOOL EnableMenuItem(HMENU menu, UINT id, UINT enable)
{
	BOOL prev = static_cast<BOOL>(-1);
	nplxCallOnGui([&] {
		if (QAction* a = menuItem(menu, id, enable & MF_BYPOSITION))
		{
			prev = a->isEnabled() ? MF_ENABLED : MF_GRAYED;
			a->setEnabled(!(enable & (MF_GRAYED | MF_DISABLED)));
		}
	});
	return prev;
}


BOOL ModifyMenuW(HMENU menu, UINT position, UINT flags, UINT_PTR newId, LPCWSTR newItem)
{
	BOOL ok = FALSE;
	nplxCallOnGui([&] {
		QAction* a = menuItem(menu, position, flags & MF_BYPOSITION);
		if (!a)
			return;
		if (!(flags & MF_SEPARATOR) && newItem)
		{
			QString t = QString::fromWCharArray(newItem);
			const qsizetype tab = t.indexOf(QLatin1Char('\t'));
			if (tab >= 0)
				t.truncate(tab);
			a->setText(t);
		}
		if (!(flags & MF_POPUP))
			a->setData(static_cast<uint>(newId));
		a->setEnabled(!(flags & (MF_GRAYED | MF_DISABLED)));
		if (flags & MF_CHECKED)
		{
			a->setCheckable(true);
			a->setChecked(true);
		}
		ok = TRUE;
	});
	return ok;
}


BOOL InsertMenuItemW(HMENU menu, UINT item, BOOL byPosition, const MENUITEMINFOW* info)
{
	BOOL ok = FALSE;
	nplxCallOnGui([&] {
		auto* w = static_cast<QWidget*>(menu);
		if (!w)
			return;
		const QList<QAction*> actions = w->actions();
		QAction* before = nullptr;
		if (byPosition)
			before = item < static_cast<UINT>(actions.size()) ? actions[static_cast<int>(item)] : nullptr;
		else
			before = menuItem(menu, item, false);

		QAction* a;
		if ((info->fMask & (MIIM_FTYPE | MIIM_TYPE)) && (info->fType & MFT_SEPARATOR))
		{
			a = new QAction(w);
			a->setSeparator(true);
		}
		else
		{
			QString t = info->dwTypeData ? QString::fromWCharArray(info->dwTypeData) : QString();
			const qsizetype tab = t.indexOf(QLatin1Char('\t'));
			if (tab >= 0)
				t.truncate(tab);
			a = newMenuAction(w, (info->fMask & MIIM_ID) ? info->wID : 0, t);
			if ((info->fMask & MIIM_STATE) && (info->fState & MF_CHECKED))
			{
				a->setCheckable(true);
				a->setChecked(true);
			}
			if ((info->fMask & MIIM_STATE) && (info->fState & MF_GRAYED))
				a->setEnabled(false);
		}
		w->insertAction(before, a);
		ok = TRUE;
	});
	return ok;
}


BOOL AppendMenuW(HMENU menu, UINT flags, UINT_PTR id, LPCWSTR item)
{
	BOOL ok = FALSE;
	nplxCallOnGui([&] {
		auto* w = static_cast<QWidget*>(menu);
		if (!w)
			return;
		QAction* a;
		if (flags & MF_SEPARATOR)
		{
			a = new QAction(w);
			a->setSeparator(true);
		}
		else
		{
			QString t = QString::fromWCharArray(item ? item : L"");
			const qsizetype tab = t.indexOf(QLatin1Char('\t'));
			if (tab >= 0)
				t.truncate(tab);
			a = newMenuAction(w, id, t);
			if (flags & MF_CHECKED)
			{
				a->setCheckable(true);
				a->setChecked(true);
			}
			if (flags & MF_GRAYED)
				a->setEnabled(false);
		}
		w->addAction(a);
		ok = TRUE;
	});
	return ok;
}


BOOL RemoveMenu(HMENU menu, UINT position, UINT flags)
{
	BOOL ok = FALSE;
	nplxCallOnGui([&] {
		if (QAction* a = menuItem(menu, position, flags & MF_BYPOSITION))
		{
			static_cast<QWidget*>(menu)->removeAction(a);
			if (a->parent() == static_cast<QWidget*>(menu))
				a->deleteLater();
			ok = TRUE;
		}
	});
	return ok;
}


BOOL DeleteMenu(HMENU menu, UINT position, UINT flags)
{
	return RemoveMenu(menu, position, flags);
}


BOOL IsMenu(HMENU menu)
{
	return menu ? TRUE : FALSE;
}


HMENU GetMenu(HWND hwnd)
{
	if (isNpp(hwnd))
		return reinterpret_cast<HMENU>(nplx::host().npp(NPPM_GETMENUHANDLE, NPPMAINMENU, 0));
	return nullptr;
}


BOOL DrawMenuBar(HWND)
{
	return TRUE;
}


COLORREF GetSysColor(int index)
{
	QColor c;
	nplxCallOnGui([&] {
		const QPalette p = QApplication::palette();
		switch (index)
		{
			case COLOR_WINDOW: c = p.color(QPalette::Base); break;
			case COLOR_WINDOWTEXT: c = p.color(QPalette::Text); break;
			case COLOR_HIGHLIGHT: c = p.color(QPalette::Highlight); break;
			case COLOR_GRAYTEXT: c = p.color(QPalette::Disabled, QPalette::Text); break;
			default: c = p.color(QPalette::Window); break;
		}
	});
	return RGB(c.red(), c.green(), c.blue());
}


// ===== dynamic libraries =====

HMODULE LoadLibraryW(LPCWSTR name)
{
	return ::dlopen(pathOf(name).c_str(), RTLD_NOW);
}


FARPROC GetProcAddress(HMODULE module, LPCSTR name)
{
	if (!module || module == &g_selfModule)
		return nullptr;
	return reinterpret_cast<FARPROC>(::dlsym(module, name));
}


BOOL FreeLibrary(HMODULE module)
{
	return (module && module != &g_selfModule && ::dlclose(module) == 0) ? TRUE : FALSE;
}


// ===== dialogs, controls and keys =====

namespace
{

std::map<std::pair<HWND, int>, HWND>& dlgItems()
{
	static std::map<std::pair<HWND, int>, HWND> items;
	return items;
}

std::map<std::pair<HWND, int>, LONG_PTR>& windowLongs()
{
	static std::map<std::pair<HWND, int>, LONG_PTR> longs;
	return longs;
}

} // anonymous namespace


HWND GetDlgItem(HWND hDlg, int id)
{
	auto it = dlgItems().find({hDlg, id});
	return it == dlgItems().end() ? nullptr : it->second;
}


void nplxSetDlgItem(HWND hDlg, int id, HWND hwnd)
{
	if (hwnd)
		dlgItems()[{hDlg, id}] = hwnd;
	else
		dlgItems().erase({hDlg, id});
}


SHORT GetKeyState(int vk)
{
	bool down = false;
	nplxCallOnGui([&] {
		const Qt::KeyboardModifiers mods = QGuiApplication::queryKeyboardModifiers();
		switch (vk)
		{
			case VK_CONTROL: down = mods & Qt::ControlModifier; break;
			case VK_SHIFT: down = mods & Qt::ShiftModifier; break;
			case VK_MENU: down = mods & Qt::AltModifier; break;
			case VK_LBUTTON: down = QGuiApplication::mouseButtons() & Qt::LeftButton; break;
			default: break;
		}
	});
	return down ? static_cast<SHORT>(0x8080) : 0;
}


LONG_PTR GetWindowLongPtrW(HWND hwnd, int index)
{
	auto it = windowLongs().find({hwnd, index});
	return it == windowLongs().end() ? 0 : it->second;
}


LONG_PTR SetWindowLongPtrW(HWND hwnd, int index, LONG_PTR value)
{
	LONG_PTR& v = windowLongs()[{hwnd, index}];
	const LONG_PTR prev = v;
	v = value;
	return prev;
}


HFONT CreateFontIndirectW(const LOGFONTW* lf)
{
	if (!lf)
		return nullptr;
	auto* f = static_cast<LOGFONTW*>(memAlloc(sizeof(LOGFONTW), false));
	*f = *lf;
	return f;
}


BOOL DeleteObject(void* object)
{
	if (!memHeader(object))
		return FALSE;
	memFree(object);
	return TRUE;
}


BOOL ChooseFontW(CHOOSEFONTW* cf)
{
	BOOL ok = FALSE;
	nplxCallOnGui([&] {
		QFont initial;
		if (cf->lpLogFont && (cf->Flags & CF_INITTOLOGFONTSTRUCT))
			initial = fontFromLogFont(*cf->lpLogFont);
		QFontDialog::FontDialogOptions options;
		if (cf->Flags & CF_FIXEDPITCHONLY)
			options |= QFontDialog::MonospacedFonts;
		bool accepted = false;
		const QFont f = QFontDialog::getFont(&accepted, initial, nplxDialogParent(), QStringLiteral("Font"), options);
		if (accepted && cf->lpLogFont)
		{
			*cf->lpLogFont = logFontFromFont(f);
			cf->iPointSize = static_cast<INT>(f.pointSizeF() * 10);
			ok = TRUE;
		}
	});
	return ok;
}


// ===== change notifications =====

namespace
{

struct ChangeWatch
{
	int fd = -1;
	int stopPipe[2] = {-1, -1};
	HANDLE event = nullptr;
	std::thread thread;
};

std::mutex g_watchMutex;
std::map<HANDLE, ChangeWatch*> g_watches;

} // anonymous namespace


HANDLE FindFirstChangeNotificationW(LPCWSTR path, BOOL, DWORD filter)
{
	// NPLX: the subtree is not watched (NppExec watches files in their directory only)
	uint32_t mask = 0;
	if (filter & (FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_DIR_NAME))
		mask |= IN_CREATE | IN_DELETE | IN_MOVED_FROM | IN_MOVED_TO;
	if (filter & FILE_NOTIFY_CHANGE_ATTRIBUTES)
		mask |= IN_ATTRIB;
	if (filter & (FILE_NOTIFY_CHANGE_SIZE | FILE_NOTIFY_CHANGE_LAST_WRITE))
		mask |= IN_MODIFY | IN_CLOSE_WRITE | IN_MOVED_TO | IN_CREATE;

	auto* w = new ChangeWatch;
	w->fd = ::inotify_init1(IN_CLOEXEC | IN_NONBLOCK);
	if (w->fd < 0 || ::inotify_add_watch(w->fd, pathOf(path).c_str(), mask) < 0 || ::pipe2(w->stopPipe, O_CLOEXEC) != 0)
	{
		setErrno();
		if (w->fd >= 0)
			::close(w->fd);
		delete w;
		return INVALID_HANDLE_VALUE;
	}
	w->event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
	w->thread = std::thread([w] {
		char buf[4096];
		for (;;)
		{
			pollfd fds[2] = {{w->fd, POLLIN, 0}, {w->stopPipe[0], POLLIN, 0}};
			if (::poll(fds, 2, -1) < 0)
			{
				if (errno == EINTR)
					continue;
				return;
			}
			if (fds[1].revents)
				return;
			if (fds[0].revents & POLLIN)
			{
				while (::read(w->fd, buf, sizeof(buf)) > 0)
				{
				}
				SetEvent(w->event);
			}
		}
	});

	std::lock_guard<std::mutex> lock(g_watchMutex);
	g_watches[w->event] = w;
	return w->event;
}


BOOL FindNextChangeNotification(HANDLE change)
{
	return ResetEvent(change);
}


BOOL FindCloseChangeNotification(HANDLE change)
{
	ChangeWatch* w = nullptr;
	{
		std::lock_guard<std::mutex> lock(g_watchMutex);
		auto it = g_watches.find(change);
		if (it == g_watches.end())
			return FALSE;
		w = it->second;
		g_watches.erase(it);
	}
	const char c = 0;
	ssize_t r = ::write(w->stopPipe[1], &c, 1);
	(void) r;
	if (w->thread.joinable())
		w->thread.join();
	::close(w->fd);
	::close(w->stopPipe[0]);
	::close(w->stopPipe[1]);
	CloseHandle(w->event);
	delete w;
	return TRUE;
}


BOOL GetFileSizeEx(HANDLE file, LARGE_INTEGER* size)
{
	DWORD high = 0;
	const DWORD low = GetFileSize(file, &high);
	if (low == INVALID_FILE_SIZE && GetLastError() != NO_ERROR)
		return FALSE;
	size->QuadPart = (static_cast<LONGLONG>(high) << 32) | low;
	return TRUE;
}


int nplxSwprintf(wchar_t* buf, const wchar_t* fmt, ...)
{
	va_list args;
	va_start(args, fmt);
	const int n = nplxMsFormatW(buf, 1u << 20, fmt, args);
	va_end(args);
	return n;
}


HGDIOBJ GetStockObject(int index)
{
	// fonts only: the system's fixed font, the dialogs' font
	static LOGFONTW fixedFont;
	static LOGFONTW guiFont;
	static std::once_flag once;
	std::call_once(once, [] {
		nplxCallOnGui([] {
			fixedFont = logFontFromFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
			guiFont = logFontFromFont(QApplication::font());
		});
	});
	switch (index)
	{
		case ANSI_FIXED_FONT:
		case SYSTEM_FIXED_FONT:
			return &fixedFont;
		case DEFAULT_GUI_FONT:
			return &guiFont;
		default:
			return nullptr;
	}
}


int GetObjectW(HGDIOBJ object, int size, void* out)
{
	// a font (the only object NppExec asks about)
	if (!object || !out || size < static_cast<int>(sizeof(LOGFONTW)))
		return 0;
	std::memcpy(out, object, sizeof(LOGFONTW));
	return sizeof(LOGFONTW);
}


HBRUSH CreateSolidBrush(COLORREF color)
{
	auto* c = static_cast<COLORREF*>(memAlloc(sizeof(COLORREF), false));
	*c = color;
	return c;
}
