// JSON Tools for NotePadLX: RemesPath's nodes, lexer and parser. See JtRemesPath.h.
// Copyright (c) 2022 Mark Johnston Olson. Apache License 2.0, see LICENSE.

#include "JtRemesPath.h"

#include <QSet>

#include <algorithm>
#include <cmath>
#include <limits>

namespace jt
{
namespace
{
QString q(const char* s) { return QString::fromUtf8(s); }

const std::vector<std::pair<int, QString>>& dtypeStrings()
{
	static const std::vector<std::pair<int, QString>> v = {{T::SCALAR, q("scalar")}, {T::ITERABLE, q("iterable")}, {T::NUM, q("numeric")},
		{T::ARR, q("array")}, {T::BOOL, q("boolean")}, {T::FLOAT, q("float")}, {T::INT, q("integer")}, {T::NUL, q("null")}, {T::OBJ, q("object")},
		{T::STR, q("string")}, {T::UNKNOWN, q("unknown")}, {T::SLICE, q("slice")}, {T::REGEX, q("regex")}};
	return v;
}

bool isCur(const JNodePtr& n) { return n && n->kind() == KindCurJson; }
const JFunc& funcOf(const JNodePtr& n) { return static_cast<const CurJson&>(*n).function; }
JNodePtr makeCur(int type, JFunc f) { return std::make_shared<CurJson>(type, std::move(f)); }
bool isIt(const JNodePtr& n) { return typeOf(n) & T::ITERABLE; }

QString typeWord(const JNode& n)
{
	return n.isObject() ? q("JSON object") : n.isArray() ? q("JSON array") : q("JSON scalar");
}

[[noreturn]] void castError(const QString& target, const JNode& n)
{
	throw RemesPathError(q("When a %1 was expected, instead got a %2.").arg(target, typeWord(n)));
}
} // namespace

QString formatDtype(int type)
{
	QStringList parts;
	for (const auto& [t, name] : dtypeStrings())
		if (t == type)
			return name;
	for (const auto& [t, name] : dtypeStrings())
		if ((type & t) == t)
		{
			parts << name;
			type -= t;
		}
	return parts.join(QLatin1Char('|'));
}

QString markLocationOfSyntaxError(const QString& query, int pos, const QString& msg)
{
	if (query.isEmpty())
		return q("Error: query is empty or contains only whitespace");
	pos = std::clamp(pos, 0, static_cast<int>(query.size()) - 1);
	return q("Syntax error at position %1: ").arg(pos) + msg + q("\r\n") + query.left(pos) + q(">>>HERE>>>") + query.mid(pos);
}

QString prettifyException(const std::exception& ex)
{
	if (const auto* e = dynamic_cast<const RemesPathError*>(&ex))
		return e->message;
	return QString::fromUtf8(ex.what());
}

// ---------------------------------------------------------------------------------------------------------------
// regular expressions

Regex makeRegex(const QString& pattern, bool multiline, bool ignoreCase)
{
	QRegularExpression::PatternOptions o = QRegularExpression::UseUnicodePropertiesOption;
	if (multiline)
		o |= QRegularExpression::MultilineOption;
	if (ignoreCase)
		o |= QRegularExpression::CaseInsensitiveOption;
	// \uXXXX is .NET's, \x{XXXX} is PCRE's
	QString p;
	for (qsizetype i = 0; i < pattern.size(); i++)
	{
		if (pattern.at(i) == QLatin1Char('\\') && i + 1 < pattern.size())
		{
			bool ok = false;
			if (pattern.at(i + 1) == QLatin1Char('u') && i + 5 < pattern.size() + 0)
				pattern.mid(i + 2, 4).toInt(&ok, 16);
			if (ok)
			{
				p += q("\\x{") + pattern.mid(i + 2, 4) + QLatin1Char('}');
				i += 5;
				continue;
			}
			p += pattern.at(i);
			p += pattern.at(++i);
			continue;
		}
		p += pattern.at(i);
	}
	auto re = std::make_shared<QRegularExpression>(p, o);
	if (!re->isValid())
		throw RemesPathError(q("Invalid regular expression \"%1\": %2 (at position %3)").arg(pattern, re->errorString()).arg(re->patternErrorOffset()));
	return re;
}

bool regexIsMatch(const Regex& re, const QString& s)
{
	return re->match(s).hasMatch();
}

QString regexEscape(const QString& s)
{
	QString r;
	for (const QChar c : s)
	{
		switch (c.unicode())
		{
		case '\n': r += q("\\n"); break;
		case '\r': r += q("\\r"); break;
		case '\t': r += q("\\t"); break;
		case '\f': r += q("\\f"); break;
		default:
			if (QStringLiteral("\\*+?|{[()^$.# ").contains(c))
				r += QLatin1Char('\\');
			r += c;
		}
	}
	return r;
}

QString regexReplace(const QRegularExpression& re, const QString& s, const QString& repl)
{
	const QStringList names = re.namedCaptureGroups();
	const int groups = re.captureCount();
	QString out;
	qsizetype last = 0;
	auto it = re.globalMatch(s);
	while (it.hasNext())
	{
		const QRegularExpressionMatch m = it.next();
		out += QStringView(s).mid(last, m.capturedStart() - last);
		last = m.capturedEnd();
		for (qsizetype i = 0; i < repl.size(); i++)
		{
			const QChar c = repl.at(i);
			if (c != QLatin1Char('$') || i + 1 >= repl.size())
			{
				out += c;
				continue;
			}
			const QChar n = repl.at(i + 1);
			if (n >= QLatin1Char('0') && n <= QLatin1Char('9'))
			{
				// the longest number that is a group
				int num = 0, best = -1;
				qsizetype end = i + 1, j = i + 1;
				while (j < repl.size() && repl.at(j) >= QLatin1Char('0') && repl.at(j) <= QLatin1Char('9') && num < 100000)
				{
					num = num * 10 + repl.at(j++).digitValue();
					if (num <= groups)
					{
						best = num;
						end = j;
					}
				}
				if (best >= 0)
				{
					out += m.captured(best);
					i = end - 1;
					continue;
				}
				out += c;
				continue;
			}
			if (n == QLatin1Char('{'))
			{
				const qsizetype close = repl.indexOf(QLatin1Char('}'), i);
				const QString name = close < 0 ? QString() : repl.mid(i + 2, close - i - 2);
				bool isNum = false;
				const int num = name.toInt(&isNum);
				const int group = isNum ? (num <= groups ? num : -1) : name.isEmpty() ? -1 : static_cast<int>(names.indexOf(name));
				if (group >= 0)
				{
					out += m.captured(group);
					i = close;
					continue;
				}
				out += c;
				continue;
			}
			i++;
			switch (n.unicode())
			{
			case '$': out += c; break;
			case '&': out += m.captured(0); break;
			case '`': out += QStringView(s).left(m.capturedStart()); break;
			case '\'': out += QStringView(s).mid(m.capturedEnd()); break;
			case '+': out += m.captured(groups); break;
			case '_': out += s; break;
			default:
				out += c;
				i--;
			}
		}
	}
	return out + QStringView(s).mid(last);
}

std::vector<int> sliceIndices(int len, const Slicer& slicer)
{
	std::optional<int> start = 0, stop = 0, stride = 1;
	if (slicer.size() == 1)
		stop = slicer[0];
	else if (slicer.size() >= 2)
	{
		start = slicer[0];
		stop = slicer[1];
		if (slicer.size() == 3)
			stride = slicer[2];
	}
	std::vector<int> out;
	if (len <= 0)
		return out;
	auto clampWithinLen = [len](int n, bool isStart) {
		if (n >= len)
			return isStart ? len - 1 : len;
		if (n < 0)
		{
			n += len;
			return n < 0 ? (isStart ? 0 : -1) : n;
		}
		return n;
	};
	int istart = 0, istop = 0, istride = 1;
	if (stride)
	{
		istride = *stride;
		if (istride == 0)
			throw RemesPathError(q("The stride parameter of a slice must be a non-zero integer, or must be left empty"));
		if (istride < 0)
		{
			if (start && *start < -len)
				return out;
			istart = start ? clampWithinLen(*start, true) : len - 1;
			istop = stop ? clampWithinLen(*stop, false) : -1;
		}
		else
		{
			if (start && *start >= len)
				return out;
			istart = start ? clampWithinLen(*start, true) : 0;
			istop = stop ? clampWithinLen(*stop, false) : len;
		}
	}
	else
	{
		istart = start ? clampWithinLen(*start, true) : 0;
		istop = stop ? clampWithinLen(*stop, false) : len;
	}
	if (istride < 0)
		for (qint64 i = istart; i > istop; i += istride)
			out.push_back(static_cast<int>(i));
	else
		for (qint64 i = istart; i < istop; i += istride)
			out.push_back(static_cast<int>(i));
	return out;
}

// ---------------------------------------------------------------------------------------------------------------
// values

namespace
{
double numValue(const JNode& n)
{
	return n.type == Dtype::INT ? static_cast<double>(n.intValue) : n.type == Dtype::FLOAT ? n.floatValue : (n.boolValue ? 1.0 : 0.0);
}
int compareDoubles(double a, double b)
{
	if (a < b)
		return -1;
	if (a > b)
		return 1;
	if (a == b)
		return 0;
	return std::isnan(a) ? (std::isnan(b) ? 0 : -1) : 1;
}
bool isNumType(Dtype t) { return bits(t) & T::NUM; }
} // namespace

int compareNodes(const JNode& a, const JNode& b)
{
	switch (a.type)
	{
	case Dtype::STR:
		if (b.type == Dtype::NULL_ || b.isIterable())
			return 1;
		if (b.type != Dtype::STR)
			throw std::invalid_argument("Object must be of type String.");
		return compareStrings(a.strValue, b.strValue);
	case Dtype::INT:
	case Dtype::FLOAT:
	case Dtype::BOOL:
		if (!isNumType(b.type))
			throw std::invalid_argument("Can't compare numbers to non-numbers");
		return compareDoubles(numValue(a), numValue(b));
	case Dtype::NULL_:
		if (!(b.type == Dtype::NULL_ || b.isIterable()))
			throw std::invalid_argument("Cannot compare null to non-null");
		return 0;
	case Dtype::ARR:
	case Dtype::OBJ: throw std::invalid_argument("Cannot compare JArrays or JObjects");
	default: throw std::invalid_argument("Cannot compare JNodes of type " + formatDtype(bits(a.type)).toStdString());
	}
}

void sortNodes(std::vector<JNodePtr>& v)
{
	std::vector<JNodePtr> copy = v; // a comparison that throws leaves v as it was
	std::stable_sort(copy.begin(), copy.end(), [](const JNodePtr& a, const JNodePtr& b) { return compareNodes(*a, *b) < 0; });
	v = std::move(copy);
}

const JNode& asArray(const JNodePtr& n)
{
	if (!n->isArray())
		castError(q("JSON array"), *n);
	return *n;
}

const JNode& asObject(const JNodePtr& n)
{
	if (!n->isObject())
		castError(q("JSON object"), *n);
	return *n;
}

const QString& asString(const JNodePtr& n)
{
	if (n->type != Dtype::STR)
		throw RemesPathError(q("When a string was expected, instead got a value of type %1.").arg(formatDtype(typeOf(n))));
	return n->strValue;
}

double convertToDouble(const JNode& n)
{
	switch (n.type)
	{
	case Dtype::INT:
	case Dtype::FLOAT:
	case Dtype::BOOL: return numValue(n);
	case Dtype::STR:
		if (const auto d = parseDotNetDouble(n.strValue))
			return *d;
		throw RemesPathError(q("Input string was not in a correct format."));
	default: return 0;
	}
}

qint64 convertToInt64(const JNode& n)
{
	switch (n.type)
	{
	case Dtype::INT: return n.intValue;
	case Dtype::BOOL: return n.boolValue;
	case Dtype::FLOAT:
	{
		const double r = std::nearbyint(n.floatValue); // half to even
		if (!(r >= -9223372036854775808.0 && r < 9223372036854775808.0))
			throw RemesPathError(q("Value was either too large or too small for an Int64."));
		return static_cast<qint64>(r);
	}
	case Dtype::STR:
	{
		bool ok = false;
		const qint64 v = n.strValue.trimmed().toLongLong(&ok);
		if (!ok)
			throw RemesPathError(q("Input string was not in a correct format."));
		return v;
	}
	default: return 0;
	}
}

int convertToInt32(const JNode& n)
{
	const qint64 v = convertToInt64(n);
	if (v < std::numeric_limits<int>::min() || v > std::numeric_limits<int>::max())
		throw RemesPathError(q("Value was either too large or too small for an Int32."));
	return static_cast<int>(v);
}

bool toBool(const JNodePtr& n)
{
	switch (n->type)
	{
	case Dtype::BOOL: return n->boolValue;
	case Dtype::INT: return n->intValue != 0;
	case Dtype::FLOAT: return n->floatValue != 0;
	case Dtype::STR: return !n->strValue.isEmpty();
	case Dtype::ARR:
	case Dtype::OBJ: return n->length() > 0;
	case Dtype::NULL_: return false;
	case Dtype::REGEX: return !static_cast<const JRegex&>(*n).regex->pattern().isEmpty();
	default: return true;
	}
}

JNodePtr tryParseNumber(const QString& s, int position)
{
	const int end = static_cast<int>(s.size());
	if (end == 0)
		return JNode::string(QString());
	const bool negative = s.at(0) == QLatin1Char('-');
	const int start = negative || s.at(0) == QLatin1Char('+') ? 1 : 0;
	const QStringView rest = QStringView(s).mid(start);
	if (rest == QLatin1String("Infinity"))
		return JNode::number(negative ? -std::numeric_limits<double>::infinity() : std::numeric_limits<double>::infinity(), position);
	if (rest == QLatin1String("NaN"))
		return JNode::number(std::numeric_limits<double>::quiet_NaN(), position);
	static const QRegularExpression hex(QStringLiteral("\\A0x([0-9a-fA-F]+)\\z"));
	static const QRegularExpression num(QStringLiteral("\\A[0-9]*(\\.[0-9]*)?([eE][+-]?[0-9]*)?\\z"));
	if (const auto m = hex.matchView(rest); m.hasMatch())
	{
		bool ok = false;
		const quint64 v = m.capturedView(1).toULongLong(&ok, 16);
		if (!ok)
			return JNode::string(s, position);
		const qint64 l = static_cast<qint64>(v);
		return JNode::integer(negative ? static_cast<qint64>(0 - v) : l, position);
	}
	const auto m = num.matchView(rest);
	if (rest.isEmpty() || !m.hasMatch())
		return JNode::string(s, position);
	if (m.capturedLength(1) <= 0 && m.capturedLength(2) <= 0)
	{
		bool ok = false;
		const qint64 l = s.toLongLong(&ok);
		if (ok)
			return JNode::integer(l, position);
	}
	if (const auto d = parseDotNetDouble(s))
		return JNode::number(*d, position);
	return JNode::string(s, position);
}

QString stringToBacktickString(const QString& s)
{
	QString r = QStringLiteral("`");
	for (const QChar c : s)
	{
		switch (c.unicode())
		{
		case '`': r += q("\\`"); break;
		case '\\': r += q("\\\\"); break;
		case '\n': r += q("\\n"); break;
		case '\t': r += q("\\t"); break;
		case '\r': r += q("\\r"); break;
		default: r += c;
		}
	}
	return r + QLatin1Char('`');
}

void ObjectBuilder::set(const QString& key, const JNodePtr& value)
{
	const auto it = _index.constFind(key);
	if (it != _index.constEnd())
	{
		node->obj[static_cast<size_t>(*it)].second = value;
		return;
	}
	_index.insert(key, static_cast<int>(node->obj.size()));
	node->obj.emplace_back(key, value);
}

JNodePtr ObjectBuilder::get(const QString& key) const
{
	const auto it = _index.constFind(key);
	return it == _index.constEnd() ? nullptr : node->obj[static_cast<size_t>(*it)].second;
}

// ---------------------------------------------------------------------------------------------------------------
// the nodes that only the parser makes

namespace
{
void mutateInto(JNode& n, const JNode& v)
{
	if (n.isArray())
		throw RemesPathError(q("Can't mutate an array."));
	if (n.isObject())
		throw RemesPathError(q("Can't mutate an object."));
	if (v.isIterable())
		throw RemesPathError(q("Can't convert a scalar to an array or object."));
	n.type = v.type;
	n.boolValue = v.boolValue;
	n.intValue = v.intValue;
	n.floatValue = v.floatValue;
	n.strValue = v.strValue;
}

class JMutator : public JNode
{
public:
	JMutator(JNodePtr s, JNodePtr m) : selector(std::move(s)), mutator(std::move(m)) { type = Dtype::UNKNOWN; }
	int kind() const override { return KindMutator; }
	JNodePtr operate(const JNodePtr& inp) const
	{
		const JNodePtr selected = isCur(selector) ? funcOf(selector)(inp) : selector;
		auto mutate = [this](const JNodePtr& v) {
			const JNodePtr n = isCur(mutator) ? funcOf(mutator)(v) : mutator;
			mutateInto(*v, *n);
		};
		if (selected->isObject())
			for (const auto& kv : selected->obj)
				mutate(kv.second);
		else if (selected->isArray())
			for (const JNodePtr& v : selected->arr)
				mutate(v);
		else
			mutate(selected);
		return inp;
	}
	JNodePtr selector, mutator;
};

enum class Assignment
{
	INVALID,
	NORMAL,
	LOOP
};

class VarAssign : public JNode
{
public:
	VarAssign(const QString& n, const JNodePtr& json, int declaration, Assignment a, bool ofInput)
		: name(n), assignment(a), indexOfDeclaration(declaration), value(json), original(isCur(json) ? json : json->copy()), isFunctionOfInput(ofInput)
	{
		type = Dtype::UNKNOWN;
	}
	int kind() const override { return KindVarAssign; }
	JNodePtr initialValue(bool isCompiling)
	{
		const bool needsReset = !isCur(value) && isFunctionOfInput;
		if (needsReset && !isCompiling)
			value = original->copy();
		if (needsReset)
			return makeCur(typeOf(value), [v = value](const JNodePtr&) { return v; });
		return value;
	}
	QString name;
	Assignment assignment;
	int indexOfDeclaration;
	int indexOfLoopEnd = INT_MAX;
	JNodePtr value, original;
	bool isFunctionOfInput;
};

class LoopEnd : public JNode
{
public:
	int kind() const override { return KindLoopEnd; }
};

class QueryContext : public JNode, public std::enable_shared_from_this<QueryContext>
{
public:
	QueryContext() { type = Dtype::UNKNOWN; }
	int kind() const override { return KindContext; }

