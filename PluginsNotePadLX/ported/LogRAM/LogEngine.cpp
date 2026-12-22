// LogRAM for NotePadLX: the log in memory and the search. MIT license.
// NPLX: written anew for Linux after LogFileDocument.cs, LogQuery.cs and AdvancedSearchQuery.cs. Same results: a
//       search returns the lines that match, a term is looked for in the bytes when that is exact and the candidates
//       are decoded and checked when it is not (GBK, letters with case outside ASCII).
// NPLX: regular expressions are PCRE2 (QRegularExpression) instead of .NET's.

#include "LogEngine.h"

#include <QFile>
#include <QFileInfo>

#include <algorithm>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <iconv.h>
#include <mutex>
#include <sys/stat.h>
#include <thread>
#include <unistd.h>
#ifdef __SSE2__
#include <emmintrin.h>
#endif

namespace logram
{
namespace
{
class Iconv
{
public:
	Iconv(const char* to, const char* from) : _cd(iconv_open(to, from)) {}
	~Iconv()
	{
		if (ok())
			iconv_close(_cd);
	}
	Iconv(const Iconv&) = delete;
	Iconv& operator=(const Iconv&) = delete;
	bool ok() const { return _cd != reinterpret_cast<iconv_t>(-1); }
	iconv_t handle() const { return _cd; }

private:
	iconv_t _cd;
};

QString fromGbk(const char* s, size_t n)
{
	static thread_local Iconv cd("UTF-8", "GBK");
	if (!cd.ok())
		return QString::fromLatin1(s, static_cast<qsizetype>(n));
	iconv(cd.handle(), nullptr, nullptr, nullptr, nullptr);
	std::string out;
	out.reserve(n * 3 / 2 + 8);
	char buffer[4096];
	char* in = const_cast<char*>(s);
	size_t left = n;
	while (left > 0)
	{
		char* o = buffer;
		size_t room = sizeof(buffer);
		const size_t r = iconv(cd.handle(), &in, &left, &o, &room);
		out.append(buffer, static_cast<size_t>(o - buffer));
		if (r == static_cast<size_t>(-1) && errno != E2BIG)
		{
			out += "\xEF\xBF\xBD";
			++in;
			--left;
		}
	}
	return QString::fromUtf8(out.data(), static_cast<qsizetype>(out.size()));
}

bool toGbk(const QString& text, QByteArray& out)
{
	Iconv cd("GBK", "UTF-8");
	QByteArray in = text.toUtf8();
	if (!cd.ok())
		return false;
	out.resize(in.size() * 2 + 4);
	char* i = in.data();
	size_t left = static_cast<size_t>(in.size());
	char* o = out.data();
	size_t room = static_cast<size_t>(out.size());
	if (iconv(cd.handle(), &i, &left, &o, &room) == static_cast<size_t>(-1))
		return false;
	out.truncate(o - out.data());
	return true;
}

inline char low(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c; }
inline char up(char c) { return c >= 'a' && c <= 'z' ? static_cast<char>(c - 32) : c; }

bool equalLow(const char* a, const char* lowered, size_t n)
{
	for (size_t i = 0; i < n; ++i)
		if (low(a[i]) != lowered[i])
			return false;
	return true;
}

// ASCII letters without case, every other byte as it is
const char* findNoCase(const char* h, const char* end, const char* needle, size_t n)
{
	if (static_cast<size_t>(end - h) < n)
		return nullptr;
	const char* last = end - n; // the last place where it can start
	const char f = needle[0], l = needle[n - 1];
#ifdef __SSE2__
	const __m128i f1 = _mm_set1_epi8(f), f2 = _mm_set1_epi8(up(f)), l1 = _mm_set1_epi8(l), l2 = _mm_set1_epi8(up(l));
	while (last - h >= 15)
	{
		const __m128i a = _mm_loadu_si128(reinterpret_cast<const __m128i*>(h));
		const __m128i b = _mm_loadu_si128(reinterpret_cast<const __m128i*>(h + n - 1));
		unsigned mask = static_cast<unsigned>(_mm_movemask_epi8(_mm_and_si128(
			_mm_or_si128(_mm_cmpeq_epi8(a, f1), _mm_cmpeq_epi8(a, f2)), _mm_or_si128(_mm_cmpeq_epi8(b, l1), _mm_cmpeq_epi8(b, l2)))));
		while (mask)
		{
			const char* p = h + __builtin_ctz(mask);
			if (equalLow(p, needle, n))
				return p;
			mask &= mask - 1;
		}
		h += 16;
	}
#endif
	for (; h <= last; ++h)
		if (low(*h) == f && low(h[n - 1]) == l && equalLow(h, needle, n))
			return h;
	return nullptr;
}

bool isStable(char32_t c)
{
	return QChar::toCaseFolded(c) == c && QChar::toUpper(c) == c && QChar::toLower(c) == c;
}

struct Term
{
	QString text;
	QByteArray anchor;  // bytes that every matching line has; empty: every line is a candidate
	bool noCase = false;
	bool exact = false; // the bytes are the whole term, and a hit is a match
	bool never = false;

