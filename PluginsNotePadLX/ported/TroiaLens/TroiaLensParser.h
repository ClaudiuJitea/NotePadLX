// The TROIA CODE EXECUTION TRACE parser and analysis of TroiaLens (web/src/lib/parser.ts, analyze.ts), in C++.
#pragma once

#include <QList>
#include <QMap>
#include <QString>
#include <QStringList>

#include <optional>
#include <vector>

namespace troia
{
enum class Kind
{
	If,
	Loop,
	While,
	Return,
	Object,
	Message,
	Assign,
	Call,
	Sql,
	Table,
	Switch,
	Params,
	Other
};

struct SqlInfo
{
	QString verb;
	QStringList tables;
	QString normalized;
	std::optional<int> rows;
	QString resolved;
	bool cached = false;
};

struct MessageInfo
{
	QString module, type, number, text;
};

struct Statement
{
	int id = 0, fileLine = 0;
	double ms = 0, exclMs = 0;
	int scopeId = 0, srcLine = 0;
	QString code, trail;
	Kind kind = Kind::Other;
	QStringList details;
	int span = 0;
	int loopId = -1;
	std::optional<int> loopRows, iterations, blockEnd;
	std::optional<SqlInfo> sql;
	std::optional<MessageInfo> message;
};

struct Scope
{
	int id = 0;
	QString name, label, owner;
	int parent = -1, depth = 0, startLine = 0, endLine = 0;
	std::vector<int> kids; // >= 0 statement id, < 0 ~scope id
	bool implicit = false;
	int callerLoop = -1;
	double selfMs = 0, totalMs = 0;
	int stmtCount = 0, totalStmtCount = 0, sqlCount = 0, totalSqlCount = 0;
};

enum class IssueKind
{
	Error,
	Warning,
	MissingParam
};

struct Issue
{
	IssueKind kind = IssueKind::Error;
	int fileLine = 0, lineEnd = 0, scopeId = 0, stmtId = -1;
	QString text;
	QStringList details;
};

struct Dump
{
	QString name, dbName;
	int fileLine = 0, lineEnd = 0, scopeId = 0, stmtId = -1, rowCount = 0;
	QStringList lines;
};

struct Meta
{
	QString title;
	QList<QPair<QString, QList<QPair<QString, QString>>>> sections;
};

struct Parsed
{
	Meta meta;
	std::vector<Scope> scopes;
	std::vector<Statement> statements;
	std::vector<Issue> issues;
	std::vector<Dump> dumps;
	int lineCount = 0, bodyStartLine = 0;
	QStringList warnings;
};

enum class Severity
{
	Critical,
	Warning,
	Info
};

struct Finding
{
	Severity severity = Severity::Info;
	QString title, detail;
	int penalty = 0;
	int fileLine = 0;
};

struct MethodStat
{
	QString name, label, owner;
	int calls = 0;
	double selfMs = 0, totalMs = 0;
	int stmts = 0, sql = 0, firstScope = 0;
};

struct SqlGroup
{
	QString normalized, verb;
	QStringList tables;
	int count = 0;
	double totalMs = 0, maxMs = 0;
	int rows = 0, dbHits = 0, cacheHits = 0;
	std::vector<int> stmtIds;
	QStringList locations;
	int maxInOneLoop = 0;
};

struct Repeat
{
	bool sql = true; // else a call
	QString label;
	int loopRuns = 0, maxPerRun = 0, loopStmtId = 0;
	QString loopCode;
	int loopFileLine = 0, count = 0, dbHits = 0;
	double totalMs = 0;
	bool hasSql = false;
	int sampleFileLine = 0;
};

struct Totals
{
	int statements = 0, scopes = 0;
	double totalMs = 0;
	int maxDepth = 0, sql = 0, sqlDb = 0, sqlCache = 0;
	double sqlMs = 0;
	int loops = 0, messages = 0, errors = 0, warnings = 0, traceErrors = 0, traceWarnings = 0, missingParams = 0;
};

struct Analysis
{
	Totals totals;
	std::vector<MethodStat> methods;
	std::vector<int> slowest;
	std::vector<SqlGroup> sqlGroups;
	std::vector<Repeat> repeats;
	std::vector<int> messages;
	std::vector<Finding> findings;
	int score = 0;
	QString grade;
};

Parsed parse(const QString& text);
Analysis analyze(const Parsed& p);
QString fmtMs(double ms);
QString normalizeSql(const QString& code);
Kind classify(const QString& code);
QString issueText(const Issue& i);
bool looksLikeTrace(const QByteArray& head);
} // namespace troia