	int indexInStatements = 0;
	bool isDeterministic = true;
	bool mutatesInput = false;

	JNodePtr operate(const JNodePtr& inp)
	{
		initializeGlobals();
		struct Resetter
		{
			QueryContext* c;
			~Resetter() { c->reset(); }
		} resetter{this};
		return evaluate(inp, 0, static_cast<int>(_statements.size()));
	}
	void addStatement(const JNodePtr& s)
	{
		_statements.push_back(s);
		indexInStatements = static_cast<int>(_statements.size());
		if (s->kind() == KindVarAssign)
		{
			auto& va = static_cast<VarAssign&>(*s);
			if (va.assignment == Assignment::LOOP)
				_loops.push_back(&va);
			_locals[va.name] = va.initialValue(true);
		}
		else if (s->kind() == KindLoopEnd)
		{
			if (_loops.empty())
				throw RemesPathError(q("No loop variable was assigned when a LoopEnd was created"));
			_loops.back()->indexOfLoopEnd = indexInStatements;
			_loops.pop_back();
		}
		else if (s->kind() == KindMutator)
			mutatesInput = true;
	}
	JNodePtr variable(int tokenIndex, const QString& name) // null: there is no such variable
	{
		const auto it = _locals.find(name);
		if (it == _locals.end())
			return nullptr;
		if (!it->second)
			throw RemesPathError(q("Variable named \"%1\" was referenced in statement %2, but was not declared yet").arg(name).arg(indexInStatements + 1));
		if (isCur(it->second))
		{
			_references.push_back(tokenIndex);
			return makeCur(typeOf(it->second), [this, name](const JNodePtr&) {
				const auto c = _cached.find(name);
				if (c == _cached.end())
					throw RemesPathError(q("The variable \"%1\" has no value yet").arg(name));
				return c->second;
			});
		}
		return it->second;
	}
	bool anyVariableReferencedInRange(int start, int end) const
	{
		return std::any_of(_references.begin(), _references.end(), [&](int x) { return x >= start && x < end; });
	}
	JNodePtr query()
	{
		if (_statements.empty())
			throw RemesPathError(q("Empty query"));
		if (_statements.size() == 1 && _statements[0]->kind() != KindVarAssign)
		{
			const JNodePtr first = _statements[0];
			if (isCur(first))
				return makeCur(typeOf(first), [f = funcOf(first)](const JNodePtr& x) {
					initializeGlobals();
					return f(x);
				});
			return first;
		}
		reset();
		return shared_from_this();
	}

private:
	JNodePtr assign(VarAssign& va, const JNodePtr& inp)
	{
		const JNodePtr v = va.initialValue(false);
		_locals[va.name] = nullptr;
		JNodePtr cached;
		if (isCur(v))
			_cached[va.name] = cached = funcOf(v)(inp);
		_locals[va.name] = v;
		return cached ? cached : v;
	}
	void loop(const VarAssign& va, const JNodePtr& inp)
	{
		const auto it = _cached.find(va.name);
		if (it == _cached.end())
			throw RemesPathError(q("The loop variable \"%1\" has no value").arg(va.name));
		const JNodePtr over = it->second;
		if (!over->isArray())
			throw RemesPathError(q("Loop variable named %1 must be an array, but got type %2").arg(va.name, formatDtype(typeOf(over))));
		const int end = std::min(va.indexOfLoopEnd, static_cast<int>(_statements.size()));
		const int start = va.indexOfDeclaration + 1;
		if (start >= end || over->arr.empty())
		{
			indexInStatements = end;
			return;
		}
		const std::vector<JNodePtr> children = over->arr;
		for (const JNodePtr& child : children)
		{
			_cached[va.name] = child;
			evaluate(inp, start, end);
		}
	}
	JNodePtr evaluate(const JNodePtr& inp, int start, int end)
	{
		JNodePtr last;
		indexInStatements = start;
		while (indexInStatements < end)
		{
			const JNodePtr s = _statements[static_cast<size_t>(indexInStatements)];
			if (s->kind() == KindVarAssign)
			{
				auto& va = static_cast<VarAssign&>(*s);
				last = assign(va, inp);
				if (va.assignment == Assignment::LOOP)
					loop(va, inp);
				else
					indexInStatements++;
				continue;
			}
			if (s->kind() != KindLoopEnd)
				last = RemesParser::canOperate(s) ? RemesParser::operate(s, inp) : s;
			indexInStatements++;
		}
		return last;
	}
	void reset()
	{
		for (auto& kv : _locals)
			kv.second = nullptr;
		_cached.clear();
	}

