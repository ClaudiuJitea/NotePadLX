// JSON Tools for NotePadLX: the JSON model, parser and formatters.
// Copyright (c) 2022 Mark Johnston Olson. Apache License 2.0, see LICENSE.
//
// A port of JsonToolsNppPlugin/JSONTools: JNode.cs (JNode, JObject, JArray, Comment), JsonParser.cs (JsonParser,
// JsonLint and its messages), IniFileParser.cs and YamlDumper.cs. Positions are UTF-8 byte offsets, as upstream.
// NPLX: the line break of pretty-printed output is a parameter (upstream: always CRLF); numbers are written as .NET
//       Framework's double.ToString("R") writes them.

#pragma once

#include <QHash>
#include <QString>
#include <QStringList>

#include <climits>
#include <memory>
#include <optional>
#include <stdexcept>
#include <utility>
#include <vector>

namespace jt
{
enum class Dtype : unsigned short
{
	TYPELESS = 0,
	BOOL = 1,
	INT = 2,
	FLOAT = 4,
	STR = 8,
	NULL_ = 16,
	OBJ = 32,
	ARR = 64,
	UNKNOWN = 128,
	REGEX = 256,
	SLICE = 512,
	FUNCTION = 4096,
	ARR_OR_OBJ = ARR | OBJ,
};

enum class PrettyPrintStyle
{
	Google,
	Whitesmith,
	PPrint
};

enum class KeyStyle
{
	JavaScript,
	Python,
	RemesPath
};

enum class DocumentType
{
	NONE,
	JSON,
	JSONL,
	INI,
	REGEX
};

enum class LoggerLevel
{
	STRICT,
	OK,
	NAN_INF,
	JSONC,
	JSON5
};

enum class ParserState
{
	STRICT,
	OK,
	NAN_INF,
	JSONC,
	JSON5,
	BAD,
	FATAL,
	SCHEMA
};

constexpr QChar DEFAULT_PATH_SEPARATOR(0x01);
constexpr int PPRINT_LINE_LENGTH = 79;
constexpr int MAX_RECURSION_DEPTH = 512;

struct Comment
{
	QString content;
	bool isMultiline = false;
	int position = 0;
};

class JNode;
using JNodePtr = std::shared_ptr<JNode>;

// JNode, JObject and JArray in one class: an object keeps its keys in insertion order, as a .NET Dictionary does
class JNode
{
public:
	JNode() = default;
	JNode(const JNode&) = default;
	JNode& operator=(const JNode&) = default;
	virtual ~JNode() = default;
	// 0 for JSON; the nodes of a RemesPath query (JtRemesPath.h) have a kind of their own
	virtual int kind() const { return 0; }

	Dtype type = Dtype::NULL_;
	int position = 0;
	bool boolValue = false;
	qint64 intValue = 0;
	double floatValue = 0;
	QString strValue;
	std::vector<JNodePtr> arr;
	std::vector<std::pair<QString, JNodePtr>> obj;

	static JNodePtr null(int position = 0);
	static JNodePtr boolean(bool v, int position = 0);
	static JNodePtr integer(qint64 v, int position = 0);
	static JNodePtr number(double v, int position = 0);
	static JNodePtr string(const QString& v, int position = 0);
	static JNodePtr array(int position = 0);
	static JNodePtr object(int position = 0);

	bool isArray() const { return type == Dtype::ARR; }
	bool isObject() const { return type == Dtype::OBJ; }
	bool isIterable() const { return isArray() || isObject(); }
	int length() const { return static_cast<int>(isArray() ? arr.size() : obj.size()); }

	// object access
	JNodePtr get(const QString& key) const;
	void set(const QString& key, JNodePtr value); // an existing key keeps its place
	bool remove(const QString& key);
	int objIndex(const QString& key) const;

