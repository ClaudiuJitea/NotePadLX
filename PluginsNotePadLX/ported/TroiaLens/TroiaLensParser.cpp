// The parser and analysis of TroiaLens (web/src/lib/parser.ts, analyze.ts) in C++. Dumps keep their lines as they are
// (the web view lays the cells out).

#include "TroiaLensParser.h"

#include <QHash>
#include <QRegularExpression>
#include <QSet>

#include <algorithm>
#include <cmath>
#include <functional>
#include <map>

namespace troia
{
namespace
{
const QChar kClose(0x258F); // ▏ closes a scope (▎ opens one)
const QChar kOpen(0x258E);
constexpr int kTextCap = 4000, kSqlCap = 16000, kLineCap = 65536, kHeadLimit = 50000;

using RE = QRegularExpression;
const RE& re(const char* pattern, RE::PatternOptions o = RE::CaseInsensitiveOption)
{
	// one compiled expression per pattern (pattern pointers are string literals)
	static QHash<const char*, RE*> cache;
	auto it = cache.find(pattern);
	if (it == cache.end())
		it = cache.insert(pattern, new RE(QString::fromUtf8(pattern), o | RE::UseUnicodePropertiesOption));
	return **it;
}

const RE& stmtRe() { return re(R"(^\s*\[(\d+(?:[.,]\d+)?)\s*(ms|msec|sec|s|min|us|µs)\]\s*\[(.+?)\s+(\d+)\]\s*:\s?(.*)$)"); }
const RE& scopeRe() { return re(R"(^\s*(\S.*?)\s*▎\s*$)", RE::NoPatternOption); }
const RE& sqlRe()
{
	return re(R"(^(SELECT\b|INSERT\s+INTO\b|UPDATE\s+[\w.]+\s+SET\b|UPDATE\s+[\w.]+\s*$|DELETE\s+FROM\b|DELETE\s+\w+\s+WHERE\b|DELETE\s*$|TRUNCATE\b|MERGE\b|EXEC(UTE)?\s+(SQL|PROC|PROCEDURE)?\b|SQLEXEC\b|EXECSQL\b|CALL\s+\w+\s*\())");
}
const RE& tableRe()
{
	return re(R"(^(LOCATERECORD|APPEND|CLEARTABLE|MOVE|DELETEROW|INSERTROW|DELETE\s+ROW|SORTTABLE|SORT\s|COPYTABLE|COPY\s|FILTERTABLE|GROUPBY|SUM\s|CREATETABLE|ADDCOLUMN|COLLAPSE|TBLMOVEFIELDS))");
}

double toMs(QString value, const QString& unit)
{
	const double n = value.replace(QLatin1Char(','), QLatin1Char('.')).toDouble();
	const QString u = unit.toLower();
	if (u == QLatin1String("sec") || u == QLatin1String("s"))
		return n * 1000;
	if (u == QLatin1String("min"))
		return n * 60000;
	if (u == QLatin1String("us") || u == QString::fromUtf8("µs"))
		return n / 1000;
	return n;
}

int countMarks(const QString& line) { return static_cast<int>(line.count(kClose)); }
QString stripMarks(QString s) { return s.remove(kClose); }
QString cap(const QString& s, int max) { return s.size() > max ? s.left(max) + QChar(0x2026) : s; }
QString trimEnd(const QString& s)
{
	qsizetype n = s.size();
	while (n > 0 && s[n - 1].isSpace())
		--n;
	return s.left(n);
}

QString sqlVerb(const QString& sql)
{
	const auto m = re(R"(^\w+)").match(sql.trimmed());
	return m.hasMatch() ? m.captured(0).toUpper() : QStringLiteral("SQL");
}

bool sameVerb(const QString& a, const QString& b)
{
	static const QSet<QString> crud{ QStringLiteral("SELECT"), QStringLiteral("INSERT"), QStringLiteral("UPDATE"), QStringLiteral("DELETE") };
	return a == b || !crud.contains(a) || !crud.contains(b);
}

SqlInfo sqlInfo(const QString& code, const QString& trail)
{
	SqlInfo info;
	info.verb = sqlVerb(code);
	QStringList tables;
	const RE& tre = info.verb == QLatin1String("SELECT") ? re(R"(\b(?:FROM|JOIN)\s+([A-Z_][\w.]*))") : re(R"(\b(?:FROM|JOIN|INTO|UPDATE)\s+([A-Z_][\w.]*))");
	for (auto it = tre.globalMatch(code); it.hasNext();)
	{
		const QString t = it.next().captured(1).toUpper();
		if (t != QLatin1String("SELECT") && t != QLatin1String("SET") && !tables.contains(t))
			tables << t;
	}
	const auto from = re(R"(\bFROM\s+(.+?)(?:\bWHERE\b|\bORDER\s*BY\b|\bGROUP\s*BY\b|$))", RE::CaseInsensitiveOption | RE::DotMatchesEverythingOption).match(code);
	if (from.hasMatch() && from.captured(1).contains(QLatin1Char(',')) && !re(R"(\bJOIN\b)").match(from.captured(1)).hasMatch())
		for (const QString& part : from.captured(1).split(QLatin1Char(',')))
		{
			const QString t = part.trimmed().split(re(R"(\s+)")).value(0);
			if (re(R"(^[A-Z_][\w.]*$)").match(t).hasMatch() && !tables.contains(t.toUpper()))
				tables << t.toUpper();
		}
	info.tables = tables;
	const auto rows = re(R"(TOTAL\s+(\d+)\s+ROWS?|(\d+)\s+row\(s\))").match(code + QLatin1Char(' ') + trail);
	if (rows.hasMatch())
		info.rows = (rows.capturedLength(1) ? rows.captured(1) : rows.captured(2)).toInt();
	info.normalized = normalizeSql(code);
	return info;
}

std::optional<MessageInfo> messageInfo(const QString& code, const QString& trail)
{
	const auto m = re(R"(^MESSAGE\s+(\w+)\s+([A-Z])(\d+))").match(code);
	if (!m.hasMatch())
		return std::nullopt;
	QString text;
	const qsizetype idx = trail.lastIndexOf(QLatin1String("MSG["));
	if (idx >= 0)
	{
		text = trail.mid(idx + 4);
		if (text.endsWith(QLatin1Char(']')))
			text.chop(1);
	}
	else
	{
		const auto w = re(R"(WITH\s+(.*)$)", RE::CaseInsensitiveOption | RE::DotMatchesEverythingOption).match(code);
		text = w.hasMatch() ? w.captured(1) : QString();
	}
	return MessageInfo{ m.captured(1).toUpper(), m.captured(2).toUpper(), m.captured(3), text.trimmed() };
}

void scopeLabel(const QString& name, QString* label, QString* owner)
{
	const auto cls = re(R"(^\(([^)]*)\)\s*(.*)$)").match(name);
	const QString rest = cls.hasMatch() ? cls.captured(2) : name;
	QStringList parts = rest.split(QLatin1Char('.'));
	if (parts.size() >= 2 && re(R"(^\d+$)").match(parts.last()).hasMatch())
		parts.removeLast();
	const QString l = parts.size() > 1 ? parts.mid(1).join(QLatin1Char('.')) : parts.value(0);
	const QString o = cls.hasMatch() ? cls.captured(1).split(QLatin1Char('.')).value(0) : parts.value(0);
	*label = l.isEmpty() ? name : l;
	*owner = o;
}

Meta parseHeader(const QStringList& lines, int end)
{
	Meta meta;
	int section = -1;
	bool refs = false;
	for (int i = 0; i < end && i < lines.size(); ++i)
	{
		QString line = lines[i];
		line.remove(kOpen).remove(kClose);
		line = line.trimmed();
		if (line.isEmpty() || re(R"(^-{5,}$)").match(line).hasMatch())
			continue;
		if (meta.title.isEmpty() && i < 3 && !line.contains(QLatin1Char(':')))
		{
			meta.title = line;
			continue;
		}
		if (re(R"(^\[.*\]\s*->\s*\[.*\]$)").match(line).hasMatch())
			continue;
		if (refs && re(R"(^(\S+)\s*->\s*(\S+?),?\s*\((\w+)\))").match(line).hasMatch())
			continue;
		const auto f = re(R"(^(.+?)\s*:\s*\[(.*)\]\s*$)", RE::NoPatternOption).match(line);
		if (f.hasMatch() && section >= 0)
		{
			meta.sections[section].second << qMakePair(f.captured(1).trimmed(), f.captured(2).trimmed());
			continue;
		}
		if (re(R"(^[A-ZÇĞİÖŞÜ][A-ZÇĞİÖŞÜ \-/]+$)", RE::NoPatternOption).match(line).hasMatch())
		{
			refs = line.contains(re(R"(DIALOG.*CROSS|CLASS.*CROSS)", RE::NoPatternOption));
			if (!refs)
			{
				meta.sections << qMakePair(line, QList<QPair<QString, QString>>());
				section = static_cast<int>(meta.sections.size()) - 1;
			}
			else
				section = -1;
		}
	}
	meta.sections.erase(std::remove_if(meta.sections.begin(), meta.sections.end(), [](const auto& s) { return s.second.isEmpty(); }), meta.sections.end());
	return meta;
}

enum class BlockType
{
	If,
	Loop,
	Switch,
	Parse
};

struct Block
{
	BlockType type;
	int stmtId;
};

struct OpenScope
{
	int scope;
	std::vector<Block> blocks;
};

class Parser
{
public:
	Parsed out;
	int n = 0;
	bool inHead = true;
	QStringList head;
	int headStmt = -1;
	std::vector<OpenScope> stack;
	int debt = 0;
	int last = -1;
	QString pendingTrail;
	std::optional<std::pair<QString, bool>> pendingDb;
	int openDml = -1;
	int implicitCount = 0;
	int bulletsFor = -1;
	std::vector<std::pair<int, QString>> pendingCmd;
	int dump = -1;