	std::vector<JNodePtr> _statements;
	std::map<QString, JNodePtr> _locals, _cached;
	std::vector<VarAssign*> _loops;
	std::vector<int> _references;
};
} // namespace

QString describeNode(const JNode& n)
{
	switch (n.kind())
	{
	case KindCurJson: return q("CurJson(type = %1)").arg(formatDtype(bits(n.type)));
	case KindRegex: return stringToBacktickString(static_cast<const JRegex&>(n).regex->pattern()).prepend(QLatin1Char('g'));
	case KindSlicer: return q("slice");
	case KindMutator: return q("JMutator");
	case KindVarAssign: return q("VarAssign(name = \"%1\")").arg(static_cast<const VarAssign&>(n).name);
	case KindLoopEnd: return q("LoopEnd()");
	case KindContext: return q("JQueryContext");
	default: return n.toString();
	}
}

// ---------------------------------------------------------------------------------------------------------------
// lexer

namespace
{
struct Tok
{
	enum Kind
	{
		Char,
		Node,
		Bin,
		Un,
		Uqs
	} kind = Char;
	QChar c;
	JNodePtr node;
	BinopPtr binop;
	const UnaryOp* unop = nullptr;
	QString str; // Uqs

	bool is(char ch) const { return kind == Char && c == QLatin1Char(ch); }
	QString describe() const
	{
		switch (kind)
		{
		case Char: return QString(c);
		case Node: return describeNode(*node);
		case Bin: return q("Binop(\"%1\")").arg(binop->name);
		case Un: return q("UnaryOp(\"%1\")").arg(unop->name);
		default: return strToString(str, true);
		}
	}
};
Tok charTok(QChar c)
{
	Tok t;
	t.c = c;
	return t;
}
Tok nodeTok(const JNodePtr& n)
{
	Tok t;
	t.kind = Tok::Node;
	t.node = n;
	return t;
}
Tok uqsTok(const QString& s)
{
	Tok t;
	t.kind = Tok::Uqs;
	t.str = s;
	return t;
}

[[noreturn]] void lexerError(int pos, const QString& query, const QString& msg)
{
	throw RemesPathError(markLocationOfSyntaxError(query, pos, msg));
}

const QRegularExpression& tokenRegex()
{
	static const QRegularExpression re(QStringLiteral("(@)|(0x[0-9a-fA-F]+)|(0|[1-9][0-9]*)(\\.[0-9]*)?([eE][-+]?[0-9]+)?|(\\.[0-9]+(?:[eE][-+]?[0-9]+)?)|(->)|"
													 "(&|\\||\\^|=~|[!=]=|<=?|>=?|\\+|-|//?|%|\\*\\*?)|([,\\[\\]\\(\\)\\{\\}\\.:=!;])|"
													 "([gjf]?(?<!\\\\)`(?:\\\\\\\\|\\\\`|[^`\\r\\n])*`)|(")
			+ unquotedStartPattern() + QStringLiteral("(?:[\\p{Mn}\\p{Mc}\\p{Nd}\\p{Pc}\\x{200c}\\x{200d}]|") + unquotedStartPattern()
			+ QStringLiteral(")*)|\\#([^\\n]*)(?:\\n|\\z)|(\\S+)"),
		QRegularExpression::UseUnicodePropertiesOption);
	return re;
}

JNodePtr parseDoubleToken(const QString& s)
{
	bool overflow = false;
	if (const auto d = parseDotNetDouble(s, &overflow))
		return JNode::number(*d);
	throw RemesPathError(overflow ? q("Value was either too large or too small for a Double.") : q("Input string was not in a correct format."));
}

Tok parseUnquotedString(const QString& unquoted)
{
	const QString s = unescapeUnquotedKey(unquoted);
	if (s == QLatin1String("null"))
		return nodeTok(JNode::null());
	if (s == QLatin1String("NaN"))
		return nodeTok(JNode::number(std::numeric_limits<double>::quiet_NaN()));
	if (s == QLatin1String("Infinity"))
		return nodeTok(JNode::number(std::numeric_limits<double>::infinity()));
	if (s == QLatin1String("true") || s == QLatin1String("false"))
		return nodeTok(JNode::boolean(s.size() == 4));
	const auto u = unaryOps().find(s);
	if (u != unaryOps().end())
	{
		Tok t;
		t.kind = Tok::Un;
		t.unop = &u->second;
		return t;
	}
	return uqsTok(s);
}

std::vector<Tok> tokenize(const QString& query);

void tokenizeFString(std::vector<Tok>& toks, const QString& f, const QString& query, int startIndex)
{
	const int len = static_cast<int>(f.size());
	toks.push_back(uqsTok(q("s_cat")));
	toks.push_back(charTok(QLatin1Char('(')));
	int lastOpen = 0;
	bool inside = false;
	QString sb;
	auto unmatched = [&]() { lexerError(startIndex + lastOpen, query, q("unmatched '{' in f-string")); };
	for (int i = 0; i < len; i++)
	{
		const QChar c = f.at(i);
		switch (c.unicode())
		{
		case '{':
			if (i == len - 1)
			{
				if (!inside)
					lastOpen = i;
				unmatched();
			}
			if (f.at(i + 1) == QLatin1Char('{'))
			{
				sb += c;
				i++;
				break;
			}
			if (inside)
				unmatched();
			lastOpen = i;
			inside = true;
			if (!sb.isEmpty())
			{
				toks.push_back(nodeTok(JNode::string(sb)));
				toks.push_back(charTok(QLatin1Char(',')));
				sb.clear();
			}
			break;
		case '}':
			if (inside)
			{
				inside = false;
				const std::vector<Tok> inner = tokenize(sb);
				toks.insert(toks.end(), inner.begin(), inner.end());
				sb.clear();
				if (i < len - 1)
					toks.push_back(charTok(QLatin1Char(',')));
			}
			else if (i < len - 1 && f.at(i + 1) == QLatin1Char('}'))
			{
				sb += c;
				i++;
			}
			else
				lexerError(startIndex + i, query,
					q("'{' characters are not allowed in f-strings except to close an interpolated section or in the \"}}\" sequence that represents a literal '}' character."));
			break;
		case '=':
			if (inside)
				lexerError(startIndex + i, query, q("'=' tokens (signifying a mutation expression) are not allowed inside f-string interpolated sections"));
			sb += c;
			break;
		case ';':
			if (inside)
				lexerError(startIndex + i, query, q("';' tokens (signifying the end of a statement) are not allowed inside f-string interpolated sections"));
			sb += c;
			break;
		default: sb += c;
		}
	}
	if (inside)
		unmatched();
	if (!sb.isEmpty())
		toks.push_back(nodeTok(JNode::string(sb)));
	toks.push_back(charTok(QLatin1Char(')')));
}

std::vector<Tok> tokenize(const QString& query)
{
	std::vector<Tok> toks;
	std::vector<int> positions;
	auto it = tokenRegex().globalMatch(query);
	while (it.hasNext())
	{
		const QRegularExpressionMatch m = it.next();
		const QString value = m.captured(0);
		const int index = static_cast<int>(m.capturedStart());
		positions.push_back(index);
		int group = 1;
		while (group <= 13 && m.capturedStart(group) < 0)
			group++;
		switch (group)
		{
		case 1: toks.push_back(nodeTok(makeCur(T::UNKNOWN, [](const JNodePtr& x) { return x; }))); break;
		case 2:
		{
			bool ok = false;
			const quint64 v = value.mid(2).toULongLong(&ok, 16);
			if (!ok)
				throw RemesPathError(q("Value was either too large or too small for an Int64."));
			toks.push_back(nodeTok(JNode::integer(static_cast<qint64>(v))));
			break;
		}
		case 3:
		{
			bool ok = false;
			const qint64 v = value.toLongLong(&ok);
			toks.push_back(nodeTok(ok ? JNode::integer(v) : parseDoubleToken(value)));
			break;
		}
		case 6: toks.push_back(nodeTok(parseDoubleToken(value))); break;
		case 7: toks.push_back(charTok(QLatin1Char('>'))); break;
		case 8:
		{
			Tok t;
			t.kind = Tok::Bin;
			t.binop = binops().at(value);
			toks.push_back(t);
			break;
		}
		case 9: toks.push_back(charTok(value.at(0))); break;
		case 10:
		{
			const QChar starter = value.at(0);
			QString sb;
			bool escaped = false;
			for (qsizetype i = starter == QLatin1Char('`') ? 1 : 2; i < value.size() - 1; i++)
			{
				const QChar c = value.at(i);
				if (c == QLatin1Char('\\'))
				{
					if (escaped)
						sb += c;
					escaped = !escaped;
				}
				else if (c == QLatin1Char('`'))
				{
					if (!escaped)
						break;
					sb += c;
					escaped = false;
				}
				else if (escaped)
				{
					if (c == QLatin1Char('r'))
						sb += QLatin1Char('\r');
					else if (c == QLatin1Char('n'))
						sb += QLatin1Char('\n');
					else if (c == QLatin1Char('t'))
						sb += QLatin1Char('\t');
					else
					{
						sb += QLatin1Char('\\');
						sb += c;
					}
					escaped = false;
				}
				else
					sb += c;
			}
			if (starter == QLatin1Char('j'))
			{
				JsonParser parser(LoggerLevel::JSON5, false, false, false);
				toks.push_back(nodeTok(parser.parse(sb)));
			}
			else if (starter == QLatin1Char('g'))
				toks.push_back(nodeTok(std::make_shared<JRegex>(makeRegex(sb, true))));
			else if (starter == QLatin1Char('f'))
				tokenizeFString(toks, sb, query, index + 2);
			else
				toks.push_back(nodeTok(JNode::string(sb)));
			break;
		}
		case 11: toks.push_back(parseUnquotedString(value)); break;
		case 12: break; // a comment
		default: lexerError(index, query, q("Invalid token \"%1\"").arg(value));
		}
	}
	if (positions.empty())
		throw RemesPathError(markLocationOfSyntaxError(QString(), 0, QString()));
	for (const char* braces : {"()", "[]", "{}"})
	{
		int lastUnclosed = -1, unclosed = 0;
		for (size_t i = 0; i < toks.size(); i++)
		{
			const int pos = positions[std::min(i, positions.size() - 1)];
			if (toks[i].is(braces[0]))
			{
				if (++unclosed >= MAX_RECURSION_DEPTH)
					lexerError(pos, query, q("Maximum recursion depth (%1) in a RemesPath query reached").arg(MAX_RECURSION_DEPTH));
				if (unclosed == 1)
					lastUnclosed = pos;
			}
			else if (toks[i].is(braces[1]) && --unclosed < 0)
				lexerError(pos, query, q("Unmatched '%1'").arg(QLatin1Char(braces[1])));
		}
		if (unclosed > 0)
			lexerError(lastUnclosed, query, q("Unclosed '%1'").arg(QLatin1Char(braces[0])));
	}
	return toks;
}

// ---------------------------------------------------------------------------------------------------------------
// indexers

struct Item // what an indexer gives: a value, or a key and a value
{
	JNodePtr value;
	bool isPair = false;
	QString key;
};
using Items = std::vector<Item>;
using IndexFunc = std::function<Items(const JNodePtr&)>;

struct IndexEntry // of a varname list (string, regex) or of a slicer list (int, slice)
{
	enum Kind
	{
		Str,
		Rex,
		Int,
		Slice
	} kind = Str;
	QString str;
	Regex regex;
	int index = 0;
	Slicer slicer;
};

struct IndexerFunc
{
	IndexFunc idxr;
	bool hasOneOption = false, isProjection = false, isDict = false;
};

struct Indexer
{
	enum Kind
	{
		None,
		VarnameList,
		SlicerList,
		Star,
		Projection,
		Boolean
	} kind = None;
	std::vector<IndexEntry> children;
	IndexFunc projFunc;
	int returnType = T::UNKNOWN;
	JNodePtr boolean;
};

enum IndexerStart
{
	NOT_AN_INDEXER = 1,
	SQUAREBRACE = 2,
	CURLYBRACE = 4,
	DOT = 8,
	DOUBLEDOT = 16,
	DOUBLEDOT_SQUAREBRACE = 32,
	FORWARD_ARROW = 64,
	BANG_SQUAREBRACE = 128,
	BANG_DOT = 256,
	ANY_DOT_TYPE = DOT | DOUBLEDOT | BANG_DOT,
	PROJECTION = CURLYBRACE | FORWARD_ARROW,
	ANY_SQUAREBRACE_TYPE = BANG_SQUAREBRACE | SQUAREBRACE | DOUBLEDOT_SQUAREBRACE,
	ANY_BANG_TYPE = BANG_DOT | BANG_SQUAREBRACE,
	ANY_DOUBLEDOT_TYPE = DOUBLEDOT | DOUBLEDOT_SQUAREBRACE
};

bool entryMatches(const IndexEntry& e, const QString& key)
{
	return e.kind == IndexEntry::Str ? key == e.str : regexIsMatch(e.regex, key);
}

void recursiveIndex(const JNodePtr& x, QString path, QSet<QString>& visited, const std::vector<IndexEntry>& children, Items& out, int depth)
{
	if (depth > MAX_RECURSION_DEPTH)
		throw RemesPathError(q("Max recursion depth (%1) reached while recursively flattening iterable.").arg(MAX_RECURSION_DEPTH));
	if (x->isArray())
	{
		for (size_t i = 0; i < x->arr.size(); i++)
			recursiveIndex(x->arr[i], path + QLatin1Char(',') + QString::number(i), visited, children, out, depth + 1);
	}
	else if (x->isObject())
	{
		for (const IndexEntry& e : children)
		{
			if (path.isEmpty())
				path = e.kind == IndexEntry::Str ? e.str : e.regex->pattern();
			for (const auto& [k, v] : x->obj)
			{
				const QString newPath = path + QLatin1Char(',') + k;
				if (entryMatches(e, k))
				{
					if (!visited.contains(newPath))
						out.push_back({v, false, QString()});
					visited.insert(newPath);
				}
				else
					recursiveIndex(v, newPath, visited, children, out, depth + 1);
			}
		}
	}
}

void flattenRecursively(const JNodePtr& n, Items& out, int depth)
{
	if (depth > MAX_RECURSION_DEPTH)
		throw RemesPathError(q("Max recursion depth (%1) reached while recursively flattening iterable.").arg(MAX_RECURSION_DEPTH));
	auto one = [&](const JNodePtr& v) {
		if (isIt(v))
			flattenRecursively(v, out, depth + 1);
		else
			out.push_back({v, false, QString()});
	};
	for (const auto& kv : n->obj)
		one(kv.second);
	for (const JNodePtr& v : n->arr)
		one(v);
}

IndexFunc multiIndex(const std::vector<IndexEntry>& children, bool isVarnameList, bool isRecursive)
{
	if (isVarnameList && isRecursive)
		return [children](const JNodePtr& x) {
			Items out;
			QSet<QString> visited;
			recursiveIndex(x, QString(), visited, children, out, 0);
			return out;
		};
	if (isVarnameList)
		return [children](const JNodePtr& x) {
			Items out;
			const JNode& o = asObject(x);
			for (const IndexEntry& e : children)
			{
				if (e.kind == IndexEntry::Str)
				{
					if (const JNodePtr v = o.get(e.str))
						out.push_back({v, true, e.str});
				}
				else
					for (const auto& [k, v] : o.obj)
						if (regexIsMatch(e.regex, k))
							out.push_back({v, true, k});
			}
			return out;
		};
	if (isRecursive)
		throw RemesPathError(q("Recursive search for array indices and slices is not implemented"));
	return [children](const JNodePtr& x) {
		Items out;
		const JNode& a = asArray(x);
		const int len = a.length();
		for (const IndexEntry& e : children)
		{
			if (e.kind == IndexEntry::Slice)
			{
				for (const int i : sliceIndices(len, e.slicer))
					out.push_back({a.arr[static_cast<size_t>(i)], false, QString()});
			}
			else if (e.index < len && e.index >= -len)
				out.push_back({a.arr[static_cast<size_t>(e.index < 0 ? e.index + len : e.index)], false, QString()});
		}
		return out;
	};
}

IndexFunc negatedIndex(const std::vector<IndexEntry>& children, bool isVarnameList)
{
	if (isVarnameList)
		return [children](const JNodePtr& x) {
			Items out;
			for (const auto& [k, v] : asObject(x).obj)
				if (std::none_of(children.begin(), children.end(), [&key = k](const IndexEntry& e) { return entryMatches(e, key); }))
					out.push_back({v, true, k});
			return out;
		};
	return [children](const JNodePtr& x) {
		Items out;
		const JNode& a = asArray(x);
		const int len = a.length();
		std::vector<bool> removed(static_cast<size_t>(len));
		for (const IndexEntry& e : children)
		{
			if (e.kind == IndexEntry::Slice)
			{
				for (const int i : sliceIndices(len, e.slicer))
					removed[static_cast<size_t>(i)] = true;
			}
			else if (e.index < len && e.index >= -len)
				removed[static_cast<size_t>(e.index < 0 ? e.index + len : e.index)] = true;
		}
		for (size_t i = 0; i < removed.size(); i++)
			if (!removed[i])
				out.push_back({a.arr[i], false, QString()});
		return out;
	};
}

Items starIndex(const JNodePtr& x)
{
	Items out;
	if (x->isObject())
		for (const auto& [k, v] : x->obj)
			out.push_back({v, true, k});
	else
		for (const JNodePtr& v : asArray(x).arr)
			out.push_back({v, false, QString()});
	return out;
}

// hasOneOption and isDict depend on the input
Items booleanIndex(const JNodePtr& inds, const JNodePtr& x, bool& hasOneOption, bool& isDict)
{
	Items out;
	hasOneOption = false;
	const JNodePtr n = isCur(inds) ? funcOf(inds)(x) : inds;
	isDict = x->isObject();
	auto asBool = [](const JNodePtr& v) {
		if (v->type != Dtype::BOOL)
			throw RemesPathError(q("bool index contains non-booleans"));
		return v->boolValue;
	};
	auto checkLength = [&n, &x]() {
		if (n->length() != x->length())
			throw RemesPathError(q("bool index length %1 does not match object/array length %2.").arg(n->length()).arg(x->length()));
	};
	if (n->type == Dtype::BOOL)
	{
		if (!n->boolValue)
			return out;
		if (x->isArray())
			for (const JNodePtr& v : x->arr)
				out.push_back({v, false, QString()});
		else
		{
			hasOneOption = true;
			out.push_back({x, false, QString()});
		}
	}
	else if (n->isObject())
	{
		const JNode& o = asObject(x);
		checkLength();
		for (size_t i = 0; i < o.obj.size(); i++)
		{
			const auto& [k, v] = o.obj[i];
			// the keys are nearly always in the same order
			const JNodePtr b = n->obj[i].first == k ? n->obj[i].second : n->get(k);
			if (b && asBool(b))
				out.push_back({v, true, k});
		}
	}
	else if (n->isArray())
	{
		const JNode& a = asArray(x);
		checkLength();
		for (size_t i = 0; i < a.arr.size(); i++)
			if (asBool(n->arr[i]))
				out.push_back({a.arr[i], false, QString()});
	}
	return out;
}

int objectOrArrayEmpty(const JNodePtr& x)
{
	return x->isIterable() ? (x->length() == 0 ? 1 : 0) : 2;
}

struct IndexerSpec
{
	IndexerFunc f;
	JNodePtr boolean; // when it is a boolean index
};

JNodePtr applyIndexers(const JNodePtr& obj, const std::vector<IndexerSpec>& idxrs, size_t ii)
{
	const IndexerSpec& spec = idxrs[ii];
	bool hasOneOption = spec.f.hasOneOption, isDictIndexer = spec.f.isDict;
	Items items = spec.boolean ? booleanIndex(spec.boolean, obj, hasOneOption, isDictIndexer) : spec.f.idxr(obj);
	if (items.empty())
		return isDictIndexer ? JNode::object() : JNode::array();
	const bool isDict = items[0].isPair;
	auto collect = [&](int position) {
		if (isDict)
		{
			ObjectBuilder b(position);
			for (const Item& it : items)
				b.set(it.key, it.value);
			return b.node;
		}
		JNodePtr a = JNode::array(position);
		a->arr.reserve(items.size());
		for (const Item& it : items)
			a->arr.push_back(it.value);
		return a;
	};
	if (ii == idxrs.size() - 1)
		return hasOneOption ? items[0].value : collect(obj->position);
	if (spec.f.isProjection)
		return applyIndexers(!isDict && hasOneOption ? items[0].value : collect(0), idxrs, ii + 1);
	if (hasOneOption)
		return applyIndexers(items[0].value, idxrs, ii + 1);
	ObjectBuilder b(obj->position);
	JNodePtr a = JNode::array(obj->position);
	for (const Item& it : items)
	{
		const JNodePtr sub = applyIndexers(it.value, idxrs, ii + 1);
		if (objectOrArrayEmpty(sub) == 1)
			continue;
		if (isDict)
			b.set(it.key, sub);
		else
			a->arr.push_back(sub);
	}
	return isDict ? b.node : a;
}

// ---------------------------------------------------------------------------------------------------------------
// functions

JNodePtr applyArgFunction(const ArgFunction& fun, Args args)
{
	if (fun.conditionalExecution)
		args.push_back(makeCur(T::UNKNOWN, [](const JNodePtr& x) { return x; }));
	if (fun.maxArgs == 0)
	{
		if (!fun.isDeterministic)
			return makeCur(fun.type, [&fun](const JNodePtr&) { return fun.call({}); });
		return fun.call({});
	}
	if (fun.argsTransform)
		fun.argsTransform(args);
	const JNodePtr x = args[0];
	bool callables = isCur(x);
	const int outType = fun.outputType(x);
	std::vector<bool> resolve(args.size()); // the arguments that are functions of the input and that the function wants the value of
	for (size_t i = 0; i < args.size(); i++)
	{
		if (!isCur(args[i]))
			continue;
		callables = true;
		const bool canBeFunction = fun.typeOptions(static_cast<int>(i)) & T::FUNCTION;
		resolve[i] = !canBeFunction || (fun.conditionalExecution && i > 0 && i == args.size() - 1);
	}
	JFunc eval = [&fun, args = std::move(args), resolve](const JNodePtr& inp) -> JNodePtr {
		Args all = args;
		for (size_t i = 0; i < all.size(); i++)
			if (resolve[i])
				all[i] = funcOf(args[i])(inp);
		if (!fun.isVectorized || !all[0]->isIterable())
			return fun.call(all);
		const JNodePtr itbl = all[0];
		if (itbl->isObject())
		{
			JNodePtr out = JNode::object();
			out->obj.reserve(itbl->obj.size());
			for (const auto& [k, v] : itbl->obj)
			{
				all[0] = v;
				out->obj.emplace_back(k, fun.call(all));
			}
			return out;
		}
		JNodePtr out = JNode::array();
		out->arr.reserve(itbl->arr.size());
		for (const JNodePtr& v : itbl->arr)
		{
			all[0] = v;
			out->arr.push_back(fun.call(all));
		}
		return out;
	};
	if (callables)
		return makeCur(outType, std::move(eval));
	if (!fun.isDeterministic)
		return makeCur(fun.type, std::move(eval));
	return eval(nullptr);
}

// ---------------------------------------------------------------------------------------------------------------
// parser

struct BinopWithArgs
{
	BinopPtr binop;
	JNodePtr left, right;
	JNodePtr call() const { return binop->resolve(left, right); }
};

struct Operand // what is on the left of the next operator: a value, or an operator that still needs its right argument
{
	JNodePtr node;
	QString pendingBinop;
	bool isNull() const { return !node && pendingBinop.isEmpty(); }
};

Operand resolveStack(std::vector<BinopWithArgs>& bwas, std::vector<JNodePtr>& args)
{
	if (args.empty())
	{
		if (!bwas.empty())
			throw RemesPathError(q("Binop %1 with no left argument").arg(bwas.back().binop->name));
		return {};
	}
	auto pop = [&args]() {
		JNodePtr n = args.back();
		args.pop_back();
		return n;
	};
	while (true)
	{
		if (bwas.empty())
		{
			if (args.size() >= 2)
				throw RemesPathError(q("Two JNodes %1 and %2 with no binop in between").arg(describeNode(*args[0]), describeNode(*args[1])));
			return {args[0], {}};
		}
		BinopWithArgs& bwa = bwas.back();
		if (bwas.size() == 1)
		{
			if (!bwa.left)
				bwa.left = pop();
			if (!args.empty())
			{
				bwa.right = pop();
				const JNodePtr result = bwa.call();
				bwas.clear();
				return {result, {}};
			}
			return {nullptr, bwa.binop->name};
		}
		const JNodePtr last = pop();
		if (bwa.left)
		{
			bwa.right = last;
			args.push_back(bwa.call());
			bwas.pop_back();
			continue;
		}
		BinopWithArgs& left = bwas[bwas.size() - 2];
		if (bwa.binop->precedesLeft(left.binop->precedence))
		{
			bwa.left = last;
			return {nullptr, bwa.binop->name};
		}
		left.right = last;
		const JNodePtr leftResult = left.call();
		bwas.erase(bwas.end() - 2);
		args.push_back(leftResult);
	}
}

class Parser
{
public:
	explicit Parser(std::vector<Tok> toks) : _toks(std::move(toks)), _ctx(std::make_shared<QueryContext>()) {}

