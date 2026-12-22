// GPL v2 or later; see Regex.h. Upstream's Replacer: the same engine (boost.regex) and the same options.
#include "Regex.h"

#include "UnicodeRegexTraits.h"

#include <cstdlib>
#include <cstring>
#include <memory>
#include <optional>
#include <string>

namespace pyscr::regex
{
namespace
{
constexpr char32_t kErrorByte = 0xDC00; // + a byte that is not part of a character, as Python's surrogateescape

// the characters of a text: UTF-8, or one byte each
class Iterator
{
public:
	using iterator_category = std::bidirectional_iterator_tag;
	using value_type = char32_t;
	using difference_type = ptrdiff_t;
	using pointer = const char32_t*;
	using reference = char32_t;

	Iterator() = default;
	Iterator(const char* begin, const char* end, const char* at, bool utf8) : _begin(begin), _end(end), _at(at), _utf8(utf8) {}

	bool operator==(const Iterator& o) const { return _at == o._at; }
	bool operator!=(const Iterator& o) const { return _at != o._at; }
	Iterator& operator++()
	{
		_at += length(_at);
		return *this;
	}
	Iterator operator++(int)
	{
		Iterator old = *this;
		++*this;
		return old;
	}
	Iterator& operator--()
	{
		if (_utf8 && trail(_at[-1]))
			for (int n = 2; n <= 4 && _at - n >= _begin; ++n)
				if (!trail(_at[-n]))
				{
					if (length(_at - n) == n)
					{
						_at -= n;
						return *this;
					}
					break;
				}
		--_at;
		return *this;
	}
	Iterator operator--(int)
	{
		Iterator old = *this;
		--*this;
		return old;
	}
	char32_t operator*() const
	{
		const auto b = [this](int i) { return static_cast<char32_t>(static_cast<unsigned char>(_at[i])); };
		const char32_t c = b(0);
		if (!_utf8 || c < 0x80)
			return c;
		switch (length(_at))
		{
			case 2: return (c & 0x1f) << 6 | (b(1) & 0x3f);
			case 3: return (c & 0x0f) << 12 | (b(1) & 0x3f) << 6 | (b(2) & 0x3f);
			case 4: return (c & 0x07) << 18 | (b(1) & 0x3f) << 12 | (b(2) & 0x3f) << 6 | (b(3) & 0x3f);
			default: return kErrorByte + c;
		}
	}
	const char* at() const { return _at; }

private:
	static bool trail(char c) { return (static_cast<unsigned char>(c) & 0xc0) == 0x80; }
	int length(const char* p) const
	{
		const auto c = static_cast<unsigned char>(*p);
		if (!_utf8 || c < 0xc2 || c > 0xf4)
			return 1;
		const int n = c < 0xe0 ? 2 : c < 0xf0 ? 3 : 4;
		if (_end - p < n)
			return 1;
		for (int i = 1; i < n; ++i)
			if (!trail(p[i]))
				return 1;
		const auto d = static_cast<unsigned char>(p[1]);
		if ((c == 0xe0 && d < 0xa0) || (c == 0xed && d > 0x9f) || (c == 0xf0 && d < 0x90) || (c == 0xf4 && d > 0x8f))
			return 1;
		return n;
	}