	// ToString: compact JSON
	QString toString(bool sortKeys = true, const QString& keyValueSep = QStringLiteral(": "), const QString& itemSep = QStringLiteral(", "),
		int maxLength = INT_MAX) const;
	QString toStringAndChangePositions(bool sortKeys = true, const QString& keyValueSep = QStringLiteral(": "),
		const QString& itemSep = QStringLiteral(", "), int maxLength = INT_MAX);
	QString prettyPrint(int indent = 4, bool sortKeys = true, PrettyPrintStyle style = PrettyPrintStyle::Google, int maxLength = INT_MAX,
		QChar indentChar = QLatin1Char(' ')) const;
	QString prettyPrintAndChangePositions(int indent = 4, bool sortKeys = true, PrettyPrintStyle style = PrettyPrintStyle::Google,
		int maxLength = INT_MAX, QChar indentChar = QLatin1Char(' '));
	QString toStringWithComments(std::vector<Comment>& comments, bool sortKeys = true) const;
	QString toStringWithCommentsAndChangePositions(std::vector<Comment>& comments, bool sortKeys = true);
	QString prettyPrintWithComments(std::vector<Comment>& comments, int indent = 4, bool sortKeys = true, QChar indentChar = QLatin1Char(' '),
		PrettyPrintStyle style = PrettyPrintStyle::Google) const;
	QString prettyPrintWithCommentsAndChangePositions(std::vector<Comment>& comments, int indent = 4, bool sortKeys = true,
		QChar indentChar = QLatin1Char(' '), PrettyPrintStyle style = PrettyPrintStyle::Google);
	QString toJsonLines(bool sortKeys = true, const QString& keyValueSep = QStringLiteral(": "), const QString& itemSep = QStringLiteral(", ")) const;
	QString toIniFile(const std::vector<Comment>& comments) const; // throws std::runtime_error
	QString valueOrToString() const { return type == Dtype::STR ? strValue : toString(); }

	// paths
	bool containsPosition(int pos) const;
	QString pathToPosition(int pos, KeyStyle style = KeyStyle::Python, QChar separator = DEFAULT_PATH_SEPARATOR); // throws std::invalid_argument

	virtual JNodePtr copy() const;
	bool equals(const JNode& other) const; // throws std::invalid_argument when the types cannot be compared