	JNodePtr parse()
	{
		int pos = 0;
		const int end = count();
		determineFunctionsOfInput();
		while (pos < end)
		{
			const int semicolon = indexOf(';', pos, end);
			const int stop = semicolon < 0 ? end : semicolon;
			_ctx->addStatement(parseStatement(pos, stop));
			pos = stop + 1;
		}
		return _ctx->isDeterministic ? _ctx->query() : _ctx;
	}

private:
	int count() const { return static_cast<int>(_toks.size()); }
	const Tok& at(int i) const
	{
		if (i < 0 || i >= count())
			throw RemesPathError(q("Unexpected end of the query"));
		return _toks[static_cast<size_t>(i)];
	}
	int indexOf(char c, int from, int end) const
	{
		for (int i = from; i < end; i++)
			if (_toks[static_cast<size_t>(i)].is(c))
				return i;
		return -1;
	}
	const Tok* peek(int pos, int end) const { return pos + 1 >= end ? nullptr : &at(pos + 1); }
	static bool isEnder(const Tok& t) { return t.kind == Tok::Char && QStringLiteral("]:},);").contains(t.c); }

	bool isVarAssign(int start, int end, QString* name, Assignment* a) const
	{
		if (!(end <= count() && start <= end - 4))
			return false;
		const Tok &k = at(start), &n = at(start + 1);
		if (k.kind != Tok::Uqs || (k.str != QLatin1String("for") && k.str != QLatin1String("var")) || n.kind != Tok::Uqs || !at(start + 2).is('='))
			return false;
		*name = n.str;
		*a = k.str == QLatin1String("for") ? Assignment::LOOP : Assignment::NORMAL;
		return true;
	}