	Term(const QString& t, bool caseSensitive, Encoding e) : text(t), noCase(!caseSensitive)
	{
		if (t.contains(QLatin1Char('\r')) || t.contains(QLatin1Char('\n')))
		{
			never = true;
			return;
		}
		QString best = t;
		if (noCase)
		{
			QString run;
			best.clear();
			const QList<uint> points = t.toUcs4();
			for (uint c : points)
			{
				if (c < 128 || (c != 0xFFFD && isStable(c)))
				{
					const char32_t cp = c;
					run += QString::fromUcs4(&cp, 1);
					if (run.size() > best.size())
						best = run;
				}
				else
					run.clear();
			}
		}
		if (e == Encoding::Gbk)
		{
			if (!toGbk(best, anchor))
				never = !best.isEmpty(); // a character that a GBK file can't have
		}
		else
		{
			anchor = best.toUtf8();
			exact = best.size() == t.size() && !t.contains(QChar(0xFFFD));
			if (t.contains(QChar(0xFFFD))) // stands for wrong bytes
				anchor.clear();
		}
		if (noCase)
			for (char& c : anchor)
				c = low(c);
	}

	const char* find(const char* from, const char* end) const
	{
		if (from >= end)
			return nullptr;
		if (noCase)
			return findNoCase(from, end, anchor.constData(), static_cast<size_t>(anchor.size()));
		return static_cast<const char*>(memmem(from, static_cast<size_t>(end - from), anchor.constData(), static_cast<size_t>(anchor.size())));
	}
	bool inText(const QString& s) const { return s.contains(text, noCase ? Qt::CaseInsensitive : Qt::CaseSensitive); }
};

QStringList cleaned(const QStringList& l)
{
	QStringList r;
	for (const QString& s : l)
		if (!s.trimmed().isEmpty() && !r.contains(s))
			r += s;
	return r;
}

constexpr quint64 kBlock = 4 * 1024 * 1024;
constexpr quint64 kRead = 16 * 1024 * 1024;

int readFully(int fd, char* to, quint64 n, quint64 offset)
{
	while (n > 0)
	{
		const ssize_t r = pread(fd, to, static_cast<size_t>(std::min<quint64>(n, 1U << 30)), static_cast<off_t>(offset));
		if (r < 0 && errno == EINTR)
			continue;
		if (r <= 0)
			return r == 0 ? -1 : errno;
		to += r;
		offset += static_cast<quint64>(r);
		n -= static_cast<quint64>(r);
	}
	return 0;
}

struct Fd
{
	int fd;
	explicit Fd(const QString& path) : fd(::open(QFile::encodeName(path).constData(), O_RDONLY | O_CLOEXEC | O_NONBLOCK)) {}
	~Fd()
	{
		if (fd >= 0)
			::close(fd);
	}
	Fd(const Fd&) = delete;
	Fd& operator=(const Fd&) = delete;
};

QString systemError(const QString& path, int e) { return QStringLiteral("%1: %2").arg(path, QString::fromLocal8Bit(std::strerror(e))); }
}

// the matching lines of a block of lines
struct Matcher
{
	const LocalLog& log;
	std::vector<Term> any, none, pattern;
	QRegularExpression regex;
	bool useRegex = false;

