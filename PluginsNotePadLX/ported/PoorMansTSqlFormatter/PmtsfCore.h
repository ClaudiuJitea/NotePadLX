// Poor Man's T-SQL Formatter library, rewritten in C++ for NotePadLX.
// Copyright (C) 2011 Tao Klerks. GNU Affero General Public License v3, see LICENSE.
// https://github.com/TaoK/PoorMansTSqlFormatter
//
// The parts the Notepad++ plugin uses (PoorMansTSqlFormatterLibShared): TSqlStandardTokenizer, TSqlStandardParser,
// TSqlStandardFormatter and its options, the identity and (minifying) obfuscating formatters used by the
// [noformat] / [minify] comment regions, and the standard keyword remapping.
// NPLX: no HTML output (HTMLColoring is kept in the options string but not used: the plugin writes plain text);
//       line breaks are the given newline (upstream: Environment.NewLine, CRLF on Windows).

#pragma once

#include <QString>

namespace pmtsf
{
struct Options
{
	QString indentString = QStringLiteral("\t");
	int spacesPerTab = 4;
	int maxLineWidth = 999;
	bool expandCommaLists = true;
	bool trailingCommas = false;
	bool spaceAfterExpandedComma = false;
	bool expandBooleanExpressions = true;
	bool expandBetweenConditions = true;
	bool expandCaseStatements = true;
	bool uppercaseKeywords = true;
	bool breakJoinOnSections = false;
	bool htmlColoring = false;
	bool keywordStandardization = false;
	bool expandInLists = true;
	int newClauseLineBreaks = 1;
	int newStatementLineBreaks = 2;

	// the IndentString setter: "\t" and "\s" stand for a tab and a space
	void setIndentString(const QString& value);
	// TSqlStandardFormatterOptions(string serializedString); false (and the defaults kept so far) for an unknown key
	// or a value that doesn't convert, as upstream throws then
	bool parse(const QString& serialized, QString* error = nullptr);
	QString toSerializedString() const;
};

// SqlFormattingManager.Format with a TSqlStandardFormatter: errorsEncountered is set when the parser found errors
// (the output then starts with errorPrefix); throws std::runtime_error on an internal formatter error
QString format(const QString& sql, const Options& options, const QString& errorPrefix, const QString& newLine, bool* errorsEncountered);
} // namespace pmtsf