	void determineFunctionsOfInput()
	{
		int pos = 0;
		const int end = count();
		bool mutates = false;
		while (pos < end)
		{
			const int semicolon = indexOf(';', pos, end);
			const int stop = semicolon < 0 ? end : semicolon;
			const int equals = indexOf('=', pos, stop);
			const int start = pos;
			pos = stop + 1;
			if (equals < 0)
				continue;
			QString name;
			Assignment a = Assignment::INVALID;
			if (!isVarAssign(start, stop, &name, &a))
			{
				mutates = true;
				continue;
			}
			bool ofInput = mutates || a == Assignment::LOOP;
			for (int i = equals + 1; i < stop && !ofInput; i++)
			{
				const Tok& t = at(i);
				ofInput = (t.kind == Tok::Node && isCur(t.node)) || (t.kind == Tok::Uqs && _ofInput.value(t.str, false));
			}
			if (ofInput)
				_ofInput[name] = true;
			else if (!_ofInput.contains(name))
				_ofInput[name] = false;
		}
		initializeGlobals();
		if (mutates)
			for (bool& b : _ofInput)
				b = true;
	}

	JNodePtr parseStatement(int start, int end)
	{
		const int equals = indexOf('=', start, end);
		if (equals == start && start < end)
			throw RemesPathError(q("Assignment operator '=' with no left-hand side"));
		if (equals >= 0)
		{
			if (equals == end - 1)
				throw RemesPathError(q("Assignment operator '=' with no right-hand side"));
			if (indexOf('=', equals + 1, end) >= 0)
				throw RemesPathError(q("Only one '=' assignment operator allowed in a statement"));
			QString name;
			Assignment a = Assignment::INVALID;
			if (isVarAssign(start, end, &name, &a))
			{
				int pos = start + 3;
				const JNodePtr value = parseExprFunc(pos, end);
				return std::make_shared<VarAssign>(name, value, _ctx->indexInStatements, a, _ofInput.value(name));
			}
			int pos = start;
			const JNodePtr selector = parseExprFunc(pos, equals);
			pos = equals + 1;
			const JNodePtr mutator = parseExprFunc(pos, end);
			return std::make_shared<JMutator>(selector, mutator);
		}
		if (end <= count() && start == end - 2 && at(start).kind == Tok::Uqs && at(start).str == QLatin1String("end") && at(start + 1).kind == Tok::Uqs
			&& at(start + 1).str == QLatin1String("for"))
			return std::make_shared<LoopEnd>();
		return parseExprFunc(start, end);
	}