	// the helpers of the formatters (internal)
	int toStringHelper(bool sortKeys, const QString& kvSep, const QString& itemSep, QString& sb, bool changePositions, int extra, int maxLength);
	int prettyPrintHelper(int indent, bool sortKeys, PrettyPrintStyle style, int depth, QString& sb, bool changePositions, int extra, int maxLength,
		QChar indentChar);
	int pprintHelper(int indent, int depth, bool sortKeys, QString& sb, bool changePositions, int extra, int maxLineEnd, int maxLength, QChar indentChar);
	std::pair<int, int> prettyPrintWithCommentsHelper(std::vector<Comment>& comments, int commentIdx, int indent, bool sortKeys, int depth, QString& sb,
		bool changePositions, int extra, QChar indentChar, bool pprint);
	std::pair<int, int> pprintWithCommentsHelper(std::vector<Comment>& comments, int commentIdx, int indent, bool sortKeys, int depth, QString& sb,
		bool changePositions, int extra, QChar indentChar, int maxSbLen);
	int compressedLengthAndPositionsWithinThresholds(int sbLength, int maxInitialPosition, int maxSbLen) const;
	std::vector<QString> keys(bool sortKeys) const;

private:
	QString prettyPrintWithCommentsStarter(std::vector<Comment>& comments, bool changePositions, int indent, bool sortKeys, QChar indentChar,
		PrettyPrintStyle style);
	QString pathToPositionHelper(int pos, KeyStyle style, std::vector<std::pair<bool, QString>>& path, QChar separator);
};

// line break of pretty-printed JSON and of comments (upstream: JNode.NL = "\r\n")
void setNewLine(const QString& nl);
const QString& newLine();
const QString& newLine();

QString strToString(const QString& s, bool quoted);
QString doubleToString(double d);
QString formatKey(const QString& key, KeyStyle style = KeyStyle::Python, QChar separator = DEFAULT_PATH_SEPARATOR);
QString formatIndex(int idx, QChar separator);
void throwIfPathSeparatorInvalid(QChar sep);
int extraUtf8Bytes(QChar c);
int extraUtf8BytesBetween(const QString& s, int start, int end);
int endOfPreviousLine(const QString& inp, int ii, int start);
// how .NET sorts strings: in the order of the user's language
int compareStrings(const QString& a, const QString& b);
QString unquotedStartPattern(); // the characters that a JSON5 unquoted key can start with
QString unescapeUnquotedKey(const QString& s);
// C#'s double.Parse(s, invariant) (NumberStyles.Float | AllowThousands)
std::optional<double> parseDotNetDouble(const QString& s, bool* overflow = nullptr);

// ---------------------------------------------------------------------------------------------------------------

enum class JsonLintType : short
{
	OK_CONTROL_CHAR = 0,
	NAN_INF_Infinity = (2 - 1) << 10,
	NAN_INF_NaN,
	JSONC_JAVASCRIPT_COMMENT = (3 - 1) << 10,
	JSON5_WHITESPACE_CHAR = (4 - 1) << 10,
	JSON5_SINGLEQUOTED_STRING,
	JSON5_ESCAPED_NEWLINE,
	JSON5_X_ESCAPE,
	JSON5_ESCAPED_CHAR,
	JSON5_UNQUOTED_KEY,
	JSON5_NUM_LEADING_PLUS,
	JSON5_HEX_NUM,
	JSON5_NUM_LEADING_DECIMAL_POINT,
	JSON5_NUM_TRAILING_DECIMAL_POINT,
	JSON5_COMMA_AFTER_LAST_ELEMENT_ARRAY,
	JSON5_COMMA_AFTER_LAST_ELEMENT_OBJECT,
	BAD_UNTERMINATED_MULTILINE_COMMENT = (5 - 1) << 10,
	BAD_PYTHON_COMMENT,
	BAD_STRING_CONTAINS_NEWLINE,
	BAD_UNTERMINATED_STRING,
	BAD_KEY_CONTAINS_NEWLINE,
	BAD_INVALID_UNQUOTED_KEY,
	BAD_PYTHON_nan,
	BAD_PYTHON_None,
	BAD_PYTHON_inf,
	BAD_UNNECESSARY_LEADING_0,
	BAD_SLASH_FRACTION,
	BAD_NUMBER_INVALID_FORMAT,
	BAD_TWO_CONSECUTIVE_COMMAS_ARRAY,
	BAD_COMMA_BEFORE_FIRST_ELEMENT_ARRAY,
	BAD_ARRAY_ENDSWITH_CURLYBRACE,
	BAD_NO_COMMA_BETWEEN_ARRAY_ITEMS,
	BAD_COLON_BETWEEN_ARRAY_ITEMS,
	BAD_UNTERMINATED_ARRAY,
	BAD_TWO_CONSECUTIVE_COMMAS_OBJECT,
	BAD_COMMA_BEFORE_FIRST_PAIR_OBJECT,
	BAD_OBJECT_ENDSWITH_SQUAREBRACE,
	BAD_NO_COMMA_BETWEEN_OBJECT_PAIRS,
	BAD_COMMA_AFTER_OBJECT_KEY,
	BAD_UNTERMINATED_OBJECT,
	BAD_COLON_BETWEEN_OBJECT_PAIRS,
	BAD_CHAR_WHERE_COLON_EXPECTED,
	BAD_NO_COLON_BETWEEN_OBJECT_KEY_VALUE,
	BAD_DUPLICATE_KEY,
	BAD_PYTHON_True,
	BAD_PYTHON_False,
	BAD_JAVASCRIPT_undefined,
	BAD_CHAR_INSTEAD_OF_EOF,
	BAD_FLOAT_TOO_LARGE,
	FATAL_EXPECTED_JAVASCRIPT_COMMENT = (6 - 1) << 10,
	FATAL_HEXADECIMAL_TOO_SHORT,
	FATAL_UNTERMINATED_KEY = FATAL_EXPECTED_JAVASCRIPT_COMMENT + 3,
	FATAL_INVALID_STARTSWITH_n,
	FATAL_PLUS_OR_MINUS_AT_EOF,
	FATAL_INVALID_STARTSWITH_I,
	FATAL_INVALID_STARTSWITH_N,
	FATAL_INVALID_STARTSWITH_i,
	FATAL_HEX_INT_OVERFLOW,
	FATAL_SECOND_DECIMAL_POINT,
	FATAL_NUM_TRAILING_e_OR_E,
	FATAL_MAX_RECURSION_DEPTH,
	FATAL_UNEXPECTED_EOF,
	FATAL_NO_VALID_LITERAL_POSSIBLE,
	FATAL_INVALID_STARTSWITH_t,
	FATAL_INVALID_STARTSWITH_f,
	FATAL_INVALID_STARTSWITH_T,
	FATAL_INVALID_STARTSWITH_F,
	FATAL_INVALID_STARTSWITH_u,
	FATAL_BADLY_LOCATED_CHAR,
	FATAL_NO_INPUT,
	FATAL_ONLY_WHITESPACE_COMMENTS,
	FATAL_JSONL_NOT_ONE_DOC_PER_LINE,
	FATAL_UNSPECIFIED_ERROR = FATAL_EXPECTED_JAVASCRIPT_COMMENT + 25,
	SCHEMA_TYPE_MISMATCH = (8 - 1) << 10,
};

struct JsonLint
{
	JsonLintType lintType = JsonLintType::OK_CONTROL_CHAR;
	int pos = 0;
	QChar curChar;
	QString param1, param2;

