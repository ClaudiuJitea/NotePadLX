// JSON Tools for NotePadLX: RemesPath, the query language of the tree viewer.
// Copyright (c) 2022 Mark Johnston Olson. Apache License 2.0, see LICENSE.
//
// A port of JsonToolsNppPlugin/JSONTools: RemesPathLexer.cs, RemesPathJNodes.cs, RemesPath.cs and RemesPathFunctions.cs.
// NPLX: regular expressions are PCRE's (QRegularExpression) with .NET's meaning of \d, \w, $ and of the replacement patterns.
//       Error messages have no .NET stack trace; "Unable to cast" errors say which JSON types they are about.

#pragma once

#include "JtCore.h"

#include <QRegularExpression>

#include <functional>
#include <map>

namespace jt
{
// combinations of Dtype, as bits
namespace T
{
constexpr int BOOL = 1, INT = 2, FLOAT = 4, STR = 8, NUL = 16, OBJ = 32, ARR = 64, UNKNOWN = 128, REGEX = 256, SLICE = 512, FUNCTION = 4096;
constexpr int FLOAT_OR_INT = FLOAT | INT, INT_OR_BOOL = INT | BOOL, NUM = FLOAT | INT | BOOL, ITERABLE = UNKNOWN | ARR | OBJ;
constexpr int STR_OR_REGEX = STR | REGEX, INT_OR_SLICE = INT | SLICE, ARR_OR_OBJ = ARR | OBJ;
constexpr int SCALAR = FLOAT | INT | BOOL | STR | NUL | REGEX, ANYTHING = SCALAR | ITERABLE;
} // namespace T

inline int bits(Dtype t) { return static_cast<int>(t); }
inline int typeOf(const JNodePtr& n) { return static_cast<int>(n->type); }
QString formatDtype(int type);

// every error of a query; what() is the message in UTF-8
class RemesPathError : public std::runtime_error
{
public:
	explicit RemesPathError(const QString& m) : std::runtime_error(m.toStdString()), message(m) {}
	QString message;
};
class RemesPathArgumentError : public RemesPathError
{
public:
	using RemesPathError::RemesPathError;
};
QString markLocationOfSyntaxError(const QString& query, int pos, const QString& msg);
// RemesParser.PrettifyException, for any std::exception
QString prettifyException(const std::exception& ex);

using JFunc = std::function<JNodePtr(const JNodePtr&)>;
using Regex = std::shared_ptr<const QRegularExpression>;
using Slicer = std::vector<std::optional<int>>;

enum NodeKind
{
	KindJson = 0,
	KindCurJson,
	KindRegex,
	KindSlicer,
	KindMutator,
	KindContext,
	KindVarAssign,
	KindLoopEnd
};

class CurJson : public JNode // a function of the input
{
public:
	CurJson(int t, JFunc f) : function(std::move(f)) { type = static_cast<Dtype>(t); }
	int kind() const override { return KindCurJson; }
	JNodePtr copy() const override { return std::make_shared<CurJson>(*this); }
	JFunc function;
};

class JRegex : public JNode
{
public:
	explicit JRegex(Regex r) : regex(std::move(r)) { type = Dtype::REGEX; }
	int kind() const override { return KindRegex; }
	JNodePtr copy() const override { return std::make_shared<JRegex>(*this); }
	Regex regex;
};

class JSlicer : public JNode
{
public:
	explicit JSlicer(Slicer s) : slicer(std::move(s)) { type = Dtype::SLICE; }
	int kind() const override { return KindSlicer; }
	JNodePtr copy() const override { return std::make_shared<JSlicer>(*this); }
	Slicer slicer;
};

// new Regex(pattern, options) as .NET does it; throws RemesPathError
Regex makeRegex(const QString& pattern, bool multiline = false, bool ignoreCase = false);
bool regexIsMatch(const Regex& re, const QString& s);
QString regexEscape(const QString& s);
QString regexReplace(const QRegularExpression& re, const QString& s, const QString& replacement); // .NET's $1, ${name}, $&, $$...
std::vector<int> sliceIndices(int len, const Slicer& slicer); // throws RemesPathError when the stride is 0
// JNode.CompareTo; throws std::invalid_argument when the types cannot be compared
int compareNodes(const JNode& a, const JNode& b);
void sortNodes(std::vector<JNodePtr>& v);
// casts, with upstream's messages when the type is not the expected one
const JNode& asArray(const JNodePtr& n);
const JNode& asObject(const JNodePtr& n);
const QString& asString(const JNodePtr& n);
// .NET's Convert.ToDouble, ToInt64, ToInt32
double convertToDouble(const JNode& n);
qint64 convertToInt64(const JNode& n);
int convertToInt32(const JNode& n);
bool toBool(const JNodePtr& n);
JNodePtr tryParseNumber(const QString& s, int position); // JsonParser.TryParseNumber: a number, or the string
QString stringToBacktickString(const QString& s);

// an object that is filled quickly however many keys it has
class ObjectBuilder
{
public:
	explicit ObjectBuilder(int position = 0) : node(JNode::object(position)) {}
	void set(const QString& key, const JNodePtr& value);
	JNodePtr get(const QString& key) const;
	JNodePtr node;

private:
	QHash<QString, int> _index;
};

struct Binop
{
	std::function<JNodePtr(const JNodePtr&, const JNodePtr&)> function;
	float precedence = 0;
	QString name;
	bool isRightAssociative = false;

