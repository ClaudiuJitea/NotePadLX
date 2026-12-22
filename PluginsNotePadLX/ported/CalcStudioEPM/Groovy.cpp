// EPM's Groovy API and the validation of Groovy rules. GPL v3, see CalcStudioEPM.cpp.

#include "Validation.h"

#include <QFile>
#include <QLocale>

#include <algorithm>
#include <dlfcn.h>

namespace calc
{

static QList<QRegularExpressionMatch> matches(const QRegularExpression& r, const QString& s)
{
	QList<QRegularExpressionMatch> out;
	for (auto it = r.globalMatch(s); it.hasNext();)
		out.append(it.next());
	return out;
}

static QString esc(const QString& s) { return QRegularExpression::escape(s); }

// ---- the API

const GroovyApi& GroovyApi::instance()
{
	static const GroovyApi api = [] {
		GroovyApi a;
		Dl_info info {};
		if (!dladdr(reinterpret_cast<const void*>(&cancelNetwork), &info) || !info.dli_fname)
			return a;
		const QJsonObject o = readJson(join(dirOf(QFile::decodeName(info.dli_fname)), QStringLiteral("groovy_api.json"))).object();
		const QJsonObject b = o.value(QLatin1String("bindings")).toObject(), t = o.value(QLatin1String("types")).toObject();
		for (auto it = b.begin(); it != b.end(); ++it)
			a.bindings.insert(it.key(), it->toString());
		const auto list = [](const QJsonValue& v) {
			QStringList l;
			for (const QJsonValue& i : v.toArray())
				l.append(i.toString());
			return l;
		};
		for (auto it = t.begin(); it != t.end(); ++it)
		{
			Type type { it.key(), list((*it)[QLatin1String("parents")]), list((*it)[QLatin1String("constants")]), {} };
			for (const QJsonValue& m : (*it)[QLatin1String("methods")].toArray())
				type.methods.append({ m[QLatin1String("name")].toString(), m[QLatin1String("params")].toString(), m[QLatin1String("returns")].toString(),
					m[QLatin1String("static")].toBool(), m[QLatin1String("deprecated")].toBool() });
			a._index.insert(type.name, int(a.types.size()));
			a.types.append(type);
		}
		return a;
	}();
	return api;
}

QString GroovyApi::baseName(const QString& type)
{
	QString t = type.trimmed();
	if (const qsizetype lt = t.indexOf(QLatin1Char('<')); lt >= 0)
		t.truncate(lt);
	return t.remove(QLatin1String("[]")).remove(QLatin1String("...")).trimmed();
}

QString GroovyApi::elementType(const QString& type)
{
	const QString t = type.trimmed();
	const qsizetype lt = t.indexOf(QLatin1Char('<')), gt = t.lastIndexOf(QLatin1Char('>'));
	if (lt < 0 || gt < lt)
		return t.endsWith(QLatin1String("[]")) ? t.chopped(2) : QString();
	QString inner = t.mid(lt + 1, gt - lt - 1).trimmed();
	return inner.contains(QLatin1Char(',')) ? QString() : inner.remove(QLatin1String("? extends ")).remove(QLatin1String("? super ")).trimmed();
}

const GroovyApi::Type* GroovyApi::find(const QString& name) const
{
	const QString t = baseName(name);
	if (t.isEmpty())
		return nullptr;
	if (const auto it = _index.constFind(t); it != _index.cend())
		return &types[*it];
	for (const Type& x : types) // a nested type without its owner
		if (x.name.endsWith(QLatin1Char('.') + t))
			return &x;
	return nullptr;
}

QList<const GroovyApi::Method*> GroovyApi::allMethods(const Type* t) const
{
	QList<const Method*> out;
	QSet<QString> seen, done;
	QList<const Type*> queue;
	if (t)
		queue.append(t);
	while (!queue.isEmpty())
	{
		const Type* cur = queue.takeFirst();
		if (done.contains(cur->name))
			continue;
		done.insert(cur->name);
		for (const Method& m : cur->methods)
			if (!seen.contains(m.name + m.params))
			{
				seen.insert(m.name + m.params);
				out.append(&m);
			}
		for (const QString& p : cur->parents)
			if (const Type* parent = find(p))
				queue.append(parent);
	}
	return out;
}

QString GroovyApi::propertyOf(const Method& m)
{
	if (m.params != QLatin1String("()") || m.returns == QLatin1String("void"))
		return {};
	for (const auto& [prefix, boolean] : { std::pair("get", false), std::pair("is", true) })
	{
		const qsizetype n = qsizetype(qstrlen(prefix));
		if (m.name.size() > n && m.name.startsWith(QLatin1String(prefix)) && m.name[n].isUpper() && (!boolean || same(m.returns, QStringLiteral("boolean"))))
			return m.name[n].toLower() + m.name.mid(n + 1);
	}
	return {};
}

QString GroovyApi::memberType(const Type* receiver, const QString& member, bool call) const
{
	if (!receiver)
		return {};
	QStringList found; // overloads nearly always return the same: the most common one
	for (const Method* m : allMethods(receiver))
		if ((call ? m->name : propertyOf(*m)) == member)
			found.append(m->returns);
	QString best;
	for (const QString& r : found)
		if (best.isNull() || found.count(r) > found.count(best))
			best = r;
	if (best.isNull() && !call && receiver->constants.contains(member))
		return receiver->name;
	return best;
}

QStringList GroovyApi::allMethodNames() const
{
	QStringList out;
	QSet<QString> seen;
	for (const Type& t : types)
		for (const Method& m : t.methods)
			if (!seen.contains(m.name))
			{
				seen.insert(m.name);
				out.append(m.name);
			}
	return out;
}

// ---- types of expressions

namespace groovyTypes
{

static qsizetype matchOpen(const QString& s, qsizetype close, QChar open, QChar closer)
{
	int depth = 0;
	QChar quote;
	for (qsizetype i = close; i >= 0; --i)
	{
		const QChar c = s[i];
		if (!quote.isNull())
		{
			if (c == quote && (i == 0 || s[i - 1] != QLatin1Char('\\')))
				quote = QChar();
		}
		else if (c == QLatin1Char('"') || c == QLatin1Char('\''))
			quote = c;
		else if (c == closer)
			++depth;
		else if (c == open && --depth == 0)
			return i;
	}
	return -1;
}

QList<Segment> parseChain(const QString& s)
{
	QList<Segment> out;
	qsizetype i = s.size() - 1;
	for (;;)
	{
		bool call = false;
		if (i >= 0 && s[i] == QLatin1Char(')'))
		{
			i = matchOpen(s, i, QLatin1Char('('), QLatin1Char(')'));
			if (i < 0)
				return {};
			--i;
			call = true;
		}
		else if (i >= 0 && s[i] == QLatin1Char(']'))
			return {}; // the type of an element isn't known
		const qsizetype end = i;
		while (i >= 0 && (s[i].isLetterOrNumber() || s[i] == QLatin1Char('_') || s[i] == QLatin1Char('$')))
			--i;
		const QString name = s.mid(i + 1, end - i);
		if (name.isEmpty() || name[0].isDigit())
			return {};
		out.prepend({ name, call });
		qsizetype j = i;
		while (j >= 0 && (s[j] == QLatin1Char(' ') || s[j] == QLatin1Char('\t')))
			--j;
		if (j < 0 || s[j] != QLatin1Char('.'))
			return out;
		i = j - 1;
		if (i >= 0 && s[i] == QLatin1Char('?'))
			--i;
		while (i >= 0 && s[i].isSpace())
			--i;
	}
}

bool isLocalName(const QString& name, const QString& context)
{
	return rx(QStringLiteral("\\b(?:def|var|final|[A-Z][\\w.]*(?:<[^>]*>)?)\\s+%1\\s*[=;,)]").arg(esc(name))).match(context).hasMatch();
}

static QString localType(const QString& name, const QString& context, int depth)
{
	const GroovyApi& api = GroovyApi::instance();
	const QString n = esc(name);
	const auto last = [&](const QString& pattern, QRegularExpression::PatternOptions o = {}) {
		const auto all = matches(rx(pattern, o), context);
		return all.isEmpty() ? QRegularExpressionMatch() : all.last();
	};
	// Cube cube = ..., DataGrid.DataCell cell ->, (Member m)
	if (const auto m = last(QStringLiteral("(?<![\\w.])([A-Z][\\w]*(?:\\.[A-Z]\\w*)*)(?:<[^<>]*(?:<[^<>]*>)?[^<>]*>)?(?:\\[\\])?\\s+") + n
			+ QStringLiteral("\\s*(?:=|;|,|\\)|->|:|$)"), QRegularExpression::MultilineOption); m.hasMatch())
	{
		if (const GroovyApi::Type* t = api.find(m.captured(1)))
			return t->name;
		if (m.captured(1) != QLatin1String("String"))
			return m.captured(1);
	}
	if (const auto m = last(QStringLiteral("\\b(?:def|var|final)\\s+") + n + QStringLiteral("\\s*=\\s*([^;\\n]+)")); m.hasMatch())
		return resolve(parseChain(m.captured(1).trimmed()), context.left(m.capturedStart()), depth + 1);
	// a parameter of a closure: receiver.each { x -> ... }, or it
	const QString calls = QStringLiteral("\\.(each|eachWithIndex|find|findAll|collect|any|every|forEach|sort)\\s*\\{");
	if (const auto m = last(calls + (name == QLatin1String("it") ? QStringLiteral("(?![^{}]*->)")
			: QStringLiteral("\\s*(?:[\\w.]+\\s+)?") + n + QStringLiteral("\\s*(?:,\\s*\\w+\\s*)?->"))); m.hasMatch())
	{
		const QString before = context.left(m.capturedStart()), receiver = resolve(parseChain(before), before, depth + 1);
		if (receiver.isNull())
			return {};
		return GroovyApi::baseName(receiver) == QLatin1String("GridIterator") ? QStringLiteral("DataGrid.DataCell") : GroovyApi::elementType(receiver);
	}
	return {};
}

QString resolve(const QList<Segment>& chain, const QString& context, int depth)
{
	if (chain.isEmpty() || depth > 4 || chain[0].call)
		return {};
	const GroovyApi& api = GroovyApi::instance();
	const QString name = chain[0].name;
	QString type = localType(name, context, depth);
	if (type.isNull())
		type = api.bindings.value(name);
	if (type.isNull() && name[0].isUpper())
		if (const GroovyApi::Type* t = api.find(name))
			type = t->name; // static access
	for (qsizetype k = 1; k < chain.size() && !type.isNull(); ++k)
		type = api.memberType(api.find(type), chain[k].name, chain[k].call);
	return type;
}

} // namespace groovyTypes

// ---- tokens

QList<Issue> finishIssues(const QString& script, QList<Issue> raw, const std::function<QString(const QString&)>& severityOf);     // Validation.cpp
QString subVarProblem(const EpmMetadata& md, const QString& name, const QString& cube);

namespace
{

struct Tok
{
	enum Kind { Ident, Keyword, Number, String, Op, Newline } kind;
	QString text;
	qsizetype pos;
	bool inString;
	bool op(const char* o) const { return kind == Op && text == QLatin1String(o); }
};
using Toks = QList<Tok>;

QSet<QString> words(const char* list)
{
	const QStringList l = QString::fromLatin1(list).split(QLatin1Char(' '), Qt::SkipEmptyParts);
	return { l.cbegin(), l.cend() };
}

const QSet<QString>& keywords()
{
	static const QSet<QString> k = words("abstract as assert boolean break byte case catch char class const continue def default do double else enum extends false final finally "
		"float for goto if implements import in instanceof int interface long native new null package private protected public return short static strictfp super switch "
		"synchronized this throw throws trait transient true try var void volatile while");
	return k;
}

class Lexer
{
public:
	Toks tokens;
	QList<Issue> issues;
	QString code;                                // strings and comments are blank