	void push(const QString& raw)
	{
		const int i = n++;
		QString line = raw.size() > kLineCap ? raw.left(kLineCap) : raw;
		line.replace(QLatin1Char('\r'), QLatin1Char(' '));
		if (!inHead)
			return body(line, i);
		head << line;
		if (re(R"(^-{10,}\s*▏)", RE::NoPatternOption).match(line).hasMatch())
			startBody(static_cast<int>(head.size()));
		else
		{
			if (headStmt < 0 && (stmtRe().match(line).hasMatch() || scopeRe().match(line).hasMatch()))
				headStmt = i;
			if (head.size() > kHeadLimit)
				startBody(headStmt >= 0 ? headStmt : static_cast<int>(head.size()));
		}
	}

	Scope& scope(int id) { return out.scopes[static_cast<size_t>(id)]; }
	Statement& stmt(int id) { return out.statements[static_cast<size_t>(id)]; }
	OpenScope& top() { return stack.back(); }

	void startBody(int start)
	{
		inHead = false;
		out.bodyStartLine = start + 1;
		out.meta = parseHeader(head, start);
		const int root = newScope(QStringLiteral("(trace)"), -1, start + 1, false, -1);
		stack = { OpenScope{ root, {} } };
		const QStringList lines = head;
		head.clear();
		for (int i = start; i < lines.size(); ++i)
			body(lines[i], i);
	}

	int newScope(const QString& name, int parent, int line, bool implicit, int callerLoop)
	{
		Scope s;
		s.id = static_cast<int>(out.scopes.size());
		s.name = name;
		scopeLabel(name, &s.label, &s.owner);
		s.parent = parent;
		s.depth = parent >= 0 ? scope(parent).depth + 1 : 0;
		s.startLine = s.endLine = line;
		s.implicit = implicit;
		s.callerLoop = callerLoop;
		out.scopes.push_back(s);
		if (parent >= 0)
			scope(parent).kids.push_back(~s.id);
		return s.id;
	}

	int currentLoop()
	{
		const OpenScope& t = top();
		for (auto it = t.blocks.rbegin(); it != t.blocks.rend(); ++it)
			if (it->type == BlockType::Loop)
				return it->stmtId;
		return scope(t.scope).callerLoop;
	}

	void pushScope(const QString& name, int line, bool implicit)
	{
		const int s = newScope(name, top().scope, line, implicit, currentLoop());
		stack.push_back(OpenScope{ s, {} });
	}

	void closeBlocks(OpenScope& o, size_t from)
	{
		for (size_t i = o.blocks.size(); i-- > from;)
		{
			Statement& st = stmt(o.blocks[i].stmtId);
			if (!st.blockEnd)
				st.blockEnd = static_cast<int>(scope(o.scope).kids.size());
		}
		o.blocks.resize(from);
	}

	void popScope(int line)
	{
		if (stack.size() <= 1)
			return;
		OpenScope o = stack.back();
		stack.pop_back();
		scope(o.scope).endLine = std::max(scope(o.scope).startLine, line);
		debt += static_cast<int>(o.blocks.size());
		closeBlocks(o, 0);
	}