	JNodePtr parseSlicer(int& pos, std::optional<int> firstNum, int end)
	{
		Slicer slicer;
		std::optional<int> last = firstNum;
		while (pos < end)
		{
			const Tok& t = at(pos);
			if (t.is(':'))
			{
				if (slicer.size() >= 3)
					throw RemesPathError(q("Index was outside the bounds of the array."));
				slicer.push_back(last);
				last.reset();
				pos++;
				continue;
			}
			if (isEnder(t))
				break;
			try
			{
				const JNodePtr n = parseExprFunc(pos, end);
				if (n->type != Dtype::INT)
					throw RemesPathError(QString());
				last = convertToInt32(*n);
			}
			catch (const std::exception&)
			{
				throw RemesPathError(q("Found non-integer while parsing a slicer"));
			}
			if (slicer.size() == 2)
				break;
		}
		if (slicer.size() >= 3)
			throw RemesPathError(q("Index was outside the bounds of the array."));
		slicer.push_back(last);
		return std::make_shared<JSlicer>(slicer);
	}

	static IndexEntry indexEntry(const JNodePtr& n)
	{
		IndexEntry e;
		if (n->type == Dtype::STR)
			e.str = n->strValue;
		else if (n->type == Dtype::INT)
		{
			e.kind = IndexEntry::Int;
			e.index = convertToInt32(*n);
		}
		else if (n->kind() == KindSlicer)
		{
			e.kind = IndexEntry::Slice;
			e.slicer = static_cast<const JSlicer&>(*n).slicer;
		}
		else if (n->kind() == KindRegex)
		{
			e.kind = IndexEntry::Rex;
			e.regex = static_cast<const JRegex&>(*n).regex;
		}
		else
			throw RemesPathError(q("Entries in an indexer list must be string, regex, int, or slice."));
		return e;
	}

	std::pair<int, int> determineIndexerStart(int pos, int end) const
	{
		const Tok* t = peek(pos - 1, end);
		if (!t || t->kind != Tok::Char || !QStringLiteral(".[{>!").contains(t->c))
			return {NOT_AN_INDEXER, pos};
		if (const Tok* n = peek(pos, end); n && n->kind == Tok::Char)
		{
			if (t->is('.') && n->is('.'))
			{
				const Tok* nn = peek(pos + 1, end);
				if (nn && nn->is('['))
					return {DOUBLEDOT_SQUAREBRACE, pos + 3};
				return {DOUBLEDOT, pos + 2};
			}
			if (t->is('!'))
			{
				if (n->is('.'))
					return {BANG_DOT, pos + 2};
				if (n->is('['))
					return {BANG_SQUAREBRACE, pos + 2};
				return {NOT_AN_INDEXER, pos};
			}
		}
		switch (t->c.unicode())
		{
		case '[': return {SQUAREBRACE, pos + 1};
		case '{': return {CURLYBRACE, pos + 1};
		case '.': return {DOT, pos + 1};
		case '>': return {FORWARD_ARROW, pos + 1};
		default: return {NOT_AN_INDEXER, pos};
		}
	}