	Matcher(const LocalLog& l, const Query& q) : log(l)
	{
		for (const QString& s : cleaned(q.includes))
			any.emplace_back(s, q.caseSensitive, l._encoding);
		for (const QString& s : cleaned(q.excludes))
			none.emplace_back(s, q.caseSensitive, l._encoding);
		if (q.pattern.isEmpty())
			return;
		if (q.regex)
		{
			useRegex = true;
			regex = QRegularExpression(q.pattern, q.caseSensitive ? QRegularExpression::NoPatternOption : QRegularExpression::CaseInsensitiveOption);
			if (!regex.isValid())
				throw QStringLiteral("%1 (%2)").arg(regex.errorString()).arg(regex.patternErrorOffset() + 1);
			regex.optimize();
		}
		else
			pattern.emplace_back(q.pattern, q.caseSensitive, l._encoding);
	}

	// the first line in [from, stop) with the term; stop when there is none
	quint64 next(const Term& t, quint64 from, quint64 stop, const std::atomic_bool& cancel) const
	{
		if (t.never)
			return stop;
		const std::vector<quint64>& starts = log._starts;
		const char* end = log._data + (stop < starts.size() ? starts[stop] : log._size);
		while (from < stop)
		{
			quint64 line = from;
			if (!t.anchor.isEmpty())
			{
				const char* p = t.find(log._data + starts[from], end);
				if (!p)
					return stop;
				const quint64 at = static_cast<quint64>(p - log._data);
				if (from + 1 < stop && at >= starts[from + 1])
					line = static_cast<quint64>(std::upper_bound(starts.begin() + static_cast<std::ptrdiff_t>(from) + 1,
										starts.begin() + static_cast<std::ptrdiff_t>(stop), at) - starts.begin()) - 1;
				if (t.exact)
					return line;
			}
			if (t.inText(log.line(line)))
				return line;
			from = line + 1;
			if ((from & 1023) == 0 && cancel.load(std::memory_order_relaxed))
				return stop;
		}
		return stop;
	}