	void endBlock(BlockType type)
	{
		OpenScope& o = top();
		for (size_t i = o.blocks.size(); i-- > 0;)
			if (o.blocks[i].type == type)
				return closeBlocks(o, i);
	}

	void seal(Statement& st)
	{
		if (st.kind == Kind::Message)
			st.message = messageInfo(st.code, st.trail);
		const int max = st.sql ? kSqlCap : kTextCap;
		st.code = cap(st.code, max);
		st.trail = cap(st.trail, max);
	}

	void startDump(const QString& line, int fileLine)
	{
		QMap<QString, QString> fields;
		QString rest = line;
		rest.replace(re(R"(^OBJECT DUMP\s*\{\s*)", RE::NoPatternOption), QString());
		for (const QString& part : rest.split(QLatin1Char(',')))
		{
			const qsizetype c = part.indexOf(QLatin1Char(':'));
			if (c > 0)
				fields.insert(part.left(c).trimmed().toUpper(), part.mid(c + 1).trimmed());
		}
		Dump d;
		d.name = fields.value(QStringLiteral("NAME"));
		d.dbName = fields.value(QStringLiteral("DB NAME"));
		d.fileLine = d.lineEnd = fileLine;
		d.scopeId = scope(top().scope).id;
		d.stmtId = last;
		d.rowCount = fields.value(QStringLiteral("ROWCOUNT")).toInt();
		out.dumps.push_back(d);
		dump = static_cast<int>(out.dumps.size()) - 1;
	}

	void endDump(int lineEnd)
	{
		Dump& d = out.dumps[static_cast<size_t>(dump)];
		dump = -1;
		d.lineEnd = lineEnd;
		if (d.stmtId >= 0)
			stmt(d.stmtId).span = std::max(stmt(d.stmtId).span, lineEnd - stmt(d.stmtId).fileLine);
	}

	bool dumpLine(const QString& line, int fileLine)
	{
		if (stmtRe().match(line).hasMatch() || scopeRe().match(line).hasMatch())
		{
			endDump(fileLine - 1);
			return false;
		}
		const int marks = countMarks(line);
		const QString t = stripMarks(line).trimmed();
		Dump& d = out.dumps[static_cast<size_t>(dump)];
		if (d.lines.size() < 10000)
			d.lines << stripMarks(line);
		if (re(R"(^\]\s*\})", RE::NoPatternOption).match(t).hasMatch())
			endDump(fileLine);
		for (int k = 0; k < marks; ++k)
			popScope(fileLine);
		return true;
	}

	void body(const QString& line, int i)
	{
		const int fileLine = i + 1;
		if (line.trimmed().isEmpty())
			return;
		if (dump >= 0)
		{
			if (dumpLine(line, fileLine))
				return;
		}
		else if (re(R"(^OBJECT DUMP\s*\{\s*(.*)$)", RE::NoPatternOption).match(line).hasMatch())
			return startDump(line, fileLine);
		const int openIssue = bulletsFor;
		bulletsFor = -1;
		const auto sm = stmtRe().match(line);
		if (sm.hasMatch())
			return statementLine(sm, fileLine);
		const auto so = scopeRe().match(line);
		if (so.hasMatch())
			return pushScope(so.captured(1).trimmed(), fileLine, false);
		if (re(R"(^\s*\t)", RE::NoPatternOption).match(line).hasMatch())
			return detailLine(line, fileLine, openIssue);
		if (openIssue >= 0 && !out.issues[static_cast<size_t>(openIssue)].details.isEmpty())
		{
			Issue& is = out.issues[static_cast<size_t>(openIssue)];
			const int marks = countMarks(line);
			QString& d = is.details.last();
			if (d.size() <= kTextCap)
				d = cap(d + QLatin1Char('\n') + stripMarks(line).trimmed(), kTextCap);
			is.lineEnd = fileLine;
			bulletsFor = openIssue;
			for (int k = 0; k < marks; ++k)
				popScope(fileLine);
			return;
		}
		if (last >= 0)
		{
			Statement& st = stmt(last);
			const int marks = countMarks(line);
			const QString t = trimEnd(stripMarks(line));
			const int max = st.sql ? kSqlCap : kTextCap;
			st.span++;
			if (!st.trail.isEmpty())
			{
				if (st.trail.size() <= max)
					st.trail += QLatin1Char('\n') + t;
			}
			else if (st.code.size() <= max)
				st.code += QLatin1Char('\n') + t;
			for (int k = 0; k < marks; ++k)
				popScope(fileLine);
		}
	}

	void statementLine(const QRegularExpressionMatch& sm, int fileLine)
	{
		const QString scopeName = sm.captured(3).trimmed();
		if (scope(top().scope).name != scopeName)
		{
			int idx = -1;
			for (int k = static_cast<int>(stack.size()) - 1; k > 0; --k)
				if (scope(stack[static_cast<size_t>(k)].scope).name == scopeName)
				{
					idx = k;
					break;
				}
			if (idx > 0)
				while (static_cast<int>(stack.size()) - 1 > idx)
					popScope(fileLine - 1);
			else
			{
				pushScope(scopeName, fileLine, true);
				implicitCount++;
			}
			debt = 0;
		}
		if (last >= 0)
			seal(stmt(last));
		const int marks = countMarks(sm.captured(5));
		const QString body = trimEnd(stripMarks(sm.captured(5)));
		const qsizetype sep = body.indexOf(QLatin1String(" : "));
		const QString code = (sep >= 0 ? body.left(sep) : body).trimmed();
		QString trail = sep >= 0 ? body.mid(sep + 3).trimmed() : QString();
		if (!pendingTrail.isEmpty())
		{
			trail = trail.isEmpty() ? pendingTrail : pendingTrail + QLatin1Char(' ') + trail;
			pendingTrail.clear();
		}
		Statement st;
		st.id = static_cast<int>(out.statements.size());
		st.fileLine = fileLine;
		st.ms = toMs(sm.captured(1), sm.captured(2));
		st.scopeId = top().scope;
		st.srcLine = sm.captured(4).toInt();
		st.code = code;
		st.trail = trail;
		st.kind = classify(code);
		st.loopId = currentLoop();
		OpenScope& t = top();
		if (st.kind == Kind::Loop || st.kind == Kind::While)
		{
			const auto rows = re(R"(TOTAL\s+(\d+)\s+ROWS?)").match(code + QLatin1Char(' ') + trail);
			if (rows.hasMatch())
				st.loopRows = rows.captured(1).toInt();
			st.iterations = 0;
			t.blocks.push_back({ BlockType::Loop, st.id });
		}
		else if (st.kind == Kind::If)
			t.blocks.push_back({ BlockType::If, st.id });
		else if (st.kind == Kind::Switch)
			t.blocks.push_back({ BlockType::Switch, st.id });
		else if (re(R"(^PARSE\b.*\bBEGIN$)", RE::CaseInsensitiveOption | RE::DotMatchesEverythingOption).match(code).hasMatch())
			t.blocks.push_back({ BlockType::Parse, st.id });
		else if (st.kind == Kind::Sql)
		{
			st.sql = sqlInfo(code, trail);
			if (pendingDb)
			{
				if (sameVerb(sqlVerb(pendingDb->first), st.sql->verb))
				{
					st.sql->resolved = pendingDb->first;
					st.sql->cached = pendingDb->second;
				}
				pendingDb.reset();
			}
		}
		openDml = st.sql && st.sql->resolved.isEmpty() && (st.sql->verb == QLatin1String("UPDATE") || st.sql->verb == QLatin1String("DELETE")) ? st.id : -1;
		scope(st.scopeId).kids.push_back(st.id);
		const QString word = re(R"(^\w+)").match(code).captured(0).toUpper();
		for (const auto& [issue, w] : pendingCmd)
			if (!word.isEmpty() && word == w)
				out.issues[static_cast<size_t>(issue)].stmtId = st.id;
		pendingCmd.clear();
		out.statements.push_back(st);
		last = st.id;
		for (int k = 0; k < marks; ++k)
			popScope(fileLine);
	}