	explicit Lexer(const QString& s) : code(s), _s(s) { lex(0, s.size(), false); }

private:
	const QString& _s;

	QChar at(qsizetype i, qsizetype end) const { return i < end ? _s[i] : QChar(); }
	static bool wordChar(QChar c) { return c.isLetterOrNumber() || c == QLatin1Char('_'); }
	void put(Tok::Kind k, const QString& t, qsizetype pos, bool in) { tokens.append({ k, t, pos, in }); }
	void issue(const char* rule, qsizetype pos, const QString& m) { issues.append({ QLatin1String(rule), pos, m, {} }); }
	void blankOut(qsizetype from, qsizetype to)
	{
		for (qsizetype k = std::max(qsizetype(0), from); k < std::min(to, code.size()); ++k)
			if (code[k] != QLatin1Char('\n'))
				code[k] = QLatin1Char(' ');
	}

	void lex(qsizetype i, qsizetype end, bool in)
	{
		static const char* const ops[] = { "==~", "<=>", "...", "..<", "===", "!==", "**=", "<<=", ">>=", "?.@", "?.", "*.", ".&", ".@", "::", "->", "==", "!=", "<=", ">=",
			"&&", "||", "++", "--", "+=", "-=", "*=", "/=", "%=", "**", "<<", "?:", "=~", "..", "&=", "|=", "^=" };
		while (i < end)
		{
			const QChar c = _s[i], n = at(i + 1, end);
			const qsizetype start = i;
			if (c == QLatin1Char('\n'))
			{
				put(Tok::Newline, QStringLiteral("\n"), i++, in);
				continue;
			}
			if (c.isSpace())
			{
				++i;
				continue;
			}
			if (c == QLatin1Char('/') && n == QLatin1Char('/'))
			{
				while (i < end && _s[i] != QLatin1Char('\n'))
					++i;
				blankOut(start, i);
				continue;
			}
			if (c == QLatin1Char('/') && n == QLatin1Char('*'))
			{
				const qsizetype close = _s.indexOf(QLatin1String("*/"), i + 2);
				if (close < 0 || close + 2 > end)
				{
					issue("syntax.unterminated-comment", i, QStringLiteral("This /* comment is never closed with */."));
					blankOut(i, end);
					return;
				}
				for (qsizetype k = i; k < close; ++k)
					if (_s[k] == QLatin1Char('\n'))
						put(Tok::Newline, QStringLiteral("\n"), k, in);
				i = close + 2;
				blankOut(start, i);
				continue;
			}
			if (c == QLatin1Char('#') && n == QLatin1Char('!') && i == 0)
			{
				while (i < end && _s[i] != QLatin1Char('\n'))
					++i;
				continue;
			}
			if (c == QLatin1Char('\'') || c == QLatin1Char('"'))
			{
				i = quoted(i, end, in);
				blankOut(start, i);
				continue;
			}
			if (c == QLatin1Char('$') && n == QLatin1Char('/'))
			{
				const qsizetype close = _s.indexOf(QLatin1String("/$"), i + 2);
				if (close < 0 || close + 2 > end)
				{
					issue("syntax.unterminated-string", i, QStringLiteral("This $/ string is never closed with /$."));
					i = end;
				}
				else
				{
					put(Tok::String, QStringLiteral("$/"), i, in);
					i = close + 2;
				}
				blankOut(start, i);
				continue;
			}
			if (c == QLatin1Char('/') && regexAllowed())
				if (const qsizetype after = slashy(i, end, in); after > 0)
				{
					i = after;
					blankOut(start, i);
					continue;
				}
			if (c.isLetter() || c == QLatin1Char('_') || c == QLatin1Char('$'))
			{
				while (i < end && (wordChar(_s[i]) || _s[i] == QLatin1Char('$')))
					++i;
				const QString w = _s.mid(start, i - start);
				put(keywords().contains(w) ? Tok::Keyword : Tok::Ident, w, start, in);
				continue;
			}
			if (c.isDigit() || (c == QLatin1Char('.') && n.isDigit()))
			{
				++i;
				while (i < end && (wordChar(_s[i]) || (_s[i] == QLatin1Char('.') && at(i + 1, end).isDigit())
						|| ((_s[i] == QLatin1Char('+') || _s[i] == QLatin1Char('-')) && _s[i - 1].toLower() == QLatin1Char('e'))))
					++i;
				put(Tok::Number, _s.mid(start, i - start), start, in);
				continue;
			}
			QString op(c);
			for (const char* o : ops)
				if (QStringView(_s).mid(i, std::min(end - i, qsizetype(3))).startsWith(QLatin1String(o)))
				{
					op = QLatin1String(o);
					break;
				}
			put(Tok::Op, op, i, in);
			i += op.size();
		}
	}

