// JSON Tools for NotePadLX: the operators and the functions of RemesPath. See JtRemesPath.h.
// Copyright (c) 2022 Mark Johnston Olson. Apache License 2.0, see LICENSE.
//
// A port of JsonToolsNppPlugin/JSONTools/RemesPathFunctions.cs.
// NPLX: a group that took no part in a regex match gives "" at the position of the match (.NET puts it at 0); range, s_mul and the
//       padding functions stop with an error instead of filling the memory; the results of regex searches are not cached.

#include "JtRemesPath.h"
#include "JtSchema.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace jt
{
QChar g_csvDelimiterInLastQuery, g_csvQuoteCharInLastQuery;

namespace
{
qint64 g_loopCount = -1;

QString q(const char* s) { return QString::fromUtf8(s); }
bool isCur(const JNodePtr& n) { return n->kind() == KindCurJson; }
const JFunc& funcOf(const JNodePtr& n) { return static_cast<const CurJson&>(*n).function; }
bool both(const JNodePtr& a, const JNodePtr& b, int t) { return (typeOf(a) & t) && (typeOf(b) & t); }
bool isNull(const JNodePtr& n) { return n->type == Dtype::NULL_; }
qint64 wrap(quint64 v) { return static_cast<qint64>(v); }
quint64 u64(const JNodePtr& n) { return static_cast<quint64>(convertToInt64(*n)); }
double dbl(const JNodePtr& n) { return convertToDouble(*n); }
int i32(const JNodePtr& n) { return convertToInt32(*n); }

constexpr qint64 kMaxItems = 50'000'000;
void checkSize(qint64 n)
{
	if (n > kMaxItems)
		throw RemesPathError(q("The result would be too large (JsonTools ran out of memory)"));
}

[[noreturn]] void opError(const char* what, const JNodePtr& a, const JNodePtr& b)
{
	throw RemesPathError(q("Can't %1 %2 and %3").arg(q(what), formatDtype(typeOf(a)), formatDtype(typeOf(b))));
}

QString nodeText(const JNodePtr& n) { return n->kind() ? describeNode(*n) : n->valueOrToString(); }

// ---- operators

JNodePtr add(const JNodePtr& a, const JNodePtr& b)
{
	if (both(a, b, T::INT_OR_BOOL))
		return JNode::integer(wrap(u64(a) + u64(b)));
	if (both(a, b, T::NUM))
		return JNode::number(dbl(a) + dbl(b));
	if (a->type == Dtype::STR && b->type == Dtype::STR)
		return JNode::string(a->strValue + b->strValue);
	opError("add objects of types", a, b);
}
JNodePtr sub(const JNodePtr& a, const JNodePtr& b)
{
	if (both(a, b, T::INT_OR_BOOL))
		return JNode::integer(wrap(u64(a) - u64(b)));
	if (both(a, b, T::NUM))
		return JNode::number(dbl(a) - dbl(b));
	opError("subtract objects of type", a, b);
}
QString strMul(const QString& s, int n)
{
	if (n <= 0)
		return QString();
	checkSize(static_cast<qint64>(s.size()) * n);
	return s.repeated(n);
}
JNodePtr mul(const JNodePtr& a, const JNodePtr& b)
{
	if (both(a, b, T::INT_OR_BOOL))
		return JNode::integer(wrap(u64(a) * u64(b)));
	if (a->type == Dtype::STR && (typeOf(b) & T::INT_OR_BOOL))
		return JNode::string(strMul(a->strValue, i32(b)));
	if (both(a, b, T::NUM))
		return JNode::number(dbl(a) * dbl(b));
	opError("multiply objects of type", a, b);
}
JNodePtr divide(const JNodePtr& a, const JNodePtr& b)
{
	if (both(a, b, T::NUM))
		return JNode::number(dbl(a) / dbl(b));
	opError("divide objects of types", a, b);
}
JNodePtr floorDivide(const JNodePtr& a, const JNodePtr& b)
{
	if (both(a, b, T::NUM))
		return JNode::integer(convertToInt64(*JNode::number(std::floor(dbl(a) / dbl(b)))));
	opError("floor divide objects of types", a, b);
}
JNodePtr power(const JNodePtr& a, const JNodePtr& b)
{
	if (both(a, b, T::NUM))
		return JNode::number(std::pow(dbl(a), dbl(b)));
	opError("exponentiate objects of type", a, b);
}
JNodePtr mod(const JNodePtr& a, const JNodePtr& b)
{
	if (both(a, b, T::INT_OR_BOOL))
	{
		const qint64 x = convertToInt64(*a), y = convertToInt64(*b);
		if (y == 0)
			throw RemesPathError(q("Attempted to divide by zero."));
		return JNode::integer(y == -1 ? 0 : x % y);
	}
	if (both(a, b, T::NUM))
		return JNode::number(std::fmod(dbl(a), dbl(b)));
	opError("use modulo operator on objects of type", a, b);
}
JNodePtr bitOr(const JNodePtr& a, const JNodePtr& b)
{
	if (a->type == Dtype::BOOL && b->type == Dtype::BOOL)
		return JNode::boolean(a->boolValue || b->boolValue);
	if (both(a, b, T::INT_OR_BOOL))
		return JNode::integer(wrap(u64(a) | u64(b)));
	opError("bitwise OR objects of type", a, b);
}
JNodePtr bitXor(const JNodePtr& a, const JNodePtr& b)
{
	if (a->type == Dtype::BOOL && b->type == Dtype::BOOL)
		return JNode::boolean(a->boolValue != b->boolValue);
	if (both(a, b, T::INT_OR_BOOL))
		return JNode::integer(wrap(u64(a) ^ u64(b)));
	opError("bitwise XOR objects of type", a, b);
}
JNodePtr bitAnd(const JNodePtr& a, const JNodePtr& b)
{
	if (a->type == Dtype::BOOL && b->type == Dtype::BOOL)
		return JNode::boolean(a->boolValue && b->boolValue);
	if (both(a, b, T::INT_OR_BOOL))
		return JNode::integer(wrap(u64(a) & u64(b)));
	opError("bitwise AND objects of type", a, b);
}

// a regex, or a string that is one; the strings are compiled once
Regex regexOf(const JNodePtr& n)
{
	if (n->kind() == KindRegex)
		return static_cast<const JRegex&>(*n).regex;
	static QHash<QString, Regex> cache;
	const QString& s = asString(n);
	const auto it = cache.constFind(s);
	if (it != cache.constEnd())
		return *it;
	if (cache.size() >= 64)
		cache.clear();
	const Regex r = makeRegex(s);
	cache.insert(s, r);
	return r;
}

JNodePtr hasPattern(const JNodePtr& a, const JNodePtr& b)
{
	if (a->type != Dtype::STR)
		throw RemesPathError(q("For \"x =~ y\" expressions, x must be a string and y must be string or regex"));
	return JNode::boolean(regexIsMatch(regexOf(b), a->strValue));
}
JNodePtr less(const JNodePtr& a, const JNodePtr& b) { return JNode::boolean(compareNodes(*a, *b) < 0); }
JNodePtr greater(const JNodePtr& a, const JNodePtr& b) { return JNode::boolean(compareNodes(*a, *b) > 0); }
JNodePtr greaterEq(const JNodePtr& a, const JNodePtr& b) { return JNode::boolean(compareNodes(*a, *b) >= 0); }
JNodePtr lessEq(const JNodePtr& a, const JNodePtr& b) { return JNode::boolean(compareNodes(*a, *b) <= 0); }
bool nodesEqual(const JNodePtr& a, const JNodePtr& b)
{
	if (a->type == Dtype::STR && (isNull(b) || b->isIterable())) // "a".CompareTo(null) is 1
		return false;
	return a->equals(*b);
}
JNodePtr isEqual(const JNodePtr& a, const JNodePtr& b) { return JNode::boolean(nodesEqual(a, b)); }
JNodePtr isNotEqual(const JNodePtr& a, const JNodePtr& b) { return JNode::boolean(!nodesEqual(a, b)); }

JNodePtr uminus(const JNodePtr& x)
{
	switch (x->type)
	{
	case Dtype::INT: return JNode::integer(wrap(0 - static_cast<quint64>(x->intValue)));
	case Dtype::FLOAT: return JNode::number(-x->floatValue);
	case Dtype::BOOL: return JNode::integer(x->boolValue ? -1 : 0);
	default: throw RemesPathError(q("Unary '-' can only be applied to ints, bools and floats"));
	}
}
JNodePtr uplus(const JNodePtr& x)
{
	switch (x->type)
	{
	case Dtype::INT: return JNode::integer(x->intValue);
	case Dtype::FLOAT: return JNode::number(x->floatValue);
	case Dtype::BOOL: return JNode::integer(x->boolValue ? 1 : 0);
	default: throw RemesPathError(q("Unary '+' can only be applied to ints, bools and floats"));
	}
}
JNodePtr unot(const JNodePtr& x) { return JNode::boolean(!toBool(x)); }
int numericOut(int x) { return x == T::FLOAT ? T::FLOAT : (x & T::INT_OR_BOOL) ? T::INT : 0; }
int notOut(int x) { return (x & (T::NUL | T::STR | T::NUM)) ? T::BOOL : 0; }
} // namespace

const std::map<QString, BinopPtr>& binops()
{
	static const std::map<QString, BinopPtr> m = [] {
		std::map<QString, BinopPtr> r;
		auto op = [&r](const char* name, JNodePtr (*f)(const JNodePtr&, const JNodePtr&), float p, bool right = false) {
			r[q(name)] = std::make_shared<Binop>(Binop{f, p, q(name), right});
		};
		op("&", bitAnd, 0);
		op("|", bitOr, 0);
		op("^", bitXor, 0);
		op("=~", hasPattern, 1);
		op("==", isEqual, 1);
		op("!=", isNotEqual, 1);
		op("<", less, 1);
		op(">", greater, 1);
		op(">=", greaterEq, 1);
		op("<=", lessEq, 1);
		op("+", add, 2);
		op("-", sub, 2);
		op("//", floorDivide, 3);
		op("%", mod, 3);
		op("*", mul, 3);
		op("/", divide, 3);
		op("**", power, 5, true);
		return r;
	}();
	return m;
}

const std::map<QString, UnaryOp>& unaryOps()
{
	static const std::map<QString, UnaryOp> m = {
		{q("-"), {uminus, 4, q("-"), true, numericOut}},
		{q("not"), {unot, -2, q("not"), false, notOut}},
		{q("+"), {uplus, 4, q("+"), true, numericOut}},
	};
	return m;
}

JNodePtr UnaryOp::call(const JNodePtr& x) const
{
	if (isCur(x))
	{
		const int t = (typeOf(x) & T::ITERABLE) ? typeOf(x) : outputType(typeOf(x));
		if (t == 0)
			throw RemesPathError(q("Invalid argument type %1 for unary function '%2'").arg(formatDtype(typeOf(x)), name));
		return std::make_shared<CurJson>(t, [this, f = funcOf(x)](const JNodePtr& json) { return call(f(json)); });
	}
	if (x->isArray())
	{
		JNodePtr out = JNode::array();
		for (const JNodePtr& v : x->arr)
			out->arr.push_back(function(v));
		return out;
	}
	if (x->isObject())
	{
		JNodePtr out = JNode::object();
		for (const auto& [k, v] : x->obj)
			out->obj.emplace_back(k, function(v));
		return out;
	}
	return function(x);
}

JNodePtr Binop::call(const JNodePtr& l, const JNodePtr& r) const
{
	if (isCur(l) || isCur(r))
		return std::make_shared<CurJson>(T::UNKNOWN,
			[f = function, l, r](const JNodePtr& json) { return f(isCur(l) ? funcOf(l)(json) : l, isCur(r) ? funcOf(r)(json) : r); });
	return function(l, r);
}

JNodePtr Binop::twoJsons(const JNodePtr& l, const JNodePtr& r) const
{
	const bool li = l->isIterable(), ri = r->isIterable();
	if (!li && !ri)
		return call(l, r);
	if (!li || !ri)
	{
		const JNodePtr& it = li ? l : r;
		auto one = [&](const JNodePtr& v) { return li ? call(v, r) : call(l, v); };
		JNodePtr out = it->isObject() ? JNode::object() : JNode::array();
		for (const auto& [k, v] : it->obj)
			out->obj.emplace_back(k, one(v));
		for (const JNodePtr& v : it->arr)
			out->arr.push_back(one(v));
		return out;
	}
	if (r->isObject())
	{
		const JNode& lo = asObject(l);
		if (lo.obj.size() != r->obj.size())
			throw RemesPathError(q("Tried to apply a binop to two dicts with different sets of keys"));
		JNodePtr out = JNode::object();
		for (size_t i = 0; i < r->obj.size(); i++)
		{
			const auto& [k, v] = r->obj[i];
			const JNodePtr lv = lo.obj[i].first == k ? lo.obj[i].second : lo.get(k);
			if (!lv)
				throw RemesPathError(q("Tried to apply a binop to two dicts with different sets of keys"));
			out->obj.emplace_back(k, call(lv, v));
		}
		return out;
	}
	const JNode& la = asArray(l);
	if (la.arr.size() != r->arr.size())
		throw RemesPathError(q("Tried to perform vectorized arithmetic on two arrays of unequal length"));
	JNodePtr out = JNode::array();
	for (size_t i = 0; i < la.arr.size(); i++)
		out->arr.push_back(call(la.arr[i], r->arr[i]));
	return out;
}

int Binop::outType(int l, int r) const
{
	if (l == T::UNKNOWN || r == T::UNKNOWN)
		return T::UNKNOWN;
	if (l == T::OBJ || r == T::OBJ)
	{
		if (l == T::ARR || r == T::ARR)
			throw RemesPathError(q("Cannot have a function of an array and an object"));
		return T::OBJ;
	}
	if (l == T::ARR || r == T::ARR)
		return T::ARR;
	auto in = [this](std::initializer_list<const char*> l2) {
		return std::any_of(l2.begin(), l2.end(), [this](const char* s) { return name == QLatin1String(s); });
	};
	if (in({"==", ">", "<", "=~", "!=", ">=", "<="}))
		return T::BOOL;
	if (!((l & T::NUM) && (r & T::NUM)))
	{
		if (in({"+"}) && l == T::STR && r == T::STR)
			return T::STR;
		if (in({"*"}) && l == T::STR && (r & T::INT_OR_BOOL))
			return T::STR;
		throw RemesPathError(q("Invalid argument types %1 and %2 for binop %3").arg(formatDtype(l), formatDtype(r), name));
	}
	if (in({"^", "&", "|"}))
	{
		if (l == T::BOOL && r == T::BOOL)
			return T::BOOL;
		if ((l & T::INT_OR_BOOL) && (r & T::INT_OR_BOOL))
			return T::INT;
		throw RemesPathError(q("Incompatible types %1 and %2 for bitwise binop %3").arg(formatDtype(l), formatDtype(r), name));
	}
	if (in({"//"}))
		return T::INT;
	if (in({"/", "**"}))
		return T::FLOAT;
	if ((l & T::INT) && (r & T::INT))
		return l & r;
	return T::FLOAT;
}

JNodePtr Binop::resolve(const JNodePtr& l, const JNodePtr& r) const
{
	const int out = outType(typeOf(l), typeOf(r));
	if (isCur(l) || isCur(r))
	{
		const bool vector = (typeOf(l) | typeOf(r)) & T::ITERABLE;
		return std::make_shared<CurJson>(out, [self = *this, l, r, vector](const JNodePtr& x) {
			const JNodePtr a = isCur(l) ? funcOf(l)(x) : l, b = isCur(r) ? funcOf(r)(x) : r;
			return vector ? self.twoJsons(a, b) : self.call(a, b);
		});
	}
	return twoJsons(l, r);
}

// ---------------------------------------------------------------------------------------------------------------

RemesPathArgumentError argumentError(const QString& description, int argNum, const ArgFunction& f, int gotType)
{
	const QString start = q("For argument %1 of function ").arg(argNum) + f.name + q(", expected ") + formatDtype(f.typeOptions(argNum)) + q(", instead ");
	return RemesPathArgumentError(start + (description.isNull() ? q("got type ") + formatDtype(gotType) : description));
}

void ArgFunction::checkType(const JNodePtr& x, int argNum) const
{
	if (!x || !(typeOf(x) & typeOptions(argNum)))
		throw argumentError(QString(), argNum, *this, x ? typeOf(x) : T::NUL);
}

void ArgFunction::throwWrongArgCount(int count) const
{
	const QString max = maxArgs == INT_MAX ? QString::number(INT_MAX) : QString::number(maxArgs);
	const QString n = minArgs == maxArgs ? q("(%1 args)").arg(maxArgs) : q("(%1 - %2 args)").arg(QString::number(minArgs), max);
	throw RemesPathError(q("Expected '%1' after argument %2 of function %3 %4").arg(count == maxArgs ? q(")") : q(","), QString::number(count), name, n));
}

void ArgFunction::padToMaxArgs(Args& args) const
{
	if (maxArgs < INT_MAX)
		while (static_cast<int>(args.size()) < maxArgs)
			args.push_back(JNode::null());
}

void initializeGlobals()
{
	g_csvDelimiterInLastQuery = QChar();
	g_csvQuoteCharInLastQuery = QChar();
}

namespace
{
const ArgFunction& fun(const char* name) { return argFunctions().at(q(name)); }
[[noreturn]] void badArg(const char* f, int n, const JNodePtr& got) { throw argumentError(QString(), n, fun(f), typeOf(got)); }
bool boolArg(const JNodePtr& n) // (bool)arg
{
	if (n->type != Dtype::BOOL)
		throw RemesPathError(q("When a boolean was expected, instead got a value of type %1.").arg(formatDtype(typeOf(n))));
	return n->boolValue;
}
bool optBool(const JNodePtr& n) { return !isNull(n) && boolArg(n); }
QChar firstChar(const JNodePtr& n)
{
	const QString& s = asString(n);
	if (s.isEmpty())
		throw RemesPathError(q("Expected a string of at least one character, got an empty string"));
	return s.at(0);
}
[[noreturn]] void indexOutOfRange(int idx, const JNodePtr& x)
{
	throw RemesPathError(q("Index %1 out of range for ").arg(idx) + formatDtype(typeOf(x)) + QLatin1Char(' ') + x->toString());
}
const JNodePtr& atIndex(const JNodePtr& x, int idx)
{
	const int len = asArray(x).length();
	if (idx >= len || idx < -len)
		indexOutOfRange(idx, x);
	return x->arr[static_cast<size_t>(idx < 0 ? idx + len : idx)];
}
JNodePtr atKey(const JNodePtr& x, const QString& key)
{
	const JNodePtr v = asObject(x).get(key);
	if (!v)
		throw RemesPathError(q("The key %1 was not present in the object.").arg(strToString(key, true)));
	return v;
}
JNodePtr atKeyOrIndex(const JNodePtr& x, const JNodePtr& key)
{
	return key->type == Dtype::STR ? atKey(x, key->strValue) : atIndex(x, i32(key));
}

// ---- functions that are not vectorized

JNodePtr andOr(const Args& a, bool isAnd)
{
	for (size_t i = 0; i + 1 < a.size(); i++)
		if (toBool(isCur(a[i]) ? funcOf(a[i])(a.back()) : a[i]) != isAnd)
			return JNode::boolean(!isAnd);
	return JNode::boolean(isAnd);
}
JNodePtr fAnd(const Args& a) { return andOr(a, true); }
JNodePtr fOr(const Args& a) { return andOr(a, false); }

JNodePtr fIn(const Args& a)
{
	if (a[1]->isArray())
	{
		for (const JNodePtr& n : a[1]->arr)
			if (compareNodes(*n, *a[0]) == 0)
				return JNode::boolean(true);
		return JNode::boolean(false);
	}
	if (a[0]->type != Dtype::STR)
		throw RemesPathError(q("'in' function first argument must be string if second argument is an object."));
	return JNode::boolean(asObject(a[1]).get(a[0]->strValue) != nullptr);
}

struct StringifyArgs
{
	QChar style;
	bool sortKeys;
	int indent = 4;
	QChar indentChar = QLatin1Char(' ');
	explicit StringifyArgs(const Args& a) : style(isNull(a[1]) ? QChar(QLatin1Char('m')) : firstChar(a[1])), sortKeys(isNull(a[2]) || boolArg(a[2]))
	{
		if (a[3]->type == Dtype::INT)
			indent = i32(a[3]);
		else if (a[3]->type == Dtype::STR && a[3]->strValue.startsWith(QLatin1Char('\t')))
		{
			indent = 1;
			indentChar = QLatin1Char('\t');
		}
	}
};
QString stringify(const JNode& n, const StringifyArgs& s, const char* f)
{
	switch (s.style.unicode())
	{
	case 'm': return n.toString(s.sortKeys, q(":"), q(","));
	case 'c': return n.toString(s.sortKeys);
	case 'g': return n.prettyPrint(s.indent, s.sortKeys, PrettyPrintStyle::Google, INT_MAX, s.indentChar);
	case 'w': return n.prettyPrint(s.indent, s.sortKeys, PrettyPrintStyle::Whitesmith, INT_MAX, s.indentChar);
	case 'p': return n.prettyPrint(s.indent, s.sortKeys, PrettyPrintStyle::PPrint, INT_MAX, s.indentChar);
	default:
		throw argumentError(q("print_style (2nd arg of %1) must be one of \"mcgwp\", got %2").arg(q(f), charDisplay(s.style)), 1, fun(f));
	}
}
JNodePtr fStringify(const Args& a) { return JNode::string(stringify(*a[0], StringifyArgs(a), "stringify")); }
JNodePtr fTypeOf(const Args& a) { return JNode::string(schemaTypeName(typeOf(a[0]))); }
JNodePtr fLen(const Args& a) { return JNode::integer(a[0]->isArray() ? a[0]->length() : asObject(a[0]).length()); }

template <class F> void eachNumber(const JNodePtr& a, const char* name, F f)
{
	for (const JNodePtr& c : asArray(a).arr)
	{
		if (!(typeOf(c) & T::NUM))
			throw RemesPathError(q("Function %1 requires an array of all numbers").arg(q(name)));
		f(dbl(c));
	}
}
JNodePtr fSum(const Args& a)
{
	double tot = 0;
	eachNumber(a[0], "Sum", [&](double d) { tot += d; });
	return JNode::number(tot);
}
JNodePtr fMean(const Args& a)
{
	double tot = 0;
	eachNumber(a[0], "Mean", [&](double d) { tot += d; });
	return JNode::number(tot / a[0]->length());
}
JNodePtr fMax(const Args& a)
{
	double best = -std::numeric_limits<double>::infinity();
	eachNumber(a[0], "Max", [&](double d) { best = d > best ? d : best; });
	return JNode::number(best);
}
JNodePtr fMin(const Args& a)
{
	double best = std::numeric_limits<double>::infinity();
	eachNumber(a[0], "Min", [&](double d) { best = d < best ? d : best; });
	return JNode::number(best);
}
JNodePtr pairOf(const JNodePtr& x, const JNodePtr& y)
{
	JNodePtr p = JNode::array();
	p->arr = {x, y};
	return p;
}
JNodePtr fEnumerate(const Args& a)
{
	JNodePtr out = JNode::array();
	qint64 i = 0;
	for (const JNodePtr& v : asArray(a[0]).arr)
		out->arr.push_back(pairOf(JNode::integer(i++), v));
	return out;
}
JNodePtr fFlatten(const Args& a)
{
	JNodePtr flat = a[0];
	asArray(flat);
	const qint64 times = isNull(a[1]) ? 1 : convertToInt64(*a[1]);
	for (qint64 i = 0; i < times; i++)
	{
		JNodePtr next = JNode::array();
		bool changed = false;
		for (const JNodePtr& c : flat->arr)
		{
			if (c->isArray())
			{
				next->arr.insert(next->arr.end(), c->arr.begin(), c->arr.end());
				changed = true;
			}
			else
				next->arr.push_back(c);
		}
		flat = next;
		if (!changed)
			break;
	}
	return flat;
}
JNodePtr fIndex(const Args& a)
{
	const int len = asArray(a[0]).length();
	const bool reverse = optBool(a[2]);
	for (int i = 0; i < len; i++)
	{
		const int at = reverse ? len - 1 - i : i;
		if (compareNodes(*a[0]->arr[static_cast<size_t>(at)], *a[1]) == 0)
			return JNode::integer(at);
	}
	throw RemesPathError(q("Element ") + a[1]->toString() + q(" not found in the array ") + a[0]->toString());
}
JNodePtr fSorted(const Args& a)
{
	JNodePtr out = JNode::array();
	out->arr = asArray(a[0]).arr;
	sortNodes(out->arr);
	if (optBool(a[1]))
		std::reverse(out->arr.begin(), out->arr.end());
	return out;
}
JNodePtr keyOf(const JNodePtr& x, const JNodePtr& key) { return isCur(key) ? funcOf(key)(x) : atKeyOrIndex(x, key); }
JNodePtr fSortBy(const Args& a)
{
	std::vector<std::pair<JNodePtr, JNodePtr>> v;
	for (const JNodePtr& x : asArray(a[0]).arr)
		v.emplace_back(keyOf(x, a[1]), x);
	std::stable_sort(v.begin(), v.end(), [](const auto& x, const auto& y) { return compareNodes(*x.first, *y.first) < 0; });
	JNodePtr out = JNode::array();
	for (const auto& p : v)
		out->arr.push_back(p.second);
	if (optBool(a[2]))
		std::reverse(out->arr.begin(), out->arr.end());
	return out;
}
JNodePtr bestBy(const Args& a, bool max)
{
	JNodePtr best = JNode::null();
	double bestVal = max ? -std::numeric_limits<double>::infinity() : std::numeric_limits<double>::infinity();
	for (const JNodePtr& x : asArray(a[0]).arr)
	{
		const double d = dbl(keyOf(x, a[1]));
		if (max ? d > bestVal : d < bestVal)
		{
			best = x;
			bestVal = d;
		}
	}
	return best;
}
JNodePtr fMaxBy(const Args& a) { return bestBy(a, true); }
JNodePtr fMinBy(const Args& a) { return bestBy(a, false); }

JNodePtr fRandomFrom0To1(const Args&) { return JNode::number(rnd::nextDouble()); }
JNodePtr fRandomFromSchema(const Args& a)
{
	auto len = [&a](size_t i, int def) {
		return a.size() > i && a[i]->type == Dtype::INT && a[i]->intValue >= 0 && a[i]->intValue < INT_MAX ? static_cast<int>(a[i]->intValue) : def;
	};
	auto flag = [&a](size_t i) { return a.size() > i && a[i]->type == Dtype::BOOL && a[i]->boolValue; };
	return randomJson(a[0], len(1, 0), len(2, 10), flag(3), flag(4));
}
JNodePtr fRandomInteger(const Args& a)
{
	if (a[0]->type != Dtype::INT)
		throw argumentError(q("both args to randint must be integers"), 0, fun("randint"));
	const int start = i32(a[0]);
	if (isNull(a[1]))
		return JNode::integer(rnd::next(start));
	if (a[1]->type != Dtype::INT)
		throw argumentError(q("both args to randint must be integers"), 1, fun("randint"));
	return JNode::integer(rnd::next(start, i32(a[1])));
}
JNodePtr fLoopCount(const Args&) { return JNode::integer(g_loopCount); }

JNodePtr fRange(const Args& a)
{
	if (isNull(a[0]))
		throw RemesPathError(q("First argument for range function cannot be null."));
	qint64 start = convertToInt64(*a[0]);
	const bool hasEnd = !isNull(a[1]), hasStep = !isNull(a[2]);
	qint64 end = convertToInt64(*a[1]), step = hasStep ? convertToInt64(*a[2]) : 1;
	JNodePtr out = JNode::array();
	if (hasStep && step == 0)
		throw RemesPathError(q("Can't have a step size of 0 for the range function"));
	if (!hasEnd)
	{
		if (start <= 0)
			return out;
		end = start;
		start = 0;
		step = 1;
	}
	if (start == end || (start < end) != (step > 0))
		return out;
	const quint64 span = start < end ? static_cast<quint64>(end) - static_cast<quint64>(start) : static_cast<quint64>(start) - static_cast<quint64>(end);
	const quint64 absStep = step > 0 ? static_cast<quint64>(step) : 0 - static_cast<quint64>(step);
	const quint64 n = (span - 1) / absStep + 1;
	checkSize(n > static_cast<quint64>(kMaxItems) ? kMaxItems + 1 : static_cast<qint64>(n));
	for (quint64 i = 0; i < n; i++)
		out->arr.push_back(JNode::integer(wrap(static_cast<quint64>(start) + i * static_cast<quint64>(step))));
	return out;
}
void recurseUntil(const JNodePtr& n, const JFunc& f, JNodePtr& out)
{
	try
	{
		const JNodePtr r = f(n);
		if (r->type == Dtype::BOOL && r->boolValue)
		{
			out->arr.push_back(n);
			return;
		}
	}
	catch (const std::exception&)
	{
	}
	for (const JNodePtr& c : n->arr)
		recurseUntil(c, f, out);
	for (const auto& kv : n->obj)
		recurseUntil(kv.second, f, out);
}
JNodePtr fRecurseUntil(const Args& a)
{
	if (!isCur(a[1]))
		throw argumentError(q("second argument must be a function that returns a boolean"), 1, fun("recurse_until"), typeOf(a[1]));
	JNodePtr out = JNode::array();
	recurseUntil(a[0], funcOf(a[1]), out);
	return out;
}
JNodePtr fValues(const Args& a)
{
	JNodePtr out = JNode::array();
	for (const auto& kv : asObject(a[0]).obj)
		out->arr.push_back(kv.second);
	return out;
}
JNodePtr fKeys(const Args& a)
{
	JNodePtr out = JNode::array();
	for (const auto& kv : asObject(a[0]).obj)
		out->arr.push_back(JNode::string(kv.first));
	return out;
}
JNodePtr fItems(const Args& a)
{
	JNodePtr out = JNode::array();
	for (const auto& [k, v] : asObject(a[0]).obj)
		out->arr.push_back(pairOf(JNode::string(k), v));
	return out;
}
JNodePtr fSet(const Args& a)
{
	ObjectBuilder b;
	for (const JNodePtr& c : asArray(a[0]).arr)
		b.set(nodeText(c), JNode::null());
	return b.node;
}
// what a HashSet of the values tells apart: 1, 1.0 and true are not the same
QString identity(const JNodePtr& n)
{
	return QString::number(typeOf(n)) + QLatin1Char(':') + (n->type == Dtype::STR ? n->strValue : n->toString());
}
JNodePtr scalarCopy(const JNodePtr& n)
{
	JNodePtr c = n->copy();
	c->position = 0;
	return c;
}
JNodePtr fUnique(const Args& a)
{
	ObjectBuilder seen;
	for (const JNodePtr& v : asArray(a[0]).arr)
	{
		if (!(typeOf(v) & T::SCALAR))
			throw argumentError(q("First argument to unique must be an array of all scalars."), 0, fun("unique"));
		const QString id = identity(v);
		if (!seen.get(id))
			seen.set(id, scalarCopy(v));
	}
	JNodePtr out = JNode::array();
	for (const auto& kv : seen.node->obj)
		out->arr.push_back(kv.second);
	if (optBool(a[1]))
		sortNodes(out->arr);
	return out;
}
JNodePtr fQuantile(const Args& a)
{
	std::vector<double> v;
	eachNumber(a[0], "Quantile", [&v](double d) { v.push_back(d); });
	const double quantile = dbl(a[1]);
	std::sort(v.begin(), v.end(), [](double x, double y) { return x < y || (std::isnan(x) && !std::isnan(y)); });
	if (v.empty())
		throw RemesPathError(q("Cannot find quantiles of an empty array"));
	if (v.size() == 1)
		return JNode::number(v[0]);
	const double ind = quantile * static_cast<double>(v.size() - 1);
	const double low = std::floor(ind);
	if (!(low >= 0) || low >= static_cast<double>(v.size()))
		throw RemesPathError(q("Index was out of range. Must be non-negative and less than the size of the collection."));
	const size_t i = static_cast<size_t>(low);
	if (ind == low)
		return JNode::number(v[i]);
	const double frac = ind - low;
	return JNode::number(v[i + 1] * frac + v[i] * (1 - frac));
}
JNodePtr fValueCounts(const Args& a)
{
	ObjectBuilder counts;
	for (const JNodePtr& v : asArray(a[0]).arr)
	{
		if (!(typeOf(v) & T::SCALAR) || isNull(v))
			throw RemesPathError(q("Can't count occurrences of objects with null values"));
		const QString id = identity(v);
		if (const JNodePtr p = counts.get(id))
			p->arr[1]->intValue++;
		else
			counts.set(id, pairOf(scalarCopy(v), JNode::integer(1)));
	}
	JNodePtr out = JNode::array();
	for (const auto& kv : counts.node->obj)
		out->arr.push_back(kv.second);
	if (a.size() > 1 && a[1]->type == Dtype::BOOL && a[1]->boolValue)
	{
		std::stable_sort(out->arr.begin(), out->arr.end(), [](const JNodePtr& x, const JNodePtr& y) { return x->arr[1]->intValue < y->arr[1]->intValue; });
		std::reverse(out->arr.begin(), out->arr.end());
	}
	return out;
}
JNodePtr fStrCat(const Args& a)
{
	QString s;
	for (const JNodePtr& n : a)
		s += nodeText(n);
	return JNode::string(s);
}
JNodePtr fStringJoin(const Args& a)
{
	const QString& sep = asString(a[0]);
	QString s;
	const JNode& arr = asArray(a[1]);
	for (size_t i = 0; i < arr.arr.size(); i++)
	{
		if (arr.arr[i]->type != Dtype::STR)
			throw RemesPathError(q("Element %1 of the array had type %2, but the array must contain only strings.").arg(i).arg(formatDtype(typeOf(arr.arr[i]))));
		if (i)
			s += sep;
		s += arr.arr[i]->strValue;
	}
	return JNode::string(s);
}
JNodePtr groupBy(const JNodePtr& itbl, const std::vector<JNodePtr>& keys, size_t i)
{
	const JNodePtr& key = keys[i];
	if (key->type != Dtype::STR && key->type != Dtype::INT)
		throw RemesPathError(q("The GroupBy function can only group by string keys or int indices"));
	ObjectBuilder b;
	for (const JNodePtr& child : asArray(itbl).arr)
	{
		const QString k = nodeText(atKeyOrIndex(child, key));
		JNodePtr group = b.get(k);
		if (!group)
			b.set(k, group = JNode::array());
		group->arr.push_back(child);
	}
	if (i + 1 < keys.size())
		for (auto& kv : b.node->obj)
			kv.second = groupBy(kv.second, keys, i + 1);
	return b.node;
}
JNodePtr fGroupBy(const Args& a)
{
	const std::vector<JNodePtr> keys = a[1]->isArray() ? a[1]->arr : std::vector<JNodePtr>{a[1]};
	if (keys.empty())
		throw RemesPathError(q("Index was out of range. Must be non-negative and less than the size of the collection."));
	return groupBy(a[0], keys, 0);
}
JNodePtr fZip(const Args& a)
{
	const int len = asArray(a[0]).length();
	for (const JNodePtr& x : a)
		if (!x->isArray() || x->length() != len)
			throw RemesPathError(q("The `zip` function expects all input arrays to have equal length"));
	JNodePtr out = JNode::array();
	for (size_t i = 0; i < static_cast<size_t>(len); i++)
	{
		JNodePtr row = JNode::array();
		for (const JNodePtr& x : a)
			row->arr.push_back(x->arr[i]);
		out->arr.push_back(row);
	}
	return out;
}
JNodePtr fDict(const Args& a)
{
	ObjectBuilder b;
	for (const JNodePtr& p : asArray(a[0]).arr)
	{
		const JNodePtr& k = atIndex(p, 0);
		const JNodePtr& v = atIndex(p, 1);
		if (k->type != Dtype::STR)
			throw RemesPathError(
				q("The Dict function's argument must be an array of two-item subarrays where the first item of each subarray is a string."));
		b.set(k->strValue, v);
	}
	return b.node;
}
JNodePtr fConcat(const Args& a)
{
	const QString err = q("All arguments to the 'concat' function must the same type - either arrays or objects");
	if (!a[0]->isIterable())
		throw RemesPathError(err);
	JNodePtr out = JNode::array();
	ObjectBuilder b;
	for (const JNodePtr& x : a)
	{
		if (x->type != a[0]->type)
			throw RemesPathError(err);
		out->arr.insert(out->arr.end(), x->arr.begin(), x->arr.end());
		for (const auto& [k, v] : x->obj)
			b.set(k, v);
	}
	return a[0]->isArray() ? out : b.node;
}
JNodePtr fAppend(const Args& a)
{
	JNodePtr out = JNode::array();
	out->arr = asArray(a[0]).arr;
	out->arr.insert(out->arr.end(), a.begin() + 1, a.end());
	return out;
}
JNodePtr fAt(const Args& a)
{
	if (!a[0]->isIterable())
		throw argumentError(q("got type %1").arg(formatDtype(typeOf(a[0]))), 0, fun("at"));
	auto one = [&a](const JNodePtr& k) { return a[0]->isArray() ? atIndex(a[0], i32(k)) : atKey(a[0], asString(k)); };
	if (!a[1]->isArray())
		return one(a[1]);
	JNodePtr out = JNode::array();
	for (const JNodePtr& k : a[1]->arr)
		out->arr.push_back(one(k));
	return out;
}
JNodePtr fAddItems(const Args& a)
{
	ObjectBuilder b;
	for (const auto& [k, v] : asObject(a[0]).obj)
		b.set(k, v);
	for (size_t i = 1; i + 1 < a.size(); i += 2)
	{
		if (a[i]->type != Dtype::STR)
			throw RemesPathError(q("Even-numbered args to 'add_items' function (new keys) must be strings"));
		b.set(a[i]->strValue, a[i + 1]);
	}
	return b.node;
}
JNodePtr fToRecords(const Args& a)
{
	const QChar s = a[1]->type == Dtype::STR ? firstChar(a[1]) : QChar(QLatin1Char('d'));
	TabularizerStrategy strategy;
	switch (s.unicode())
	{
	case 'd': strategy = TabularizerStrategy::DEFAULT; break;
	case 'r': strategy = TabularizerStrategy::FULL_RECURSIVE; break;
	case 'n': strategy = TabularizerStrategy::NO_RECURSION; break;
	case 's': strategy = TabularizerStrategy::STRINGIFY_ITERABLES; break;
	default:
		throw RemesPathError(q("ToRecords second arg must be either blank or one of\n'd': default\n'r': full recursive\n'n': no recursion\n's': stringify "
							   "iterables\nSee the JSON to CSV form documentation."));
	}
	return buildTable(a[0], *buildSchema(*a[0]), strategy);
}
JNodePtr fPivot(const Args& a)
{
	const JNode& arr = asArray(a[0]);
	if (arr.arr.empty())
		throw RemesPathError(q("Index was out of range. Must be non-negative and less than the size of the collection."));
	if (!arr.arr[0]->isIterable())
		throw RemesPathError(q("First argument to Pivot must be an array of arrays or an array of objects"));
	const bool arrays = arr.arr[0]->isArray();
	auto cell = [arrays](const JNodePtr& row, const JNodePtr& col) { return arrays ? atIndex(row, i32(col)) : atKey(row, asString(col)); };
	ObjectBuilder b;
	for (const JNodePtr& row : arr.arr)
	{
		const QString key = nodeText(cell(row, a[1]));
		JNodePtr v = b.get(key);
		if (!v)
			b.set(key, v = JNode::array());
		v->arr.push_back(cell(row, a[2]));
	}
	const size_t uniq = b.node->obj.size();
	for (size_t i = 3; i < a.size(); i++)
	{
		JNodePtr v = JNode::array();
		for (size_t j = 0; j < arr.arr.size(); j += uniq)
			v->arr.push_back(cell(arr.arr[j], a[i]));
		b.set(arrays ? QString::number(i32(a[i])) : asString(a[i]), v);
	}
	return b.node;
}
JNodePtr fAll(const Args& a)
{
	for (const JNodePtr& n : asArray(a[0]).arr)
		if (!boolArg(n))
			return JNode::boolean(false);
	return JNode::boolean(true);
}
JNodePtr fAny(const Args& a)
{
	for (const JNodePtr& n : asArray(a[0]).arr)
		if (boolArg(n))
			return JNode::boolean(true);
	return JNode::boolean(false);
}
void pathMap(const JNodePtr& x, const QString& path, JNode& out)
{
	if (x->isArray())
		for (size_t i = 0; i < x->arr.size(); i++)
			pathMap(x->arr[i], path + QLatin1Char('[') + QString::number(i) + QLatin1Char(']'), out);
	else if (x->isObject())
		for (const auto& [k, v] : x->obj)
			pathMap(v, path + formatKey(k, KeyStyle::RemesPath), out);
	else
		out.obj.emplace_back(path, x);
}
JNodePtr fPathMap(const Args& a)
{
	if (!a[0]->isIterable())
		badArg("path_map", 0, a[0]);
	JNodePtr out = JNode::object();
	pathMap(a[0], QString(), *out);
	return out;
}

// ---- vectorized functions

JNodePtr fStrLen(const Args& a)
{
	if (a[0]->type != Dtype::STR)
		badArg("s_len", 0, a[0]);
	return JNode::integer(a[0]->strValue.size());
}
JNodePtr fStrMul(const Args& a)
{
	if (!(typeOf(a[1]) & T::INT_OR_BOOL))
		badArg("s_mul", 1, a[1]);
	return JNode::string(strMul(asString(a[0]), i32(a[1])));
}
JNodePtr fStrCount(const Args& a)
{
	qint64 n = 0;
	auto it = regexOf(a[1])->globalMatch(asString(a[0]));
	for (; it.hasNext(); it.next())
		n++;
	return JNode::integer(n);
}
JNodePtr fStrFind(const Args& a)
{
	JNodePtr out = JNode::array();
	auto it = regexOf(a[1])->globalMatch(asString(a[0]));
	while (it.hasNext())
		out->arr.push_back(JNode::string(it.next().captured(0)));
	return out;
}

const char* const kIntRegex = "[+-]?(?:0x[\\da-fA-F]+|\\d+)";
const char* const kNumberRegex = "[+-]?(?:0x[\\da-fA-F]+|\\d+(?:\\.\\d*)?|\\.\\d+)(?:[eE][+-]?\\d+)?";

std::vector<int> columnsToParse(const Args& a, int first, int nColumns, const char* f)
{
	std::vector<int> v;
	for (size_t i = static_cast<size_t>(first); i < a.size(); i++)
	{
		if (a[i]->type != Dtype::INT)
			throw argumentError(q("Arguments %1 onward to %2 must be integers").arg(first).arg(q(f)), first, fun(f));
		const int x = i32(a[i]);
		v.push_back(nColumns >= 1 && x < 0 ? nColumns + x : x);
	}
	std::sort(v.begin(), v.end());
	return v;
}
QString unquoteCsv(const QString& s, QChar quote)
{
	if (!quote.isNull() && s.size() >= 2 && s.at(0) == quote)
		return s.mid(1, s.size() - 2).replace(QString(2, quote), QString(quote));
	return s;
}
JNodePtr findAll(const QString& text, const Regex& rex, const Args& args, int firstOptional, const char* f, int maxGroup, HeaderHandlingInCsv header,
	QChar quote)
{
	std::vector<int> columns = columnsToParse(args, firstOptional, maxGroup, f);
	const int minGroup = header == HeaderHandlingInCsv::INCLUDE_FULL_MATCH_AS_FIRST_ITEM ? 0 : 1;
	if (maxGroup < 0)
	{
		maxGroup = rex->captureCount();
		for (int& c : columns)
			if (c < 0)
				c += maxGroup;
		std::sort(columns.begin(), columns.end());
	}
	const int nColumns = minGroup >= maxGroup ? 1 : maxGroup + 1 - minGroup;
	JNodePtr rows = JNode::array();
	QStringList names;
	int at = 0, extra = 0; // the UTF-8 position of text[at] is at + extra
	auto moveTo = [&](int pos) {
		if (pos > at)
			extra += extraUtf8BytesBetween(text, at, pos);
		else
			extra -= extraUtf8BytesBetween(text, pos, at);
		at = pos;
		return pos + extra;
	};
	auto value = [quote](const QString& s, bool asNumber, int pos) {
		if (!asNumber)
			return JNode::string(unquoteCsv(s, quote), pos);
		JNodePtr n = tryParseNumber(s, pos);
		if (n->type == Dtype::STR)
			n->strValue = unquoteCsv(n->strValue, quote);
		return n;
	};
	bool first = true;
	auto it = rex->globalMatch(text);
	while (it.hasNext())
	{
		const QRegularExpressionMatch m = it.next();
		const int rowPos = moveTo(static_cast<int>(m.capturedStart()));
		if (first && header == HeaderHandlingInCsv::MAP_HEADER_TO_ROWS)
			for (int g = nColumns == 1 ? maxGroup == 1 : minGroup; g <= (nColumns == 1 ? (maxGroup == 1) : maxGroup); g++)
				names << unquoteCsv(m.captured(g), quote);
		const bool asRow = header == HeaderHandlingInCsv::INCLUDE_HEADER_ROWS_AS_ARRAYS || header == HeaderHandlingInCsv::INCLUDE_FULL_MATCH_AS_FIRST_ITEM || !first;
		first = false;
		if (!asRow)
			continue;
		if (nColumns == 1)
		{
			const int g = maxGroup == 1 ? 1 : 0;
			const int pos = m.capturedStart(g) < 0 ? rowPos : moveTo(static_cast<int>(m.capturedStart(g)));
			const JNodePtr v = value(m.captured(g), !columns.empty() && columns[0] >= 0, pos);
			if (header == HeaderHandlingInCsv::MAP_HEADER_TO_ROWS)
			{
				JNodePtr row = JNode::object(rowPos);
				row->set(names[0], v);
				rows->arr.push_back(row);
			}
			else
				rows->arr.push_back(v);
			continue;
		}
		JNodePtr row = header == HeaderHandlingInCsv::MAP_HEADER_TO_ROWS ? JNode::object(rowPos) : JNode::array(rowPos);
		size_t nextColumn = 0;
		int pos = rowPos;
		for (int g = minGroup; g <= maxGroup; g++)
		{
			if (m.capturedStart(g) >= 0)
				pos = moveTo(static_cast<int>(m.capturedStart(g)));
			const bool asNumber = nextColumn < columns.size() && columns[nextColumn] == g - minGroup;
			if (asNumber)
				nextColumn++;
			const JNodePtr v = value(m.captured(g), asNumber, pos);
			if (row->isObject())
				row->set(names[g - minGroup], v);
			else
				row->arr.push_back(v);
		}
		rows->arr.push_back(row);
	}
	return rows;
}
JNodePtr fCsvRead(const Args& a)
{
	if (a[1]->type != Dtype::INT)
		badArg("s_csv", 1, a[1]);
	const int nColumns = i32(a[1]);
	const QChar delim = a.size() > 2 ? firstChar(a[2]) : QChar(QLatin1Char(','));
	g_csvDelimiterInLastQuery = delim;
	const QString newline = a.size() > 3 ? asString(a[3]) : q("\r\n");
	const QChar quote = a.size() > 4 ? firstChar(a[4]) : QChar(QLatin1Char('"'));
	g_csvQuoteCharInLastQuery = quote;
	const QString h = a.size() > 5 ? asString(a[5]) : q("n");
	HeaderHandlingInCsv header;
	if (h == QLatin1String("n"))
		header = HeaderHandlingInCsv::SKIP_HEADER_ROWS_AS_ARRAYS;
	else if (h == QLatin1String("h"))
		header = HeaderHandlingInCsv::INCLUDE_HEADER_ROWS_AS_ARRAYS;
	else if (h == QLatin1String("d"))
		header = HeaderHandlingInCsv::MAP_HEADER_TO_ROWS;
	else
		throw argumentError(q("header_handling (6th argument, default 'n') must be 'n' (no header, rows as arrays), 'h' (include header, rows as arrays), or "
							  "'d' (rows as objects with header as keys)"),
			5, fun("s_csv"));
	static QString lastPattern;
	static Regex last;
	const QString pattern = csvRowRegex(nColumns, delim, newline, quote, true);
	if (!last || pattern != lastPattern)
	{
		last = makeRegex(pattern);
		lastPattern = pattern;
	}
	return findAll(asString(a[0]), last, a, 6, "s_csv", nColumns, header, quote);
}
JNodePtr fToCsv(const Args& a)
{
	const JNode& arr = asArray(a[0]);
	if (arr.arr.empty())
		return JNode::string(QString());
	const QChar delim = a[1]->type == Dtype::STR ? firstChar(a[1]) : QChar(QLatin1Char(','));
	const QString newline = a[2]->type == Dtype::STR ? a[2]->strValue : q("\r\n");
	const QChar quote = a[3]->type == Dtype::STR ? firstChar(a[3]) : QChar(QLatin1Char('"'));
	QString sb;
	int nColumns = 0;
	const bool objects = arr.arr[0]->isObject();
	if (objects)
	{
		for (size_t i = 0; i < arr.arr[0]->obj.size(); i++)
		{
			if (i)
				sb += delim;
			applyQuotesIfNeeded(sb, arr.arr[0]->obj[i].first, delim, quote);
		}
		sb += newline;
	}
	for (const JNodePtr& row : arr.arr)
	{
		if (objects)
			asObject(row);
		else if (!row->isArray())
		{
			csvStringToSb(sb, *row, delim, quote, false);
			nColumns = 1;
			sb += newline;
			continue;
		}
		nColumns = row->length();
		for (int i = 0; i < nColumns; i++)
		{
			if (i)
				sb += delim;
			csvStringToSb(sb, objects ? *row->obj[static_cast<size_t>(i)].second : *row->arr[static_cast<size_t>(i)], delim, quote, false);
		}
		sb += newline;
	}
	if (nColumns == 1)
		sb.chop(newline.size());
	return JNode::string(sb);
}
JNodePtr fCsvRegexAsJNode(const Args& a)
{
	if (a[0]->type != Dtype::INT)
		throw argumentError(q("first arg to csv_regex must be integer, not %1").arg(formatDtype(typeOf(a[0]))), 0, fun("csv_regex"));
	return std::make_shared<JRegex>(makeRegex(csvRowRegex(i32(a[0]), isNull(a[1]) ? QChar(QLatin1Char(',')) : firstChar(a[1]),
		isNull(a[2]) ? q("\r\n") : asString(a[2]), isNull(a[3]) ? QChar(QLatin1Char('"')) : firstChar(a[3]))));
}
JNodePtr fStrFindAll(const Args& a)
{
	const bool full = a.size() > 2 && boolArg(a[2]);
	return findAll(asString(a[0]), regexOf(a[1]), a, 3, "s_fa", -1,
		full ? HeaderHandlingInCsv::INCLUDE_FULL_MATCH_AS_FIRST_ITEM : HeaderHandlingInCsv::INCLUDE_HEADER_ROWS_AS_ARRAYS, QChar());
}
JNodePtr regexSplit(const QString& s, const QRegularExpression& re)
{
	JNodePtr out = JNode::array();
	qsizetype last = 0;
	auto it = re.globalMatch(s);
	while (it.hasNext())
	{
		const QRegularExpressionMatch m = it.next();
		out->arr.push_back(JNode::string(s.mid(last, m.capturedStart() - last)));
		last = m.capturedEnd();
		for (int g = 1; g <= re.captureCount(); g++)
			if (m.capturedStart(g) >= 0)
				out->arr.push_back(JNode::string(m.captured(g)));
	}
	out->arr.push_back(JNode::string(s.mid(last)));
	return out;
}
JNodePtr fStrSplit(const Args& a)
{
	static const QRegularExpression space(QStringLiteral("\\s+"), QRegularExpression::UseUnicodePropertiesOption);
	return regexSplit(asString(a[0]), isNull(a[1]) ? space : *regexOf(a[1]));
}
JNodePtr fStrSplitLines(const Args& a)
{
	static const QRegularExpression eol(QStringLiteral("\\r\\n?|\\n"));
	return regexSplit(asString(a[0]), eol);
}
JNodePtr fStrLower(const Args& a) { return JNode::string(asString(a[0]).toLower()); }
JNodePtr fStrUpper(const Args& a) { return JNode::string(asString(a[0]).toUpper()); }
JNodePtr fStrStrip(const Args& a) { return JNode::string(asString(a[0]).trimmed()); }
JNodePtr fStrSlice(const Args& a)
{
	const QString& s = asString(a[0]);
	const int len = static_cast<int>(s.size());
	if (a[1]->kind() == KindSlicer)
	{
		QString r;
		for (const int i : sliceIndices(len, static_cast<const JSlicer&>(*a[1]).slicer))
			r += s.at(i);
		return JNode::string(r);
	}
	const int i = i32(a[1]);
	if (i >= len || i < -len)
		indexOutOfRange(i, a[0]);
	return JNode::string(s.mid(i < 0 ? i + len : i, 1));
}
JNodePtr fStrSub(const Args& a)
{
	const QString& s = asString(a[0]);
	if (a[1]->kind() != KindRegex)
	{
		const QString& from = asString(a[1]);
		if (from.isEmpty())
			throw RemesPathError(q("String cannot be of zero length."));
		return JNode::string(QString(s).replace(from, asString(a[2])));
	}
	const Regex re = regexOf(a[1]);
	if (!isCur(a[2]))
		return JNode::string(regexReplace(*re, s, asString(a[2])));
	struct LoopCountKeeper
	{
		qint64 previous = g_loopCount;
		~LoopCountKeeper() { g_loopCount = previous; }
	} keeper;
	g_loopCount = 0;
	QString out;
	qsizetype last = 0;
	auto it = re->globalMatch(s);
	while (it.hasNext())
	{
		const QRegularExpressionMatch m = it.next();
		out += QStringView(s).mid(last, m.capturedStart() - last);
		last = m.capturedEnd();
		JNodePtr groups = JNode::array();
		for (int g = 0; g <= re->captureCount(); g++)
			groups->arr.push_back(JNode::string(m.captured(g)));
		const qint64 count = ++g_loopCount;
		out += asString(funcOf(a[2])(groups));
		g_loopCount = count;
	}
	return JNode::string(out + QStringView(s).mid(last));
}
QString padding(const Args& a)
{
	const QString &s = asString(a[0]), &with = asString(a[1]);
	const qint64 missing = convertToInt64(*a[2]) - s.size();
	if (with.isEmpty())
		throw RemesPathError(q("Attempted to divide by zero."));
	if (missing <= 0)
		return QString();
	checkSize(missing);
	return with.repeated((missing + with.size() - 1) / with.size());
}
JNodePtr fStrLeftPad(const Args& a) { return JNode::string(padding(a) + a[0]->strValue); }
JNodePtr fStrRightPad(const Args& a) { return JNode::string(asString(a[0]) + padding(a)); }
JNodePtr fZFill(const Args& a)
{
	const int n = i32(a[1]);
	if (n < 0)
		throw RemesPathError(q("Non-negative number required."));
	checkSize(n);
	return JNode::string(nodeText(a[0]).rightJustified(n, QLatin1Char('0')));
}
JNodePtr fStrFormat(const Args& a)
{
	const StringifyArgs s(a);
	if (a[0]->type != Dtype::STR)
		badArg("s_format", 0, a[0]);
	const bool remember = optBool(a[4]);
	JsonParser parser(LoggerLevel::JSON5, false, false, remember);
	const JNodePtr result = parser.parse(a[0]->strValue);
	if (parser.fatal())
		return JNode::string(a[0]->strValue);
	if (remember)
	{
		switch (s.style.unicode())
		{
		case 'm':
		case 'c': return JNode::string(result->toStringWithComments(parser.comments, s.sortKeys));
		case 'g':
		case 'w': return JNode::string(result->prettyPrintWithComments(parser.comments, s.indent, s.sortKeys, s.indentChar, PrettyPrintStyle::Google));
		case 'p': return JNode::string(result->prettyPrintWithComments(parser.comments, s.indent, s.sortKeys, s.indentChar, PrettyPrintStyle::PPrint));
		default: break;
		}
	}
	return JNode::string(stringify(*result, s, "s_format"));
}
JNodePtr fStrIndex(const Args& a)
{
	if (a[0]->type != Dtype::STR)
		badArg("s_index", 0, a[0]);
	if (a[1]->type == Dtype::STR)
	{
		const qsizetype i = a[0]->strValue.indexOf(a[1]->strValue);
		if (i < 0)
			throw RemesPathError(q("s_index(s, toFind) couldn't find substring toFind in string s"));
		return JNode::integer(i);
	}
	if (a[1]->kind() != KindRegex)
		badArg("s_index", 1, a[1]);
	const QRegularExpressionMatch m = regexOf(a[1])->match(a[0]->strValue);
	if (!m.hasMatch())
		throw RemesPathError(q("s_index(s, toFind) couldn't match regex toFind in string s"));
	return JNode::integer(m.capturedStart());
}
JNodePtr fIsStr(const Args& a) { return JNode::boolean(a[0]->type == Dtype::STR); }
JNodePtr fIsNum(const Args& a) { return JNode::boolean(typeOf(a[0]) & T::NUM); }
JNodePtr fIsExpr(const Args& a) { return JNode::boolean(a[0]->isIterable()); }
JNodePtr fIsNull(const Args& a) { return JNode::boolean(isNull(a[0])); }
JNodePtr fIfElse(const Args& a)
{
	const JNodePtr& v = toBool(a[0]) ? a[1] : a[2];
	return isCur(v) ? funcOf(v)(a[3]) : v;
}
JNodePtr fLog(const Args& a)
{
	if (!(typeOf(a[0]) & T::FLOAT_OR_INT))
		badArg("log", 0, a[0]);
	const double x = dbl(a[0]);
	if (isNull(a[1]))
		return JNode::number(std::log(x));
	const double base = dbl(a[1]);
	if (base == 1 || (x != 1 && (base == 0 || std::isinf(base))))
		return JNode::number(std::numeric_limits<double>::quiet_NaN());
	return JNode::number(std::log(x) / std::log(base));
}
JNodePtr fLog2(const Args& a)
{
	if (!(typeOf(a[0]) & T::FLOAT_OR_INT))
		badArg("log2", 0, a[0]);
	return JNode::number(std::log(dbl(a[0])) / std::log(2.0));
}
JNodePtr fAbs(const Args& a)
{
	if (typeOf(a[0]) & T::INT_OR_BOOL)
	{
		const qint64 v = convertToInt64(*a[0]);
		if (v == std::numeric_limits<qint64>::min())
			throw RemesPathError(q("Negating the minimum value of a twos complement number is invalid."));
		return JNode::integer(v < 0 ? -v : v);
	}
	if (a[0]->type != Dtype::FLOAT)
		badArg("abs", 0, a[0]);
	return JNode::number(std::fabs(a[0]->floatValue));
}
JNodePtr fIsNa(const Args& a) { return JNode::boolean(std::isnan(dbl(a[0]))); }
JNodePtr fToBool(const Args& a) { return JNode::boolean(toBool(a[0])); }
JNodePtr fToStr(const Args& a) { return JNode::string(nodeText(a[0])); }
JNodePtr fToFloat(const Args& a) { return JNode::number(dbl(a[0])); }
JNodePtr fToInt(const Args& a) { return JNode::integer(convertToInt64(*a[0])); }
JNodePtr fToNum(const Args& a)
{
	if (a[0]->type != Dtype::STR)
		return JNode::number(dbl(a[0]));
	static const QRegularExpression hex(QStringLiteral("\\A([+-]?)[0-9]x([0-9a-fA-F]+)\\z"));
	if (const auto m = hex.match(a[0]->strValue); m.hasMatch())
	{
		bool ok = false;
		const quint64 v = m.captured(2).toULongLong(&ok, 16);
		if (!ok)
			throw RemesPathError(q("Value was either too large or too small for an Int64."));
		const double d = static_cast<double>(static_cast<qint64>(v));
		return JNode::number(m.captured(1) == QLatin1String("-") ? -d : d);
	}
	return JNode::number(dbl(a[0]));
}
JNodePtr fRound(const Args& a)
{
	if (a[0]->type == Dtype::INT)
		return JNode::integer(a[0]->intValue);
	if (a[0]->type != Dtype::FLOAT)
		badArg("round", 0, a[0]);
	const double d = a[0]->floatValue;
	if (isNull(a[1]))
		return JNode::integer(convertToInt64(*a[0]));
	const int digits = i32(a[1]);
	if (digits < 0 || digits > 15)
		throw RemesPathError(q("Rounding digits must be between 0 and 15, inclusive."));
	if (!(std::fabs(d) < 1e16))
		return JNode::number(d);
	const double p = std::pow(10.0, digits);
	return JNode::number(std::nearbyint(d * p) / p);
}
JNodePtr fParse(const Args& a)
{
	JsonParser parser(LoggerLevel::JSON5, false, false);
	const JNodePtr result = parser.parse(asString(a[0]));
	JNodePtr out = JNode::object();
	if (const auto e = parser.fatalError(); parser.fatal() && e)
		out->set(q("error"), JNode::string(e->message() + q(" at position %1 (char %2)").arg(QString::number(e->pos), charDisplay(e->curChar))));
	else
		out->set(q("result"), result);
	return out;
}

void replaceNull(Args& a, size_t i, const char* s)
{
	if (a.size() > i && isNull(a[i]))
		a[i] = JNode::string(q(s));
}
void transform_s_csv(Args& a)
{
	replaceNull(a, 2, ",");
	replaceNull(a, 3, "\r\n");
	replaceNull(a, 4, "\"");
	replaceNull(a, 5, "n");
}
void transform_s_fa(Args& a)
{
	if (typeOf(a[1]) & T::STR_OR_REGEX)
		a[1] = transformRegex(a[1]);
	if (a.size() > 2 && isNull(a[2]))
		a[2] = JNode::boolean(false);
}
void transform_s_sub(Args& a)
{
	if (typeOf(a[1]) & T::REGEX)
		a[1] = transformRegex(a[1]);
}
} // namespace

QString csvRowRegex(int nColumns, QChar delim, const QString& newline, QChar quote, bool forMatching)
{
	auto clean = [](QChar c) { return c == QLatin1Char('\t') ? q("\\t") : regexEscape(QString(c)); };
	QString nl;
	if (newline == QLatin1String("\r") || newline == QLatin1String("\\r"))
		nl = q("\\r");
	else if (newline == QLatin1String("\n") || newline == QLatin1String("\\n"))
		nl = q("\\n");
	else if (newline == QLatin1String("\r\n") || newline == QLatin1String("\\r\\n"))
		nl = q("\\r\\n");
	else
		throw RemesPathError(q("newline must be one of [\\r\\n, \\r, \\n] or an escaped form of one of those"));
	const QString d = clean(delim);
	// NPLX: s_csv has a pattern that matches the same and does not run out of PCRE's stack in a long quoted column
	const QString column = q(forMatching ? "([^{DELIM}\\r\\n{QUOTE}]*|{QUOTE}[^{QUOTE}]*+(?:{QUOTE}{2}[^{QUOTE}]*+)*{QUOTE})"
										 : "([^{DELIM}\\r\\n{QUOTE}]*|{QUOTE}(?:[^{QUOTE}]|{QUOTE}{2})*{QUOTE})").replace(q("{QUOTE}"), clean(quote)).replace(q("{DELIM}"), d);
	QString s = q("(?:\\A|(?<=") + nl + q("))");
	for (int i = 0; i < nColumns - 1; i++)
		s += column + d;
	return s + column + q("(?=\\Z|") + nl + QLatin1Char(')');
}

JNodePtr transformRegex(const JNodePtr& n)
{
	if (isCur(n))
		return std::make_shared<CurJson>(T::REGEX, [f = funcOf(n)](const JNodePtr& x) { return transformRegex(f(x)); });
	const QString pat = n->kind() == KindRegex ? static_cast<const JRegex&>(*n).regex->pattern() : asString(n);
	static const QRegularExpression re(QStringLiteral("(?<!\\\\)\\((\\?:)?(INT|NUMBER)\\)"));
	QString fixed;
	qsizetype last = 0;
	auto it = re.globalMatch(pat);
	while (it.hasNext())
	{
		const QRegularExpressionMatch m = it.next();
		fixed += QStringView(pat).mid(last, m.capturedStart() - last);
		last = m.capturedEnd();
		fixed += m.capturedLength(1) > 0 ? q("(?:") : q("(");
		fixed += q(m.capturedView(2) == QLatin1String("INT") ? kIntRegex : kNumberRegex) + QLatin1Char(')');
	}
	fixed += QStringView(pat).mid(last);
	return std::make_shared<JRegex>(makeRegex(fixed, true));
}

const std::map<QString, ArgFunction>& argFunctions()
{
	static const std::map<QString, ArgFunction> table = [] {
		std::map<QString, ArgFunction> r;
		auto add = [&r](JNodePtr (*f)(const Args&), const char* name, int type, int min, int max, bool vectorized, std::vector<int> types, bool deterministic,
					   bool conditional, void (*transform)(Args&)) {
			r[q(name)] = ArgFunction{f, q(name), type, min, max, vectorized, std::move(types), deterministic, conditional, transform};
		};
		add(fAddItems, "add_items", T::OBJ, 3, INT_MAX, false, {T::OBJ, T::STR, T::ANYTHING, T::ANYTHING}, true, false, nullptr);
		add(fAll, "all", T::BOOL, 1, 1, false, {T::ARR}, true, false, nullptr);
		add(fAnd, "and", T::BOOL, 2, INT_MAX, false, {T::ANYTHING | T::FUNCTION, T::ANYTHING | T::FUNCTION, T::ANYTHING | T::FUNCTION}, true, true, nullptr);
		add(fAny, "any", T::BOOL, 1, 1, false, {T::ARR}, true, false, nullptr);
		add(fAppend, "append", T::ARR, 2, INT_MAX, false, {T::ARR, T::ANYTHING, T::ANYTHING}, true, false, nullptr);
		add(fAt, "at", T::ANYTHING, 2, 2, false, {T::ARR_OR_OBJ, T::ARR | T::INT | T::STR}, true, false, nullptr);
		add(fMean, "avg", T::FLOAT, 1, 1, false, {T::ARR}, true, false, nullptr);
		add(fConcat, "concat", T::ARR_OR_OBJ, 2, INT_MAX, false, {T::ITERABLE, T::ITERABLE, T::ITERABLE}, true, false, nullptr);
		add(fCsvRegexAsJNode, "csv_regex", T::REGEX, 1, 4, false, {T::INT, T::STR, T::STR, T::STR}, true, false, nullptr);
		add(fDict, "dict", T::OBJ, 1, 1, false, {T::ARR}, true, false, nullptr);
		add(fEnumerate, "enumerate", T::ARR, 1, 1, false, {T::ARR}, true, false, nullptr);
		add(fFlatten, "flatten", T::ARR, 1, 2, false, {T::ARR, T::INT}, true, false, nullptr);
		add(fGroupBy, "group_by", T::OBJ, 2, 2, false, {T::ARR, T::STR | T::INT | T::ARR}, true, false, nullptr);
		add(fIn, "in", T::BOOL, 2, 2, false, {T::ANYTHING, T::ITERABLE}, true, false, nullptr);
		add(fIndex, "index", T::INT, 2, 3, false, {T::ITERABLE, T::SCALAR, T::BOOL}, true, false, nullptr);
		add(fItems, "items", T::ARR, 1, 1, false, {T::OBJ}, true, false, nullptr);
		add(fIsExpr, "iterable", T::BOOL, 1, 1, false, {T::ANYTHING}, true, false, nullptr);
		add(fKeys, "keys", T::ARR, 1, 1, false, {T::OBJ}, true, false, nullptr);
		add(fLen, "len", T::INT, 1, 1, false, {T::ITERABLE}, true, false, nullptr);
		add(fLoopCount, "loop", T::INT, 0, 0, false, {}, false, false, nullptr);
		add(fMax, "max", T::FLOAT, 1, 1, false, {T::ARR}, true, false, nullptr);
		add(fMaxBy, "max_by", T::ANYTHING, 2, 2, false, {T::ARR, T::STR | T::INT | T::FUNCTION}, true, false, nullptr);
		add(fMean, "mean", T::FLOAT, 1, 1, false, {T::ARR}, true, false, nullptr);
		add(fMin, "min", T::FLOAT, 1, 1, false, {T::ARR}, true, false, nullptr);
		add(fMinBy, "min_by", T::ANYTHING, 2, 2, false, {T::ARR, T::STR | T::INT | T::FUNCTION}, true, false, nullptr);
		add(fOr, "or", T::BOOL, 2, INT_MAX, false, {T::ANYTHING | T::FUNCTION, T::ANYTHING | T::FUNCTION, T::ANYTHING | T::FUNCTION}, true, true, nullptr);
		add(fPathMap, "path_map", T::OBJ, 1, 1, false, {T::ITERABLE}, true, false, nullptr);
		add(fPivot, "pivot", T::OBJ, 3, INT_MAX, false, {T::ARR, T::STR | T::INT, T::STR | T::INT, T::STR | T::INT}, true, false, nullptr);
		add(fQuantile, "quantile", T::FLOAT, 2, 2, false, {T::ARR, T::FLOAT}, true, false, nullptr);
		add(fRandomFrom0To1, "rand", T::FLOAT, 0, 0, false, {}, false, false, nullptr);
		add(fRandomFromSchema, "rand_schema", T::ANYTHING, 1, 5, false, {T::OBJ, T::INT, T::INT, T::BOOL, T::BOOL}, false, false, nullptr);
		add(fRandomInteger, "randint", T::INT, 1, 2, false, {T::INT, T::INT}, false, false, nullptr);
		add(fRange, "range", T::ARR, 1, 3, false, {T::INT, T::INT, T::INT}, true, false, nullptr);
		add(fRecurseUntil, "recurse_until", T::ARR, 2, 2, false, {T::ARR_OR_OBJ, T::FUNCTION | T::ANYTHING}, true, true, nullptr);
		add(fStrCat, "s_cat", T::STR, 1, INT_MAX, false, {T::ANYTHING, T::ANYTHING}, true, false, nullptr);
		add(fStringJoin, "s_join", T::STR, 2, 2, false, {T::STR, T::ARR}, true, false, nullptr);
		add(fSet, "set", T::OBJ, 1, 1, false, {T::ARR}, true, false, nullptr);
		add(fSortBy, "sort_by", T::ARR, 2, 3, false, {T::ARR, T::STR | T::INT | T::FUNCTION, T::BOOL}, true, false, nullptr);
		add(fSorted, "sorted", T::ARR, 1, 2, false, {T::ARR, T::BOOL}, true, false, nullptr);
		add(fStringify, "stringify", T::STR, 1, 4, false, {T::ANYTHING, T::NUL | T::STR, T::BOOL | T::STR, T::INT | T::STR | T::NUL}, true, false, nullptr);
		add(fSum, "sum", T::FLOAT, 1, 1, false, {T::ARR}, true, false, nullptr);
		add(fToCsv, "to_csv", T::STR, 1, 4, false, {T::ARR, T::STR, T::STR, T::STR}, true, false, nullptr);
		add(fToRecords, "to_records", T::ARR, 1, 2, false, {T::ITERABLE, T::STR}, true, false, nullptr);
		add(fTypeOf, "type", T::STR, 1, 1, false, {T::ANYTHING}, true, false, nullptr);
		add(fUnique, "unique", T::ARR, 1, 2, false, {T::ARR, T::BOOL}, true, false, nullptr);
		add(fValueCounts, "value_counts", T::ARR, 1, 2, false, {T::ARR, T::BOOL}, true, false, nullptr);
		add(fValues, "values", T::ARR, 1, 1, false, {T::OBJ}, true, false, nullptr);
		add(fZip, "zip", T::ARR, 2, INT_MAX, false, {T::ARR, T::ARR, T::ARR}, true, false, nullptr);
		add(fAbs, "abs", T::FLOAT_OR_INT, 1, 1, true, {T::FLOAT_OR_INT | T::ITERABLE}, true, false, nullptr);
		add(fToBool, "bool", T::BOOL, 1, 1, true, {T::ANYTHING}, true, false, nullptr);
		add(fToFloat, "float", T::FLOAT, 1, 1, true, {T::ANYTHING}, true, false, nullptr);
		add(fIfElse, "ifelse", T::UNKNOWN, 3, 3, true, {T::ANYTHING, T::ANYTHING | T::FUNCTION, T::ANYTHING | T::FUNCTION}, true, true, nullptr);
		add(fToInt, "int", T::INT, 1, 1, true, {T::ANYTHING}, true, false, nullptr);
		add(fIsExpr, "is_expr", T::BOOL, 1, 1, true, {T::ANYTHING}, true, false, nullptr);
		add(fIsNum, "is_num", T::BOOL, 1, 1, true, {T::ANYTHING}, true, false, nullptr);
		add(fIsStr, "is_str", T::STR, 1, 1, true, {T::ANYTHING}, true, false, nullptr);
		add(fIsNa, "isna", T::BOOL, 1, 1, true, {T::ANYTHING}, true, false, nullptr);
		add(fIsNull, "isnull", T::BOOL, 1, 1, true, {T::ANYTHING}, true, false, nullptr);
		add(fLog, "log", T::FLOAT, 1, 2, true, {T::FLOAT_OR_INT | T::ITERABLE, T::FLOAT_OR_INT}, true, false, nullptr);
		add(fLog2, "log2", T::FLOAT, 1, 1, true, {T::FLOAT_OR_INT | T::ITERABLE}, true, false, nullptr);
		add(fToNum, "num", T::FLOAT, 1, 1, true, {T::ANYTHING}, true, false, nullptr);
		add(fParse, "parse", T::OBJ, 1, 1, true, {T::STR | T::ITERABLE}, true, false, nullptr);
		add(fRound, "round", T::FLOAT_OR_INT, 1, 2, true, {T::FLOAT_OR_INT | T::ITERABLE, T::INT}, true, false, nullptr);
		add(fStrCount, "s_count", T::INT, 2, 2, true, {T::STR | T::ITERABLE, T::STR_OR_REGEX}, true, false, nullptr);
		add(fCsvRead, "s_csv", T::ARR, 2, INT_MAX, true, {T::STR | T::ITERABLE, T::INT, T::STR | T::NUL, T::STR | T::NUL, T::STR | T::NUL, T::STR | T::NUL, T::INT}, true, false, transform_s_csv);
		add(fStrFindAll, "s_fa", T::ARR, 2, INT_MAX, true, {T::STR | T::ITERABLE, T::STR_OR_REGEX, T::BOOL | T::NUL, T::INT}, true, false, transform_s_fa);
		add(fStrFind, "s_find", T::ARR, 2, 2, true, {T::STR | T::ITERABLE, T::REGEX}, true, false, nullptr);
		add(fStrFormat, "s_format", T::STR, 1, 5, true, {T::ANYTHING, T::NUL | T::STR, T::BOOL | T::STR, T::INT | T::STR | T::NUL, T::BOOL | T::NUL}, true, false, nullptr);
		add(fStrIndex, "s_index", T::INT, 2, 2, true, {T::STR | T::ITERABLE, T::STR_OR_REGEX}, true, false, nullptr);
		add(fStrLen, "s_len", T::INT, 1, 1, true, {T::STR | T::ITERABLE}, true, false, nullptr);
		add(fStrSplitLines, "s_lines", T::ARR, 1, 1, true, {T::STR | T::ITERABLE}, true, false, nullptr);
		add(fStrLower, "s_lower", T::STR, 1, 1, true, {T::STR | T::ITERABLE}, true, false, nullptr);
		add(fStrLeftPad, "s_lpad", T::STR, 3, 3, true, {T::STR | T::ITERABLE, T::STR | T::ITERABLE, T::INT | T::ITERABLE}, true, false, nullptr);
		add(fStrMul, "s_mul", T::STR, 2, 2, true, {T::STR | T::ITERABLE, T::INT}, true, false, nullptr);
		add(fStrRightPad, "s_rpad", T::STR, 3, 3, true, {T::STR | T::ITERABLE, T::STR | T::ITERABLE, T::INT | T::ITERABLE}, true, false, nullptr);
		add(fStrSlice, "s_slice", T::STR, 2, 2, true, {T::STR | T::ITERABLE, T::INT_OR_SLICE}, true, false, nullptr);
		add(fStrSplit, "s_split", T::ARR, 1, 2, true, {T::STR | T::ITERABLE, T::STR_OR_REGEX}, true, false, nullptr);
		add(fStrStrip, "s_strip", T::STR, 1, 1, true, {T::STR | T::ITERABLE}, true, false, nullptr);
		add(fStrSub, "s_sub", T::STR, 3, 3, true, {T::STR | T::ITERABLE, T::STR_OR_REGEX, T::STR | T::FUNCTION}, true, false, transform_s_sub);
		add(fStrUpper, "s_upper", T::STR, 1, 1, true, {T::STR | T::ITERABLE}, true, false, nullptr);
		add(fToStr, "str", T::STR, 1, 1, true, {T::ANYTHING}, true, false, nullptr);
		add(fZFill, "zfill", T::STR, 2, 2, true, {T::ANYTHING, T::INT | T::ITERABLE}, true, false, nullptr);
		return r;
	}();
	return table;
}
} // namespace jt
