// JSON Tools for NotePadLX: the JSON model, parser and formatters.
// Copyright (c) 2022 Mark Johnston Olson. Apache License 2.0, see LICENSE.
//
// A line-by-line port of JsonToolsNppPlugin/JSONTools/JNode.cs, JsonParser.cs, IniFileParser.cs and YamlDumper.cs.

#include "JtCore.h"

#include <QCollator>
#include <QRegularExpression>

#include <algorithm>
#include <climits>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>

namespace jt
{
namespace
{
QString g_nl = QStringLiteral("\r\n");

const QCollator& keyCollator()
{
	static const QCollator collator = [] {
		QCollator c;
		c.setCaseSensitivity(Qt::CaseInsensitive);
		return c;
	}();
	return collator;
}

bool isJson5Whitespace(QChar c)
{
	switch (c.unicode())
	{
	case 0x2028: case 0x2029: case 0xfeff: case 0xa0: case 0x1680: case 0x2000: case 0x2001: case 0x2002: case 0x2003: case 0x2004:
	case 0x2005: case 0x2006: case 0x2007: case 0x2008: case 0x2009: case 0x200A: case 0x202F: case 0x205F: case 0x3000:
		return true;
	default:
		return false;
	}
}

QChar charAt(const QString& s, int pos)
{
	return pos < 0 || pos >= s.size() ? QChar(0) : s.at(pos);
}

// .NET Framework double.ToString("R"): 15 significant digits when they round-trip, else 17
QString dotNetR(double d)
{
	if (d == 0)
		return QStringLiteral("0");
	char buf[64];
	int precision = 15;
	std::snprintf(buf, sizeof buf, "%.14e", d);
	if (std::strtod(buf, nullptr) != d)
	{
		precision = 17;
		std::snprintf(buf, sizeof buf, "%.16e", d);
	}
	const QString s = QString::fromLatin1(buf);
	const bool negative = s.startsWith(QLatin1Char('-'));
	const int e = static_cast<int>(s.indexOf(QLatin1Char('e')));
	QString digits = s.mid(negative ? 1 : 0, e - (negative ? 1 : 0)).remove(QLatin1Char('.'));
	const int exponent = s.mid(e + 1).toInt();
	while (digits.size() > 1 && digits.endsWith(QLatin1Char('0')))
		digits.chop(1);
	QString out = negative ? QStringLiteral("-") : QString();
	if (exponent >= precision || exponent <= -5)
	{
		out += digits.left(1);
		if (digits.size() > 1)
			out += QLatin1Char('.') + digits.mid(1);
		out += QString(QLatin1Char('E')) + QLatin1Char(exponent < 0 ? '-' : '+') + QStringLiteral("%1").arg(std::abs(exponent), 2, 10, QLatin1Char('0'));
	}
	else if (exponent < 0)
		out += QStringLiteral("0.") + QString(-exponent - 1, QLatin1Char('0')) + digits;
	else if (digits.size() <= exponent + 1)
		out += digits + QString(exponent + 1 - digits.size(), QLatin1Char('0'));
	else
		out += digits.left(exponent + 1) + QLatin1Char('.') + digits.mid(exponent + 1);
	return out;
}

void charToSb(QString& sb, QChar c)
{
	switch (c.unicode())
	{
	case '\\': sb += QLatin1String("\\\\"); break;
	case '"': sb += QLatin1String("\\\""); break;
	case 0x08: sb += QLatin1String("\\b"); break;
	case 0x09: sb += QLatin1String("\\t"); break;
	case 0x0A: sb += QLatin1String("\\n"); break;
	case 0x0B: sb += QLatin1String("\\v"); break;
	case 0x0C: sb += QLatin1String("\\f"); break;
	case 0x0D: sb += QLatin1String("\\r"); break;
	default:
		if (c.unicode() < 0x20)
			sb += QStringLiteral("\\u") + QStringLiteral("%1").arg(static_cast<int>(c.unicode()), 4, 16, QLatin1Char('0')).toUpper();
		else
			sb += c;
	}
}

const QRegularExpression& dotCompatibleRegex()
{
	static const QRegularExpression re(QStringLiteral("^[_a-zA-Z][_a-zA-Z\\d]*$"), QRegularExpression::UseUnicodePropertiesOption);
	return re;
}

QString scalarToString(const JNode& n)
{
	switch (n.type)
	{
	case Dtype::STR:
		return strToString(n.strValue, true);
	case Dtype::FLOAT:
		if (std::isinf(n.floatValue))
			return n.floatValue < 0 ? QStringLiteral("-Infinity") : QStringLiteral("Infinity");
		if (std::isnan(n.floatValue))
			return QStringLiteral("NaN");
		return doubleToString(n.floatValue);
	case Dtype::INT:
		return QString::number(n.intValue);
	case Dtype::NULL_:
		return QStringLiteral("null");
	case Dtype::BOOL:
		return n.boolValue ? QStringLiteral("true") : QStringLiteral("false");
	default:
		return QStringLiteral("JSON_Tools.JSON_Tools.JNode");
	}
}

// Comment.ToStringHelper and Comment.AppendAllCommentsBeforePosition
int commentToSb(QString& sb, const Comment& c, const QString& singleLineStart)
{
	sb += c.isMultiline ? QStringLiteral("/*") : singleLineStart;
	sb += c.content;
	if (c.isMultiline)
		sb += QLatin1String("*/");
	sb += g_nl;
	return extraUtf8BytesBetween(c.content, 0, static_cast<int>(c.content.size()));
}

std::pair<int, int> appendAllCommentsBeforePosition(QString& sb, const std::vector<Comment>& comments, int commentIdx, int extra, int position,
	const QString& dent, DocumentType type = DocumentType::JSON)
{
	const QString start = type == DocumentType::INI ? QStringLiteral(";") : QStringLiteral("//");
	for (; commentIdx < static_cast<int>(comments.size()); commentIdx++)
	{
		const Comment& c = comments[static_cast<size_t>(commentIdx)];
		if (c.position > position)
			break;
		sb += dent;
		extra += commentToSb(sb, c, start);
	}
	return {commentIdx, extra};
}

void sortComments(std::vector<Comment>& comments)
{
	std::stable_sort(comments.begin(), comments.end(), [](const Comment& a, const Comment& b) { return a.position < b.position; });
}

int appendKeyAndGetUtf8Extra(QString& sb, const QString& dent, const QString& k, const QString& closeQuoteAndColon)
{
	const QString escaped = strToString(k, false);
	sb += dent;
	sb += QLatin1Char('"');
	sb += escaped;
	sb += closeQuoteAndColon;
	return extraUtf8BytesBetween(escaped, 0, static_cast<int>(escaped.size()));
}
} // namespace

void setNewLine(const QString& nl)
{
	g_nl = nl;
}

const QString& newLine()
{
	return g_nl;
}

// ---------------------------------------------------------------------------------------------------------------
// helpers

int extraUtf8Bytes(QChar c)
{
	const ushort u = c.unicode();
	return u < 128 ? 0 : u > 2047 ? (u >= 0xd800 && u <= 0xdfff ? 1 : 2) : 1;
}

int extraUtf8BytesBetween(const QString& s, int start, int end)
{
	int count = 0;
	for (int i = start; i < end; i++)
		count += extraUtf8Bytes(s.at(i));
	return count;
}

int endOfPreviousLine(const QString& inp, int ii, int start)
{
	const int len = static_cast<int>(inp.size());
	const int pos = ii >= len ? len - 1 : ii - 1;
	if (pos <= start)
	{
		if (start == len - 1)
			return len;
		return start;
	}
	const QChar c = inp.at(pos);
	if (c != QLatin1Char('\n'))
		return pos + 1;
	if (pos >= 1 && inp.at(pos - 1) == QLatin1Char('\r'))
		return pos - 1;
	return pos;
}

QString strToString(const QString& s, bool quoted)
{
	QString sb;
	sb.reserve(s.size() + 2);
	if (quoted)
		sb += QLatin1Char('"');
	for (const QChar c : s)
		charToSb(sb, c);
	if (quoted)
		sb += QLatin1Char('"');
	return sb;
}

QString doubleToString(double d)
{
	const QString s = dotNetR(d);
	const bool isValidLong = d == std::round(d) && !(d > static_cast<double>(std::numeric_limits<qint64>::max()) || d < static_cast<double>(std::numeric_limits<qint64>::min()));
	if (isValidLong && !s.contains(QLatin1Char('E')))
		return s + QStringLiteral(".0");
	return s;
}

int compareStrings(const QString& a, const QString& b)
{
	if (a == b)
		return 0;
	if (const int c = keyCollator().compare(a, b))
		return c;
	return a.compare(b) < 0 ? 1 : -1; // equal but for the case: .NET puts the lower case first
}

std::optional<double> parseDotNetDouble(const QString& input, bool* overflow)
{
	if (overflow)
		*overflow = false;
	const QString s = input.trimmed();
	if (s == QLatin1String("Infinity"))
		return std::numeric_limits<double>::infinity();
	if (s == QLatin1String("-Infinity"))
		return -std::numeric_limits<double>::infinity();
	if (s == QLatin1String("NaN"))
		return std::numeric_limits<double>::quiet_NaN();
	static const QRegularExpression re(QStringLiteral("^([+-]?)((?:\\d[\\d,]*)?)(?:\\.(\\d*))?(?:[eE]([+-]?\\d+))?$"));
	const QRegularExpressionMatch m = re.match(s);
	if (!m.hasMatch() || (m.captured(2).isEmpty() && m.captured(3).isEmpty()))
		return std::nullopt;
	QString normalized = m.captured(1) + QString(m.captured(2)).remove(QLatin1Char(','));
	if (normalized.isEmpty() || normalized == QLatin1String("-") || normalized == QLatin1String("+"))
		normalized += QLatin1Char('0');
	if (!m.captured(3).isEmpty())
		normalized += QLatin1Char('.') + m.captured(3);
	if (m.capturedLength(4) > 0)
		normalized += QLatin1Char('e') + m.captured(4);
	const QByteArray latin = normalized.toLatin1();
	const double d = std::strtod(latin.constData(), nullptr);
	if (std::isinf(d))
	{
		if (overflow)
			*overflow = true;
		return std::nullopt;
	}
	return d;
}

QString formatIndex(int idx, QChar separator)
{
	return separator == DEFAULT_PATH_SEPARATOR ? QStringLiteral("[%1]").arg(idx) : QString(separator) + QString::number(idx);
}

void throwIfPathSeparatorInvalid(QChar sep)
{
	if (sep == QLatin1Char('"') || (sep >= QLatin1Char('0') && sep <= QLatin1Char('9')))
		throw std::invalid_argument("separator CANNOT be any of the characters in the following JSON string: \"\\\"0123456789\"");
}

QString formatKey(const QString& key, KeyStyle style, QChar separator)
{
	if (separator != DEFAULT_PATH_SEPARATOR)
	{
		throwIfPathSeparatorInvalid(separator);
		return !key.contains(separator) && dotCompatibleRegex().match(key).hasMatch() ? QString(separator) + key
																					 : QString(separator) + strToString(key, true);
	}
	const bool dotCompatible = dotCompatibleRegex().match(key).hasMatch();
	QString escaped = strToString(key, false);
	switch (style)
	{
	case KeyStyle::RemesPath:
		if (dotCompatible)
			return QLatin1Char('.') + key;
		return QStringLiteral("[`") + escaped.replace(QLatin1String("\\\""), QLatin1String("\"")).replace(QLatin1String("`"), QLatin1String("\\`"))
			+ QStringLiteral("`]");
	case KeyStyle::JavaScript:
		if (dotCompatible)
			return QLatin1Char('.') + key;
		if (key.contains(QLatin1Char('\'')))
			return QStringLiteral("[\"") + escaped + QStringLiteral("\"]");
		return QStringLiteral("['") + escaped.replace(QLatin1String("\\\""), QLatin1String("\"")) + QStringLiteral("']");
	case KeyStyle::Python:
		if (escaped.contains(QLatin1Char('\'')))
			return QStringLiteral("[\"") + escaped + QStringLiteral("\"]");
		return QStringLiteral("['") + escaped.replace(QLatin1String("\\\""), QLatin1String("\"")) + QStringLiteral("']");
	}
	return QString();
}

// ---------------------------------------------------------------------------------------------------------------
// JNode

JNodePtr JNode::null(int position)
{
	auto n = std::make_shared<JNode>();
	n->position = position;
	return n;
}

JNodePtr JNode::boolean(bool v, int position)
{
	auto n = std::make_shared<JNode>();
	n->type = Dtype::BOOL;
	n->boolValue = v;
	n->position = position;
	return n;
}

JNodePtr JNode::integer(qint64 v, int position)
{
	auto n = std::make_shared<JNode>();
	n->type = Dtype::INT;
	n->intValue = v;
	n->position = position;
	return n;
}

JNodePtr JNode::number(double v, int position)
{
	auto n = std::make_shared<JNode>();
	n->type = Dtype::FLOAT;
	n->floatValue = v;
	n->position = position;
	return n;
}

JNodePtr JNode::string(const QString& v, int position)
{
	auto n = std::make_shared<JNode>();
	n->type = Dtype::STR;
	n->strValue = v;
	n->position = position;
	return n;
}

JNodePtr JNode::array(int position)
{
	auto n = std::make_shared<JNode>();
	n->type = Dtype::ARR;
	n->position = position;
	return n;
}

JNodePtr JNode::object(int position)
{
	auto n = std::make_shared<JNode>();
	n->type = Dtype::OBJ;
	n->position = position;
	return n;
}

int JNode::objIndex(const QString& key) const
{
	for (size_t i = 0; i < obj.size(); i++)
		if (obj[i].first == key)
			return static_cast<int>(i);
	return -1;
}

JNodePtr JNode::get(const QString& key) const
{
	const int i = objIndex(key);
	return i < 0 ? nullptr : obj[static_cast<size_t>(i)].second;
}

void JNode::set(const QString& key, JNodePtr value)
{
	const int i = objIndex(key);
	if (i >= 0)
		obj[static_cast<size_t>(i)].second = std::move(value);
	else
		obj.emplace_back(key, std::move(value));
}

bool JNode::remove(const QString& key)
{
	const int i = objIndex(key);
	if (i < 0)
		return false;
	obj.erase(obj.begin() + i);
	return true;
}

std::vector<QString> JNode::keys(bool sortKeys) const
{
	std::vector<QString> out;
	out.reserve(obj.size());
	for (const auto& kv : obj)
		out.push_back(kv.first);
	if (sortKeys)
		std::sort(out.begin(), out.end(), [](const QString& a, const QString& b) { return keyCollator().compare(a, b) < 0; });
	return out;
}

int JNode::toStringHelper(bool sortKeys, const QString& kvSep, const QString& itemSep, QString& sb, bool changePositions, int extra, int maxLength)
{
	if (type == Dtype::OBJ)
	{
		if (sb.size() >= maxLength)
			return -1;
		if (changePositions)
			position = static_cast<int>(sb.size()) + extra;
		sb += QLatin1Char('{');
		int ctr = 0;
		for (const QString& k : keys(sortKeys))
		{
			JNodePtr v = get(k);
			const QString escaped = strToString(k, false);
			sb += QLatin1Char('"');
			sb += escaped;
			sb += QLatin1Char('"');
			sb += kvSep;
			extra += extraUtf8BytesBetween(escaped, 0, static_cast<int>(escaped.size()));
			extra = v->toStringHelper(sortKeys, kvSep, itemSep, sb, changePositions, extra, maxLength);
			if (sb.size() >= maxLength)
				return -1;
			if (++ctr < static_cast<int>(obj.size()))
				sb += itemSep;
		}
		sb += QLatin1Char('}');
		return extra;
	}
	if (type == Dtype::ARR)
	{
		if (sb.size() >= maxLength)
			return -1;
		if (changePositions)
			position = static_cast<int>(sb.size()) + extra;
		sb += QLatin1Char('[');
		int ctr = 0;
		for (const JNodePtr& v : arr)
		{
			extra = v->toStringHelper(sortKeys, kvSep, itemSep, sb, changePositions, extra, maxLength);
			if (sb.size() >= maxLength)
				return -1;
			if (++ctr < static_cast<int>(arr.size()))
				sb += itemSep;
		}
		sb += QLatin1Char(']');
		return extra;
	}
	if (changePositions)
		position = static_cast<int>(sb.size()) + extra;
	const QString str = scalarToString(*this);
	sb += str;
	if (type == Dtype::STR)
		return extra + extraUtf8BytesBetween(str, 1, static_cast<int>(str.size()) - 1);
	return extra;
}

QString JNode::toString(bool sortKeys, const QString& keyValueSep, const QString& itemSep, int maxLength) const
{
	if (!isIterable())
		return scalarToString(*this);
	QString sb;
	JNode& self = const_cast<JNode&>(*this);
	self.toStringHelper(sortKeys, keyValueSep, itemSep, sb, false, 0, maxLength);
	if (sb.size() >= maxLength)
		sb += QLatin1String("...");
	return sb;
}

QString JNode::toStringAndChangePositions(bool sortKeys, const QString& keyValueSep, const QString& itemSep, int maxLength)
{
	if (!isIterable())
	{
		position = 0;
		return scalarToString(*this);
	}
	QString sb;
	toStringHelper(sortKeys, keyValueSep, itemSep, sb, true, 0, maxLength);
	if (sb.size() >= maxLength)
		sb += QLatin1String("...");
	return sb;
}

int JNode::prettyPrintHelper(int indent, bool sortKeys, PrettyPrintStyle style, int depth, QString& sb, bool changePositions, int extra, int maxLength,
	QChar indentChar)
{
	if (!isIterable())
		return toStringHelper(sortKeys, QStringLiteral(": "), QStringLiteral(", "), sb, changePositions, extra, maxLength);
	if (sb.size() >= maxLength)
		return -1;
	const QString dent(indent * depth, indentChar);
	const QChar open = isObject() ? QLatin1Char('{') : QLatin1Char('[');
	const QChar close = isObject() ? QLatin1Char('}') : QLatin1Char(']');
	const int count = length();
	int ctr = 0;
	auto child = [this](int i, const std::vector<QString>& ks) -> std::pair<QString, JNodePtr> {
		if (isObject())
			return {ks[static_cast<size_t>(i)], get(ks[static_cast<size_t>(i)])};
		return {QString(), arr[static_cast<size_t>(i)]};
	};
	const std::vector<QString> ks = isObject() ? keys(sortKeys) : std::vector<QString>();
	switch (style)
	{
	case PrettyPrintStyle::Whitesmith:
		if (isObject())
			sb += dent;
		else
			sb += dent;
		if (changePositions)
			position = static_cast<int>(sb.size()) + extra;
		sb += open;
		sb += g_nl;
		for (int i = 0; i < count; i++)
		{
			auto [k, v] = child(i, ks);
			if (isObject())
			{
				extra += appendKeyAndGetUtf8Extra(sb, dent, k, QStringLiteral("\":"));
				if (v->isIterable())
					sb += g_nl;
				else
					sb += QLatin1Char(' ');
			}
			else if (!v->isIterable())
				sb += dent;
			extra = v->prettyPrintHelper(indent, sortKeys, style, depth + 1, sb, changePositions, extra, maxLength, indentChar);
			if (sb.size() >= maxLength)
				return -1;
			if (++ctr < count)
				sb += QLatin1Char(',');
			sb += g_nl;
		}
		sb += dent + close;
		break;
	case PrettyPrintStyle::Google:
	{
		if (changePositions)
			position = static_cast<int>(sb.size()) + extra;
		sb += open;
		sb += g_nl;
		const QString extraDent((depth + 1) * indent, indentChar);
		for (int i = 0; i < count; i++)
		{
			auto [k, v] = child(i, ks);
			if (isObject())
				extra += appendKeyAndGetUtf8Extra(sb, extraDent, k, QStringLiteral("\": "));
			else
				sb += extraDent;
			extra = v->prettyPrintHelper(indent, sortKeys, style, depth + 1, sb, changePositions, extra, maxLength, indentChar);
			if (sb.size() >= maxLength)
				return -1;
			if (++ctr < count)
				sb += QLatin1Char(',');
			sb += g_nl;
		}
		sb += dent + close;
		break;
	}
	case PrettyPrintStyle::PPrint:
	{
		if (changePositions)
			position = static_cast<int>(sb.size()) + extra;
		sb += open;
		sb += g_nl;
		const QString extraDent((depth + 1) * indent, indentChar);
		for (int i = 0; i < count; i++)
		{
			auto [k, v] = child(i, ks);
			const int maxLineEnd = static_cast<int>(sb.size()) + PPRINT_LINE_LENGTH;
			if (isObject())
				extra += appendKeyAndGetUtf8Extra(sb, extraDent, k, QStringLiteral("\": "));
			else
				sb += extraDent;
			extra = v->pprintHelper(indent, depth, sortKeys, sb, changePositions, extra, maxLineEnd, maxLength, indentChar);
			if (sb.size() >= maxLength)
				return -1;
			if (++ctr < count)
				sb += QLatin1Char(',');
			sb += g_nl;
		}
		sb += dent + close;
		break;
	}
	}
	return extra;
}

int JNode::pprintHelper(int indent, int depth, bool sortKeys, QString& sb, bool changePositions, int extra, int maxLineEnd, int maxLength, QChar indentChar)
{
	if (!isIterable())
		return toStringHelper(sortKeys, QStringLiteral(":"), QStringLiteral(","), sb, changePositions, extra, INT_MAX);
	if (length() > PPRINT_LINE_LENGTH / (isObject() ? 8 : 3))
		return prettyPrintHelper(indent, sortKeys, PrettyPrintStyle::PPrint, depth + 1, sb, changePositions, extra, maxLength, indentChar);
	const qsizetype og = sb.size();
	const int childExtra = toStringHelper(sortKeys, QStringLiteral(": "), QStringLiteral(", "), sb, changePositions, extra, maxLineEnd);
	if (childExtra == -1)
	{
		sb.truncate(og);
		return prettyPrintHelper(indent, sortKeys, PrettyPrintStyle::PPrint, depth + 1, sb, changePositions, extra, maxLength, indentChar);
	}
	return childExtra;
}

QString JNode::prettyPrint(int indent, bool sortKeys, PrettyPrintStyle style, int maxLength, QChar indentChar) const
{
	if (!isIterable())
		return scalarToString(*this);
	QString sb;
	JNode& self = const_cast<JNode&>(*this);
	self.prettyPrintHelper(indent, sortKeys, style, 0, sb, false, 0, maxLength, indentChar);
	if (sb.size() >= maxLength)
		sb += QLatin1String("...");
	return sb;
}

QString JNode::prettyPrintAndChangePositions(int indent, bool sortKeys, PrettyPrintStyle style, int maxLength, QChar indentChar)
{
	if (!isIterable())
	{
		position = 0;
		return scalarToString(*this);
	}
	QString sb;
	prettyPrintHelper(indent, sortKeys, style, 0, sb, true, 0, maxLength, indentChar);
	if (sb.size() >= maxLength)
		sb += QLatin1String("...");
	return sb;
}

int JNode::compressedLengthAndPositionsWithinThresholds(int sbLength, int maxInitialPosition, int maxSbLen) const
{
	if (position >= maxInitialPosition || sbLength >= maxSbLen)
		return -1;
	if (!isIterable())
		return sbLength + static_cast<int>(scalarToString(*this).size());
	sbLength += 1;
	const int count = length();
	for (int i = 0; i < count; i++)
	{
		const JNodePtr& c = isObject() ? obj[static_cast<size_t>(i)].second : arr[static_cast<size_t>(i)];
		if (isObject())
			sbLength += static_cast<int>(strToString(obj[static_cast<size_t>(i)].first, true).size()) + 2;
		sbLength = c->compressedLengthAndPositionsWithinThresholds(sbLength, maxInitialPosition, maxSbLen);
		if (sbLength == -1 || sbLength >= maxSbLen)
			return -1;
		sbLength += i < count - 1 ? 2 : 1;
	}
	return sbLength;
}

std::pair<int, int> JNode::prettyPrintWithCommentsHelper(std::vector<Comment>& comments, int commentIdx, int indent, bool sortKeys, int depth, QString& sb,
	bool changePositions, int extra, QChar indentChar, bool pprint)
{
	if (!isIterable())
		return {commentIdx, toStringHelper(sortKeys, QStringLiteral(": "), QStringLiteral(", "), sb, changePositions, extra, INT_MAX)};
	if (changePositions)
		position = static_cast<int>(sb.size()) + extra;
	const std::vector<QString> ks = isObject() ? keys(sortKeys) : std::vector<QString>();
	sb += isObject() ? QLatin1Char('{') : QLatin1Char('[');
	sb += g_nl;
	const QString dent(indent * depth, indentChar);
	const QString extraDent((depth + 1) * indent, indentChar);
	const int count = length();
	int ctr = 0;
	for (int i = 0; i < count; i++)
	{
		JNodePtr v = isObject() ? get(ks[static_cast<size_t>(i)]) : arr[static_cast<size_t>(i)];
		std::tie(commentIdx, extra) = appendAllCommentsBeforePosition(sb, comments, commentIdx, extra, v->position, extraDent);
		const int lineEnd = static_cast<int>(sb.size()) + PPRINT_LINE_LENGTH;
		if (isObject())
			extra += appendKeyAndGetUtf8Extra(sb, extraDent, ks[static_cast<size_t>(i)], QStringLiteral("\": "));
		else
			sb += extraDent;
		std::tie(commentIdx, extra) = pprint
			? v->pprintWithCommentsHelper(comments, commentIdx, indent, sortKeys, depth + 1, sb, changePositions, extra, indentChar, lineEnd)
			: v->prettyPrintWithCommentsHelper(comments, commentIdx, indent, sortKeys, depth + 1, sb, changePositions, extra, indentChar, false);
		if (++ctr < count)
			sb += QLatin1Char(',');
		sb += g_nl;
	}
	sb += dent + (isObject() ? QLatin1Char('}') : QLatin1Char(']'));
	return {commentIdx, extra};
}

std::pair<int, int> JNode::pprintWithCommentsHelper(std::vector<Comment>& comments, int commentIdx, int indent, bool sortKeys, int depth, QString& sb,
	bool changePositions, int extra, QChar indentChar, int maxSbLen)
{
	if (!isIterable())
		return {commentIdx, toStringHelper(sortKeys, QStringLiteral(": "), QStringLiteral(", "), sb, changePositions, extra, INT_MAX)};
	if (length() <= PPRINT_LINE_LENGTH / (isObject() ? 8 : 3))
	{
		const int nextCommentPos = commentIdx >= static_cast<int>(comments.size()) ? INT_MAX : comments[static_cast<size_t>(commentIdx)].position;
		if (compressedLengthAndPositionsWithinThresholds(static_cast<int>(sb.size()), nextCommentPos, maxSbLen) != -1)
			return {commentIdx, toStringHelper(sortKeys, QStringLiteral(": "), QStringLiteral(", "), sb, changePositions, extra, INT_MAX)};
	}
	return prettyPrintWithCommentsHelper(comments, commentIdx, indent, sortKeys, depth, sb, changePositions, extra, indentChar, true);
}

QString JNode::toStringWithComments(std::vector<Comment>& comments, bool sortKeys) const
{
	sortComments(comments);
	QString sb;
	appendAllCommentsBeforePosition(sb, comments, 0, 0, INT_MAX, QString());
	const_cast<JNode&>(*this).toStringHelper(sortKeys, QStringLiteral(": "), QStringLiteral(", "), sb, false, 0, INT_MAX);
	return sb;
}

QString JNode::toStringWithCommentsAndChangePositions(std::vector<Comment>& comments, bool sortKeys)
{
	sortComments(comments);
	QString sb;
	const int extra = appendAllCommentsBeforePosition(sb, comments, 0, 0, INT_MAX, QString()).second;
	position = extra;
	toStringHelper(sortKeys, QStringLiteral(": "), QStringLiteral(", "), sb, true, extra, INT_MAX);
	return sb;
}

QString JNode::prettyPrintWithCommentsStarter(std::vector<Comment>& comments, bool changePositions, int indent, bool sortKeys, QChar indentChar,
	PrettyPrintStyle style)
{
	sortComments(comments);
	const bool pprint = style == PrettyPrintStyle::PPrint;
	QString sb;
	auto [commentIdx, extra] = appendAllCommentsBeforePosition(sb, comments, 0, 0, position, QString());
	commentIdx = prettyPrintWithCommentsHelper(comments, commentIdx, indent, sortKeys, 0, sb, changePositions, extra, indentChar, pprint).first;
	sb += g_nl;
	appendAllCommentsBeforePosition(sb, comments, commentIdx, 0, INT_MAX, QString());
	return sb;
}

QString JNode::prettyPrintWithComments(std::vector<Comment>& comments, int indent, bool sortKeys, QChar indentChar, PrettyPrintStyle style) const
{
	return const_cast<JNode&>(*this).prettyPrintWithCommentsStarter(comments, false, indent, sortKeys, indentChar, style);
}

QString JNode::prettyPrintWithCommentsAndChangePositions(std::vector<Comment>& comments, int indent, bool sortKeys, QChar indentChar, PrettyPrintStyle style)
{
	return prettyPrintWithCommentsStarter(comments, true, indent, sortKeys, indentChar, style);
}

QString JNode::toJsonLines(bool sortKeys, const QString& keyValueSep, const QString& itemSep) const
{
	QString sb;
	for (size_t i = 0; i < arr.size(); i++)
	{
		sb += arr[i]->toString(sortKeys, keyValueSep, itemSep);
		if (i + 1 < arr.size())
			sb += QLatin1Char('\n');
	}
	return sb;
}

QString JNode::toIniFile(const std::vector<Comment>& comments) const
{
	static const char* kError = "Only objects where all children are objects with only string values can be converted to ini files";
	QString sb;
	int commentIdx = 0, extra = 0;
	for (const auto& [header, section] : obj)
	{
		if (!section->isObject())
			throw std::runtime_error(kError);
		std::tie(commentIdx, extra) = appendAllCommentsBeforePosition(sb, comments, commentIdx, extra, section->position, QString(), DocumentType::INI);
		sb += QLatin1Char('[') + header + QLatin1Char(']') + g_nl;
		extra += extraUtf8BytesBetween(header, 0, static_cast<int>(header.size()));
		for (const auto& [key, value] : section->obj)
		{
			if (value->type != Dtype::STR)
				throw std::runtime_error(kError);
			std::tie(commentIdx, extra) = appendAllCommentsBeforePosition(sb, comments, commentIdx, extra, value->position, QString(), DocumentType::INI);
			sb += key + QLatin1Char('=') + value->strValue + g_nl;
			extra += extraUtf8BytesBetween(key, 0, static_cast<int>(key.size()));
			extra += extraUtf8BytesBetween(value->strValue, 0, static_cast<int>(value->strValue.size()));
		}
	}
	appendAllCommentsBeforePosition(sb, comments, commentIdx, extra, INT_MAX, QString(), DocumentType::INI);
	return sb;
}

bool JNode::containsPosition(int pos) const
{
	if (position == pos)
		return true;
	if (isIterable())
		return false;
	const QString str = scalarToString(*this);
	const int len = type == Dtype::STR ? static_cast<int>(str.toUtf8().size()) : static_cast<int>(str.size());
	return pos > position && pos <= position + len;
}

QString JNode::pathToPosition(int pos, KeyStyle style, QChar separator)
{
	std::vector<std::pair<bool, QString>> path;
	return pathToPositionHelper(pos, style, path, separator);
}

QString JNode::pathToPositionHelper(int pos, KeyStyle style, std::vector<std::pair<bool, QString>>& path, QChar separator)
{
	if (containsPosition(pos))
	{
		QString sb;
		for (const auto& [isIndex, member] : path)
			sb += isIndex ? formatIndex(member.toInt(), separator) : formatKey(member, style, separator);
		return sb;
	}
	if (isArray())
	{
		if (arr.empty())
			return QString();
		size_t i = 0;
		while (i + 1 < arr.size() && arr[i + 1]->position <= pos)
			i++;
		path.emplace_back(true, QString::number(i));
		const QString result = arr[i]->pathToPositionHelper(pos, style, path, separator);
		if (!result.isEmpty())
			return result;
		path.pop_back();
	}
	else if (isObject())
	{
		for (const auto& [k, v] : obj)
		{
			path.emplace_back(false, k);
			const QString result = v->pathToPositionHelper(pos, style, path, separator);
			if (!result.isEmpty())
				return result;
			path.pop_back();
		}
	}
	return QString();
}

JNodePtr JNode::copy() const
{
	auto n = std::make_shared<JNode>(*this);
	for (auto& c : n->arr)
		c = c->copy();
	for (auto& kv : n->obj)
		kv.second = kv.second->copy();
	return n;
}

bool JNode::equals(const JNode& other) const
{
	auto isNum = [](Dtype t) { return t == Dtype::INT || t == Dtype::FLOAT || t == Dtype::BOOL; };
	auto asDouble = [](const JNode& n) {
		return n.type == Dtype::INT ? static_cast<double>(n.intValue) : n.type == Dtype::FLOAT ? n.floatValue : (n.boolValue ? 1.0 : 0.0);
	};
	switch (type)
	{
	case Dtype::STR:
		if (other.type != Dtype::STR)
			throw std::invalid_argument("Object must be of type String.");
		return strValue == other.strValue;
	case Dtype::INT:
	case Dtype::FLOAT:
	case Dtype::BOOL:
		if (!isNum(other.type))
			throw std::invalid_argument("Can't compare numbers to non-numbers");
	{
		const double a = asDouble(*this), b = asDouble(other); // double.CompareTo: NaN equals NaN
		return a == b || (std::isnan(a) && std::isnan(b));
	}
	case Dtype::NULL_:
		if (!(other.type == Dtype::NULL_ || other.isIterable()))
			throw std::invalid_argument("Cannot compare null to non-null");
		return true;
	case Dtype::ARR:
		if (!other.isArray())
			throw std::invalid_argument("Cannot compare array to non-array");
		if (arr.size() != other.arr.size())
			return false;
		for (size_t i = 0; i < arr.size(); i++)
			if (!arr[i]->equals(*other.arr[i]))
				return false;
		return true;
	case Dtype::OBJ:
		if (!other.isObject())
			throw std::invalid_argument("Cannot compare object to non-object");
		if (obj.size() != other.obj.size())
			return false;
		for (const auto& [k, v] : obj)
		{
			JNodePtr o = other.get(k);
			if (!o || !v->equals(*o))
				return false;
		}
		return true;
	default:
		throw std::invalid_argument("Cannot compare JNodes of this type");
	}
}

// ---------------------------------------------------------------------------------------------------------------
// JsonLint

QString charDisplay(QChar c)
{
	switch (c.unicode())
	{
	case 0: return QStringLiteral("'\\x00'");
	case '\t': return QStringLiteral("'\\t'");
	case '\r': return QStringLiteral("'\\r'");
	case '\n': return QStringLiteral("'\\n'");
	case '\'': return QStringLiteral("'\\''");
	default: return QLatin1Char('\'') + QString(c) + QLatin1Char('\'');
	}
}

QString parserStateName(ParserState s)
{
	static const char* names[] = {"STRICT", "OK", "NAN_INF", "JSONC", "JSON5", "BAD", "FATAL", "SCHEMA"};
	const int i = static_cast<int>(s);
	return i >= 0 && i < 8 ? QString::fromLatin1(names[i]) : QString::number(i);
}

QString loggerLevelName(LoggerLevel l)
{
	return parserStateName(static_cast<ParserState>(l));
}

QString JsonLint::message() const
{
	using T = JsonLintType;
	auto one = [this](const char* f) { return QString::fromUtf8(f).replace(QLatin1String("{0}"), param1); };
	switch (lintType)
	{
	case T::OK_CONTROL_CHAR: return QStringLiteral("Control characters (ASCII code less than 0x20) are disallowed inside strings under the strict JSON specification");
	case T::NAN_INF_Infinity: return QStringLiteral("Infinity is not allowed in the original JSON specification");
	case T::NAN_INF_NaN: return QStringLiteral("NaN is not allowed in the original JSON specification");
	case T::JSONC_JAVASCRIPT_COMMENT: return QStringLiteral("JavaScript comments are not allowed in the original JSON specification");
	case T::JSON5_WHITESPACE_CHAR: return QStringLiteral("Whitespace characters other than ' ', '\\t', '\\r', and '\\n' are only allowed in JSON5");
	case T::JSON5_SINGLEQUOTED_STRING: return QStringLiteral("Singlequoted strings are only allowed in JSON5");
	case T::JSON5_ESCAPED_NEWLINE: return QStringLiteral("Escaped newline characters are only allowed in JSON5");
	case T::JSON5_X_ESCAPE: return QStringLiteral("\\x escapes are only allowed in JSON5");
	case T::JSON5_ESCAPED_CHAR: return one("Escaped char '{0}' is only allowed in JSON5");
	case T::JSON5_UNQUOTED_KEY: return QStringLiteral("Unquoted keys are only allowed in JSON5");
	case T::JSON5_NUM_LEADING_PLUS: return QStringLiteral("Leading + signs in numbers are only allowed in JSON5");
	case T::JSON5_HEX_NUM: return QStringLiteral("Hexadecimal numbers are only allowed in JSON5");
	case T::JSON5_NUM_LEADING_DECIMAL_POINT: return QStringLiteral("Numbers with a leading decimal point are only allowed in JSON5");
	case T::JSON5_COMMA_AFTER_LAST_ELEMENT_ARRAY: return QStringLiteral("Comma after last element of array");
	case T::JSON5_COMMA_AFTER_LAST_ELEMENT_OBJECT: return QStringLiteral("Comma after last key-value pair of object");
	case T::JSON5_NUM_TRAILING_DECIMAL_POINT: return QStringLiteral("Numbers with a trailing decimal point are only allowed in JSON5");
	case T::BAD_UNTERMINATED_MULTILINE_COMMENT: return QStringLiteral("Unterminated multi-line comment");
	case T::BAD_PYTHON_COMMENT: return QStringLiteral("Python-style '#' comments are not allowed in any well-accepted JSON specification");
	case T::BAD_STRING_CONTAINS_NEWLINE: return QStringLiteral("String literal contains newline");
	case T::BAD_KEY_CONTAINS_NEWLINE: return QStringLiteral("Object key contains newline");
	case T::BAD_UNTERMINATED_STRING: return one("Unterminated string literal starting at position {0}");
	case T::BAD_INVALID_UNQUOTED_KEY: return one("No valid unquoted key beginning at {0}");
	case T::BAD_PYTHON_nan: return QStringLiteral("nan is not a valid representation of Not a Number in JSON");
	case T::BAD_PYTHON_None: return QStringLiteral("None is not allowed in any JSON specification");
	case T::BAD_PYTHON_inf: return QStringLiteral("inf is not the correct representation of Infinity in JSON");
	case T::BAD_UNNECESSARY_LEADING_0: return QStringLiteral("Numbers with an unnecessary leading 0 (like \"01\") are not allowed in any JSON specification");
	case T::BAD_SLASH_FRACTION: return QStringLiteral("Fractions of the form 1/3 are not allowed in any JSON specification");
	case T::BAD_NUMBER_INVALID_FORMAT: return one("Number string {0} had bad format");
	case T::BAD_TWO_CONSECUTIVE_COMMAS_ARRAY: return one("Two consecutive commas after element {0} of array");
	case T::BAD_COMMA_BEFORE_FIRST_ELEMENT_ARRAY: return QStringLiteral("Comma before first value in array");
	case T::BAD_ARRAY_ENDSWITH_CURLYBRACE: return QStringLiteral("Expected ']' at the end of an array, but found '}'");
	case T::BAD_NO_COMMA_BETWEEN_ARRAY_ITEMS: return QStringLiteral("No comma between array members");
	case T::BAD_COLON_BETWEEN_ARRAY_ITEMS: return QStringLiteral("':' (key-value separator) where ',' between array members expected. Maybe you forgot to close the array?");
	case T::BAD_UNTERMINATED_ARRAY: return QStringLiteral("Unterminated array");
	case T::BAD_TWO_CONSECUTIVE_COMMAS_OBJECT: return one("Two consecutive commas after key-value pair {0} of object");
	case T::BAD_COMMA_BEFORE_FIRST_PAIR_OBJECT: return QStringLiteral("Comma before first value in object");
	case T::BAD_NO_COMMA_BETWEEN_OBJECT_PAIRS: return one("No comma after key-value pair {0} in object");
	case T::BAD_UNTERMINATED_OBJECT: return QStringLiteral("Unterminated object");
	case T::BAD_OBJECT_ENDSWITH_SQUAREBRACE: return QStringLiteral("Expected '}' at the end of an object, but found ']'");
	case T::BAD_COLON_BETWEEN_OBJECT_PAIRS: return QStringLiteral("':' found instead of comma after key-value pair");
	case T::BAD_CHAR_WHERE_COLON_EXPECTED: return QStringLiteral("Found '%1' after key %2 when colon expected").arg(param1, param2);
	case T::BAD_NO_COLON_BETWEEN_OBJECT_KEY_VALUE: return one("No ':' between key {0} and value {0} of object");
	case T::BAD_DUPLICATE_KEY: return one("Object has multiple of key \"{0}\"");
	case T::BAD_PYTHON_True: return QStringLiteral("True is not allowed in any JSON specification");
	case T::BAD_PYTHON_False: return QStringLiteral("False is not allowed in any JSON specification");
	case T::BAD_JAVASCRIPT_undefined: return QStringLiteral("undefined is not allowed in any JSON specification");
	case T::BAD_CHAR_INSTEAD_OF_EOF: return one("At end of valid JSON document, got {0} instead of EOF");
	case T::BAD_FLOAT_TOO_LARGE: return one("Number string {0} is too large for a 64-bit floating point number");
	case T::FATAL_EXPECTED_JAVASCRIPT_COMMENT: return QStringLiteral("Expected JavaScript comment after '/'");
	case T::FATAL_HEXADECIMAL_TOO_SHORT: return one("Could not find valid hexadecimal of length {0}");
	case T::FATAL_UNTERMINATED_KEY: return QStringLiteral("Unterminated object key");
	case T::FATAL_INVALID_STARTSWITH_n: return QStringLiteral("Expected literal starting with 'n' to be null or nan");
	case T::FATAL_PLUS_OR_MINUS_AT_EOF: return one("'{0}' sign at end of document");
	case T::FATAL_INVALID_STARTSWITH_I: return QStringLiteral("Expected literal starting with 'I' to be Infinity");
	case T::FATAL_INVALID_STARTSWITH_N: return QStringLiteral("Expected literal starting with 'N' to be NaN or None");
	case T::FATAL_INVALID_STARTSWITH_i: return QStringLiteral("Expected literal starting with 'i' to be inf");
	case T::FATAL_HEX_INT_OVERFLOW: return QStringLiteral("Hex number too large for a 64-bit signed integer type");
	case T::FATAL_SECOND_DECIMAL_POINT: return QStringLiteral("Number with a decimal point in the wrong place");
	case T::FATAL_NUM_TRAILING_e_OR_E: return QStringLiteral("Scientific notation 'e' with no number following");
	case T::FATAL_MAX_RECURSION_DEPTH: return QStringLiteral("Maximum recursion depth (%1) reached").arg(MAX_RECURSION_DEPTH);
	case T::FATAL_UNEXPECTED_EOF: return QStringLiteral("Unexpected end of file");
	case T::FATAL_NO_VALID_LITERAL_POSSIBLE: return QStringLiteral("No valid literal possible");
	case T::FATAL_INVALID_STARTSWITH_t: return QStringLiteral("Expected literal starting with 't' to be true");
	case T::FATAL_INVALID_STARTSWITH_f: return QStringLiteral("Expected literal starting with 'f' to be false");
	case T::FATAL_INVALID_STARTSWITH_T: return QStringLiteral("Expected literal starting with 'T' to be True");
	case T::FATAL_INVALID_STARTSWITH_F: return QStringLiteral("Expected literal starting with 'F' to be False");
	case T::FATAL_INVALID_STARTSWITH_u: return QStringLiteral("Expected literal starting with 'u' to be undefined");
	case T::FATAL_BADLY_LOCATED_CHAR: return one("Badly located character {0}");
	case T::FATAL_NO_INPUT: return QStringLiteral("No input");
	case T::FATAL_ONLY_WHITESPACE_COMMENTS: return QStringLiteral("Input is only whitespace and maybe comments");
	case T::FATAL_JSONL_NOT_ONE_DOC_PER_LINE: return QStringLiteral("JSON Lines document does not contain exactly one JSON document per line");
	case T::FATAL_UNSPECIFIED_ERROR:
	case T::SCHEMA_TYPE_MISMATCH:
		return param1;
	default:
		if (static_cast<int>(lintType) >= static_cast<int>(T::SCHEMA_TYPE_MISMATCH))
			return param1;
		return QStringLiteral("No message was found for JsonLintType %1").arg(static_cast<int>(lintType));
	}
}

QString JsonLint::toString() const
{
	return QStringLiteral("Syntax error (severity = %1) at position %2 (char %3): %4").arg(parserStateName(severity())).arg(pos).arg(charDisplay(curChar), message());
}

JNodePtr JsonLint::toJson() const
{
	JNodePtr o = JNode::object();
	o->set(QStringLiteral("message"), JNode::string(message()));
	o->set(QStringLiteral("position"), JNode::integer(pos));
	o->set(QStringLiteral("severity"), JNode::string(parserStateName(severity())));
	return o;
}

JsonParserException::JsonParserException(const JsonLint& l)
	: std::runtime_error(QStringLiteral("%1 at position %2 (char %3)").arg(l.message()).arg(l.pos).arg(charDisplay(l.curChar)).toStdString()), lint(l)
{
}

// ---------------------------------------------------------------------------------------------------------------
// JsonParser

JsonParser::JsonParser(LoggerLevel level, bool throwLogged, bool throwFatal, bool remember)
	: rememberComments(remember), loggerLevel(level), throwIfLogged(throwLogged), throwIfFatal(throwFatal)
{
}

std::optional<JsonLint> JsonParser::fatalError() const
{
	if (exitedEarly() && !lint.empty())
		return lint.back();
	return std::nullopt;
}

void JsonParser::reset()
{
	lint.clear();
	comments.clear();
	_state = ParserState::STRICT;
	_utf8ExtraBytes = 0;
	ii = 0;
}

bool JsonParser::handleError(JsonLintType type, const QString& inp, int pos, const QString& p1, const QString& p2)
{
	const ParserState severity = static_cast<ParserState>(1 + (static_cast<int>(type) >> 10));
	if (_state < severity)
		_state = severity;
	const bool isFatal = fatal();
	if (static_cast<int>(severity) > static_cast<int>(loggerLevel))
	{
		JsonLint l;
		l.lintType = type;
		l.pos = utf8Pos();
		l.curChar = charAt(inp, pos);
		l.param1 = p1;
		l.param2 = p2;
		lint.push_back(l);
		if (throwIfLogged || (isFatal && throwIfFatal))
			throw JsonParserException(l);
	}
	return isFatal;
}

void JsonParser::consumeLine(const QString& inp)
{
	while (ii < inp.size())
	{
		const QChar c = inp.at(ii++);
		if (c == QLatin1Char('\n'))
			return;
		_utf8ExtraBytes += extraUtf8Bytes(c);
	}
}

bool JsonParser::consumeInsignificantChars(const QString& inp)
{
	const int len = static_cast<int>(inp.size());
	while (ii < len)
	{
		QChar c = inp.at(ii);
		switch (c.unicode())
		{
		case ' ':
		case '\t':
		case '\r':
		case '\n':
			ii++;
			break;
		case '/':
		{
			const int commentStartUtf8 = utf8Pos();
			const int contentStart = ii + 2;
			int contentEnd;
			bool isMultiline;
			ii++;
			if (ii == len)
			{
				handleError(JsonLintType::FATAL_EXPECTED_JAVASCRIPT_COMMENT, inp, len - 1);
				return false;
			}
			handleError(JsonLintType::JSONC_JAVASCRIPT_COMMENT, inp, ii);
			c = inp.at(ii);
			if (c == QLatin1Char('/'))
			{
				isMultiline = false;
				consumeLine(inp);
				contentEnd = endOfPreviousLine(inp, ii, contentStart);
			}
			else if (c == QLatin1Char('*'))
			{
				isMultiline = true;
				bool ended = false;
				while (ii < len - 1)
				{
					c = inp.at(ii++);
					if (c == QLatin1Char('*'))
					{
						if (inp.at(ii) == QLatin1Char('/'))
						{
							ended = true;
							ii++;
							break;
						}
					}
					else
						_utf8ExtraBytes += extraUtf8Bytes(c);
				}
				if (!ended)
				{
					handleError(JsonLintType::BAD_UNTERMINATED_MULTILINE_COMMENT, inp, len - 1);
					ii++;
					return false;
				}
				contentEnd = ii - 2;
			}
			else
			{
				handleError(JsonLintType::FATAL_EXPECTED_JAVASCRIPT_COMMENT, inp, ii);
				return false;
			}
			if (rememberComments)
				comments.push_back({inp.mid(contentStart, contentEnd - contentStart), isMultiline, commentStartUtf8});
			break;
		}
		case '#':
		{
			const int commentStartUtf8 = utf8Pos();
			const int contentStart = ii + 1;
			handleError(JsonLintType::BAD_PYTHON_COMMENT, inp, ii);
			consumeLine(inp);
			const int contentEnd = endOfPreviousLine(inp, ii, contentStart);
			if (rememberComments)
				comments.push_back({inp.mid(contentStart, contentEnd - contentStart), false, commentStartUtf8});
			break;
		}
		default:
			if (isJson5Whitespace(c))
			{
				handleError(JsonLintType::JSON5_WHITESPACE_CHAR, inp, ii);
				_utf8ExtraBytes += extraUtf8Bytes(c);
				ii++;
				break;
			}
			return true;
		}
	}
	return true;
}

int JsonParser::parseHexChar(const QString& inp, int length)
{
	if (ii >= inp.size() - length)
	{
		handleError(JsonLintType::FATAL_HEXADECIMAL_TOO_SHORT, inp, ii, QString::number(length));
		return -1;
	}
	const int end = std::min(ii + length, static_cast<int>(inp.size()));
	const QString hexNum = inp.mid(ii, end - ii).trimmed();
	ii = end - 1;
	bool ok = false;
	const int value = hexNum.toInt(&ok, 16);
	if (!ok || hexNum.startsWith(QLatin1Char('-')) || hexNum.startsWith(QLatin1Char('+')) || hexNum.startsWith(QLatin1String("0x"), Qt::CaseInsensitive))
	{
		handleError(JsonLintType::FATAL_HEXADECIMAL_TOO_SHORT, inp, ii, QString::number(length));
		return -1;
	}
	return value;
}

bool JsonParser::handleCharErrors(int c, const QString& inp, int pos)
{
	if (c < 0x20)
	{
		if (c == '\n')
			return handleError(JsonLintType::BAD_STRING_CONTAINS_NEWLINE, inp, pos);
		if (c < 0)
			return true;
		return handleError(JsonLintType::OK_CONTROL_CHAR, inp, pos);
	}
	return false;
}

namespace
{
std::optional<QChar> escapeMap(QChar c)
{
	switch (c.unicode())
	{
	case '\\': return QLatin1Char('\\');
	case 'n': return QLatin1Char('\n');
	case 'r': return QLatin1Char('\r');
	case 'b': return QChar(0x08);
	case 't': return QLatin1Char('\t');
	case 'f': return QChar(0x0c);
	case '/': return QLatin1Char('/');
	case 'v': return QChar(0x0b);
	case '\'': return QLatin1Char('\'');
	case '"': return QLatin1Char('"');
	default: return std::nullopt;
	}
}

const QString kUnquotedStart = QStringLiteral("(?:[_\\$\\p{Lu}\\p{Ll}\\p{Lt}\\p{Lm}\\p{Lo}\\p{Nl}]|\\\\u[\\da-f]{4})");

const QRegularExpression& unquotedKeyRegex()
{
	static const QRegularExpression re(kUnquotedStart + QStringLiteral("(?:[\\p{Mn}\\p{Mc}\\p{Nd}\\p{Pc}\\x{200c}\\x{200d}]|") + kUnquotedStart + QStringLiteral(")*"),
		QRegularExpression::CaseInsensitiveOption | QRegularExpression::UseUnicodePropertiesOption);
	return re;
}
} // namespace

QString unquotedStartPattern()
{
	return kUnquotedStart;
}

QString unescapeUnquotedKey(const QString& s)
{
	static const QRegularExpression escapes(QStringLiteral("\\\\u([\\da-f]{4})"), QRegularExpression::CaseInsensitiveOption);
	QString sb;
	qsizetype start = 0;
	auto it = escapes.globalMatch(s);
	while (it.hasNext())
	{
		const QRegularExpressionMatch m = it.next();
		sb += QStringView(s).mid(start, m.capturedStart() - start);
		sb += QChar(static_cast<char16_t>(m.captured(1).toInt(nullptr, 16)));
		start = m.capturedEnd();
	}
	return sb + QStringView(s).mid(start);
}

JNodePtr JsonParser::parseString(const QString& inp)
{
	const int len = static_cast<int>(inp.size());
	const int startUtf8 = ii + _utf8ExtraBytes;
	const QChar quote = inp.at(ii++);
	if (quote == QLatin1Char('\''))
		handleError(JsonLintType::JSON5_SINGLEQUOTED_STRING, inp, ii);
	QString sb;
	while (true)
	{
		if (ii >= len)
		{
			handleError(JsonLintType::BAD_UNTERMINATED_STRING, inp, ii - 1, QString::number(startUtf8));
			break;
		}
		const QChar c = inp.at(ii);
		if (c == quote)
			break;
		if (c == QLatin1Char('\\'))
		{
			if (ii >= len - 2)
			{
				handleError(JsonLintType::BAD_UNTERMINATED_STRING, inp, len - 1, QString::number(startUtf8));
				ii++;
				continue;
			}
			const QChar next = inp.at(ii + 1);
			if (next == quote)
			{
				sb += quote;
				ii += 1;
			}
			else if (const auto esc = escapeMap(next))
			{
				sb += *esc;
				ii += 1;
			}
			else if (next == QLatin1Char('u'))
			{
				ii += 2;
				const int hex = parseHexChar(inp, 4);
				if (handleCharErrors(hex, inp, ii))
					break;
				sb += QChar(static_cast<char16_t>(hex));
			}
			else if (next == QLatin1Char('\n') || next == QLatin1Char('\r'))
			{
				handleError(JsonLintType::JSON5_ESCAPED_NEWLINE, inp, ii + 1);
				ii++;
				if (next == QLatin1Char('\r') && ii < len - 1 && inp.at(ii + 1) == QLatin1Char('\n'))
					ii++;
			}
			else if (next == QLatin1Char('x'))
			{
				ii += 2;
				const int hex = parseHexChar(inp, 2);
				if (handleCharErrors(hex, inp, ii))
					break;
				handleError(JsonLintType::JSON5_X_ESCAPE, inp, ii);
				sb += QChar(static_cast<char16_t>(hex));
			}
			else
				handleError(JsonLintType::JSON5_ESCAPED_CHAR, inp, ii + 1, QString(next));
		}
		else
		{
			if (handleCharErrors(c.unicode(), inp, ii))
				break;
			_utf8ExtraBytes += extraUtf8Bytes(c);
			sb += c;
		}
		ii++;
	}
	ii++;
	return JNode::string(sb, startUtf8);
}

QString JsonParser::parseKey(const QString& inp, bool& ok)
{
	ok = true;
	const int len = static_cast<int>(inp.size());
	const QChar quote = inp.at(ii);
	if (quote == QLatin1Char('\''))
		handleError(JsonLintType::JSON5_SINGLEQUOTED_STRING, inp, ii);
	if (quote != QLatin1Char('\'') && quote != QLatin1Char('"'))
		return parseUnquotedKey(inp, ok);
	ii++;
	QString sb;
	while (true)
	{
		if (ii >= len)
		{
			handleError(JsonLintType::FATAL_UNTERMINATED_KEY, inp, ii - 1);
			ok = false;
			return QString();
		}
		const QChar c = inp.at(ii);
		if (c == quote)
			break;
		if (c == QLatin1Char('\\'))
		{
			if (ii >= len - 2)
			{
				handleError(JsonLintType::FATAL_UNTERMINATED_KEY, inp, len - 1);
				ok = false;
				return QString();
			}
			const QChar next = inp.at(ii + 1);
			if (next == quote)
			{
				sb += quote;
				ii++;
			}
			else if (const auto esc = escapeMap(next))
			{
				sb += *esc;
				ii++;
			}
			else if (next == QLatin1Char('u'))
			{
				ii += 2;
				const int hex = parseHexChar(inp, 4);
				if (handleCharErrors(hex, inp, ii))
					break;
				sb += QChar(static_cast<char16_t>(hex));
			}
			else if (next == QLatin1Char('\n') || next == QLatin1Char('\r'))
			{
				handleError(JsonLintType::JSON5_ESCAPED_NEWLINE, inp, ii + 1);
				ii++;
				if (next == QLatin1Char('\r') && ii < len - 1 && inp.at(ii + 1) == QLatin1Char('\n'))
					ii++;
			}
			else if (next == QLatin1Char('x'))
			{
				ii += 2;
				const int hex = parseHexChar(inp, 2);
				if (handleCharErrors(hex, inp, ii))
					break;
				handleError(JsonLintType::JSON5_X_ESCAPE, inp, ii);
				sb += QChar(static_cast<char16_t>(hex));
			}
			else
				handleError(JsonLintType::JSON5_ESCAPED_CHAR, inp, ii + 1, QString(next));
		}
		else if (c.unicode() < 0x20)
		{
			if (c == QLatin1Char('\n'))
				handleError(JsonLintType::BAD_KEY_CONTAINS_NEWLINE, inp, ii);
			else
				handleError(JsonLintType::OK_CONTROL_CHAR, inp, ii);
			sb += c;
		}
		else
		{
			_utf8ExtraBytes += extraUtf8Bytes(c);
			sb += c;
		}
		ii++;
	}
	ii++;
	return sb;
}

QString JsonParser::parseUnquotedKey(const QString& inp, bool& ok)
{
	const QRegularExpressionMatch m = unquotedKeyRegex().match(inp, ii, QRegularExpression::NormalMatch, QRegularExpression::AnchorAtOffsetMatchOption);
	if (!m.hasMatch())
	{
		handleError(JsonLintType::BAD_INVALID_UNQUOTED_KEY, inp, ii, QString::number(ii));
		ok = false;
		return QString();
	}
	handleError(JsonLintType::JSON5_UNQUOTED_KEY, inp, ii);
	QString result = m.captured(0);
	ii += static_cast<int>(result.size());
	_utf8ExtraBytes += extraUtf8BytesBetween(result, 0, static_cast<int>(result.size()));
	if (result.contains(QLatin1String("\\u")))
	{
		static const QRegularExpression escapes(QStringLiteral("(?<=\\\\u)[\\da-f]{4}"), QRegularExpression::CaseInsensitiveOption);
		auto it = escapes.globalMatch(result);
		while (it.hasNext())
			if (handleCharErrors(it.next().captured(0).toInt(nullptr, 16), inp, ii))
			{
				ok = false;
				return QString();
			}
		result = unescapeUnquotedKey(result);
	}
	return result;
}

JNodePtr JsonParser::parseNumber(const QString& inp)
{
	const int len = static_cast<int>(inp.size());
	int parsed = 1;
	int start = ii;
	const int startUtf8 = start + _utf8ExtraBytes;
	QChar c = inp.at(ii);
	bool negative = false;
	auto at = [&inp](int i) { return inp.at(i); };
	if (c < QLatin1Char('0') || c > QLatin1Char('9'))
	{
		if (c == QLatin1Char('n'))
		{
			if (ii <= len - 4 && at(ii + 1) == QLatin1Char('u') && at(ii + 2) == QLatin1Char('l') && at(ii + 3) == QLatin1Char('l'))
			{
				ii += 4;
				return JNode::null(startUtf8);
			}
			if (ii <= len - 3 && at(ii + 1) == QLatin1Char('a') && at(ii + 2) == QLatin1Char('n'))
			{
				handleError(JsonLintType::BAD_PYTHON_nan, inp, ii);
				ii += 3;
				return JNode::number(std::numeric_limits<double>::quiet_NaN(), startUtf8);
			}
			handleError(JsonLintType::FATAL_INVALID_STARTSWITH_n, inp, ii + 1);
			return JNode::null(startUtf8);
		}
		if (c == QLatin1Char('-') || c == QLatin1Char('+'))
		{
			if (c == QLatin1Char('+'))
				handleError(JsonLintType::JSON5_NUM_LEADING_PLUS, inp, ii);
			else
				negative = true;
			ii++;
			if (ii >= len)
			{
				handleError(JsonLintType::FATAL_PLUS_OR_MINUS_AT_EOF, inp, len - 1, QString(c));
				return JNode::null(startUtf8);
			}
		}
		c = at(ii);
		if (c == QLatin1Char('I'))
		{
			if (ii <= len - 8 && at(ii + 1) == QLatin1Char('n') && inp.mid(ii + 2, 6) == QLatin1String("finity"))
			{
				handleError(JsonLintType::NAN_INF_Infinity, inp, ii);
				ii += 8;
				return JNode::number(negative ? -std::numeric_limits<double>::infinity() : std::numeric_limits<double>::infinity(), startUtf8);
			}
			handleError(JsonLintType::FATAL_INVALID_STARTSWITH_I, inp, ii + 1);
			return JNode::null(startUtf8);
		}
		if (c == QLatin1Char('N'))
		{
			if (ii <= len - 3 && at(ii + 1) == QLatin1Char('a') && at(ii + 2) == QLatin1Char('N'))
			{
				handleError(JsonLintType::NAN_INF_NaN, inp, ii);
				ii += 3;
				return JNode::number(std::numeric_limits<double>::quiet_NaN(), startUtf8);
			}
			if (ii <= len - 4 && at(ii + 1) == QLatin1Char('o') && at(ii + 2) == QLatin1Char('n') && at(ii + 3) == QLatin1Char('e'))
			{
				ii += 4;
				handleError(JsonLintType::BAD_PYTHON_None, inp, ii);
				return JNode::null(startUtf8);
			}
			handleError(JsonLintType::FATAL_INVALID_STARTSWITH_N, inp, ii + 1);
			return JNode::null(startUtf8);
		}
		if (c == QLatin1Char('i'))
		{
			if (ii <= len - 3 && at(ii + 1) == QLatin1Char('n') && at(ii + 2) == QLatin1Char('f'))
			{
				handleError(JsonLintType::BAD_PYTHON_inf, inp, ii);
				ii += 3;
				return JNode::number(negative ? -std::numeric_limits<double>::infinity() : std::numeric_limits<double>::infinity(), startUtf8);
			}
			handleError(JsonLintType::FATAL_INVALID_STARTSWITH_i, inp, ii);
			return JNode::null(startUtf8);
		}
	}
	if (c == QLatin1Char('0') && ii < len - 1)
	{
		const QChar next = at(ii + 1);
		if (next == QLatin1Char('x'))
		{
			handleError(JsonLintType::JSON5_HEX_NUM, inp, ii);
			ii += 2;
			start = ii;
			while (ii < len)
			{
				c = at(ii);
				if (!((c >= QLatin1Char('0') && c <= QLatin1Char('9')) || (c >= QLatin1Char('a') && c <= QLatin1Char('f')) || (c >= QLatin1Char('A') && c <= QLatin1Char('F'))))
					break;
				ii++;
			}
			QString hex = inp.mid(start, ii - start);
			while (hex.size() > 1 && hex.startsWith(QLatin1Char('0')))
				hex.remove(0, 1);
			bool ok = false;
			const quint64 value = hex.toULongLong(&ok, 16);
			if (!ok || hex.size() > 16)
			{
				handleError(JsonLintType::FATAL_HEX_INT_OVERFLOW, inp, start);
				return JNode::null(startUtf8);
			}
			const qint64 v = static_cast<qint64>(value);
			return JNode::integer(negative ? -v : v, startUtf8);
		}
		if (next >= QLatin1Char('0') && next <= QLatin1Char('9'))
			handleError(JsonLintType::BAD_UNNECESSARY_LEADING_0, inp, ii);
	}
	while (ii < len)
	{
		c = at(ii);
		if (c >= QLatin1Char('0') && c <= QLatin1Char('9'))
			ii++;
		else if (c == QLatin1Char('.'))
		{
			if (parsed != 1)
			{
				handleError(JsonLintType::FATAL_SECOND_DECIMAL_POINT, inp, ii);
				break;
			}
			if (ii == start)
				handleError(JsonLintType::JSON5_NUM_LEADING_DECIMAL_POINT, inp, startUtf8);
			parsed = 3;
			ii++;
		}
		else if (c == QLatin1Char('e') || c == QLatin1Char('E'))
		{
			if ((parsed & 4) != 0)
				break;
			if (ii >= 1 && at(ii - 1) == QLatin1Char('.'))
				handleError(JsonLintType::JSON5_NUM_TRAILING_DECIMAL_POINT, inp, startUtf8);
			parsed += 4;
			ii++;
			if (ii < len)
			{
				c = at(ii);
				if (c == QLatin1Char('+') || c == QLatin1Char('-'))
					ii++;
			}
			else
			{
				handleError(JsonLintType::FATAL_NUM_TRAILING_e_OR_E, inp, len - 1);
				return JNode::null(startUtf8);
			}
		}
		else if (c == QLatin1Char('/') && ii < len - 1)
		{
			const QChar nextC = at(ii + 1);
			if (!((nextC >= QLatin1Char('0') && nextC <= QLatin1Char('9')) || nextC == QLatin1Char('-') || nextC == QLatin1Char('.') || nextC == QLatin1Char('+')))
				break;
			handleError(JsonLintType::BAD_SLASH_FRACTION, inp, startUtf8);
			const std::optional<double> numer = parseDotNetDouble(inp.mid(start, ii - start));
			if (!numer)
				throw std::runtime_error("Input string was not in a correct format.");
			ii++;
			JNodePtr denomNode = parseNumber(inp);
			if (fatal())
				return JNode::number(*numer, startUtf8);
			const double denom = denomNode->type == Dtype::INT ? static_cast<double>(denomNode->intValue)
				: denomNode->type == Dtype::FLOAT                ? denomNode->floatValue
																 : 0.0;
			return JNode::number(*numer / denom, startUtf8);
		}
		else
			break;
	}
	const QString numstr = inp.mid(start, ii - start);
	if (parsed == 1)
	{
		static const QRegularExpression intRe(QStringLiteral("^[+-]?[0-9]+$"));
		if (!intRe.match(numstr).hasMatch())
		{
			handleError(JsonLintType::BAD_NUMBER_INVALID_FORMAT, inp, startUtf8, strToString(numstr, true));
			return JNode::number(std::numeric_limits<double>::quiet_NaN(), startUtf8);
		}
		bool ok = false;
		const qint64 v = numstr.toLongLong(&ok);
		if (ok)
			return JNode::integer(v, startUtf8);
	}
	bool overflow = false;
	double num;
	const std::optional<double> d = parseDotNetDouble(numstr, &overflow);
	if (d)
		num = *d;
	else
	{
		JsonLintType err = JsonLintType::BAD_NUMBER_INVALID_FORMAT;
		if (overflow)
		{
			num = negative ? -std::numeric_limits<double>::infinity() : std::numeric_limits<double>::infinity();
			err = JsonLintType::BAD_FLOAT_TOO_LARGE;
		}
		else
			num = std::numeric_limits<double>::quiet_NaN();
		handleError(err, inp, startUtf8, strToString(numstr, true));
	}
	if (!numstr.isEmpty() && numstr.back() == QLatin1Char('.'))
		handleError(JsonLintType::JSON5_NUM_TRAILING_DECIMAL_POINT, inp, startUtf8);
	return JNode::number(num, startUtf8);
}

JNodePtr JsonParser::parseArray(const QString& inp, int recursionDepth)
{
	const int len = static_cast<int>(inp.size());
	JNodePtr arr = JNode::array(ii + _utf8ExtraBytes);
	auto& children = arr->arr;
	bool alreadySeenComma = false;
	ii++;
	if (recursionDepth == MAX_RECURSION_DEPTH)
	{
		handleError(JsonLintType::FATAL_MAX_RECURSION_DEPTH, inp, ii);
		return arr;
	}
	while (ii < len)
	{
		if (!consumeInsignificantChars(inp))
			return arr;
		if (ii >= len)
			break;
		const QChar curC = inp.at(ii);
		if (curC == QLatin1Char(','))
		{
			if (alreadySeenComma)
				handleError(JsonLintType::BAD_TWO_CONSECUTIVE_COMMAS_ARRAY, inp, ii, QString::number(static_cast<int>(children.size()) - 1));
			alreadySeenComma = true;
			if (children.empty())
				handleError(JsonLintType::BAD_COMMA_BEFORE_FIRST_ELEMENT_ARRAY, inp, ii);
			ii++;
			continue;
		}
		if (curC == QLatin1Char(']'))
		{
			if (alreadySeenComma)
				handleError(JsonLintType::JSON5_COMMA_AFTER_LAST_ELEMENT_ARRAY, inp, ii);
			ii++;
			return arr;
		}
		if (curC == QLatin1Char('}'))
		{
			handleError(JsonLintType::BAD_ARRAY_ENDSWITH_CURLYBRACE, inp, ii);
			if (alreadySeenComma)
				handleError(JsonLintType::JSON5_COMMA_AFTER_LAST_ELEMENT_ARRAY, inp, ii);
			ii++;
			return arr;
		}
		if (!children.empty() && !alreadySeenComma)
			handleError(JsonLintType::BAD_NO_COMMA_BETWEEN_ARRAY_ITEMS, inp, ii);
		alreadySeenComma = false;
		const int iiBefore = ii;
		const int extraBefore = _utf8ExtraBytes;
		JNodePtr child = parseSomething(inp, recursionDepth);
		if (child->type == Dtype::STR && ii < len && inp.at(ii) == QLatin1Char(':'))
		{
			handleError(JsonLintType::BAD_COLON_BETWEEN_ARRAY_ITEMS, inp, ii);
			ii = iiBefore;
			_utf8ExtraBytes = extraBefore;
			return arr;
		}
		children.push_back(child);
		if (fatal())
			return arr;
	}
	ii++;
	handleError(JsonLintType::BAD_UNTERMINATED_ARRAY, inp, len - 1);
	return arr;
}

JNodePtr JsonParser::parseObject(const QString& inp, int recursionDepth)
{
	const int len = static_cast<int>(inp.size());
	JNodePtr obj = JNode::object(ii + _utf8ExtraBytes);
	bool alreadySeenComma = false;
	ii++;
	if (recursionDepth == MAX_RECURSION_DEPTH)
	{
		handleError(JsonLintType::FATAL_MAX_RECURSION_DEPTH, inp, ii);
		return obj;
	}
	while (ii < len)
	{
		if (!consumeInsignificantChars(inp))
			return obj;
		if (ii >= len)
			break;
		const QChar curC = inp.at(ii);
		if (curC == QLatin1Char(','))
		{
			if (alreadySeenComma)
				handleError(JsonLintType::BAD_TWO_CONSECUTIVE_COMMAS_OBJECT, inp, ii, QString::number(obj->length() - 1));
			alreadySeenComma = true;
			if (obj->length() == 0)
				handleError(JsonLintType::BAD_COMMA_BEFORE_FIRST_PAIR_OBJECT, inp, ii);
			ii++;
			continue;
		}
		if (curC == QLatin1Char('}'))
		{
			if (alreadySeenComma)
				handleError(JsonLintType::JSON5_COMMA_AFTER_LAST_ELEMENT_OBJECT, inp, ii);
			ii++;
			return obj;
		}
		if (curC == QLatin1Char(']'))
		{
			handleError(JsonLintType::BAD_OBJECT_ENDSWITH_SQUAREBRACE, inp, ii);
			if (alreadySeenComma)
				handleError(JsonLintType::JSON5_COMMA_AFTER_LAST_ELEMENT_OBJECT, inp, ii);
			ii++;
			return obj;
		}
		const int childCount = obj->length();
		if (childCount > 0 && !alreadySeenComma)
		{
			handleError(JsonLintType::BAD_NO_COMMA_BETWEEN_OBJECT_PAIRS, inp, ii, QString::number(childCount - 1));
			if (ii < len - 1 && curC == QLatin1Char(':'))
			{
				handleError(JsonLintType::BAD_COLON_BETWEEN_OBJECT_PAIRS, inp, ii);
				ii++;
				consumeInsignificantChars(inp);
				if (ii >= len)
					break;
			}
		}
		const int iiBeforeKey = ii;
		const int extraBeforeKey = _utf8ExtraBytes;
		bool keyOk = true;
		const QString key = parseKey(inp, keyOk);
		if (fatal() || !keyOk)
			return obj;
		if (ii >= len)
			break;
		if (inp.at(ii) == QLatin1Char(':'))
			ii++;
		else
		{
			if (!consumeInsignificantChars(inp))
				return obj;
			if (ii >= len)
				break;
			const QChar c = inp.at(ii);
			if (c == QLatin1Char(':'))
				ii++;
			else if (c == QLatin1Char(',') || c == QLatin1Char(']'))
			{
				handleError(JsonLintType::BAD_CHAR_WHERE_COLON_EXPECTED, inp, ii, QString(c), QString::number(childCount));
				ii = iiBeforeKey;
				_utf8ExtraBytes = extraBeforeKey;
				return obj;
			}
			else
				handleError(JsonLintType::BAD_NO_COLON_BETWEEN_OBJECT_KEY_VALUE, inp, ii, QString::number(childCount));
		}
		if (!consumeInsignificantChars(inp))
			return obj;
		if (ii >= len)
			break;
		JNodePtr val = parseSomething(inp, recursionDepth);
		obj->set(key, val);
		if (fatal())
			return obj;
		if (obj->length() == childCount)
			handleError(JsonLintType::BAD_DUPLICATE_KEY, inp, ii, key);
		alreadySeenComma = false;
	}
	ii++;
	handleError(JsonLintType::BAD_UNTERMINATED_OBJECT, inp, len - 1);
	return obj;
}

JNodePtr JsonParser::parseSomething(const QString& inp, int recursionDepth)
{
	const int len = static_cast<int>(inp.size());
	const int startUtf8 = ii + _utf8ExtraBytes;
	if (ii >= len)
	{
		handleError(JsonLintType::FATAL_UNEXPECTED_EOF, inp, len - 1);
		return JNode::null(startUtf8);
	}
	const QChar curC = inp.at(ii);
	if (curC == QLatin1Char('"') || curC == QLatin1Char('\''))
		return parseString(inp);
	if ((curC >= QLatin1Char('0') && curC <= QLatin1Char('9')) || curC == QLatin1Char('-') || curC == QLatin1Char('+') || curC == QLatin1Char('n')
		|| curC == QLatin1Char('I') || curC == QLatin1Char('N') || curC == QLatin1Char('.') || curC == QLatin1Char('i'))
		return parseNumber(inp);
	if (curC == QLatin1Char('['))
		return parseArray(inp, recursionDepth + 1);
	if (curC == QLatin1Char('{'))
		return parseObject(inp, recursionDepth + 1);
	if (ii > len - 4)
	{
		handleError(JsonLintType::FATAL_NO_VALID_LITERAL_POSSIBLE, inp, ii);
		return JNode::null(startUtf8);
	}
	const QChar nextC = inp.at(ii + 1);
	if (curC == QLatin1Char('t'))
	{
		if (nextC == QLatin1Char('r') && inp.at(ii + 2) == QLatin1Char('u') && inp.at(ii + 3) == QLatin1Char('e'))
		{
			ii += 4;
			return JNode::boolean(true, startUtf8);
		}
		handleError(JsonLintType::FATAL_INVALID_STARTSWITH_t, inp, ii + 1);
		return JNode::null(startUtf8);
	}
	if (curC == QLatin1Char('f'))
	{
		if (ii <= len - 5 && nextC == QLatin1Char('a') && inp.mid(ii + 2, 3) == QLatin1String("lse"))
		{
			ii += 5;
			return JNode::boolean(false, startUtf8);
		}
		handleError(JsonLintType::FATAL_INVALID_STARTSWITH_f, inp, ii + 1);
		return JNode::null(startUtf8);
	}
	if (curC == QLatin1Char('T'))
	{
		if (nextC == QLatin1Char('r') && inp.at(ii + 2) == QLatin1Char('u') && inp.at(ii + 3) == QLatin1Char('e'))
		{
			ii += 4;
			handleError(JsonLintType::BAD_PYTHON_True, inp, ii);
			return JNode::boolean(true, startUtf8);
		}
		handleError(JsonLintType::FATAL_INVALID_STARTSWITH_T, inp, ii + 1);
		return JNode::null(startUtf8);
	}
	if (curC == QLatin1Char('F'))
	{
		if (ii <= len - 5 && nextC == QLatin1Char('a') && inp.mid(ii + 2, 3) == QLatin1String("lse"))
		{
			ii += 5;
			handleError(JsonLintType::BAD_PYTHON_False, inp, ii);
			return JNode::boolean(false, startUtf8);
		}
		handleError(JsonLintType::FATAL_INVALID_STARTSWITH_F, inp, ii + 1);
		return JNode::null(startUtf8);
	}
	if (curC == QLatin1Char('u'))
	{
		if (ii <= len - 9 && nextC == QLatin1Char('n') && inp.mid(ii + 2, 7) == QLatin1String("defined"))
		{
			ii += 9;
			handleError(JsonLintType::BAD_JAVASCRIPT_undefined, inp, startUtf8 - _utf8ExtraBytes);
		}
		else
			handleError(JsonLintType::FATAL_INVALID_STARTSWITH_u, inp, ii + 1);
		return JNode::null(startUtf8);
	}
	handleError(JsonLintType::FATAL_BADLY_LOCATED_CHAR, inp, ii, ii >= len ? QStringLiteral("\"\\x00\"") : strToString(inp.mid(ii, 1), true));
	return JNode::null(startUtf8);
}

JNodePtr JsonParser::parse(const QString& inp)
{
	reset();
	const int len = static_cast<int>(inp.size());
	if (len == 0)
	{
		handleError(JsonLintType::FATAL_NO_INPUT, inp, 0);
		return JNode::null();
	}
	if (!consumeInsignificantChars(inp))
		return JNode::null();
	if (ii >= len)
	{
		handleError(JsonLintType::FATAL_ONLY_WHITESPACE_COMMENTS, inp, len - 1);
		return JNode::null();
	}
	JNodePtr json = parseSomething(inp, 0);
	if (fatal())
		return json;
	if (!consumeInsignificantChars(inp))
		return json;
	if (ii < len)
		handleError(JsonLintType::BAD_CHAR_INSTEAD_OF_EOF, inp, ii, QString(inp.at(ii)));
	return json;
}

JNodePtr JsonParser::parseJsonLines(const QString& inp)
{
	reset();
	const int len = static_cast<int>(inp.size());
	if (len == 0)
	{
		handleError(JsonLintType::FATAL_NO_INPUT, inp, 0);
		return JNode::null();
	}
	if (!consumeInsignificantChars(inp))
		return JNode::null();
	if (ii >= len)
	{
		handleError(JsonLintType::FATAL_ONLY_WHITESPACE_COMMENTS, inp, len - 1);
		return JNode::null();
	}
	int lastII = 0;
	JNodePtr arr = JNode::array(0);
	int lineNum = 0;
	while (ii < len)
	{
		JNodePtr json = parseSomething(inp, 0);
		const int endOfLastJson = ii;
		consumeInsignificantChars(inp);
		arr->arr.push_back(json);
		if (fatal())
			return arr;
		const int maxLastII = std::min(ii, len);
		for (; lastII < maxLastII; lastII++)
		{
			if (inp.at(lastII) == QLatin1Char('\n'))
			{
				if (lastII < endOfLastJson)
				{
					handleError(JsonLintType::FATAL_JSONL_NOT_ONE_DOC_PER_LINE, inp, lastII);
					return arr;
				}
				lineNum++;
			}
		}
		if (!(lineNum == arr->length() || (ii >= len && lineNum == arr->length() - 1)))
		{
			if (ii >= len)
				ii = len - 1;
			handleError(JsonLintType::FATAL_JSONL_NOT_ONE_DOC_PER_LINE, inp, ii);
			return arr;
		}
		if (!consumeInsignificantChars(inp))
			return arr;
	}
	return arr;
}

// ---------------------------------------------------------------------------------------------------------------
// IniFileParser

IniParserException::IniParserException(const QString& msg, QChar c, int pos, int line)
	: std::runtime_error(msg.toStdString()), message(msg), curChar(c), position(pos), lineNum(line + 1)
{
}

QString IniParserException::toString() const
{
	return QStringLiteral("%1 at line %2, position %3 (char %4)").arg(message).arg(lineNum).arg(position).arg(charDisplay(curChar));
}

JsonLint IniParserException::toJsonLint() const
{
	JsonLint l;
	l.lintType = JsonLintType::FATAL_UNSPECIFIED_ERROR;
	l.pos = position;
	l.curChar = curChar;
	l.param1 = message;
	return l;
}

JNodePtr IniFileParser::parse(const QString& inp)
{
	_ii = 0;
	_lineNum = 0;
	_utf8ExtraBytes = 0;
	comments.clear();
	const int len = static_cast<int>(inp.size());
	JNodePtr doc = JNode::object(0);
	while (_ii < len)
	{
		consumeInsignificantChars(inp);
		if (_ii >= len)
			break; // NPLX: upstream reads past the end here
		QChar c = inp.at(_ii++);
		if (c != QLatin1Char('['))
			throw IniParserException(QStringLiteral("Expected section header"), c, _ii, _lineNum);
		const int startOfHeader = _ii;
		const int headerStartUtf8 = _ii - 1 + _utf8ExtraBytes;
		int endOfHeader = -1;
		bool finished = false;
		while (_ii < len && !finished)
		{
			c = inp.at(_ii);
			switch (c.unicode())
			{
			case ']':
				endOfHeader = _ii;
				break;
			case ' ':
			case '\t':
			case '\r':
				break;
			case '\n':
				_ii++;
				_lineNum++;
				if (endOfHeader < 0)
					throw IniParserException(QStringLiteral("Opening '[' and closing ']' of section header were not on the same line"), c, headerStartUtf8 - 1, _lineNum);
				finished = true;
				continue;
			default:
				if (isJson5Whitespace(c))
				{
					_utf8ExtraBytes += extraUtf8Bytes(c);
					break;
				}
				if (endOfHeader > 0)
					throw IniParserException(QStringLiteral("Non-whitespace between end of section header and end of header line"), QLatin1Char('['), headerStartUtf8 - 1, _lineNum);
				_utf8ExtraBytes += extraUtf8Bytes(c);
				break;
			}
			_ii++;
		}
		if (endOfHeader < 0)
			throw IniParserException(QStringLiteral("Opening '[' and closing ']' of section header were not on the same line"), c, headerStartUtf8 - 1, _lineNum);
		const QString header = inp.mid(startOfHeader, endOfHeader - startOfHeader);
		if (doc->objIndex(header) >= 0)
			throw IniParserException(QStringLiteral("Document has duplicate section header [%1]").arg(header), c, headerStartUtf8 - 1, _lineNum);
		JNodePtr section = parseSection(inp, header);
		section->position = headerStartUtf8;
		doc->set(header, section);
	}
	return doc;
}

JNodePtr IniFileParser::parseSection(const QString& inp, const QString& header)
{
	JNodePtr section = JNode::object(0);
	while (_ii < inp.size())
	{
		const int indent = consumeInsignificantChars(inp);
		const int keyStartUtf8 = utf8Pos();
		if (_ii >= inp.size())
			break;
		const QChar c = inp.at(_ii);
		if (c == QLatin1Char('['))
			break;
		auto kv = parseKeyValuePair(inp, indent);
		if (section->objIndex(kv.first) >= 0)
			throw IniParserException(QStringLiteral("Section [%1] has duplicate key \"%2\"").arg(header, kv.first), c, keyStartUtf8, _lineNum);
		section->set(kv.first, kv.second);
	}
	return section;
}

std::pair<QString, JNodePtr> IniFileParser::parseKeyValuePair(const QString& inp, int keyIndent)
{
	const int len = static_cast<int>(inp.size());
	if (_ii >= len)
		throw IniParserException(QStringLiteral("EOF when expecting key-value pair"), inp.at(len - 1), len - 1, _lineNum);
	const int startOfKey = _ii;
	const QChar startC = inp.at(_ii);
	const int keyStartUtf8 = utf8Pos();
	int endOfKey = _ii;
	bool foundSep = false;
	bool done = false;
	while (_ii < len && !done)
	{
		const QChar c = inp.at(_ii);
		switch (c.unicode())
		{
		case '=':
		case ':':
			foundSep = true;
			break;
		case ' ':
		case '\t':
		case '\r':
			break;
		case '\n':
			if (!foundSep)
				throw IniParserException(QStringLiteral("No '=' or ':' on same line as key"), startC, keyStartUtf8, _lineNum);
			done = true;
			continue;
		default:
			if (isJson5Whitespace(c))
			{
				_utf8ExtraBytes += extraUtf8Bytes(c);
				break;
			}
			if (foundSep)
			{
				done = true;
				continue;
			}
			_utf8ExtraBytes += extraUtf8Bytes(c);
			endOfKey = _ii;
			break;
		}
		_ii++;
	}
	const QString key = inp.mid(startOfKey, endOfKey + 1 - startOfKey);
	const int startOfValue = _ii;
	int endOfValue = _ii;
	while (_ii < len)
	{
		const int lineStart = _ii;
		consumeLine(inp);
		endOfValue = endOfPreviousLine(inp, _ii, lineStart);
		const int indent = consumeToIndent(inp);
		if (_ii < len)
		{
			if (indent > keyIndent)
			{
				const QChar c = inp.at(_ii);
				if (c == QLatin1Char(';') || c == QLatin1Char('#'))
					break;
			}
			else
				break;
		}
	}
	const QString value = inp.mid(startOfValue, endOfValue - startOfValue);
	if (key.contains(QLatin1Char('=')) || key.contains(QLatin1Char(':')))
		throw IniParserException(QStringLiteral("Invalid key is empty or contains ':' or '='"), charAt(inp, startOfValue), startOfValue, _lineNum);
	return {key, JNode::string(value, keyStartUtf8)};
}

int IniFileParser::consumeInsignificantChars(const QString& inp)
{
	int indent = 0;
	while (_ii < inp.size())
	{
		const QChar c = inp.at(_ii);
		switch (c.unicode())
		{
		case '\n':
			_lineNum++;
			_ii++;
			indent = 0;
			break;
		case ';':
		case '#':
		{
			const int commentStartUtf8 = utf8Pos();
			const int contentStart = _ii + 1;
			consumeLine(inp);
			const int contentEnd = endOfPreviousLine(inp, _ii, contentStart);
			comments.push_back({inp.mid(contentStart, contentEnd - contentStart), false, commentStartUtf8});
			indent = 0;
			break;
		}
		default:
			if (c == QLatin1Char(' ') || c == QLatin1Char('\t') || c == QLatin1Char('\r') || isJson5Whitespace(c))
			{
				indent++;
				_ii++;
				_utf8ExtraBytes += extraUtf8Bytes(c);
				break;
			}
			return indent;
		}
	}
	return 0;
}

void IniFileParser::consumeLine(const QString& inp)
{
	while (_ii < inp.size())
	{
		const QChar c = inp.at(_ii++);
		if (c == QLatin1Char('\n'))
		{
			_lineNum++;
			return;
		}
		_utf8ExtraBytes += extraUtf8Bytes(c);
	}
}

int IniFileParser::consumeToIndent(const QString& inp)
{
	int indent = 0;
	while (_ii < inp.size())
	{
		const QChar c = inp.at(_ii);
		if (c == QLatin1Char('\n'))
		{
			_ii++;
			_lineNum++;
			return 0;
		}
		if (c == QLatin1Char(' ') || c == QLatin1Char('\t') || c == QLatin1Char('\r'))
		{
		}
		else if (isJson5Whitespace(c))
			_utf8ExtraBytes += extraUtf8Bytes(c);
		else
			return indent;
		_ii++;
		indent++;
	}
	return 0;
}

// ---------------------------------------------------------------------------------------------------------------
// YamlDumper

namespace
{
QString escapeBackslash(const QString& s, bool key)
{
	QString sb = QStringLiteral("\"");
	for (const QChar c : s)
	{
		switch (c.unicode())
		{
		case 0: sb += QLatin1String("\\0"); break;
		case '\n': sb += QLatin1String("\\n"); break;
		case '\t': sb += QLatin1String("\\\\t"); break;
		case '\\': sb += QLatin1String("\\\\"); break;
		case '"': sb += QLatin1String("\\\""); break;
		case '\'': sb += key ? QLatin1String("''") : QLatin1String("\\'"); break;
		case 0x0c: sb += QLatin1String("\\\\f"); break;
		case 0x08: sb += QLatin1String("\\\\b"); break;
		default: sb += c;
		}
	}
	return sb + QLatin1Char('"');
}

QString yamlKeyRepr(const QString& k)
{
	if (parseDotNetDouble(k))
		return QLatin1Char('\'') + k + QLatin1Char('\'');
	static const QRegularExpression forbidden(QStringLiteral("[\\t :\\x00]"));
	if (forbidden.match(k).hasMatch())
		return escapeBackslash(k, true);
	return k;
}

QString yamlValRepr(const JNode& v)
{
	switch (v.type)
	{
	case Dtype::NULL_:
		return QStringLiteral("null");
	case Dtype::BOOL:
		return v.boolValue ? QStringLiteral("True") : QStringLiteral("False");
	case Dtype::INT:
		return QString::number(v.intValue);
	case Dtype::FLOAT:
		if (std::isinf(v.floatValue))
			return v.floatValue > 0 ? QStringLiteral(".inf") : QStringLiteral("-.inf");
		if (std::isnan(v.floatValue))
			return QStringLiteral(".nan");
		return doubleToString(v.floatValue);
	case Dtype::STR:
	{
		const QString& s = v.strValue;
		if (parseDotNetDouble(s))
			return QLatin1Char('\'') + s + QLatin1Char('\'');
		if (!s.isEmpty() && (s.front() == QLatin1Char(' ') || s.back() == QLatin1Char(' ')))
			return QLatin1Char('"') + s + QLatin1Char('"');
		static const QRegularExpression backslash(QStringLiteral("[\\\\:\"'\\r\\t\\n\\f\\x08\\x00]"));
		if (backslash.match(s).hasMatch())
			return escapeBackslash(s, false);
		return s;
	}
	default:
		return v.toString();
	}
}

void buildYaml(QString& sb, const JNode& tok, int depth, int indent)
{
	const QString indentSpace(indent * depth, QLatin1Char(' '));
	if (tok.isObject())
	{
		if (tok.obj.empty())
		{
			sb += indentSpace + QStringLiteral("{}\n");
			return;
		}
		for (const auto& [k, v] : tok.obj)
		{
			if (v->isIterable())
			{
				sb += indentSpace + yamlKeyRepr(k) + QStringLiteral(":\n");
				buildYaml(sb, *v, depth + 1, indent);
			}
			else
				sb += indentSpace + yamlKeyRepr(k) + QStringLiteral(": ") + yamlValRepr(*v) + QLatin1Char('\n');
		}
	}
	else if (tok.isArray())
	{
		if (tok.arr.empty())
		{
			sb += indentSpace + QStringLiteral("[]\n");
			return;
		}
		for (const JNodePtr& child : tok.arr)
		{
			if (child->isIterable())
			{
				sb += indentSpace + QStringLiteral("-\n");
				buildYaml(sb, *child, depth + 1, indent);
			}
			else
				sb += indentSpace + QStringLiteral("- ") + yamlValRepr(*child) + QLatin1Char('\n');
		}
	}
	else
		sb += yamlValRepr(tok) + QLatin1Char('\n');
}
} // namespace

QString dumpYaml(const JNode& json, int indent)
{
	QString sb;
	buildYaml(sb, json, 0, indent);
	return sb;
}
} // namespace jt