	bool three(qsizetype i, qsizetype end, QChar q) const { return i + 2 < end && _s[i] == q && _s[i + 1] == q && _s[i + 2] == q; }

	qsizetype quoted(qsizetype i, qsizetype end, bool in)
	{
		const QChar q = _s[i];
		const bool triple = three(i, end, q);
		const qsizetype start = i;
		put(Tok::String, QString(q), start, in);
		i += triple ? 3 : 1;
		for (;;)
		{
			if (i >= end)
			{
				issue("syntax.unterminated-string", start, QStringLiteral("This string starting with %1 is never closed.").arg(QString(triple ? 3 : 1, q)));
				return end;
			}
			const QChar c = _s[i];
			if (c == QLatin1Char('\\'))
			{
				i += 2;
				continue;
			}
			if (!triple && c == QLatin1Char('\n'))
			{
				issue("syntax.unterminated-string", start, QStringLiteral("This string starting with %1 is not closed before the end of the line.").arg(q));
				return i;
			}
			if (c == q && (!triple || three(i, end, q)))
				return i + (triple ? 3 : 1);
			if (q == QLatin1Char('"') && c == QLatin1Char('$') && i + 1 < end)
			{
				const QChar n = _s[i + 1];
				if (n == QLatin1Char('{'))
				{
					const qsizetype close = matchingBrace(i + 1, end);
					if (close < 0)
					{
						issue("syntax.unterminated-string", i, QStringLiteral("This ${…} inside a string is never closed with }."));
						return end;
					}
					lex(i + 2, close, true); // the expression is code
					i = close + 1;
					continue;
				}
				if (n.isLetter() || n == QLatin1Char('_'))
				{
					qsizetype k = i + 1;
					while (k < end && wordChar(_s[k]))
						++k;
					put(Tok::Ident, _s.mid(i + 1, k - i - 1), i + 1, true);
					i = k;
					continue;
				}
			}
			++i;
		}
	}

	qsizetype slashy(qsizetype i, qsizetype end, bool in) // on one line only
	{
		for (qsizetype k = i + 1; k < end; ++k)
		{
			if (_s[k] == QLatin1Char('\\'))
				++k;
			else if (_s[k] == QLatin1Char('\n'))
				return -1;
			else if (_s[k] == QLatin1Char('/'))
			{
				put(Tok::String, QStringLiteral("/"), i, in);
				return k + 1;
			}
		}
		return -1;
	}

	qsizetype matchingBrace(qsizetype open, qsizetype end) const
	{
		int depth = 0;
		for (qsizetype k = open; k < end; ++k)
		{
			const QChar c = _s[k];
			if (c == QLatin1Char('\\'))
				++k;
			else if (c == QLatin1Char('{'))
				++depth;
			else if (c == QLatin1Char('}') && --depth == 0)
				return k;
			else if (c == QLatin1Char('\'') || c == QLatin1Char('"'))
				for (++k; k < end && _s[k] != c; ++k)
					if (_s[k] == QLatin1Char('\\'))
						++k;
		}
		return -1;
	}

