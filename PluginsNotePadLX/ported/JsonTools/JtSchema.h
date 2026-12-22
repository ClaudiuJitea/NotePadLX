// JSON Tools for NotePadLX: JSON schemas, random JSON and the conversion of JSON to tables.
// Copyright (c) 2022 Mark Johnston Olson. Apache License 2.0, see LICENSE.
//
// A port of JsonToolsNppPlugin/JSONTools: JsonSchemaMaker.cs, JsonSchemaValidator.cs, RandomJsonFromSchema.cs, JsonTabularize.cs,
// and of Utils/RandomStringFromRegex.cs.

#pragma once

#include "JtRemesPath.h"

namespace jt
{
struct Schema;
using SchemaPtr = std::shared_ptr<Schema>;
struct Schema // what BuildSchema makes; an empty one validates everything
{
	std::optional<int> type; // bits of Dtype
	std::optional<std::vector<SchemaPtr>> anyOf;
	SchemaPtr items;
	std::optional<std::vector<std::pair<QString, SchemaPtr>>> properties;
	std::optional<QStringList> required;
	bool requiredIsSet = true;
	bool propertiesFirst = false;

	bool empty() const { return !type && !anyOf && !items && !properties && !required; }
	SchemaPtr property(const QString& key) const;
};
QString schemaTypeName(int type);
SchemaPtr buildSchema(const JNode& json);
JNodePtr schemaToJNode(const Schema& s);
JNodePtr getSchema(const JNode& json); // with "$schema"

// ---------------------------------------------------------------------------------------------------------------

constexpr int SCHEMA_RECURSION_LIMIT = 64;
using ValidationFunc = std::function<bool(const JNodePtr&, std::vector<JsonLint>&)>; // true: valid
ValidationFunc compileValidationFunc(const JNodePtr& schema, int maxLintCount); // throws RemesPathError when the schema is bad

// ---------------------------------------------------------------------------------------------------------------

namespace rnd
{
double nextDouble(); // [0, 1)
int next(int maxExclusive);
int next(int min, int maxExclusive); // throws RemesPathError when min > max
} // namespace rnd
// a function that makes random strings that match the regular expression (ASCII only); throws RemesPathError
std::function<QString()> randomStringGenerator(const QString& regex, bool ignoreCase = false, bool dotAll = false);
// the regular expressions of the schema that random strings cannot be made for: (regex, error message)
std::vector<std::pair<QString, QString>> incompatiblePatterns(const JNodePtr& schema);
JNodePtr randomJson(const JNodePtr& schema, int minArrayLength, int maxArrayLength, bool extendedAsciiStrings, bool usePatterns);

// ---------------------------------------------------------------------------------------------------------------

enum class TabularizerStrategy
{
	DEFAULT,
	FULL_RECURSIVE,
	NO_RECURSION,
	STRINGIFY_ITERABLES
};
namespace JsonFormat
{
constexpr int BAD = 1, REC = 2, ROW = 4, SCAL = 8, SQR = 16, TAB = 32, ANY_TABLE = SQR | REC | TAB;
}
int classifySchema(const Schema& s);
std::vector<std::pair<QString, int>> findTabsInSchema(const Schema& s); // the path (as JSON) and the format of every table
JNodePtr buildTable(const JNodePtr& json, const Schema& s, TabularizerStrategy strategy, const QString& keySep = QStringLiteral("."));
QString tableToCsv(const JNode& table, QChar delim = QLatin1Char(','), QChar quote = QLatin1Char('"'), const QString& newline = QStringLiteral("\n"),
	QStringList header = {}, bool boolsAsInts = false, bool useFirstRowKeysAsHeader = false);
void applyQuotesIfNeeded(QString& sb, const QString& s, QChar delim, QChar quote);
void csvStringToSb(QString& sb, const JNode& n, QChar delim, QChar quote, bool boolsAsInts);
} // namespace jt