	void detailLine(const QString& line, int fileLine, int openIssue)
	{
		int marks = countMarks(line);
		const QString t = stripMarks(line).trimmed();
		const auto blockEnd = re(R"(^(-(TRUE|ELSE) BLOCK ENDED|-?ENDLOOP|-?ENDWHILE|-?ENDFOR|-?ENDSWITCH|-?ENDPARSE))").match(t);
		if (blockEnd.hasMatch())
		{
			const QString b = blockEnd.captured(1);
			const BlockType type = b.contains(QLatin1String("BLOCK"), Qt::CaseInsensitive) ? BlockType::If
				: b.contains(QLatin1String("SWITCH"), Qt::CaseInsensitive)                 ? BlockType::Switch
				: b.contains(QLatin1String("PARSE"), Qt::CaseInsensitive)                  ? BlockType::Parse
																						   : BlockType::Loop;
			if (debt > 0 && marks > 0)
			{
				debt--;
				marks--;
			}
			else
				endBlock(type);
			const QString rest = t.mid(blockEnd.capturedLength(0)).trimmed();
			if (rest.startsWith(QLatin1String("->")))
				pendingTrail = rest;
			for (int k = 0; k < marks; ++k)
				popScope(fileLine);
			return;
		}
		const auto db = re(R"(^->\s*DB(\s+CACHE)?\s*\[(.*)\]\s*$)", RE::CaseInsensitiveOption | RE::DotMatchesEverythingOption).match(t);
		const int dml = openDml;
		openDml = -1;
		if (db.hasMatch())
		{
			const QString sql = db.captured(2).trimmed();
			if (dml >= 0 && sameVerb(sqlVerb(sql), stmt(dml).sql->verb))
			{
				stmt(dml).sql->resolved = sql;
				stmt(dml).sql->cached = db.capturedLength(1) > 0;
			}
			else
				pendingDb = std::make_pair(sql, db.capturedLength(1) > 0);
		}
		else if (dml >= 0 && re(R"(^(FROM|WHERE|SET|AND|OR)\b|^\()").match(t).hasMatch())
		{
			Statement& st = stmt(dml);
			st.span++;
			if (st.code.size() <= kSqlCap)
			{
				st.code += QLatin1Char('\n') + t;
				const SqlInfo info = sqlInfo(st.code, st.trail);
				st.sql->verb = info.verb;
				st.sql->tables = info.tables;
				st.sql->normalized = info.normalized;
				if (info.rows)
					st.sql->rows = info.rows;
			}
			openDml = dml;
		}
		else if (re(R"(^\+(TRUE|ELSE) BLOCK STARTED|^\+CASE\b|^-END ITERATION)").match(t).hasMatch())
		{
		}
		else if (re(R"(^\+ACTIVE ROW|^\+START ITERATION)").match(t).hasMatch())
		{
			const int loopId = currentLoop();
			if (loopId >= 0 && stmt(loopId).iterations && stmt(loopId).scopeId == top().scope)
				stmt(loopId).iterations = *stmt(loopId).iterations + 1;
		}
		else
		{
			bool ownLine = true;
			const auto im = re(R"(^(Errors?|Warnings?)\s*:\s?(.*)$)", RE::NoPatternOption).match(t);
			const auto mp = im.hasMatch() ? QRegularExpressionMatch() : re(R"(^(.*?)\s*<=\s*\?\?\?\s*!!Missing Parameter!!)").match(t);
			if (im.hasMatch() || mp.hasMatch())
			{
				Issue issue;
				issue.kind = im.hasMatch() ? (im.captured(1).startsWith(QLatin1Char('E')) ? IssueKind::Error : IssueKind::Warning) : IssueKind::MissingParam;
				issue.fileLine = issue.lineEnd = fileLine;
				issue.scopeId = top().scope;
				issue.stmtId = last;
				issue.text = cap((im.hasMatch() ? im.captured(2) : mp.captured(1)).trimmed(), kTextCap);
				out.issues.push_back(issue);
				const int id = static_cast<int>(out.issues.size()) - 1;
				if (im.hasMatch())
				{
					bulletsFor = id;
					const auto cmd = re(R"(^(\w+)\s+command\b)").match(issue.text);
					if (cmd.hasMatch())
					{
						pendingCmd.emplace_back(id, cmd.captured(1).toUpper());
						ownLine = false;
					}
				}
			}
			else if (openIssue >= 0 && t.startsWith(QLatin1Char('*')))
			{
				Issue& is = out.issues[static_cast<size_t>(openIssue)];
				const QString d = t.mid(1).trimmed();
				if (!d.isEmpty())
					is.details << cap(d, kTextCap);
				is.lineEnd = fileLine;
				bulletsFor = openIssue;
			}
			if (last >= 0 && ownLine)
			{
				Statement& st = stmt(last);
				if (st.sql)
				{
					const auto rows = re(R"(^\[(?:Number of rows|AFFECTED ROW COUNT)\s*:\s*(\d+)\]|^\[SYS_AFFECTEDROWCOUNT\[(\d+)\])").match(t);
					if (rows.hasMatch())
						st.sql->rows = (rows.capturedLength(1) ? rows.captured(1) : rows.captured(2)).toInt();
				}
				if (st.details.size() < 40)
				{
					st.details << cap(t, kTextCap);
					st.span++;
				}
			}
		}
		for (int k = 0; k < marks; ++k)
			popScope(fileLine);
	}