	bool regexAllowed() const
	{
		if (tokens.isEmpty())
			return true;
		const Tok& t = tokens.last();
		static const QSet<QString> values = words("this super true false null"), closers = words(") ] } ++ --");
		return t.kind == Tok::Newline || (t.kind == Tok::Keyword && !values.contains(t.text)) || (t.kind == Tok::Op && !closers.contains(t.text));
	}
};

void addIssue(QList<Issue>& issues, const char* rule, qsizetype pos, const QString& m) { issues.append({ QLatin1String(rule), pos, m, {} }); }

const QSet<QString>& primitives()
{
	static const QSet<QString> p = words("int long double float boolean char byte short void");
	return p;
}
const QSet<QString>& accessOps()
{
	static const QSet<QString> p = words(". ?. *. .& .@ ?.@ ::");
	return p;
}
const QSet<QString>& modifiers()
{
	static const QSet<QString> p = words("public private protected static final synchronized abstract transient volatile");
	return p;
}

void checkBrackets(const Toks& toks, QList<Issue>& issues)
{
	static const QString opens = QStringLiteral("([{"), closes = QStringLiteral(")]}");
	QList<const Tok*> stack;
	const auto closer = [](const QString& o) { return QString(closes[opens.indexOf(o)]); };
	for (const Tok& t : toks)
	{
		if (t.kind != Tok::Op || t.text.size() != 1)
			continue;
		if (opens.contains(t.text))
			stack.append(&t);
		const qsizetype i = closes.indexOf(t.text);
		if (i < 0)
			continue;
		const QString open(opens[i]);
		if (std::none_of(stack.cbegin(), stack.cend(), [&](const Tok* s) { return s->text == open; }))
		{
			addIssue(issues, "syntax.unbalanced-brackets", t.pos, QStringLiteral("'%1' has no matching '%2'.").arg(t.text, open));
			continue;
		}
		while (stack.last()->text != open) // never closed in between
		{
			const Tok* u = stack.takeLast();
			addIssue(issues, "syntax.unbalanced-brackets", u->pos, QStringLiteral("'%1' is never closed (expected '%2' before this '%3').").arg(u->text, closer(u->text), t.text));
		}
		stack.removeLast();
	}
	for (const Tok* u : stack)
		addIssue(issues, "syntax.unbalanced-brackets", u->pos, QStringLiteral("'%1' is never closed with '%2'.").arg(u->text, closer(u->text)));
}

// ---- undeclared names

class NameChecker
{
public:
	NameChecker(const Toks& toks, const GroovyRules& rules, QList<Issue>& issues)
		: _issues(issues), _globals(rules.knownGlobals.cbegin(), rules.knownGlobals.cend()), _functions(rules.knownFunctions.cbegin(), rules.knownFunctions.cend())
	{
		bool newLine = true;
		for (const Tok& t : toks)
		{
			if (t.kind == Tok::Newline)
			{
				newLine = true;
				continue;
			}
			_t.append(t);
			_lineStart.append(newLine);
			newLine = false;
		}
	}

	void run()
	{
		findMethods();
		_scopes.append(Scope());
		for (qsizetype i = 0; i < _t.size(); ++i)
		{
			const Tok& t = _t[i];
			if (t.op("{") && !t.inString)
			{
				openScope(i);
				continue;
			}
			if (t.op("}") && !t.inString)
			{
				if (_scopes.size() > 1)
					_scopes.removeLast();
				continue;
			}
			if (t.kind == Tok::Keyword)
			{
				if (t.text == QLatin1String("import") || t.text == QLatin1String("package"))
					while (i + 1 < _t.size() && !_lineStart[i + 1] && _t[i + 1].text != QLatin1String(";"))
						++i;
				else if (t.text == QLatin1String("class") || t.text == QLatin1String("interface") || t.text == QLatin1String("enum") || t.text == QLatin1String("trait"))
				{
					_nextIsClass = true;
					if (is(i + 1, Tok::Ident))
					{
						_globals.insert(_t[i + 1].text);
						_declared.insert(i + 1);
					}
				}
				else if (t.text == QLatin1String("def") || t.text == QLatin1String("var") || t.text == QLatin1String("final"))
					afterDef(i);
				else if (primitives().contains(t.text))
					typed(i);
				continue;
			}
			if (t.kind != Tok::Ident)
				continue;
			if (!t.inString && t.text[0].isUpper())
				typed(i);
			else if (!_declared.contains(i))
				reference(i);
		}
	}

private:
	struct Scope
	{
		QSet<QString> names;
		bool isMethod = false;                   // the script's locals aren't visible past it
		bool isClass = false;                    // its fields stay visible inside its methods
	};
	Toks _t;                                     // without newlines
	QList<bool> _lineStart;
	QList<Issue>& _issues;
	QSet<QString> _globals, _functions, _reported;
	QHash<qsizetype, QStringList> _methodParams;
	QSet<qsizetype> _declared;
	QList<Scope> _scopes;
	bool _nextIsClass = false;

	bool in(qsizetype k) const { return k >= 0 && k < _t.size(); }
	bool is(qsizetype k, Tok::Kind kind) const { return in(k) && _t[k].kind == kind; }
	bool op(qsizetype k, const char* o) const { return in(k) && _t[k].op(o); }
	bool access(qsizetype k) const { return is(k, Tok::Op) && accessOps().contains(_t[k].text); }
	qsizetype matchParen(qsizetype open) const
	{
		int depth = 0;
		for (qsizetype k = open; k < _t.size(); ++k)
			if (op(k, "("))
				++depth;
			else if (op(k, ")") && --depth == 0)
				return k;
		return -1;
	}
	bool opens(qsizetype k) const { return op(k, "(") || op(k, "[") || op(k, "{"); }
	bool closes(qsizetype k) const { return op(k, ")") || op(k, "]") || op(k, "}"); }

	void findMethods()
	{
		for (qsizetype i = 0; i + 1 < _t.size(); ++i)
		{
			if (!is(i, Tok::Ident) || !op(i + 1, "("))
				continue;
			const qsizetype p = i - 1;
			const bool hasType = p >= 0 && ((_t[p].kind == Tok::Keyword && (_t[p].text == QLatin1String("def") || primitives().contains(_t[p].text) || modifiers().contains(_t[p].text)))
				|| (_t[p].kind == Tok::Ident && _t[p].text[0].isUpper() && !access(p - 1)) || op(p, ">") || op(p, "]"));
			const qsizetype close = hasType ? matchParen(i + 1) : -1;
			if (close < 0)
				continue;
			qsizetype body = close + 1;
			if (is(body, Tok::Keyword) && _t[body].text == QLatin1String("throws"))
				while (body < _t.size() && !op(body, "{"))
					++body;
			if (!op(body, "{"))
				continue;
			_functions.insert(_t[i].text);
			_declared.insert(i);
			QStringList names;
			int depth = 0;
			for (qsizetype k = i + 2; k < close; ++k)
			{
				if (opens(k) || op(k, "<"))
					++depth;
				else if (closes(k) || op(k, ">"))
					--depth;
				else if (depth == 0 && is(k, Tok::Ident) && (op(k + 1, ",") || k + 1 == close || op(k + 1, "=")))
				{
					names.append(_t[k].text);
					_declared.insert(k);
				}
			}
			_methodParams.insert(body, names);
		}
	}