	ParserState severity() const { return static_cast<ParserState>((static_cast<int>(lintType) >> 10) + 1); }
	QString message() const;
	QString toString() const; // "Syntax error (severity = ...) at position ... (char ...): message"
	JNodePtr toJson() const;
};

QString parserStateName(ParserState s);
QString loggerLevelName(LoggerLevel l);
QString charDisplay(QChar c);

class JsonParserException : public std::runtime_error
{
public:
	explicit JsonParserException(const JsonLint& lint);
	JsonLint lint;
};

class JsonParser
{
public:
	explicit JsonParser(LoggerLevel loggerLevel = LoggerLevel::NAN_INF, bool throwIfLogged = true, bool throwIfFatal = true, bool rememberComments = false);

	std::vector<JsonLint> lint;
	int ii = 0;
	std::vector<Comment> comments;
	bool rememberComments = false;
	LoggerLevel loggerLevel;
	bool throwIfLogged;
	bool throwIfFatal;

	ParserState state() const { return _state; }
	int utf8Pos() const { return ii + _utf8ExtraBytes; }
	bool fatal() const { return _state == ParserState::FATAL; }
	bool hasLogged() const { return static_cast<int>(_state) > static_cast<int>(loggerLevel); }
	bool exitedEarly() const { return fatal() || (throwIfLogged && hasLogged()); }
	std::optional<JsonLint> fatalError() const;

	JNodePtr parse(const QString& inp);
	JNodePtr parseJsonLines(const QString& inp);
	JNodePtr parseSomething(const QString& inp, int recursionDepth);
	JNodePtr parseString(const QString& inp);
	void reset();

private:
	bool handleError(JsonLintType type, const QString& inp, int pos, const QString& p1 = QString(), const QString& p2 = QString());
	void consumeLine(const QString& inp);
	bool consumeInsignificantChars(const QString& inp);
	int parseHexChar(const QString& inp, int length);
	bool handleCharErrors(int c, const QString& inp, int ii);
	QString parseKey(const QString& inp, bool& ok);
	QString parseUnquotedKey(const QString& inp, bool& ok);
	JNodePtr parseNumber(const QString& inp);
	JNodePtr parseArray(const QString& inp, int recursionDepth);
	JNodePtr parseObject(const QString& inp, int recursionDepth);

	ParserState _state = ParserState::STRICT;
	int _utf8ExtraBytes = 0;
};

// ---------------------------------------------------------------------------------------------------------------

class IniParserException : public std::runtime_error
{
public:
	IniParserException(const QString& message, QChar c, int pos, int lineNum);
	QString message;
	QChar curChar;
	int position;
	int lineNum;
	QString toString() const;
	JsonLint toJsonLint() const;
};

class IniFileParser
{
public:
	std::vector<Comment> comments;
	JNodePtr parse(const QString& inp); // throws IniParserException

private:
	JNodePtr parseSection(const QString& inp, const QString& header);
	std::pair<QString, JNodePtr> parseKeyValuePair(const QString& inp, int keyIndent);
	int consumeInsignificantChars(const QString& inp);
	void consumeLine(const QString& inp);
	int consumeToIndent(const QString& inp);
	int utf8Pos() const { return _ii + _utf8ExtraBytes; }
	int _ii = 0;
	int _utf8ExtraBytes = 0;
	int _lineNum = 0;
};

QString dumpYaml(const JNode& json, int indent = 4);
} // namespace jt