	const char* _begin = nullptr;
	const char* _end = nullptr;
	const char* _at = nullptr;
	bool _utf8 = true;
};

std::u32string decode(const char* s, size_t n, bool utf8)
{
	std::u32string r;
	for (Iterator i(s, s + n, s, utf8), end(s, s + n, s + n, utf8); i != end; ++i)
		r += *i;
	return r;
}

void encode(std::string& out, char32_t c, bool utf8)
{
	if (c < 0x80)
		out += static_cast<char>(c);
	else if (c > kErrorByte && c < kErrorByte + 0x100)
		out += static_cast<char>(c - kErrorByte);
	else if (!utf8)
		out += c < 0x100 ? static_cast<char>(c) : '?';
	else if (c < 0x800)
		(out += static_cast<char>(0xc0 | c >> 6)) += static_cast<char>(0x80 | (c & 0x3f));
	else if (c < 0x10000)
		((out += static_cast<char>(0xe0 | c >> 12)) += static_cast<char>(0x80 | (c >> 6 & 0x3f))) += static_cast<char>(0x80 | (c & 0x3f));
	else
		(((out += static_cast<char>(0xf0 | c >> 18)) += static_cast<char>(0x80 | (c >> 12 & 0x3f))) += static_cast<char>(0x80 | (c >> 6 & 0x3f)))
			+= static_cast<char>(0x80 | (c & 0x3f));
}

using Regex = boost::basic_regex<char32_t, utf32_regex_traits>;
using Matches = boost::regex_iterator<Iterator, char32_t, utf32_regex_traits>;

struct Engine
{
	Regex regex;
	Matches it;
	const char* text = nullptr;
	bool utf8 = true;
	bool started = false;
	Iterator first;
	Iterator last;
	boost::regex_constants::match_flag_type flags {};
};
}

void* open(const char* pattern, size_t patternLength, const char* text, size_t length, ptrdiff_t start, int flags, char* error, size_t errorSize)
{
	namespace rc = boost::regex_constants;
	try
	{
		auto e = std::make_unique<Engine>();
		e->utf8 = flags & Utf8;
		rc::syntax_option_type syntax = flags & Literal ? rc::literal : rc::normal;
		if (flags & IgnoreCase)
			syntax |= rc::icase;
		e->regex.assign(decode(pattern, patternLength, e->utf8), syntax);
		e->text = text;
		e->first = Iterator(text, text + length, text + start, e->utf8);
		e->last = Iterator(text, text + length, text + length, e->utf8);
		e->flags = rc::match_default;
		if (!(flags & DotAll))
			e->flags |= rc::match_not_dot_newline;
		if (flags & WholeDoc)
			e->flags |= rc::match_single_line;
		return e.release();
	}
	catch (const std::exception& x)
	{
		std::strncpy(error, x.what(), errorSize - 1);
		error[errorSize - 1] = '\0';
		return nullptr;
	}
}

int next(void* engine, ptrdiff_t* spans, int maxGroups)
{
	auto* e = static_cast<Engine*>(engine);
	try
	{
		if (e->started)
			++e->it;
		else
			e->it = Matches(e->first, e->last, e->regex, e->flags);
		e->started = true;
		if (e->it == Matches())
			return 0;
		const auto& m = *e->it;
		const int n = std::min(static_cast<int>(m.size()), maxGroups);
		for (int i = 0; i < n; ++i)
		{
			spans[2 * i] = m[i].matched ? m[i].first.at() - e->text : -1;
			spans[2 * i + 1] = m[i].matched ? m[i].second.at() - e->text : -1;
		}
		return n;
	}
	catch (const std::exception&)
	{
		return -1;
	}
}

char* expand(void* engine, const char* format, size_t formatLength, size_t* size)
{
	auto* e = static_cast<Engine*>(engine);
	std::string out;
	try
	{
		for (char32_t c : e->it->format(decode(format, formatLength, e->utf8), boost::regex_constants::format_all))
			encode(out, c, e->utf8);
	}
	catch (const std::exception&) {}
	auto* r = static_cast<char*>(std::malloc(out.size() + 1));
	std::memcpy(r, out.c_str(), out.size() + 1);
	*size = out.size();
	return r;
}

int group(void* engine, const char* name)
{
	auto* e = static_cast<Engine*>(engine);
	const std::u32string n = decode(name, std::strlen(name), true);
	for (size_t i = 0; i <= e->regex.mark_count(); ++i)
		if (e->it->named_subexpression_index(n.data(), n.data() + n.size()) == static_cast<int>(i))
			return static_cast<int>(i);
	return -1;
}

void close(void* engine) { delete static_cast<Engine*>(engine); }
}
