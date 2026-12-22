// JSON that is written back as it was read. GPL v3, see CalcStudioEPM.cpp.

#include "Json.h"

namespace calc
{

Json Json::array(const QStringList& strings)
{
	Json j;
	j.kind = Array;
	for (const QString& s : strings)
		j.items.emplace_back(s);
	return j;
}

Json Json::object()
{
	Json j;
	j.kind = Object;
	return j;
}

Json Json::number(const QString& n, bool whole)
{
	Json j;
	j.kind = whole ? Int : Float;
	j.text = n;
	return j;
}

Json Json::boolean(bool b)
{
	Json j;
	j.kind = Bool;
	j.text = b ? QStringLiteral("true") : QStringLiteral("false");
	return j;
}

const Json* Json::find(const QString& key) const
{
	const qsizetype i = kind == Object ? keys.indexOf(key) : -1;
	return i < 0 ? nullptr : &items[size_t(i)];
}

Json& Json::operator[](const QString& key)
{
	if (Json* j = find(key))
		return *j;
	kind = Object;
	keys.append(key);
	items.emplace_back();
	return items.back();
}

QString Json::str(const char* key) const
{
	const Json* j = find(QString::fromUtf8(key));
	return !j || j->kind == Null || j->kind == Array || j->kind == Object ? QString() : QStringLiteral("") + j->text;
}

QStringList Json::strings(const char* key) const
{
	QStringList out;
	if (const Json* j = find(QString::fromUtf8(key)); j && j->kind == Array)
		for (const Json& i : j->items)
			out.append(i.text);
	return out;
}

std::vector<Json> Json::objects(const char* key) const
{
	std::vector<Json> out;
	if (const Json* j = find(QString::fromUtf8(key)); j && j->kind == Array)
		for (const Json& i : j->items)
			if (i.kind == Object)
				out.push_back(i);
	return out;
}

bool Json::operator==(const Json& o) const
{
	if (kind != o.kind)
		return false;
	if (kind == Float)
		return text.toDouble() == o.text.toDouble();
	if (kind != Object)
		return text == o.text && items == o.items;
	if (keys.size() != o.keys.size())
		return false;
	for (qsizetype i = 0; i < keys.size(); ++i)
		if (const Json* other = o.find(keys[i]); !other || !(items[size_t(i)] == *other))
			return false;
	return true;
}

static void quoted(QString& out, const QString& s)
{
	out += QLatin1Char('"');
	for (const QChar c : s)
	{
		switch (c.unicode())
		{
		case '"': out += QLatin1String("\\\""); break;
		case '\\': out += QLatin1String("\\\\"); break;
		case '\b': out += QLatin1String("\\b"); break;
		case '\f': out += QLatin1String("\\f"); break;
		case '\n': out += QLatin1String("\\n"); break;
		case '\r': out += QLatin1String("\\r"); break;
		case '\t': out += QLatin1String("\\t"); break;
		default:
			if (c.unicode() < 0x20 || c.unicode() == 0x85 || c.unicode() == 0x2028 || c.unicode() == 0x2029)
				out += QStringLiteral("\\u%1").arg(int(c.unicode()), 4, 16, QLatin1Char('0'));
			else
				out += c;
		}
	}
	out += QLatin1Char('"');
}

static void writeTo(QString& out, const Json& j)
{
	switch (j.kind)
	{
	case Json::Null: out += QLatin1String("null"); break;
	case Json::Bool:
	case Json::Int:
	case Json::Float: out += j.text; break;
	case Json::String: quoted(out, j.text); break;
	case Json::Array:
	case Json::Object:
		out += QLatin1Char(j.kind == Json::Array ? '[' : '{');
		for (size_t i = 0; i < j.items.size(); ++i)
		{
			if (i)
				out += QLatin1Char(',');
			if (j.kind == Json::Object)
			{
				quoted(out, j.keys[qsizetype(i)]);
				out += QLatin1Char(':');
			}
			writeTo(out, j.items[i]);
		}
		out += QLatin1Char(j.kind == Json::Array ? ']' : '}');
		break;
	}
}

QString Json::write() const
{
	QString out;
	writeTo(out, *this);
	return out;
}

namespace
{

struct Parser
{
	const QString& s;
	qsizetype i = 0;
	int depth = 0;

	[[noreturn]] void fail(const char* what) const { throw EpmException(QStringLiteral("Invalid JSON at position %1: %2").arg(i).arg(QLatin1String(what))); }
	void space() { while (i < s.size() && s[i].isSpace()) ++i; }
	QChar at() const { return i < s.size() ? s[i] : QChar(); }
	void expect(char c)
	{
		space();
		if (at() != QLatin1Char(c))
			fail("unexpected character");
		++i;
	}
	QString string()
	{
		expect('"');
		QString out = QStringLiteral("");
		for (;; ++i)
		{
			if (i >= s.size())
				fail("a string isn't closed");
			const QChar c = s[i];
			if (c == QLatin1Char('"'))
				break;
			if (c != QLatin1Char('\\'))
			{
				out += c;
				continue;
			}
			++i;
			switch (at().unicode())
			{
			case 'b': out += QLatin1Char('\b'); break;
			case 'f': out += QLatin1Char('\f'); break;
			case 'n': out += QLatin1Char('\n'); break;
			case 'r': out += QLatin1Char('\r'); break;
			case 't': out += QLatin1Char('\t'); break;
			case 'u':
			{
				bool ok = false;
				const ushort u = s.mid(i + 1, 4).toUShort(&ok, 16);
				if (!ok || i + 4 >= s.size())
					fail("a wrong \\u");
				out += QChar(u);
				i += 4;
				break;
			}
			default: out += at();
			}
		}
		++i;
		return out;
	}
	Json value()
	{
		if (++depth > 200)
			fail("nested too deeply");
		space();
		Json j;
		const char c = at().toLatin1();
		if (c == '"')
		{
			j.kind = Json::String;
			j.text = string();
		}
		else if (c == '{' || c == '[')
		{
			const bool object = c == '{';
			j.kind = object ? Json::Object : Json::Array;
			++i;
			space();
			if (at() == QLatin1Char(object ? '}' : ']'))
				++i;
			else
				for (;;)
				{
					if (object)
					{
						const QString key = string();
						expect(':');
						Json v = value();
						j[key] = std::move(v);
					}
					else
						j.items.push_back(value());
					space();
					if (at() == QLatin1Char(','))
					{
						++i;
						continue;
					}
					expect(object ? '}' : ']');
					break;
				}
		}
		else
		{
			const qsizetype from = i;
			while (i < s.size() && (s[i].isLetterOrNumber() || s[i] == QLatin1Char('-') || s[i] == QLatin1Char('+') || s[i] == QLatin1Char('.')))
				++i;
			const QString t = s.mid(from, i - from);
			bool number = false;
			t.toDouble(&number);
			if (t == QLatin1String("true") || t == QLatin1String("false"))
				j = Json::boolean(t == QLatin1String("true"));
			else if (number)
				j = Json::number(t, !t.contains(QLatin1Char('.')) && !t.contains(QLatin1Char('e'), Qt::CaseInsensitive));
			else if (t != QLatin1String("null"))
				fail("unexpected text");
		}
		--depth;
		return j;
	}
};

} // namespace

Json Json::parse(const QString& s)
{
	Parser p { s };
	Json j = p.value();
	p.space();
	if (p.i != s.size())
		p.fail("more text after the end");
	return j;
}

} // namespace calc