	void openScope(qsizetype i)
	{
		Scope scope;
		scope.isClass = std::exchange(_nextIsClass, false);
		scope.names.insert(QStringLiteral("it"));
		if (const auto it = _methodParams.constFind(i); it != _methodParams.cend())
		{
			scope.isMethod = true;
			for (const QString& p : *it)
				scope.names.insert(p);
		}
		else
		{
			static const QSet<QString> allowed = words(", < > [ ] . ?");
			QList<qsizetype> candidates; // { a, b -> } or { String s, int n -> }
			for (qsizetype k = i + 1; k < _t.size(); ++k)
			{
				const Tok& t = _t[k];
				if (t.op("->"))
				{
					for (const qsizetype c : candidates)
					{
						scope.names.insert(_t[c].text);
						_declared.insert(c);
					}
					break;
				}
				if (!(t.kind == Tok::Ident || (t.kind == Tok::Keyword && (primitives().contains(t.text) || t.text == QLatin1String("def") || t.text == QLatin1String("final")))
						|| (t.kind == Tok::Op && allowed.contains(t.text))))
					break;
				if (t.kind == Tok::Ident && (op(k + 1, ",") || op(k + 1, "->")))
					candidates.append(k);
			}
		}
		_scopes.append(scope);
	}

	void afterDef(qsizetype i)
	{
		qsizetype k = i + 1;
		while (is(k, Tok::Keyword) && modifiers().contains(_t[k].text))
			++k;
		if (op(k, "(")) // def (a, b) = ...
		{
			const qsizetype close = matchParen(k);
			for (qsizetype m = k + 1; m < close; ++m)
				if (is(m, Tok::Ident) && (op(m + 1, ",") || m + 1 == close))
					declare(m);
			return;
		}
		// at the end of a line it is a declaration, whatever the next line starts with; "def Type x" is left to typed()
		const bool ends = !in(k + 1) || _lineStart[k + 1];
		if (is(k, Tok::Ident) && (ends || (!op(k + 1, "(") && !is(k + 1, Tok::Ident))))
			declareList(k);
	}

	void typed(qsizetype i)
	{
		if (access(i - 1))
			return;
		if (is(i - 1, Tok::Keyword) && (_t[i - 1].text == QLatin1String("new") || _t[i - 1].text == QLatin1String("as") || _t[i - 1].text == QLatin1String("instanceof")))
			return;
		qsizetype k = i + 1;
		while (op(k, ".") && is(k + 1, Tok::Ident))
			k += 2;
		if (op(k, "<"))
		{
			int depth = 0;
			for (; k < _t.size(); ++k)
			{
				if (op(k, "<"))
					++depth;
				else if (op(k, ">"))
				{
					if (--depth == 0)
					{
						++k;
						break;
					}
				}
				else if (!(is(k, Tok::Ident) || op(k, ",") || op(k, "?") || op(k, ".") || op(k, "[") || op(k, "]")
						|| (is(k, Tok::Keyword) && (_t[k].text == QLatin1String("extends") || _t[k].text == QLatin1String("super") || primitives().contains(_t[k].text)))))
					return; // a comparison
			}
		}
		while (op(k, "[") && op(k + 1, "]"))
			k += 2;
		if (!is(k, Tok::Ident) || _t[k].inString)
			return;
		const qsizetype n = k + 1;
		if (!in(n) || (_lineStart[n] && !op(n, "(")) || op(n, "=") || op(n, ";") || op(n, ",") || op(n, ")") || op(n, ":") || op(n, "->") || op(n, "}")
			|| (is(n, Tok::Keyword) && _t[n].text == QLatin1String("in")))
			declareList(k);
	}

	void declare(qsizetype k)
	{
		_scopes.last().names.insert(_t[k].text);
		_declared.insert(k);
	}

	void declareList(qsizetype k)
	{
		declare(k);
		int depth = 0;
		for (qsizetype m = k + 1; m < _t.size(); ++m)
		{
			if (depth == 0 && _lineStart[m])
				break;
			if (opens(m))
				++depth;
			else if (closes(m))
			{
				if (depth == 0)
					break;
				--depth;
			}
			else if (depth == 0 && (op(m, ";") || op(m, "->")))
				break;
			else if (depth == 0 && op(m, ",") && is(m + 1, Tok::Ident) && (op(m + 2, "=") || op(m + 2, ",") || op(m + 2, ";") || !in(m + 2) || _lineStart[m + 2]))
				declare(m + 1);
		}
	}

	bool visible(const QString& name) const
	{
		bool crossed = false;
		for (qsizetype s = _scopes.size() - 1; s >= 0; --s)
		{
			if ((!crossed || _scopes[s].isClass) && _scopes[s].names.contains(name))
				return true;
			crossed = crossed || _scopes[s].isMethod;
		}
		return _globals.contains(name);
	}

	void once(const char* rule, const Tok& t, const QString& message)
	{
		const QString key = QLatin1String(rule) + QLatin1Char(':') + t.text;
		if (_reported.contains(key))
			return;
		_reported.insert(key);
		addIssue(_issues, rule, t.pos, message);
	}