	bool precedesLeft(float left) const { return left > precedence ? false : left < precedence ? true : isRightAssociative; }
	JNodePtr call(const JNodePtr& l, const JNodePtr& r) const;
	JNodePtr resolve(const JNodePtr& l, const JNodePtr& r) const;

private:
	JNodePtr twoJsons(const JNodePtr& l, const JNodePtr& r) const;
	int outType(int l, int r) const;
};
using BinopPtr = std::shared_ptr<const Binop>;
const std::map<QString, BinopPtr>& binops();

struct UnaryOp
{
	JNodePtr (*function)(const JNodePtr&);
	float precedence;
	QString name;
	bool isSelfNegating;
	int (*outputType)(int);
	JNodePtr call(const JNodePtr& x) const;
};
const std::map<QString, UnaryOp>& unaryOps();

using Args = std::vector<JNodePtr>;
struct ArgFunction
{
	JNodePtr (*call)(const Args&);
	QString name;
	int type;
	int minArgs;
	int maxArgs;
	bool isVectorized;
	std::vector<int> inputTypes;
	bool isDeterministic = true;
	bool conditionalExecution = false;
	void (*argsTransform)(Args&) = nullptr;

	int typeOptions(int argNum) const
	{
		return inputTypes[std::min(static_cast<size_t>(argNum), inputTypes.size() - 1)] | T::UNKNOWN;
	}
	int outputType(const JNodePtr& x) const { return isVectorized && (typeOf(x) & T::ITERABLE) ? typeOf(x) : type; }
	void checkType(const JNodePtr& x, int argNum) const;
	[[noreturn]] void throwWrongArgCount(int count) const;
	void padToMaxArgs(Args& args) const;
};
const std::map<QString, ArgFunction>& argFunctions();
RemesPathArgumentError argumentError(const QString& description, int argNum, const ArgFunction& f, int gotType = T::NUL);
void initializeGlobals();

// the delimiter and the quote of the last s_csv call (0: none), used when the document of a query is saved as CSV again
extern QChar g_csvDelimiterInLastQuery, g_csvQuoteCharInLastQuery;

enum class HeaderHandlingInCsv
{
	SKIP_HEADER_ROWS_AS_ARRAYS,
	INCLUDE_HEADER_ROWS_AS_ARRAYS,
	MAP_HEADER_TO_ROWS,
	INCLUDE_FULL_MATCH_AS_FIRST_ITEM
};
QString csvRowRegex(int nColumns, QChar delim = QLatin1Char(','), const QString& newline = QStringLiteral("\r\n"), QChar quote = QLatin1Char('"'),
	bool forMatching = false);
JNodePtr transformRegex(const JNodePtr& regexOrString);

class RemesParser
{
public:
	JNodePtr compile(const QString& query);
	JNodePtr search(const QString& query, const JNodePtr& json);

	static bool canOperate(const JNodePtr& n);
	static bool isMutator(const JNodePtr& n);
	static JNodePtr operate(const JNodePtr& query, const JNodePtr& input);

private:
	QHash<QString, JNodePtr> _cache;
	QStringList _order; // least recently used first
};
QString describeNode(const JNode& n); // ToString() of any node
} // namespace jt