	void measureScopes()
	{
		auto& scopes = out.scopes;
		auto& statements = out.statements;
		std::vector<double> incl(scopes.size(), -1);
		std::function<double(const std::vector<int>&)> measure;
		std::function<double(int)> scopeTime = [&](int id) {
			if (incl[static_cast<size_t>(id)] >= 0)
				return incl[static_cast<size_t>(id)];
			incl[static_cast<size_t>(id)] = 0; // a cycle can't happen; guards anyway
			const double t = measure(scopes[static_cast<size_t>(id)].kids);
			incl[static_cast<size_t>(id)] = t;
			scopes[static_cast<size_t>(id)].totalMs = t;
			return t;
		};
		struct Frame
		{
			size_t to;
			double sum, pre;
			Statement* owner;
			double before;
		};
		measure = [&](const std::vector<int>& kids) -> double {
			std::vector<Frame> frames{ Frame{ kids.size(), 0, 0, nullptr, 0 } };
			size_t j = 0;
			for (;;)
			{
				Frame& f = frames.back();
				if (j >= f.to)
				{
					const Frame done = f;
					frames.pop_back();
					const double t = done.sum + done.pre;
					if (!done.owner)
						return t;
					const double inner = done.before + t;
					done.owner->exclMs = std::max(0.0, done.owner->ms - inner);
					frames.back().sum += std::max(done.owner->ms, inner);
					continue;
				}
				const int k = kids[j];
				if (k < 0)
				{
					f.pre += scopeTime(~k);
					j++;
					continue;
				}
				Statement& st = statements[static_cast<size_t>(k)];
				double inner = f.pre;
				f.pre = 0;
				j++;
				if (st.blockEnd && static_cast<size_t>(*st.blockEnd) > j)
				{
					const size_t to = std::min(static_cast<size_t>(*st.blockEnd), f.to);
					frames.push_back(Frame{ to, 0, 0, &st, inner });
					continue;
				}
				if (st.kind == Kind::Call && j < f.to && kids[j] < 0)
				{
					inner += scopeTime(~kids[j]);
					j++;
				}
				st.exclMs = std::max(0.0, st.ms - inner);
				f.sum += std::max(st.ms, inner);
			}
		};
		for (size_t i = scopes.size(); i-- > 0;)
			scopeTime(static_cast<int>(i));
	}