	Indexer parseIndexer(int& pos, int end, int start)
	{
		Indexer idx;
		if (start == CURLYBRACE)
			return parseProjection(pos, end);
		if (start == FORWARD_ARROW)
			return parseMap(pos, end);
		const Tok& t = at(pos);
		if (start & ANY_DOT_TYPE)
		{
			if (t.kind == Tok::Bin && t.binop->name == QLatin1String("*"))
			{
				idx.kind = Indexer::Star;
				pos++;
				return idx;
			}
			if (t.kind != Tok::Uqs && t.kind != Tok::Node)
				throw RemesPathError(t.kind == Tok::Char ? q("When a JSON scalar was expected, instead got a character.") : q("'.' syntax for indexers requires that the indexer be a string, regex, or '*'"));
			const JNodePtr n = t.kind == Tok::Uqs ? JNode::string(t.str) : t.node;
			if (!(typeOf(n) & T::STR_OR_REGEX) || isCur(n))
				throw RemesPathError(q("'.' syntax for indexers requires that the indexer be a string, regex, or '*'"));
			idx.kind = Indexer::VarnameList;
			idx.children.push_back(indexEntry(n));
			pos++;
			return idx;
		}
		if (t.kind == Tok::Bin && t.binop->name == QLatin1String("*"))
		{
			const Tok* n = peek(pos, end);
			if (n && n->is(']'))
			{
				idx.kind = Indexer::Star;
				pos += 2;
				return idx;
			}
			throw RemesPathError(q("Unacceptable first token '*' for indexer list"));
		}
		JNodePtr last;
		int lastType = T::UNKNOWN;
		auto chooseKind = [&]() {
			if (idx.kind == Indexer::None)
			{
				if (lastType & T::STR_OR_REGEX)
					idx.kind = Indexer::VarnameList;
				else if (lastType & T::INT_OR_SLICE)
					idx.kind = Indexer::SlicerList;
			}
		};
		auto addEntry = [&]() {
			const IndexEntry e = indexEntry(last);
			const bool isName = e.kind == IndexEntry::Str || e.kind == IndexEntry::Rex;
			if (isName != (idx.kind == Indexer::VarnameList))
				throw RemesPathError(q("Cannot have indexers with a mix of ints/slicers and strings/regexes"));
			idx.children.push_back(e);
		};
		while (pos < end)
		{
			const Tok& tok = at(pos);
			if (tok.kind == Tok::Char && !tok.is('('))
			{
				if (tok.is(']'))
				{
					if (!last)
						throw RemesPathError(q("Empty indexer"));
					chooseKind();
					pos++;
					if (idx.kind == Indexer::None)
					{
						idx.kind = Indexer::Boolean;
						idx.boolean = last;
					}
					else
						addEntry();
					return idx;
				}
				if (tok.is(','))
				{
					if (!last)
						throw RemesPathError(q("Comma before first token in indexer"));
					chooseKind();
					addEntry();
					last.reset();
					lastType = T::UNKNOWN;
					pos++;
				}
				else if (tok.is(':'))
				{
					if (last && last->type != Dtype::INT)
						throw RemesPathError(q("Expected token other than ':' after %1 in an indexer").arg(describeNode(*last)));
					last = parseSlicer(pos, last ? std::optional<int>(convertToInt32(*last)) : std::nullopt, end);
					lastType = typeOf(last);
				}
				else
					throw RemesPathError(q("Expected token other than %1 after %2 in an indexer").arg(tok.describe(), last ? describeNode(*last) : QString()));
			}
			else if (last)
				throw RemesPathError(q("Consecutive indexers %1 and %2 must be separated by commas").arg(describeNode(*last), tok.describe()));
			else
			{
				last = parseExprFunc(pos, end);
				lastType = typeOf(last);
			}
		}
		throw RemesPathError(q("Unterminated indexer"));
	}

	JNodePtr unquoted(int pos, const QString& s)
	{
		if (const JNodePtr v = _ctx->variable(pos, s))
			return v;
		return JNode::string(s);
	}

	JNodePtr parseExpr(int& pos, int end)
	{
		if (_toks.empty())
			throw RemesPathError(q("Empty query"));
		const Tok& t = at(pos);
		JNodePtr last;
		if (t.kind == Tok::Bin)
			throw RemesPathError(q("Binop %1 without appropriate left operand").arg(t.describe()));
		if (t.kind == Tok::Char)
		{
			if (!t.is('('))
				throw RemesPathError(q("Invalid token %1 at position %2").arg(t.c).arg(pos));
			int unclosed = 1;
			const int start = pos + 1;
			for (int i = start; i < end; i++)
			{
				if (at(i).is('('))
					unclosed++;
				else if (at(i).is(')') && --unclosed == 0)
				{
					int p = start;
					last = parseExprFunc(p, i);
					pos = i + 1;
					break;
				}
			}
		}
		else if (t.kind == Tok::Uqs)
		{
			if (pos < end - 1 && at(pos + 1).is('('))
			{
				const auto f = argFunctions().find(t.str);
				if (f == argFunctions().end())
					throw RemesPathError(q("'%1' is not the name of a RemesPath function.").arg(t.str));
				pos++;
				last = parseArgFunction(pos, f->second, end);
			}
			else
			{
				last = unquoted(pos, t.str);
				pos++;
			}
		}
		else if (t.kind == Tok::Node)
		{
			last = t.node;
			pos++;
		}
		if (!last)
			throw RemesPathError(q("Found null where JNode expected"));
		auto [start, startEnd] = determineIndexerStart(pos, end);
		if (!isIt(last) && !(start & PROJECTION))
			return last;
		std::vector<IndexerSpec> idxrs;
		pos = startEnd;
		int returnType = typeOf(last);
		bool keepChaining = true;
		while (start != NOT_AN_INDEXER)
		{
			const bool isRecursive = start & ANY_DOUBLEDOT_TYPE, isNegated = start & ANY_BANG_TYPE;
			const Indexer cur = parseIndexer(pos, end, start);
			const bool isVarnameList = cur.kind == Indexer::VarnameList;
			IndexerSpec spec;
			spec.f.isDict = isVarnameList && !isRecursive;
			spec.f.hasOneOption = start == FORWARD_ARROW;
			switch (cur.kind)
			{
			case Indexer::VarnameList:
			case Indexer::SlicerList:
				if (!isRecursive && !isNegated && cur.children.size() == 1 && cur.children[0].kind == (isVarnameList ? IndexEntry::Str : IndexEntry::Int))
					spec.f.hasOneOption = true;
				spec.f.idxr = isNegated ? negatedIndex(cur.children, isVarnameList) : multiIndex(cur.children, isVarnameList, isRecursive);
				if (keepChaining)
				{
					if (isRecursive)
					{
						keepChaining = false;
						returnType = T::ARR;
					}
					else if (spec.f.hasOneOption && !isNegated)
						returnType = T::UNKNOWN;
					else
					{
						returnType = isVarnameList ? T::OBJ : T::ARR;
						keepChaining = false;
					}
				}
				break;
			case Indexer::Boolean:
				if (isNegated)
					throw RemesPathError(q("Negated boolean indices are not supported; just invert the logic to get the same effect."));
				spec.boolean = cur.boolean;
				keepChaining = false;
				break;
			case Indexer::Projection:
				spec.f.idxr = cur.projFunc;
				spec.f.isProjection = true;
				spec.f.isDict = false;
				if (keepChaining)
					returnType = cur.returnType;
				break;
			default:
				if (isNegated)
					throw RemesPathError(q("Negated star indexers are not supported."));
				if (isRecursive)
				{
					if (keepChaining)
						returnType = T::ARR;
					spec.f.idxr = [](const JNodePtr& x) {
						Items out;
						flattenRecursively(x, out, 0);
						return out;
					};
				}
				else
					spec.f.idxr = starIndex;
				keepChaining = false;
			}
			idxrs.push_back(std::move(spec));
			std::tie(start, pos) = determineIndexerStart(pos, end);
		}
		if (idxrs.empty())
			return last;
		if (isCur(last))
			return makeCur(returnType, [f = funcOf(last), idxrs](const JNodePtr& inp) { return applyIndexers(f(inp), idxrs, 0); });
		if (_ctx->anyVariableReferencedInRange(startEnd, pos))
			return makeCur(returnType, [last, idxrs](const JNodePtr&) { return applyIndexers(last, idxrs, 0); });
		return applyIndexers(last, idxrs, 0);
	}