	void reference(qsizetype i)
	{
		const Tok& t = _t[i];
		if (access(i - 1) || op(i - 1, "@") || (op(i + 1, ":") && !t.inString)) // obj.name, @Annotation, a map key or label
			return;
		if (is(i + 1, Tok::Keyword) && _t[i + 1].text == QLatin1String("in") && op(i - 1, "("))
		{
			declare(i); // for (x in list)
			return;
		}
		// name(...) or, at the start of a statement, println "x"
		const bool call = op(i + 1, "(") || (!t.inString && (_lineStart[i] || op(i - 1, ";") || op(i - 1, "{") || op(i - 1, "->")) && in(i + 1) && !_lineStart[i + 1]
			&& (is(i + 1, Tok::String) || is(i + 1, Tok::Number) || (is(i + 1, Tok::Ident) && !op(i + 2, "="))));
		if (call)
		{
			if (!_functions.contains(t.text) && !visible(t.text))
				once("unknown-function", t, QStringLiteral("'%1(…)' is not defined in this script and is not a known function.").arg(t.text));
			return;
		}
		if (visible(t.text))
			return;
		if (op(i + 1, "=") && !t.inString)
		{
			_globals.insert(t.text);
			once("binding-assignment", t, QStringLiteral("'%1' is assigned without def — it becomes a script-wide binding variable. Use 'def %1 = …'.").arg(t.text));
			return;
		}
		once("undeclared-variable", t, (_scopes[0].names.contains(t.text)
			? QStringLiteral("'%1' is a script-level variable; it is not visible inside a method. Pass it as a parameter.")
			: QStringLiteral("'%1' is not declared — no def, type or parameter defines it before this line.")).arg(t.text));
	}
};

// ---- runtime prompts, restricted code

const QRegularExpression& rtpsComment()
{
	static const QRegularExpression r = rx("/\\*\\s*RTPS:(.*?)\\*/", QRegularExpression::DotMatchesEverythingOption);
	return r;
}
const QRegularExpression& braced()
{
	static const QRegularExpression r = rx("\\{(\\w+)\\}");
	return r;
}

void checkRtps(const QString& script, const Toks& code, const VariableDictionary* dict, QList<Issue>& issues)
{
	const CiSet header(rtpsHeader::names(script));
	CiSet reported;
	for (qsizetype i = 0; i + 2 < code.size(); ++i)
	{
		if (code[i].kind != Tok::Ident || code[i].text != QLatin1String("rtps") || !code[i + 1].op(".") || code[i + 2].kind != Tok::Ident)
			continue;
		if (i > 0 && code[i - 1].kind == Tok::Op && accessOps().contains(code[i - 1].text))
			continue;
		const QString name = code[i + 2].text;
		if (!header.contains(name) && reported.add(QStringLiteral("hdr:") + name))
			addIssue(issues, "rtps.not-declared", code[i + 2].pos,
				QStringLiteral("rtps.%1 is used but {%1} is not in the /*RTPS: */ header, so Calculation Manager won't prompt for it.").arg(name));
		if (!dict || i + 4 >= code.size() || code[i + 3].text != QLatin1String(".") || code[i + 4].kind != Tok::Ident)
			continue;
		const QString accessor = code[i + 4].text;
		const VariableEntry* v = accessor == QLatin1String("member") || accessor == QLatin1String("members") ? dict->find(name) : nullptr;
		if (v && !v->type.isNull() && !same(v->type, accessor) && reported.add(QStringLiteral("type:") + name + accessor))
			addIssue(issues, "rtps.type-usage", code[i + 4].pos, QStringLiteral("rtps.%1.%2 — %1 is a %3 prompt%4.").arg(name, accessor, VariableEntry::labelFor(v->type),
				v->type == QLatin1String("member") ? QStringLiteral(", use .member") : v->type == QLatin1String("members") ? QStringLiteral(", use .members") : QStringLiteral(", it has no member(s)")));
	}
	if (!dict || dict->variables.isEmpty())
		return;
	if (const auto h = rtpsComment().match(script); h.hasMatch())
		for (const auto& m : matches(braced(), h.captured(1)))
			if (!dict->find(m.captured(1)))
				addIssue(issues, "rtps.unknown-variable", h.capturedStart(1) + m.capturedStart(),
					QStringLiteral("{%1} in the /*RTPS: */ header is not in this connection's variable dictionary — Deploy can't add it as a prompt.").arg(m.captured(1)));
}

void checkRestricted(const QString& code, const GroovyRules& rules, QList<Issue>& issues)
{
	for (const RestrictedPattern& p : rules.restricted)
	{
		const QString severity = p.severity.trimmed().toLower();
		if (severity == QLatin1String("off") || blank(p.pattern))
			continue;
		const QRegularExpression r = rx(p.pattern);
		if (!r.isValid())
		{
			issues.append({ QStringLiteral("restricted"), 0, QStringLiteral("Invalid restricted pattern '%1' in groovy_validation.json: %2").arg(p.pattern, r.errorString()), QStringLiteral("warning") });
			continue;
		}
		// PCRE's own match limit stops a pattern that would take too long
		for (qsizetype at = 0; at <= code.size();)
		{
			const auto m = r.match(code, at);
			if (!m.isValid())
			{
				issues.append({ QStringLiteral("restricted"), 0, QStringLiteral("Restricted pattern '%1' in groovy_validation.json took too long and was skipped.").arg(p.pattern), QStringLiteral("warning") });
				break;
			}
			if (!m.hasMatch())
				break;
			issues.append({ QStringLiteral("restricted"), m.capturedStart(), blank(p.message) ? QStringLiteral("'%1' is restricted.").arg(m.captured()) : p.message,
				severity.isEmpty() ? QStringLiteral("warning") : severity });
			at = std::max(m.capturedEnd(), m.capturedStart() + 1);
		}
	}
}

// ---- the EPM API

int countArguments(const Toks& toks, qsizetype open, qsizetype& close)
{
	int depth = 0, commas = 0;
	bool any = false;
	for (qsizetype k = open; k < toks.size(); ++k)
	{
		const Tok& t = toks[k];
		if (t.op("(") || t.op("[") || t.op("{"))
		{
			if (++depth > 1)
				any = true;
		}
		else if (t.op(")") || t.op("]") || t.op("}"))
		{
			if (--depth == 0)
			{
				close = k;
				return any ? commas + 1 : 0;
			}
		}
		else if (depth == 1 && t.op(","))
			++commas;
		else if (depth >= 1)
			any = true;
	}
	close = -1;
	return 0;
}

int paramCount(const QString& params)
{
	const QString p = trimEndOf(params.trimmed(), ")").mid(params.trimmed().startsWith(QLatin1Char('(')) ? 1 : 0).trimmed();
	if (p.isEmpty())
		return 0;
	int depth = 0, n = 1;
	for (const QChar c : p)
	{
		if (c == QLatin1Char('<'))
			++depth;
		else if (c == QLatin1Char('>'))
			--depth;
		else if (c == QLatin1Char(',') && depth == 0)
			++n;
	}
	return n;
}

void checkApi(const Toks& toks, const QString& code, const GroovyRules& rules, QList<Issue>& issues)
{
	// what every object has: Groovy, GDK, java.lang.Object
	static const QSet<QString> universal = words("each eachWithIndex collect collectMany collectEntries find findAll findResult findIndexOf any every inject sort sum max min count "
		"unique groupBy countBy size toString equals hashCode getClass with tap is isCase asType join contains first last iterator forEach stream use withCloseable close getAt "
		"putAt get put add addAll remove isEmpty keySet values entrySet toList toSet asList getProperty setProperty invokeMethod getMetaClass metaClass class properties identity "
		"dump inspect split grep reverse take drop subList indexOf flatten intersect minus plus clone compareTo name ordinal valueOf");
	const GroovyApi& api = GroovyApi::instance();
	const CiSet allowed(rules.knownApiMembers);
	QSet<QString> reported;
	const auto once = [&](const QString& key) {
		if (reported.contains(key))
			return false;
		reported.insert(key);
		return true;
	};
	for (qsizetype i = 1; i < toks.size() && !api.types.isEmpty(); ++i)
	{
		const Tok& name = toks[i];
		if (name.kind != Tok::Ident || name.inString || !(toks[i - 1].op(".") || toks[i - 1].op("?.")))
			continue;
		const QString before = code.left(toks[i - 1].pos);
		const GroovyApi::Type* type = api.find(groovyTypes::resolve(groovyTypes::parseChain(before), before));
		if (!type)
			continue;
		const bool call = i + 1 < toks.size() && (toks[i + 1].op("(") || toks[i + 1].op("{"));
		const QString full = type->name + QLatin1Char('.') + name.text;
		QList<const GroovyApi::Method*> methods = api.allMethods(type);
		methods.removeIf([&](const GroovyApi::Method* m) { return m->name != name.text; });
		if (methods.isEmpty())
		{
			if (!universal.contains(name.text) && !type->constants.contains(name.text) && !(!call && !api.memberType(type, name.text, false).isNull())
				&& !allowed.contains(full) && !allowed.contains(QStringLiteral("*.") + name.text) && once(QStringLiteral("u:") + full))
				addIssue(issues, "api.unknown-member", name.pos, QStringLiteral("%1 has no %2 '%3' in the EPM Groovy API. If it does exist, add \"%4\" to Known API members "
					"(Configure… › Groovy validation).").arg(type->name, call ? QStringLiteral("method") : QStringLiteral("property"), name.text, full));
			continue;
		}
		if (std::all_of(methods.cbegin(), methods.cend(), [](const GroovyApi::Method* m) { return m->deprecated; }) && once(QStringLiteral("d:") + full))
			addIssue(issues, "api.deprecated", name.pos, full + QStringLiteral(" is deprecated in the EPM Groovy API."));
		if (!call || !toks[i + 1].op("("))
			continue;
		qsizetype close = -1;
		int args = countArguments(toks, i + 1, close);
		if (close < 0)
			continue;
		if (close + 1 < toks.size() && toks[close + 1].op("{"))
			++args; // a closure after the brackets
		if (std::any_of(methods.cbegin(), methods.cend(), [&](const GroovyApi::Method* m) {
				const int n = paramCount(m->params);
				return m->params.contains(QLatin1String("...")) ? args >= n - 1 : args == n;
			}))
			continue;
		QStringList takes;
		for (const GroovyApi::Method* m : methods)
			if (const QString s = m->name + m->params; !takes.contains(s) && takes.size() < 4)
				takes.append(s);
		addIssue(issues, "api.argument-count", name.pos, QStringLiteral("%1 is called with %2 argument%3; it takes: %4").arg(full).arg(args)
			.arg(args == 1 ? QString() : QStringLiteral("s"), takes.join(QStringLiteral("  |  "))));
	}
}

// ---- other checks

void checkGrids(const QString& code, QList<Issue>& issues)
{
	static const QRegularExpression load = rx("\\.\\s*loadGrid\\s*\\("), withTry = rx("\\btry\\s*\\("), used = rx("^\\s*\\.\\s*(use|withCloseable)\\b"), target = rx("(\\w+)\\s*=[^=]*$");
	for (const auto& m : matches(load, code))
	{
		const qsizetype lineStart = code.lastIndexOf(QLatin1Char('\n'), m.capturedStart()) + 1;
		const QString head = code.mid(lineStart, m.capturedStart() - lineStart);
		if (withTry.match(head).hasMatch())
			continue;
		int depth = 0;
		qsizetype close = -1;
		for (qsizetype k = m.capturedEnd() - 1; k < code.size() && close < 0; ++k)
			if (code[k] == QLatin1Char('('))
				++depth;
			else if (code[k] == QLatin1Char(')') && --depth == 0)
				close = k;
		if (close > 0 && used.match(code.mid(close + 1, 40)).hasMatch())
			continue;
		if (const auto t = target.match(head); t.hasMatch()
			&& rx(QStringLiteral("\\b%1\\s*\\??\\.\\s*(close|use|withCloseable)\\b").arg(esc(t.captured(1)))).match(code).hasMatch())
			continue;
		addIssue(issues, "grid.not-closed", m.capturedStart() + 1, QStringLiteral("This grid from loadGrid(…) is never closed: call .close() on it, or use "
			"cube.loadGrid(…).withCloseable { … }, so EPM releases it."));
	}
}

void checkUnusedPrompts(const QString& script, const Toks& toks, QList<Issue>& issues)
{
	const auto h = rtpsComment().match(script);
	if (!h.hasMatch())
		return;
	CiSet used;
	for (qsizetype i = 0; i + 2 < toks.size(); ++i)
		if (toks[i].kind == Tok::Ident && toks[i].text == QLatin1String("rtps") && (toks[i + 1].op(".") || toks[i + 1].op("?.")) && toks[i + 2].kind == Tok::Ident)
			used.add(toks[i + 2].text);
	static const QRegularExpression indexed = rx("\\brtps\\s*(?:\\[\\s*|\\.get\\s*\\(\\s*)[\"']([^\"']+)[\"']");
	for (const auto& m : matches(indexed, script))
		used.add(m.captured(1));
	for (const auto& m : matches(braced(), h.captured(1)))
		if (!used.contains(m.captured(1)))
			addIssue(issues, "rtps.unused", h.capturedStart(1) + m.capturedStart(),
				QStringLiteral("{%1} is in the /*RTPS: */ header, so users are asked for it, but the script never reads rtps.%1.").arg(m.captured(1)));
}

void checkIfs(const Toks& toks, QList<Issue>& issues)
{
	for (qsizetype i = 0; i + 1 < toks.size(); ++i)
	{
		if (toks[i].kind != Tok::Keyword || toks[i].text != QLatin1String("if") || !toks[i + 1].op("("))
			continue;
		int depth = 0;
		for (qsizetype k = i + 1; k < toks.size(); ++k)
		{
			const Tok& t = toks[k];
			if (t.kind != Tok::Op || t.inString)
				continue;
			if (t.op("("))
				++depth;
			else if (t.op(")") && --depth == 0)
				break;
			else if (t.op("=") && depth == 1)
				addIssue(issues, "if.assignment", t.pos, QStringLiteral("'=' in an if condition assigns a value; use '==' to compare."));
		}
	}
}

void checkSingleQuoted(const QString& s, const Toks& toks, QList<Issue>& issues)
{
	static const QRegularExpression interpolated = rx("\\$\\{|\\$[A-Za-z_]");
	for (const Tok& t : toks)
	{
		if (t.kind != Tok::String || t.text != QLatin1String("'") || t.inString)
			continue;
		const bool triple = QStringView(s).mid(t.pos).startsWith(QLatin1String("'''"));
		const qsizetype start = t.pos + (triple ? 3 : 1);
		qsizetype end = -1;
		if (triple)
			end = s.indexOf(QLatin1String("'''"), start);
		else
			for (qsizetype i = start; i < s.size() && s[i] != QLatin1Char('\n') && end < 0; ++i)
				if (s[i] == QLatin1Char('\\'))
					++i;
				else if (s[i] == QLatin1Char('\''))
					end = i;
		if (end >= 0 && interpolated.match(s.mid(start, end - start)).hasMatch())
			addIssue(issues, "string.single-quoted-interpolation", t.pos, QStringLiteral("'…' strings are not interpolated: ${…} stays as literal text here. Use \"…\" (or \"\"\"…\"\"\")."));
	}
}

bool inComment(const QString& s, qsizetype pos)
{
	if (const qsizetype open = s.lastIndexOf(QLatin1String("/*"), pos); open >= 0)
		if (const qsizetype close = s.indexOf(QLatin1String("*/"), open); close < 0 || close > pos)
			return true;
	const qsizetype start = s.lastIndexOf(QLatin1Char('\n'), pos) + 1, sl = s.indexOf(QLatin1String("//"), start);
	return sl >= 0 && sl < pos && s.mid(start, sl - start).count(QLatin1Char('"')) % 2 == 0;
}

void checkMetadata(const QString& script, const QString& code, const ValidationContext& ctx, QList<Issue>& issues)
{
	if (!ctx.metadata)
		return;
	const EpmMetadata& md = *ctx.metadata;
	const auto inCode = [&](qsizetype pos) { return pos < code.size() && code[pos] != QLatin1Char(' '); };
	CiSet reported;
	const auto date = [](const QDateTime& d) { return QLocale().toString(d, QLocale::ShortFormat); };
	if (md.hasVariables)
	{
		static const QRegularExpression user = rx("(?:getDimension\\s*\\(\\s*[\"']([^\"']+)[\"'][^)]*\\)\\s*\\.\\s*)?getUserVariable\\s*\\(\\s*[\"']([^\"']+)[\"']"),
			substitution = rx("getSubstitutionVariable(?:Value)?\\s*\\(\\s*[\"']([^\"']+)[\"']"), inText = rx("&([A-Za-z_]\\w*)");
		for (const auto& m : matches(user, script))
		{
			if (!inCode(m.capturedStart()))
				continue;
			const QString name = m.captured(2), dimension = m.captured(1);
			const UserVariable* v = md.userNamed(name);
			if (!v)
			{
				if (reported.add(QStringLiteral("uv:") + name))
					addIssue(issues, "uservar.unknown", m.capturedStart(2) - 1,
						QStringLiteral("'%1' is not a user variable of the application (as of the last pull, %2).").arg(name, date(md.variablesPulled)));
			}
			else if (!dimension.isEmpty() && !same(v->dimension, dimension))
				addIssue(issues, "uservar.wrong-dimension", m.capturedStart(2) - 1, QStringLiteral("User variable '%1' belongs to %2, not %3.").arg(name, v->dimension, dimension));
		}
		const auto check = [&](const QString& name, qsizetype pos) {
			if (!reported.add(QStringLiteral("sv:") + name))
				return;
			if (const QString p = subVarProblem(md, name, ctx.cube); !p.isNull())
				addIssue(issues, p.startsWith(QLatin1String("exists")) ? "subvar.wrong-cube" : "subvar.unknown", pos, QStringLiteral("Substitution variable '%1' %2").arg(name, p));
		};
		for (const auto& m : matches(substitution, script))
			if (inCode(m.capturedStart()))
				check(m.captured(1), m.capturedStart(1) - 1);
		for (const auto& m : matches(inText, script)) // in the calc script text a rule builds
			if (!inCode(m.capturedStart()) && !inComment(script, m.capturedStart()))
				check(m.captured(1), m.capturedStart());
	}
	if (!md.hasDimensions())
		return;
	static const QRegularExpression dimension = rx("getDimension\\s*\\(\\s*[\"']([^\"']+)[\"']"),
		member = rx("getDimension\\s*\\(\\s*[\"']([^\"']+)[\"'][^)]*\\)\\s*\\.\\s*getMember\\s*\\(\\s*[\"']([^\"']+)[\"']");
	for (const auto& m : matches(dimension, script))
		if (inCode(m.capturedStart()) && !md.byName.contains(m.captured(1)) && reported.add(QStringLiteral("dim:") + m.captured(1)))
			addIssue(issues, "dimension.unknown", m.capturedStart(1) - 1,
				QStringLiteral("'%1' is not a dimension of the application (dimensions downloaded %2).").arg(m.captured(1), date(md.dimensionsPulled)));
	for (const auto& m : matches(member, script))
		if (inCode(m.capturedStart()) && md.byName.contains(m.captured(1)) && !containsCi(md.dimensionsOfMember(m.captured(2)), m.captured(1))
			&& reported.add(QStringLiteral("m:") + m.captured(2)))
			addIssue(issues, "member.unknown", m.capturedStart(2) - 1,
				QStringLiteral("'%1' is not a member or alias of %2 (dimensions downloaded %3).").arg(m.captured(2), m.captured(1), date(md.dimensionsPulled)));
}

} // namespace

QList<Issue> validateGroovy(const QString& script, const GroovyRules& rules, const VariableDictionary* dictionary, const ValidationContext& context)
{
	const QString head = script.left(2000).trimmed();
	if (head.startsWith(QLatin1String("<?xml")) || head.startsWith(QLatin1String("<HBRRepo")))
		return { { QStringLiteral("not-groovy"), 0, QStringLiteral("This file holds the rule's XML, not a Groovy script (graphical rule, or an older pull) — there is nothing to validate."),
			QStringLiteral("warning"), 1, 1 } };
	const Lexer lexer(script);
	QList<Issue> raw = lexer.issues;
	checkBrackets(lexer.tokens, raw);
	NameChecker(lexer.tokens, rules, raw).run();
	Toks toks = lexer.tokens;
	toks.removeIf([](const Tok& t) { return t.kind == Tok::Newline; });
	checkRtps(script, toks, dictionary, raw);
	checkRestricted(lexer.code, rules, raw);
	checkApi(toks, lexer.code, rules, raw);
	checkGrids(lexer.code, raw);
	checkUnusedPrompts(script, toks, raw);
	checkIfs(toks, raw);
	checkSingleQuoted(script, toks, raw);
	checkMetadata(script, lexer.code, context, raw);
	return finishIssues(script, raw, [&](const QString& r) { return rules.severityOf(r); });
}

} // namespace calc