	Parsed finish()
	{
		if (inHead)
			startBody(headStmt >= 0 ? headStmt : static_cast<int>(head.size()));
		if (dump >= 0)
			endDump(n);
		if (last >= 0)
			seal(stmt(last));
		out.lineCount = n;
		while (stack.size() > 1)
			popScope(n);
		closeBlocks(stack[0], 0);
		scope(0).endLine = n;
		measureScopes();
		for (const Statement& st : out.statements)
		{
			Scope& s = scope(st.scopeId);
			s.selfMs += st.exclMs;
			s.stmtCount++;
			if (st.sql)
				s.sqlCount++;
		}
		for (size_t i = out.scopes.size(); i-- > 0;)
		{
			Scope& s = out.scopes[i];
			s.totalStmtCount += s.stmtCount;
			s.totalSqlCount += s.sqlCount;
			if (s.parent >= 0)
			{
				scope(s.parent).totalStmtCount += s.totalStmtCount;
				scope(s.parent).totalSqlCount += s.totalSqlCount;
			}
		}
		if (out.statements.empty())
			out.warnings << QString::fromUtf8("Dosyada trace satırı bulunamadı. Bu bir Troia trace dosyası mı?");
		if (implicitCount > 0)
			out.warnings << QString::fromUtf8("%1 scope, başlangıç satırı olmadan bulundu (trace bir çağrının ortasında başlamış olabilir).").arg(implicitCount);
		return std::move(out);
	}
};
} // namespace

Kind classify(const QString& code)
{
	QString c = code;
	while (!c.isEmpty() && c[0].isSpace())
		c.remove(0, 1);
	if (re(R"(^IF\b)").match(c).hasMatch())
		return Kind::If;
	if (re(R"(^LOOP\b|^FOR\b)").match(c).hasMatch())
		return Kind::Loop;
	if (re(R"(^WHILE\b)").match(c).hasMatch())
		return Kind::While;
	if (re(R"(^RETURN\b)").match(c).hasMatch())
		return Kind::Return;
	if (re(R"(^OBJECT\s*:)").match(c).hasMatch())
		return Kind::Object;
	if (re(R"(^MESSAGE\b)").match(c).hasMatch())
		return Kind::Message;
	if (re(R"(^SWITCH\b)").match(c).hasMatch())
		return Kind::Switch;
	if (re(R"(^PARAMETERS\b)").match(c).hasMatch())
		return Kind::Params;
	if (sqlRe().match(c).hasMatch())
		return Kind::Sql;
	if (tableRe().match(c).hasMatch())
		return Kind::Table;
	if (re(R"(^[\w.]+\s*=(?!=))", RE::NoPatternOption).match(c).hasMatch())
		return Kind::Assign;
	if (re(R"(^(THIS\.)?[\w.]+\s*\(.*\)\s*;?\s*$)").match(c).hasMatch())
		return Kind::Call;
	return Kind::Other;
}

QString normalizeSql(const QString& code)
{
	QString s = code;
	s.replace(re(R"(:\s*TOTAL\s+\d+\s+ROWS?.*$)"), QString());
	s.replace(re(R"(\(\s*\d+\s+row\(s\).*?\))"), QString());
	s.replace(re(R"(\[[^\]]*\])", RE::NoPatternOption), QString());
	s.replace(re(R"('(?:[^']|'')*')", RE::NoPatternOption), QStringLiteral("?"));
	s.replace(re(R"((?<![\w.])-?\d+(\.\d+)?(?![\w.]))", RE::NoPatternOption), QStringLiteral("?"));
	s.replace(re(R"(\s+)", RE::NoPatternOption), QStringLiteral(" "));
	s.replace(re(R"(\s*;\s*$)", RE::NoPatternOption), QString());
	return s.trimmed().toUpper();
}

QString fmtMs(double ms)
{
	if (ms >= 60000)
		return QString::number(ms / 60000, 'f', 1) + QStringLiteral(" dk");
	if (ms >= 1000)
		return QString::number(ms / 1000, 'f', ms >= 10000 ? 0 : 1) + QStringLiteral(" sn");
	return QString::number(std::llround(ms)) + QStringLiteral(" ms");
}

QString issueText(const Issue& i)
{
	if (!i.text.isEmpty())
		return i.text;
	if (!i.details.isEmpty())
		return i.details.last();
	return i.kind == IssueKind::Warning ? QString::fromUtf8("Uyarı") : QStringLiteral("Hata");
}

bool looksLikeTrace(const QByteArray& b)
{
	const int start = b.startsWith("\xEF\xBB\xBF") ? 3 : 0;
	if (b.mid(start).startsWith("TROIA CODE EXECUTION TRACE"))
		return true;
	return b.left(1 << 20).contains("\xE2\x96\x8E");
}

Parsed parse(const QString& text)
{
	Parser p;
	const QStringList lines = text.split(QRegularExpression(QStringLiteral("\r?\n")));
	for (const QString& l : lines)
		p.push(l);
	return p.finish();
}

// --------------------------------------------------------------------------------------------- analysis

namespace
{
struct Cap
{
	int used, max;
};
void add(std::vector<Finding>& list, Finding f, Cap& c)
{
	const int p = std::max(0, std::min(f.penalty, c.max - c.used));
	c.used += p;
	f.penalty = p;
	list.push_back(f);
}
} // namespace

Analysis analyze(const Parsed& p)
{
	constexpr int repeatInLoop = 5, hotLineN = 1000, manySql = 100, tooManySql = 500, deepStack = 20;
	constexpr double slowMs = 1000, warnMs = 200;
	const auto& scopes = p.scopes;
	const auto& statements = p.statements;
	Analysis a;
	std::map<QString, MethodStat> methodMap;
	QStringList methodOrder;
	int maxDepth = 0;
	for (const Scope& s : scopes)
	{
		if (s.id == 0)
			continue;
		maxDepth = std::max(maxDepth, s.depth);
		auto it = methodMap.find(s.name);
		if (it == methodMap.end())
		{
			it = methodMap.emplace(s.name, MethodStat{ s.name, s.label, s.owner, 0, 0, 0, 0, 0, s.id }).first;
			methodOrder << s.name;
		}
		MethodStat& m = it->second;
		m.calls++;
		m.selfMs += s.selfMs;
		m.stmts += s.stmtCount;
		m.sql += s.sqlCount;
		bool nested = false;
		for (int q = s.parent; q > 0; q = scopes[static_cast<size_t>(q)].parent)
			if (scopes[static_cast<size_t>(q)].name == s.name)
			{
				nested = true;
				break;
			}
		if (!nested)
			m.totalMs += s.totalMs;
	}
	for (const QString& n : methodOrder)
		a.methods.push_back(methodMap[n]);
	std::stable_sort(a.methods.begin(), a.methods.end(), [](const MethodStat& x, const MethodStat& y) { return x.totalMs != y.totalMs ? x.totalMs > y.totalMs : x.calls > y.calls; });

	// hot lines
	struct Hot
	{
		QString key, scopeName;
		int srcLine;
		QString code;
		int count = 0;
		double ms = 0;
		int firstFileLine;
	};
	std::map<QString, Hot> hotMap;
	QStringList hotOrder;
	for (const Statement& st : statements)
	{
		const QString scopeName = scopes[static_cast<size_t>(st.scopeId)].name;
		const QString key = scopeName + QLatin1Char('#') + QString::number(st.srcLine);
		auto it = hotMap.find(key);
		if (it == hotMap.end())
		{
			it = hotMap.emplace(key, Hot{ key, scopeName, st.srcLine, st.code.section(QLatin1Char('\n'), 0, 0), 0, 0, st.fileLine }).first;
			hotOrder << key;
		}
		it->second.count++;
		it->second.ms += st.ms;
	}
	std::vector<Hot> hotLines;
	for (const QString& k : hotOrder)
		if (hotMap[k].count > 1)
			hotLines.push_back(hotMap[k]);
	std::stable_sort(hotLines.begin(), hotLines.end(), [](const Hot& x, const Hot& y) { return x.count != y.count ? x.count > y.count : x.ms > y.ms; });
	if (hotLines.size() > 100)
		hotLines.resize(100);

	for (const Statement& st : statements)
		if (st.ms > 0)
			a.slowest.push_back(st.id);
	std::stable_sort(a.slowest.begin(), a.slowest.end(), [&](int x, int y) {
		const Statement &sx = statements[static_cast<size_t>(x)], &sy = statements[static_cast<size_t>(y)];
		return sx.exclMs != sy.exclMs ? sx.exclMs > sy.exclMs : sx.ms > sy.ms;
	});
	if (a.slowest.size() > 50)
		a.slowest.resize(50);

	// SQL groups
	std::map<QString, std::pair<SqlGroup, std::map<int, int>>> sqlMap;
	QStringList sqlOrder;
	int sqlCount = 0, sqlDb = 0;
	double sqlMs = 0;
	for (const Statement& st : statements)
	{
		if (!st.sql)
			continue;
		sqlCount++;
		if (!st.sql->cached)
			sqlDb++;
		sqlMs += st.ms;
		auto it = sqlMap.find(st.sql->normalized);
		if (it == sqlMap.end())
		{
			SqlGroup g;
			g.normalized = st.sql->normalized;
			g.verb = st.sql->verb;
			g.tables = st.sql->tables;
			it = sqlMap.emplace(st.sql->normalized, std::make_pair(g, std::map<int, int>())).first;
			sqlOrder << st.sql->normalized;
		}
		SqlGroup& g = it->second.first;
		g.count++;
		g.totalMs += st.ms;
		g.maxMs = std::max(g.maxMs, st.ms);
		g.rows += st.sql->rows.value_or(0);
		if (st.sql->cached)
			g.cacheHits++;
		else
			g.dbHits++;
		g.stmtIds.push_back(st.id);
		const QString loc = scopes[static_cast<size_t>(st.scopeId)].name + QStringLiteral(" : ") + QString::number(st.srcLine);
		if (!g.locations.contains(loc))
			g.locations << loc;
		if (st.loopId >= 0)
		{
			const int n = ++it->second.second[st.loopId];
			g.maxInOneLoop = std::max(g.maxInOneLoop, n);
		}
	}
	for (const QString& k : sqlOrder)
		a.sqlGroups.push_back(sqlMap[k].first);
	std::stable_sort(a.sqlGroups.begin(), a.sqlGroups.end(), [](const SqlGroup& x, const SqlGroup& y) { return x.totalMs != y.totalMs ? x.totalMs > y.totalMs : x.count > y.count; });

	// repeats in loops
	struct Run
	{
		bool sql;
		QString label;
		int loopId, count = 0, dbHits = 0;
		double ms = 0;
		bool hasSql;
		int fileLine;
	};
	std::map<QString, Run> perRun;
	QStringList runOrder;
	auto bump = [&](bool sql, const QString& label, int loopId, double ms, bool hasSql, int fileLine, bool dbHit) {
		const QString key = (sql ? QStringLiteral("sql|") : QStringLiteral("call|")) + label + QLatin1Char('|') + QString::number(loopId);
		auto it = perRun.find(key);
		if (it == perRun.end())
		{
			it = perRun.emplace(key, Run{ sql, label, loopId, 0, 0, 0, hasSql, fileLine }).first;
			runOrder << key;
		}
		it->second.count++;
		if (dbHit)
			it->second.dbHits++;
		it->second.ms += ms;
	};
	for (const Statement& st : statements)
		if (st.sql && st.loopId >= 0)
			bump(true, st.sql->normalized, st.loopId, st.ms, true, st.fileLine, !st.sql->cached);
	for (const Scope& s : scopes)
	{
		if (s.id == 0 || s.implicit || s.callerLoop < 0)
			continue;
		const Scope& parent = scopes[static_cast<size_t>(s.parent)];
		if (parent.id != 0 && parent.callerLoop == s.callerLoop && statements[static_cast<size_t>(s.callerLoop)].scopeId != parent.id)
			continue;
		bump(false, s.name, s.callerLoop, s.totalMs, s.totalSqlCount > 0, s.startLine, false);
	}
	std::map<QString, Repeat> merged;
	QStringList mergedOrder;
	for (const QString& k : runOrder)
	{
		const Run& r = perRun[k];
		const Statement& loop = statements[static_cast<size_t>(r.loopId)];
		const QString key = (r.sql ? QStringLiteral("sql|") : QStringLiteral("call|")) + r.label + QLatin1Char('|') + scopes[static_cast<size_t>(loop.scopeId)].name
			+ QLatin1Char('#') + QString::number(loop.srcLine);
		auto it = merged.find(key);
		if (it == merged.end())
		{
			Repeat m;
			m.sql = r.sql;
			m.label = r.label;
			m.loopStmtId = r.loopId;
			m.loopCode = loop.code.section(QLatin1Char('\n'), 0, 0);
			m.loopFileLine = loop.fileLine;
			m.hasSql = r.hasSql;
			m.sampleFileLine = r.fileLine;
			it = merged.emplace(key, m).first;
			mergedOrder << key;
		}
		Repeat& m = it->second;
		m.loopRuns++;
		m.count += r.count;
		m.dbHits += r.dbHits;
		m.totalMs += r.ms;
		if (r.count > m.maxPerRun)
		{
			m.maxPerRun = r.count;
			m.loopStmtId = r.loopId;
			m.loopFileLine = loop.fileLine;
			m.sampleFileLine = r.fileLine;
		}
	}
	for (const QString& k : mergedOrder)
		if (merged[k].maxPerRun >= repeatInLoop)
			a.repeats.push_back(merged[k]);
	std::stable_sort(a.repeats.begin(), a.repeats.end(), [](const Repeat& x, const Repeat& y) {
		if (x.hasSql != y.hasSql)
			return x.hasSql;
		return x.dbHits != y.dbHits ? x.dbHits > y.dbHits : x.count > y.count;
	});

	for (const Statement& st : statements)
		if (st.message)
			a.messages.push_back(st.id);
	int issueCount[3] = { 0, 0, 0 };
	for (const Issue& i : p.issues)
		issueCount[static_cast<int>(i.kind)]++;
	Totals& t = a.totals;
	t.statements = static_cast<int>(statements.size());
	t.scopes = static_cast<int>(scopes.size()) - 1;
	t.totalMs = scopes.empty() ? 0 : scopes[0].totalMs;
	t.maxDepth = maxDepth;
	t.sql = sqlCount;
	t.sqlDb = sqlDb;
	t.sqlCache = sqlCount - sqlDb;
	t.sqlMs = sqlMs;
	for (const Statement& st : statements)
		if (st.kind == Kind::Loop || st.kind == Kind::While)
			t.loops++;
	t.messages = static_cast<int>(a.messages.size());
	for (int id : a.messages)
	{
		const QString& type = statements[static_cast<size_t>(id)].message->type;
		if (type == QLatin1String("E"))
			t.errors++;
		else if (type == QLatin1String("W"))
			t.warnings++;
	}
	t.traceErrors = issueCount[0];
	t.traceWarnings = issueCount[1];
	t.missingParams = issueCount[2];

	// findings
	auto& findings = a.findings;
	Cap capN1{ 0, 40 };
	for (const Repeat& r : a.repeats)
	{
		if (!r.sql)
			continue;
		const bool cacheOnly = r.dbHits < repeatInLoop;
		const QString runs = r.loopRuns > 1 ? QString::fromUtf8(" (%1 döngü çalışmasında toplam %2)").arg(r.loopRuns).arg(r.count) : QString();
		add(findings,
			Finding{ cacheOnly ? Severity::Info : r.dbHits >= 20 ? Severity::Critical : Severity::Warning,
				cacheOnly ? QString::fromUtf8("Döngüde tekrarlanan sorgu (önbellekten): %1 kez%2").arg(r.maxPerRun).arg(runs)
						  : QString::fromUtf8("N+1 sorgu: aynı SQL döngüde %1 kez veritabanına gitti%2").arg(r.dbHits).arg(runs),
				QString::fromUtf8("%1 — döngü: %2. %3")
					.arg(r.label.left(160), r.loopCode.left(100),
						cacheOnly ? QString::fromUtf8("Çoğu önbellekten geldi, yine de döngü dışına alınabilir.") : QString::fromUtf8("Sorguyu döngü dışına alıp tek seferde okuyun.")),
				cacheOnly ? 2 : 15, r.sampleFileLine },
			capN1);
	}
	Cap capCalls{ 0, 16 };
	for (const Repeat& r : a.repeats)
	{
		if (r.sql)
			continue;
		add(findings,
			Finding{ r.hasSql ? Severity::Warning : Severity::Info,
				QString::fromUtf8("Döngüde tekrarlanan çağrı: %1 (%2×%3)").arg(r.label).arg(r.maxPerRun).arg(r.loopRuns > 1 ? QString::fromUtf8(", %1 döngüde").arg(r.loopRuns) : QString()),
				r.hasSql ? QString::fromUtf8("Çağrılan metot SQL çalıştırıyor. Toplam %1. Döngü: %2. Veriyi toplu okumayı düşünün.").arg(fmtMs(r.totalMs), r.loopCode.left(100))
						 : QString::fromUtf8("Toplam %1. Döngü: %2. Döngü dışına alınabilecek iş olup olmadığını kontrol edin.").arg(fmtMs(r.totalMs), r.loopCode.left(100)),
				r.hasSql ? 8 : 2, r.sampleFileLine },
			capCalls);
	}
	Cap capSlow{ 0, 25 };
	for (int id : a.slowest)
	{
		const Statement& st = statements[static_cast<size_t>(id)];
		if (st.exclMs < warnMs)
			break;
		const bool crit = st.exclMs >= slowMs;
		add(findings,
			Finding{ crit ? Severity::Critical : Severity::Warning, QString::fromUtf8("Yavaş satır: %1").arg(fmtMs(st.exclMs)),
				QString::fromUtf8("%1 : %2 — %3").arg(scopes[static_cast<size_t>(st.scopeId)].name).arg(st.srcLine).arg(st.code.section(QLatin1Char('\n'), 0, 0).left(140)), crit ? 10 : 3,
				st.fileLine },
			capSlow);
	}
	if (sqlDb > manySql)
	{
		Cap c{ 0, 10 };
		add(findings,
			Finding{ sqlDb > tooManySql ? Severity::Critical : Severity::Warning, QString::fromUtf8("Çok sayıda veritabanı sorgusu: %1").arg(sqlDb),
				QString::fromUtf8("%1 veritabanı, %2 önbellek. Toplam SQL süresi %3. Tekrarlanan sorguları birleştirmek faydalı olabilir.").arg(sqlDb).arg(sqlCount - sqlDb).arg(fmtMs(sqlMs)),
				sqlDb > tooManySql ? 10 : 5, 0 },
			c);
	}
	Cap capMsg{ 0, 15 };
	for (int id : a.messages)
	{
		const Statement& st = statements[static_cast<size_t>(id)];
		const MessageInfo& m = *st.message;
		if (m.type != QLatin1String("E") && m.type != QLatin1String("W"))
			continue;
		QString detail = m.text;
		detail.replace(QRegularExpression(QStringLiteral("\\s+")), QStringLiteral(" "));
		add(findings,
			Finding{ m.type == QLatin1String("E") ? Severity::Warning : Severity::Info,
				QString::fromUtf8("%1 mesajı: %2 %3%4").arg(m.type == QLatin1String("E") ? QStringLiteral("Hata") : QString::fromUtf8("Uyarı"), m.module, m.type, m.number),
				detail.isEmpty() ? st.code.left(160) : detail.left(200), m.type == QLatin1String("E") ? 5 : 1, st.fileLine },
			capMsg);
	}
	auto firstIssue = [&](IssueKind k) -> const Issue* {
		for (const Issue& i : p.issues)
			if (i.kind == k)
				return &i;
		return nullptr;
	};
	if (const Issue* f = firstIssue(IssueKind::Error))
		findings.push_back(Finding{ Severity::Warning, QString::fromUtf8("Çalışma hatası: %1").arg(issueCount[0]),
			QString::fromUtf8("Trace \"Errors:\" satırları içeriyor. İlki: %1").arg(issueText(*f).left(160)), 0, f->fileLine });
	if (const Issue* f = firstIssue(IssueKind::Warning))
		findings.push_back(Finding{ Severity::Info, QString::fromUtf8("Çalışma uyarısı: %1").arg(issueCount[1]), QString::fromUtf8("İlki: %1").arg(issueText(*f).left(160)), 0, f->fileLine });
	if (const Issue* f = firstIssue(IssueKind::MissingParam))
		findings.push_back(Finding{ Severity::Info, QString::fromUtf8("Eksik parametre: %1").arg(issueCount[2]),
			QString::fromUtf8("Metotlar bazı parametreleri almadan çağrılmış. İlki: %1 %2").arg(scopes[static_cast<size_t>(f->scopeId)].name, f->text), 0, f->fileLine });
	Cap capHot{ 0, 10 };
	for (const Hot& h : hotLines)
	{
		const bool seqSearch = h.code.contains(QRegularExpression(QStringLiteral("LOCATERECORD\\s+SEQUENTIAL"), QRegularExpression::CaseInsensitiveOption));
		if (h.count >= hotLineN || (seqSearch && h.count >= 50))
			add(findings,
				Finding{ h.count >= hotLineN ? Severity::Warning : Severity::Info,
					seqSearch ? QString::fromUtf8("Döngüde sıralı arama: %1 kez").arg(h.count) : QString::fromUtf8("Sık çalışan satır: %1 kez").arg(h.count),
					QString::fromUtf8("%1 : %2 — %3%4")
						.arg(h.scopeName)
						.arg(h.srcLine)
						.arg(h.code.left(120))
						.arg(seqSearch ? QString::fromUtf8(". Sıralı arama her satırda tabloyu baştan tarar; büyük tablolarda maliyet karesel artar.") : QString()),
					h.count >= hotLineN ? 5 : 3, h.firstFileLine },
				capHot);
	}
	if (maxDepth >= deepStack)
	{
		Cap c{ 0, 3 };
		add(findings,
			Finding{ Severity::Info, QString::fromUtf8("Derin çağrı zinciri: %1 seviye").arg(maxDepth), QString::fromUtf8("Çok derin iç içe çağrılar takibi ve performansı zorlaştırır."), 3, 0 },
			c);
	}
	std::stable_sort(findings.begin(), findings.end(), [](const Finding& x, const Finding& y) {
		return x.severity != y.severity ? static_cast<int>(x.severity) < static_cast<int>(y.severity) : x.penalty > y.penalty;
	});
	int penalty = 0;
	for (const Finding& f : findings)
		penalty += f.penalty;
	a.score = statements.empty() ? 0 : std::max(0, 100 - penalty);
	a.grade = a.score >= 90 ? QString::fromUtf8("Mükemmel") : a.score >= 75 ? QString::fromUtf8("İyi") : a.score >= 50 ? QStringLiteral("Orta") : QStringLiteral("Zayıf");
	return a;
}
} // namespace troia