	void run(quint64 first, quint64 stop, const std::atomic_bool& cancel, std::vector<quint64>& out) const
	{
		constexpr quint64 unknown = ~quint64(0);
		std::vector<quint64> hitAny(any.size(), unknown), hitNone(none.size(), unknown);
		quint64 hitPattern = unknown;
		const auto refresh = [&](quint64& hit, const Term& t, quint64 line) {
			if (hit == unknown || hit < line)
				hit = next(t, line, stop, cancel);
			return hit;
		};
		quint64 line = first;
		quint64 steps = 0;
		while (line < stop)
		{
			if ((++steps & 1023) == 0 && cancel.load(std::memory_order_relaxed))
				return;
			quint64 c = line;
			if (useRegex)
			{
				if (!regex.match(log.line(line)).hasMatch())
				{
					++line;
					continue;
				}
			}
			else if (!pattern.empty())
				c = refresh(hitPattern, pattern[0], line);
			if (!any.empty())
			{
				quint64 nearest = stop;
				for (size_t i = 0; i < any.size(); ++i)
					nearest = std::min(nearest, refresh(hitAny[i], any[i], line));
				c = std::max(c, nearest);
			}
			if (c >= stop)
				return;
			bool excluded = false;
			for (size_t i = 0; i < none.size() && !excluded; ++i)
				excluded = refresh(hitNone[i], none[i], c) == c;
			if (!excluded)
				out.push_back(c);
			line = c + 1;
		}
	}
};

QString decodeLine(const char* s, size_t n, Encoding e, bool firstLine)
{
	while (n > 0 && (s[n - 1] == '\n' || s[n - 1] == '\r'))
		--n;
	if (e == Encoding::Gbk)
		return fromGbk(s, n);
	if (firstLine && n >= 3 && std::memcmp(s, "\xEF\xBB\xBF", 3) == 0)
	{
		s += 3;
		n -= 3;
	}
	return QString::fromUtf8(s, static_cast<qsizetype>(n));
}

quint64 availableMemory()
{
	QFile f(QStringLiteral("/proc/meminfo"));
	if (f.open(QIODevice::ReadOnly))
	{
		const QList<QByteArray> lines = f.readAll().split('\n');
		for (const QByteArray& l : lines)
			if (l.startsWith("MemAvailable:"))
				return l.mid(13).simplified().split(' ').first().toULongLong() * 1024;
	}
	return 0;
}

LocalLog::~LocalLog() { std::free(_data); }

void LocalLog::reserve(quint64 bytes)
{
	if (bytes <= _capacity)
		return;
	if (_capacity > 0) // it grows: leave room, a followed log grows again
		bytes += std::min<quint64>(bytes / 8, 64 * 1024 * 1024);
	char* p = static_cast<char*>(std::realloc(_data, static_cast<size_t>(bytes)));
	if (!p)
		throw std::bad_alloc();
	_data = p;
	_capacity = bytes;
}

void LocalLog::index(quint64 from, quint64 to)
{
	if (_starts.empty() && to > 0)
		_starts.push_back(0);
	const char* p = _data + from;
	const char* end = _data + to;
	while (p < end && (p = static_cast<const char*>(std::memchr(p, '\n', static_cast<size_t>(end - p)))))
	{
		++p;
		const quint64 start = static_cast<quint64>(p - _data);
		if (start < _size) // the end of the last line doesn't start a line
			_starts.push_back(start);
	}
}

void LocalLog::open(const std::atomic_bool& cancel, const Progress& progress)
{
	const Fd f(_path);
	struct stat st;
	if (f.fd < 0 || fstat(f.fd, &st) != 0)
		throw systemError(_path, errno);
	if (!S_ISREG(st.st_mode))
		throw QStringLiteral("%1: not a regular file").arg(_path);
	const quint64 size = static_cast<quint64>(st.st_size);
	const quint64 limit = availableMemory() / 10 * 8;
	if (limit > 0 && size > limit)
		throw QStringLiteral("The log file exceeds the current available memory limit (about %1 MB).").arg(limit / 1048576);
	try
	{
		reserve(std::max<quint64>(size, 1));
		_size = size;
		for (quint64 at = 0; at < size; at += kRead)
		{
			if (cancel)
				throw Cancelled {};
			const quint64 n = std::min(kRead, size - at);
			const int e = readFully(f.fd, _data + at, n, at);
			if (e != 0)
				throw e < 0 ? QStringLiteral("The log was truncated while loading; refresh it.") : systemError(_path, e);
			index(at, at + n);
			if (progress)
				progress(at + n, size);
		}
	}
	catch (const std::bad_alloc&)
	{
		throw QStringLiteral("Out of memory while building the log index.");
	}
}

LocalLog::Append LocalLog::readAppended(const std::atomic_bool& cancel) const
{
	Append a;
	a.oldLineCount = _starts.size();
	a.from = _size;
	const Fd f(_path);
	struct stat st;
	if (f.fd < 0 || fstat(f.fd, &st) != 0)
		throw systemError(_path, errno);
	const quint64 size = static_cast<quint64>(st.st_size);
	if (size < _size)
	{
		a.truncated = true;
		return a;
	}
	const quint64 limit = availableMemory() / 10 * 4; // the bytes are there twice for a moment
	if (limit > 0 && size - _size > limit)
		throw QStringLiteral("The log file exceeds the available memory limit.");
	try
	{
		a.bytes.resize(static_cast<size_t>(size - _size));
	}
	catch (const std::bad_alloc&)
	{
		throw QStringLiteral("The log file exceeds the available memory limit.");
	}
	for (quint64 at = 0; at < a.bytes.size(); at += kRead)
	{
		if (cancel)
			throw Cancelled {};
		const int e = readFully(f.fd, a.bytes.data() + at, std::min<quint64>(kRead, a.bytes.size() - at), _size + at);
		if (e != 0)
			throw e < 0 ? QStringLiteral("The log was truncated while loading; refresh it.") : systemError(_path, e);
	}
	return a;
}

void LocalLog::commit(const Append& a)
{
	if (a.truncated || a.bytes.empty() || a.from != _size)
		return;
	const quint64 old = _size;
	reserve(old + a.bytes.size());
	std::memcpy(_data + old, a.bytes.data(), a.bytes.size());
	_size = old + a.bytes.size();
	if (old > 0 && _data[old - 1] == '\n')
		_starts.push_back(old);
	index(old, _size);
}

QString LocalLog::line(quint64 i, size_t maxBytes) const
{
	if (i >= _starts.size())
		return {};
	const quint64 start = _starts[i];
	const quint64 end = i + 1 < _starts.size() ? _starts[i + 1] : _size;
	size_t n = static_cast<size_t>(end - start);
	if (maxBytes > 0 && n > maxBytes)
		n = maxBytes;
	return decodeLine(_data + start, n, _encoding, i == 0);
}

void LocalLog::search(const Query& q, quint64 firstLine, const std::atomic_bool& cancel, const Batch& onBatch, const Progress& progress) const
{
	const Matcher matcher(*this, q);
	const quint64 lines = _starts.size();
	if (firstLine >= lines)
		return;
	struct Block
	{
		quint64 first, stop;
		std::vector<quint64> hits;
		bool done = false;
	};
	std::vector<Block> blocks;
	for (quint64 a = firstLine; a < lines;)
	{
		quint64 b = static_cast<quint64>(std::upper_bound(_starts.begin() + static_cast<std::ptrdiff_t>(a) + 1, _starts.end(), _starts[a] + kBlock) - _starts.begin());
		b = std::max(b > a + 1 && b < lines ? b - 1 : b, a + 1);
		blocks.push_back({ a, b, {}, false });
		a = b;
	}
	std::atomic<size_t> nextBlock { 0 };
	std::mutex lock;
	size_t emitted = 0;
	const auto work = [&] {
		for (;;)
		{
			const size_t i = nextBlock++;
			if (i >= blocks.size() || cancel)
				return;
			std::vector<quint64> hits;
			matcher.run(blocks[i].first, blocks[i].stop, cancel, hits);
			if (cancel)
				return;
			const std::lock_guard<std::mutex> hold(lock);
			blocks[i].hits = std::move(hits);
			blocks[i].done = true;
			std::vector<quint64> batch;
			const size_t before = emitted;
			while (emitted < blocks.size() && blocks[emitted].done)
			{
				std::vector<quint64>& h = blocks[emitted].hits;
				if (batch.empty())
					batch = std::move(h);
				else
					batch.insert(batch.end(), h.begin(), h.end());
				h = {};
				++emitted;
			}
			if (!batch.empty())
				onBatch(std::move(batch));
			if (progress && emitted != before)
			{
				const quint64 stop = blocks[emitted - 1].stop;
				progress(stop < lines ? _starts[stop] : _size, _size);
			}
		}
	};
	// one core stays free for the rest of the machine
	const size_t threads = std::min<size_t>(blocks.size(), std::clamp<size_t>(std::thread::hardware_concurrency(), 2, 9) - 1);
	std::vector<std::thread> pool;
	for (size_t i = 1; i < threads; ++i)
		pool.emplace_back(work);
	work();
	for (std::thread& t : pool)
		t.join();
	if (cancel)
		throw Cancelled {};
}

std::vector<int> LocalLog::findIn(const std::vector<quint64>& lines, const QString& text, bool caseSensitive) const
{
	std::vector<int> r;
	Query q;
	q.pattern = text;
	q.caseSensitive = caseSensitive;
	const Matcher m(*this, q);
	const std::atomic_bool go { false };
	if (m.pattern.empty())
		return r;
	for (size_t i = 0; i < lines.size(); ++i)
		if (lines[i] < _starts.size() && m.next(m.pattern[0], lines[i], lines[i] + 1, go) == lines[i])
			r.push_back(static_cast<int>(i));
	return r;
}

// ---- the search box ----

namespace
{
QStringList splitUnescaped(const QString& text, QChar delimiter)
{
	QStringList r;
	qsizetype start = 0;
	for (qsizetype i = 0; i < text.size(); ++i)
	{
		if (text[i] == QLatin1Char('\\') && i + 1 < text.size())
			++i;
		else if (text[i] == delimiter)
		{
			r += text.mid(start, i - start);
			start = i + 1;
		}
	}
	r += text.mid(start);
	return r;
}

const QString kEscaped = QStringLiteral("\\,;()");

QString unescaped(const QString& t)
{
	QString r;
	for (qsizetype i = 0; i < t.size(); ++i)
	{
		if (t[i] == QLatin1Char('\\') && i + 1 < t.size() && kEscaped.contains(t[i + 1]))
			++i;
		r += t[i];
	}
	return r;
}

bool parseSegment(const QString& s, bool& exclude, QString& inside)
{
	static const QRegularExpression re(QStringLiteral("^(not\\s*)?in\\s*\\((.*)\\)$"),
		QRegularExpression::CaseInsensitiveOption | QRegularExpression::DotMatchesEverythingOption);
	const QRegularExpressionMatch m = re.match(s);
	exclude = m.capturedLength(1) > 0;
	inside = m.captured(2);
	return m.hasMatch();
}
}

bool parseAdvanced(const QString& text, QStringList& includes, QStringList& excludes)
{
	includes.clear();
	excludes.clear();
	const QStringList segments = splitUnescaped(text, QLatin1Char(';'));
	for (const QString& segment : segments)
	{
		const QString s = segment.trimmed();
		if (s.isEmpty())
			continue;
		bool exclude = false;
		QString inside;
		if (!parseSegment(s, exclude, inside))
			return false;
		const QStringList parts = splitUnescaped(inside, QLatin1Char(','));
		for (const QString& part : parts)
		{
			const QString term = unescaped(part.trimmed());
			if (!term.isEmpty())
				(exclude ? excludes : includes) += term;
		}
	}
	return !includes.isEmpty() || !excludes.isEmpty();
}

QString formatAdvanced(const QStringList& includes, const QStringList& excludes)
{
	const auto terms = [](const QStringList& l) {
		QStringList r;
		for (const QString& t : l)
		{
			QString e;
			for (QChar c : t)
			{
				if (kEscaped.contains(c))
					e += QLatin1Char('\\');
				e += c;
			}
			r += e;
		}
		return r.join(QLatin1Char(','));
	};
	QStringList parts;
	if (!includes.isEmpty())
		parts += QStringLiteral("in(%1)").arg(terms(includes));
	if (!excludes.isEmpty())
		parts += QStringLiteral("notin(%1)").arg(terms(excludes));
	return parts.join(QLatin1Char(';'));
}

Query makeQuery(const QString& text, bool regex, bool caseSensitive)
{
	Query q;
	q.regex = regex;
	q.caseSensitive = caseSensitive;
	if (regex || !parseAdvanced(text, q.includes, q.excludes))
	{
		q.includes.clear();
		q.excludes.clear();
		q.pattern = text;
	}
	return q;
}
}