	JNodePtr parseExprFunc(int& pos, int end)
	{
		const Tok* nt = peek(pos, end);
		if (!nt || isEnder(*nt))
		{
			const Tok& t = at(pos);
			JNodePtr n = t.kind == Tok::Uqs ? unquoted(pos, t.str) : t.kind == Tok::Node ? t.node : nullptr;
			if (!n)
				throw RemesPathError(q("Invalid token %1 where JNode expected").arg(t.describe()));
			pos++;
			return n;
		}
		JNodePtr curNode; // the last token, when it was a value
		bool hasPrevious = false;
		Operand left;
		std::vector<const UnaryOp*> unops;
		auto addUnop = [&unops](const UnaryOp& u) {
			if (!unops.empty() && unops.back()->name == u.name && u.isSelfNegating)
				unops.pop_back();
			else
				unops.push_back(&u);
		};
		std::vector<BinopWithArgs> bwas;
		std::vector<JNodePtr> args;
		while (pos < end)
		{
			const Tok& cur = at(pos);
			if (isEnder(cur))
			{
				if (!hasPrevious)
					throw RemesPathError(q("No expression found where scalar expected"));
				break;
			}
			if (cur.kind == Tok::Bin)
			{
				const JNodePtr leftNode = curNode;
				if (!leftNode)
				{
					const auto u = unaryOps().find(cur.binop->name);
					if (u == unaryOps().end())
						throw RemesPathError(q("Binop %1 with invalid left operand").arg(cur.binop->name));
					addUnop(u->second);
				}
				else
				{
					BinopPtr bop = cur.binop;
					const bool hadUnops = !unops.empty();
					JNodePtr operand = leftNode;
					while (!unops.empty())
					{
						const UnaryOp* u = unops.back();
						unops.pop_back();
						if (cur.binop->precedesLeft(u->precedence))
						{
							auto wrapped = std::make_shared<Binop>(*bop);
							wrapped->function = [u, old = bop](const JNodePtr& a, const JNodePtr& b) { return u->call(old->call(a, b)); };
							bop = wrapped;
						}
						else
							operand = u->call(operand);
					}
					if (hadUnops && !args.empty())
						args.back() = operand;
					bwas.push_back({bop, nullptr, nullptr});
					left = resolveStack(bwas, args);
				}
				curNode.reset();
				pos++;
			}
			else if (cur.kind == Tok::Un)
			{
				addUnop(*cur.unop);
				curNode.reset();
				pos++;
			}
			else
			{
				JNodePtr n = parseExpr(pos, end);
				if (left.node)
					throw RemesPathError(q("Two JNodes %1 and %2 with no binop in between").arg(describeNode(*left.node), describeNode(*n)));
				const Tok* next = peek(pos - 1, end);
				if (!next || isEnder(*next))
					while (!unops.empty())
					{
						n = unops.back()->call(n);
						unops.pop_back();
					}
				args.push_back(n);
				if (pos >= end || !(at(pos).kind == Tok::Bin && !bwas.empty()))
					left = resolveStack(bwas, args);
				curNode = n;
			}
			hasPrevious = true;
		}
		if (left.isNull())
			throw RemesPathError(q("Null return from ParseExprFunc"));
		if (!left.node)
			throw RemesPathError(q("Binop %1 with no right argument").arg(left.pendingBinop));
		return left.node;
	}

	JNodePtr parseArgFunction(int& pos, const ArgFunction& fun, int end)
	{
		pos++;
		int argNum = 0;
		Args args;
		if (!fun.isDeterministic)
			_ctx->isDeterministic = false;
		if (fun.maxArgs == 0)
		{
			if (!at(pos).is(')'))
				throw RemesPathError(q("Expected no arguments for function %1 (0 args)").arg(fun.name));
			pos++;
			return applyArgFunction(fun, args);
		}
		while (pos < end)
		{
			const Tok& t = at(pos);
			if (t.is(',') || t.is(')'))
			{
				const bool close = t.is(')');
				if (!(fun.maxArgs > fun.minArgs && argNum >= fun.minArgs && (close || argNum < fun.maxArgs - 1)))
					throw argumentError(q("Omitting a required argument for a function is not allowed"), argNum, fun);
				args.push_back(JNode::null());
				argNum++;
				pos++;
				if (close)
				{
					fun.padToMaxArgs(args);
					return applyArgFunction(fun, args);
				}
				continue;
			}
			const int options = fun.typeOptions(argNum);
			const bool spread = t.kind == Tok::Bin && t.binop->name == QLatin1String("*");
			if (spread)
				pos++;
			JNodePtr arg;
			QString why;
			try
			{
				int p = pos;
				try
				{
					arg = parseExprFunc(p, end);
					pos = p;
				}
				catch (const std::exception& e)
				{
					why = prettifyException(e);
				}
				if (options & T::SLICE)
				{
					const Tok* n = peek(pos - 1, end);
					if (n && n->is(':'))
						arg = parseSlicer(pos, arg ? std::optional<int>(convertToInt32(*arg)) : std::nullopt, end);
				}
			}
			catch (const std::exception& e)
			{
				throw argumentError(q("threw exception %1.").arg(prettifyException(e)), argNum, fun);
			}
			if (!arg && !why.isEmpty()) // NPLX: upstream says only that it got "null" here
				throw argumentError(q("threw exception %1.").arg(why), argNum, fun);
			if (!spread)
				fun.checkType(arg, argNum);
			const Tok& after = at(pos);
			pos++;
			if (after.kind != Tok::Char)
				throw RemesPathError(q("Arguments of arg functions must be followed by ',' or ')', not %1").arg(after.describe()));
			const bool comma = after.is(','), close = after.is(')');
			if (spread)
			{
				if (!close)
					throw RemesPathError(q("There can be no arguments to a function after an array that was spread to multiple args using the '*' operator"));
				return spreadArray(args, arg, fun);
			}
			args.push_back(arg);
			argNum++;
			if ((argNum < fun.minArgs && !comma) || (argNum == fun.maxArgs && !close))
				fun.throwWrongArgCount(argNum);
			if (close)
			{
				fun.padToMaxArgs(args);
				return applyArgFunction(fun, args);
			}
		}
		fun.throwWrongArgCount(argNum);
	}

	static JNodePtr spreadArray(Args args, const JNodePtr& arr, const ArgFunction& fun)
	{
		if (isCur(arr))
			return makeCur(fun.outputType(arr), [args, f = funcOf(arr), &fun](const JNodePtr& inp) {
				Args called;
				for (const JNodePtr& a : args)
					called.push_back(isCur(a) ? funcOf(a)(inp) : a);
				return spreadArray(called, f(inp), fun);
			});
		if (!arr->isArray())
			throw RemesPathError(q("Any function argument preceded by '*' must be an array, got type %1").arg(formatDtype(typeOf(arr))));
		for (const JNodePtr& child : arr->arr)
		{
			fun.checkType(child, static_cast<int>(args.size()));
			args.push_back(child);
		}
		const int n = static_cast<int>(args.size());
		if (n < fun.minArgs || n > fun.maxArgs)
			fun.throwWrongArgCount(n);
		fun.padToMaxArgs(args);
		return applyArgFunction(fun, args);
	}

	Indexer parseProjection(int& pos, int end)
	{
		std::vector<std::pair<QString, JNodePtr>> children;
		bool isObject = false;
		while (pos < end)
		{
			const JNodePtr key = parseExprFunc(pos, end);
			const Tok* n = peek(pos - 1, end);
			if (!n || n->kind != Tok::Char)
				throw RemesPathError(q("Values or key-value pairs in a projection must be comma-delimited"));
			if (n->is(':'))
			{
				if (!children.empty() && !isObject)
					throw RemesPathError(q("Mixture of values and key-value pairs in object/array projection"));
				if (key->type != Dtype::STR || isCur(key))
					throw RemesPathError(q("Object projection keys must be string, not type %1 (value %2)").arg(formatDtype(typeOf(key)), describeNode(*key)));
				pos++;
				const JNodePtr val = parseExprFunc(pos, end);
				children.emplace_back(key->strValue, val);
				isObject = true;
				n = peek(pos - 1, end);
				if (!n || n->kind != Tok::Char)
					throw RemesPathError(q("Key-value pairs in projection must be delimited by ',' and projections must end with '}'."));
			}
			else
			{
				if (isObject)
					throw RemesPathError(q("Mixture of values and key-value pairs in object/array projection"));
				children.emplace_back(QString(), key);
			}
			if (n->is('}'))
			{
				pos++;
				Indexer idx;
				idx.kind = Indexer::Projection;
				idx.returnType = isObject ? T::OBJ : T::ARR;
				idx.projFunc = [children, isObject](const JNodePtr& x) {
					Items out;
					for (const auto& [k, v] : children)
						out.push_back({isCur(v) ? funcOf(v)(x) : v->copy(), isObject, k});
					return out;
				};
				return idx;
			}
			if (!n->is(','))
				throw RemesPathError(q("Values or key-value pairs in a projection must be comma-delimited"));
			pos++;
		}
		throw RemesPathError(q("Unterminated projection"));
	}

	Indexer parseMap(int& pos, int end)
	{
		const JNodePtr val = parseExprFunc(pos, end);
		Indexer idx;
		idx.kind = Indexer::Projection;
		idx.returnType = typeOf(val);
		idx.projFunc = [val](const JNodePtr& x) { return Items{{isCur(val) ? funcOf(val)(x) : val->copy(), false, QString()}}; };
		return idx;
	}

	std::vector<Tok> _toks;
	std::shared_ptr<QueryContext> _ctx;
	QHash<QString, bool> _ofInput;
};
} // namespace

// ---------------------------------------------------------------------------------------------------------------

bool RemesParser::canOperate(const JNodePtr& n)
{
	return n->kind() == KindCurJson || n->kind() == KindMutator || n->kind() == KindContext;
}

bool RemesParser::isMutator(const JNodePtr& n)
{
	return n->kind() == KindMutator || (n->kind() == KindContext && static_cast<const QueryContext&>(*n).mutatesInput);
}

JNodePtr RemesParser::operate(const JNodePtr& query, const JNodePtr& input)
{
	switch (query->kind())
	{
	case KindCurJson: return funcOf(query)(input);
	case KindMutator: return static_cast<const JMutator&>(*query).operate(input);
	case KindContext: return static_cast<QueryContext&>(*query).operate(input);
	default: return query;
	}
}

JNodePtr RemesParser::compile(const QString& query)
{
	const auto it = _cache.constFind(query);
	if (it != _cache.constEnd())
	{
		_order.removeOne(query);
		_order.append(query);
		return *it;
	}
	const JNodePtr result = Parser(tokenize(query)).parse();
	if (result->kind() != KindContext || static_cast<const QueryContext&>(*result).isDeterministic)
	{
		if (_order.size() >= 64)
			_cache.remove(_order.takeFirst());
		_cache.insert(query, result);
		_order.append(query);
	}
	return result;
}

JNodePtr RemesParser::search(const QString& query, const JNodePtr& json)
{
	return operate(compile(query), json);
}
} // namespace jt
