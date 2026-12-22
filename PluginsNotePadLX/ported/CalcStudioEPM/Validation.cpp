// The validation of calc scripts. GPL v3, see CalcStudioEPM.cpp.

#include "Validation.h"

#include <QLocale>

#include <algorithm>

namespace calc
{

static CiSet words(const char* list) { return CiSet(QString::fromLatin1(list).split(QLatin1Char(' '), Qt::SkipEmptyParts)); }

const CiSet& memberFunctions()
{
	static const CiSet s = words("RELATIVE CHILDREN ICHILDREN DESCENDANTS IDESCENDANTS LDESCENDANTS ILDESCENDANTS RDESCENDANTS IRDESCENDANTS ANCESTORS IANCESTORS ALLANCESTORS "
		"IALLANCESTORS LANCESTORS ILANCESTORS SIBLINGS ISIBLINGS LSIBLINGS RSIBLINGS ILSIBLINGS IRSIBLINGS PARENT LIST REMOVE INTERSECT MERGE RANGE XRANGE ISMBR ISDESC ISIDESC "
		"ISCHILD ISICHILD ISANCEST ISIANCEST ISPARENT ISIPARENT ISSIBLING ISISIBLING ISSAMEGEN ISSAMELEV PRIOR NEXT PRIORS NEXTS SHIFT SUMRANGE AVGRANGE MAXRANGE MINRANGE "
		"MAXSRANGE MINSRANGE CURRMBRRANGE GENMBRS LEVMBRS PARENTVAL ANCESTVAL SANCESTVAL SPARENTVAL NAME ATTRIBUTE ACCUM PTD");
	return s;
}

const CiSet& nonMemberStatements()
{
	static const CiSet s = words("DATAEXPORT DATAEXPORTCOND DATAIMPORTBIN SET VAR ARRAY THREADVAR");
	return s;
}

QList<Issue> finishIssues(const QString& script, QList<Issue> raw, const std::function<QString(const QString&)>& severityOf)
{
	QList<qsizetype> starts { 0 };
	for (qsizetype i = script.indexOf(QLatin1Char('\n')); i >= 0; i = script.indexOf(QLatin1Char('\n'), i + 1))
		starts.append(i + 1);
	const auto lineOf = [&](qsizetype pos) { return int(std::upper_bound(starts.cbegin(), starts.cend(), pos) - starts.cbegin()); }; // from 1
	std::stable_sort(raw.begin(), raw.end(), [](const Issue& a, const Issue& b) { return a.pos < b.pos; });
	static const QRegularExpression lineRef = rx("\\{line:(\\d+)\\}");
	QList<Issue> out;
	QSet<QString> seen;
	for (Issue i : raw)
	{
		if (i.severity.isNull())
			i.severity = severityOf(i.rule);
		const QString key = i.rule + QLatin1Char('@') + QString::number(i.pos);
		if ((i.severity != QLatin1String("error") && i.severity != QLatin1String("warning")) || seen.contains(key))
			continue;
		seen.insert(key);
		i.line = std::max(1, lineOf(i.pos));
		i.column = int(i.pos - starts[i.line - 1]) + 1;
		if (const auto m = lineRef.match(i.message); m.hasMatch())
			i.message.replace(m.capturedStart(), m.capturedLength(), QString::number(lineOf(m.captured(1).toLongLong())));
		out.append(i);
	}
	return out;
}

QString subVarProblem(const EpmMetadata& md, const QString& name, const QString& cube)
{
	const auto found = md.substitutionNamed(name);
	if (found.isEmpty())
		return QStringLiteral("is not a substitution variable of the application (as of the last pull, %1).").arg(QLocale().toString(md.variablesPulled, QLocale::ShortFormat));
	QStringList cubes;
	for (const SubstitutionVariable& v : found)
	{
		if (cube.isEmpty() || same(v.planType, QStringLiteral("ALL")) || same(v.planType, cube))
			return {};
		cubes.append(v.planType);
	}
	return QStringLiteral("exists only for %1, not for %2.").arg(cubes.join(QStringLiteral(", ")), cube);
}

namespace
{

struct Tok
{
	// Rtp {Name}, SubVar &Name, Planning [[...]], Missing #Mi; the text is without its marker
	enum Kind { Word, Function, String, Number, Rtp, SubVar, Planning, Missing, Op } kind;
	QString text;
	qsizetype pos;
	bool op(const char* o) const { return kind == Op && text == QLatin1String(o); }
	bool is(const char* w) const { return kind == Word && text.compare(QLatin1String(w), Qt::CaseInsensitive) == 0; }
	bool in(const CiSet& s) const { return kind == Word && s.contains(text); }
	QString show() const
	{
		return kind == String ? QLatin1Char('"') + text + QLatin1Char('"') : kind == Function ? QLatin1Char('@') + text
			: kind == Rtp ? QLatin1Char('{') + text + QLatin1Char('}') : kind == SubVar ? QLatin1Char('&') + text : text;
	}
};

class Checker
{
public:
	Checker(const QString& script, const CalcCatalog& catalog, const ValidationContext& ctx) : _s(script), _c(catalog), _ctx(ctx)
	{
		_keywords = words("SET TO AND OR NOT ON OFF HIGH LOW DEFAULT LEVEL0 INPUT ALL SKIPNONE SKIPMISSING SKIPZERO SKIPBOTH CELL BLOCK TOPDOWN BOTTOMUP GEN LEV TRUE FALSE VAR "
			"ARRAY THREADVAR Template");
		_commandWords.add(QStringLiteral("SET"));
		for (const QString& cmd : catalog.commands)
		{
			const QStringList w = cmd.split(QLatin1Char(' '));
			_commandWords.add(w.first());
			for (const QString& x : w)
				_keywords.add(x);
		}
		for (const QString& o : catalog.setOptions)
			_keywords.add(o);
		for (const CalcBlock& b : catalog.blocks)
			for (const QString& x : QStringList { b.open, b.close } + b.middle)
				_keywords.add(x);
	}

	QList<Issue> run(const VariableDictionary* dictionary, bool isTemplate)
	{
		lex();
		if (!isTemplate)
		{
			structure();
			otherBrackets();
		}
		functions();
		setOptions();
		prompts(dictionary);
		templates();
		memberBlocks();
		ifConditions();
		fixParallel();
		commands();
		smartCharacters();
		substitutionVariables();
		members();
		statementEnds(isTemplate);
		return _issues;
	}

private:
	const QString& _s;
	const CalcCatalog& _c;
	const ValidationContext& _ctx;
	QList<Tok> _t;
	QList<Issue> _issues;
	CiSet _keywords, _commandWords;

	void issue(const char* rule, qsizetype pos, const QString& m) { _issues.append({ QLatin1String(rule), pos, m, {} }); }
	bool op(qsizetype i, const char* o) const { return i >= 0 && i < _t.size() && _t[i].op(o); }
	bool statementStart(qsizetype i) const
	{
		if (i == 0)
			return true;
		const Tok& p = _t[i - 1];
		return p.op(";") || p.op("(") || p.op(")") || p.is("ENDFIX") || p.is("ENDFIXPARALLEL") || p.is("ENDEXCLUDE") || p.is("ENDLOOP") || p.is("ENDIF") || p.is("ELSE");
	}
	qsizetype match(qsizetype open, const char* o, const char* c) const
	{
		int depth = 0;
		for (qsizetype k = open; k < _t.size(); ++k)
			if (_t[k].op(o))
				++depth;
			else if (_t[k].op(c) && --depth == 0)
				return k;
		return -1;
	}
	qsizetype matchParen(qsizetype open) const { return match(open, "(", ")"); }

	static bool wordChar(QChar c) { return c.isLetterOrNumber() || c == QLatin1Char('_'); }
	static bool wordStart(QChar c) { return c.isLetter() || c == QLatin1Char('_'); }

	void lex()
	{
		const qsizetype end = _s.size();
		const auto word = [&](qsizetype from, Tok::Kind k, qsizetype pos) {
			qsizetype i = from;
			while (i < end && wordChar(_s[i]))
				++i;
			_t.append({ k, _s.mid(from, i - from), pos });
			return i;
		};
		for (qsizetype i = 0; i < end;)
		{
			const QChar c = _s[i], n = i + 1 < end ? _s[i + 1] : QChar();
			if (c.isSpace())
			{
				++i;
				continue;
			}
			if (c == QLatin1Char('/') && n == QLatin1Char('*'))
			{
				const qsizetype close = _s.indexOf(QLatin1String("*/"), i + 2);
				if (close < 0)
				{
					issue("syntax.unterminated-comment", i, QStringLiteral("This /* comment is never closed with */."));
					return;
				}
				i = close + 2;
				continue;
			}
			if (c == QLatin1Char('/') && n == QLatin1Char('/'))
			{
				while (i < end && _s[i] != QLatin1Char('\n'))
					++i;
				continue;
			}
			if (c == QLatin1Char('"'))
			{
				qsizetype k = i + 1;
				while (k < end && _s[k] != QLatin1Char('"') && _s[k] != QLatin1Char('\n'))
					++k;
				if (k >= end || _s[k] != QLatin1Char('"'))
				{
					issue("syntax.unterminated-string", i, QStringLiteral("This \"quoted name\" is not closed before the end of the line."));
					i = k;
					continue;
				}
				_t.append({ Tok::String, _s.mid(i + 1, k - i - 1), i });
				i = k + 1;
				continue;
			}
			if (c == QLatin1Char('{')) // {Name} is a runtime prompt, another brace only that
			{
				qsizetype k = i + 1;
				while (k < end && (wordChar(_s[k]) || _s[k] == QLatin1Char(' ') || _s[k] == QLatin1Char('\t')))
					++k;
				const QString inner = _s.mid(i + 1, k - i - 1).trimmed();
				if (k < end && _s[k] == QLatin1Char('}') && !inner.isEmpty() && !inner.contains(QLatin1Char(' ')) && !inner.contains(QLatin1Char('\t')))
				{
					_t.append({ Tok::Rtp, inner, i });
					i = k + 1;
					continue;
				}
			}
			if (c == QLatin1Char('[') && n == QLatin1Char('['))
			{
				const qsizetype close = _s.indexOf(QLatin1String("]]"), i + 2);
				if (close < 0)
				{
					issue("syntax.unterminated-expression", i, QStringLiteral("This [[Planning expression is never closed with ]]."));
					return;
				}
				_t.append({ Tok::Planning, _s.mid(i + 2, close - i - 2), i });
				i = close + 2;
				continue;
			}
			if (c == QLatin1Char('&') && wordStart(n))
				i = word(i + 1, Tok::SubVar, i);
			else if (c == QLatin1Char('@') && wordStart(n))
				i = word(i + 1, Tok::Function, i);
			else if (c == QLatin1Char('#') && n.isLetter())
				i = word(i + 1, Tok::Missing, i);
			else if (c.isDigit() || (c == QLatin1Char('.') && n.isDigit()))
			{
				const qsizetype from = i;
				const auto e = [](QChar x) { return x == QLatin1Char('e') || x == QLatin1Char('E'); };
				const auto sign = [](QChar x) { return x == QLatin1Char('-') || x == QLatin1Char('+'); };
				while (i < end && (_s[i].isDigit() || _s[i] == QLatin1Char('.') || (e(_s[i]) && i + 1 < end && (_s[i + 1].isDigit() || sign(_s[i + 1]))) || (sign(_s[i]) && e(_s[i - 1]))))
					++i;
				if (i < end && wordStart(_s[i]))
					i = word(from, Tok::Word, from); // a member like 2024_Plan
				else
					_t.append({ Tok::Number, _s.mid(from, i - from), from });
			}
			else if (wordStart(c))
				i = word(i, Tok::Word, i);
			else
			{
				QString o(c);
				for (const char* m : { "->", "==", "<>", "!=", "<=", ">=" })
					if (QStringView(_s).mid(i, 2) == QLatin1String(m))
						o = QLatin1String(m);
				_t.append({ Tok::Op, o, i });
				i += o.size();
			}
		}
	}

	// ---- blocks and brackets

	void structure()
	{
		CiMap<const CalcBlock*> opens, closes, middles;
		for (const CalcBlock& b : _c.blocks)
		{
			if (!blank(b.open))
				opens[b.open] = &b;
			if (!blank(b.close))
				closes[b.close] = &b;
			for (const QString& m : b.middle)
				middles[m] = &b;
		}
		struct Open { const CalcBlock* block; qsizetype pos, depth; };
		QList<Open> blocks;
		QList<qsizetype> parens;
		for (qsizetype i = 0; i < _t.size(); ++i)
		{
			const Tok& t = _t[i];
			if (t.op("("))
			{
				parens.append(t.pos);
				continue;
			}
			if (t.op(")"))
			{
				if (parens.isEmpty())
				{
					issue("syntax.unbalanced-brackets", t.pos, QStringLiteral("')' has no matching '('."));
					continue;
				}
				while (!blocks.isEmpty() && blocks.last().depth >= parens.size())
				{
					const Open o = blocks.takeLast();
					issue("block.unbalanced", o.pos, QStringLiteral("%1 is not closed with %2 before the ')' on this member block.").arg(o.block->open, o.block->close));
				}
				parens.removeLast();
				continue;
			}
			if (t.kind != Tok::Word || op(i - 1, "->")) // "Mbr"->FIX is a member
				continue;
			if (const auto o = opens.find(t.text))
			{
				if ((*o)->requiresMemberBlock && parens.isEmpty())
					issue("block.outside-member-block", t.pos, QStringLiteral("%1 must be inside a member block, e.g. \"Account\" ( %1 (…) … %2; ).").arg((*o)->open, (*o)->close));
				blocks.append({ *o, t.pos, parens.size() });
			}
			else if (const auto m = middles.find(t.text))
			{
				if (blocks.isEmpty() || !same(blocks.last().block->open, (*m)->open))
					issue("block.unbalanced", t.pos, QStringLiteral("%1 without an open %2%3").arg(t.text.toUpper(), (*m)->open, blocks.isEmpty() ? QStringLiteral(".")
						: QStringLiteral(" (the innermost open block is %1 on line {line:%2}).").arg(blocks.last().block->open).arg(blocks.last().pos)));
			}
			else if (const auto c = closes.find(t.text))
			{
				if (std::none_of(blocks.cbegin(), blocks.cend(), [&](const Open& b) { return same(b.block->open, (*c)->open); }))
				{
					issue("block.unbalanced", t.pos, QStringLiteral("%1 without a matching %2.").arg((*c)->close, (*c)->open));
					continue;
				}
				while (!same(blocks.last().block->open, (*c)->open))
				{
					const Open b = blocks.takeLast();
					issue("block.unbalanced", b.pos, QStringLiteral("%1 is never closed with %2 (found %3 first).").arg(b.block->open, b.block->close, (*c)->close));
				}
				blocks.removeLast();
			}
		}
		for (const Open& o : blocks)
			issue("block.unbalanced", o.pos, QStringLiteral("%1 is never closed with %2.").arg(o.block->open, o.block->close));
		for (const qsizetype p : parens)
			issue("syntax.unbalanced-brackets", p, QStringLiteral("'(' is never closed with ')'."));
	}

	void otherBrackets()
	{
		QList<const Tok*> stack;
		for (const Tok& t : _t)
		{
			if (t.op("{") || t.op("["))
				stack.append(&t);
			else if (t.op("}") || t.op("]"))
			{
				const char* open = t.op("}") ? "{" : "[";
				if (!stack.isEmpty() && stack.last()->op(open))
					stack.removeLast();
				else
					issue("syntax.unbalanced-brackets", t.pos, QStringLiteral("'%1' has no matching '%2'.").arg(t.text, QLatin1String(open)));
			}
		}
		for (const Tok* o : stack)
			issue("syntax.unbalanced-brackets", o->pos, QStringLiteral("'%1' is never closed with '%2'.").arg(o->text, o->op("{") ? QStringLiteral("}") : QStringLiteral("]")));
	}

	// ---- functions, SET, prompts

	void functions()
	{
		const auto at = [](const QString& s) { return s.startsWith(QLatin1Char('@')) ? s : QLatin1Char('@') + s; };
		CiMap<const CalcFunction*> known;
		CiSet constants;
		for (const CalcFunction& f : _c.functions)
			if (!blank(f.name))
				known[at(f.name)] = &f;
		for (const QString& c : _c.constants)
			constants.add(at(c));
		for (qsizetype i = 0; i < _t.size(); ++i)
		{
			if (_t[i].kind != Tok::Function)
				continue;
			const qsizetype pos = _t[i].pos;
			const QString name = QLatin1Char('@') + _t[i].text.toUpper();
			if (constants.contains(name))
				continue;
			const auto f = known.find(name);
			if (!f)
			{
				issue("function.unknown", pos, QStringLiteral("%1 is not a known function. If it exists, add it to calcscript_catalog.json (Edit rules…).").arg(name));
				continue;
			}
			const CalcFunction& fn = **f;
			if (!op(i + 1, "("))
			{
				issue("function.missing-parentheses", pos, QStringLiteral("%1 must be followed by its parameters in brackets: %2").arg(name, fn.syntax));
				continue;
			}
			const qsizetype close = matchParen(i + 1);
			if (close < 0)
				continue; // reported with the brackets
			int depth = 0, args = 1;
			for (qsizetype k = i + 1; k < close; ++k)
				if (op(k, "("))
					++depth;
				else if (op(k, ")"))
					--depth;
				else if (depth == 1 && op(k, ","))
					++args;
			if (args == 1 && close == i + 2)
				args = 0;
			if (args >= fn.minArgs && (fn.maxArgs < 0 || args <= fn.maxArgs))
				continue;
			const QString expected = fn.maxArgs < 0 ? QStringLiteral("at least %1").arg(fn.minArgs) : fn.minArgs == fn.maxArgs ? QString::number(fn.minArgs)
				: QStringLiteral("%1 to %2").arg(fn.minArgs).arg(fn.maxArgs);
			issue("function.argument-count", pos, QStringLiteral("%1 takes %2 parameter%3 but has %4. Syntax: %5").arg(name, expected,
				expected == QLatin1String("1") ? QString() : QStringLiteral("s")).arg(args).arg(fn.syntax));
		}
	}

	void setOptions()
	{
		const CiSet options(_c.setOptions);
		for (qsizetype i = 0; i + 1 < _t.size(); ++i)
			if (_t[i].is("SET") && (i == 0 || op(i - 1, ";") || op(i - 1, ")") || op(i - 1, "(")) && _t[i + 1].kind == Tok::Word && !options.contains(_t[i + 1].text))
				issue("command.unknown-set", _t[i + 1].pos,
					QStringLiteral("SET %1 is not a known SET command. If it is valid, add it to SetOptions in calcscript_catalog.json.").arg(_t[i + 1].text.toUpper()));
	}

	void prompts(const VariableDictionary* dict)
	{
		if (!dict || dict->variables.isEmpty())
			return;
		CiSet reported;
		for (const Tok& t : _t)
			if (t.kind == Tok::Rtp && !dict->find(t.text) && reported.add(t.text))
				issue("rtp.unknown-variable", t.pos, QStringLiteral("{%1} is not in this connection's variable dictionary — Deploy can't add it as a runtime prompt.").arg(t.text));
	}

	// ---- %Template(name:="...", application:="...", plantype:="...", dtps:=( "dtp":=[[...]], ... ))

	bool isTemplateCall(qsizetype i) const { return op(i, "%") && i + 2 < _t.size() && _t[i + 1].is("Template") && op(i + 2, "("); }

	void templates()
	{
		for (qsizetype i = 0; i + 2 < _t.size(); ++i)
		{
			const qsizetype close = isTemplateCall(i) ? matchParen(i + 2) : -1;
			if (close < 0)
				continue;
			CiMap<QString> args;
			QList<const Tok*> passed;
			int depth = 0;
			for (qsizetype k = i + 3; k < close; ++k)
			{
				const Tok& t = _t[k];
				const bool assigned = op(k + 1, ":") && op(k + 2, "=");
				if (t.op("("))
					++depth;
				else if (t.op(")"))
					--depth;
				else if (depth == 0 && t.kind == Tok::Word && assigned && k + 3 < close && _t[k + 3].kind == Tok::String)
					args[t.text] = _t[k + 3].text;
				else if (depth == 1 && t.kind == Tok::String && assigned && k + 2 < close)
					passed.append(&t);
			}
			QStringList missing;
			for (const char* a : { "name", "application", "plantype" })
				if (!args.contains(QLatin1String(a)))
					missing.append(QLatin1String(a) + QStringLiteral(":=\"…\""));
			if (!missing.isEmpty())
			{
				issue("template.missing-argument", _t[i].pos, QStringLiteral("%Template needs ") + missing.join(QStringLiteral(", ")) + QLatin1Char('.'));
				continue;
			}
			if (blank(_ctx.folder) || !isDir(join(_ctx.folder, paths::calcManagerDir, paths::calcFolder)))
				continue; // nothing pulled to compare with
			const QString name = args.value(QStringLiteral("name")), app = args.value(QStringLiteral("application")), plan = args.value(QStringLiteral("plantype"));
			const QString text = readText(join(join(join(paths::resources(_ctx.folder), paths::planningDir, app), plan), QStringLiteral("Templates"), paths::toFileName(name)));
			if (text.isNull())
			{
				issue("template.not-found", _t[i].pos,
					QStringLiteral("Template '%1' (%2 / %3) is not in the last pull. Check the name, or pull again if it was created since.").arg(name, app, plan));
				continue;
			}
			static const QRegularExpression declaration = rx("<template_prompt name=\"([^\"]+)\"");
			CiSet declared;
			for (auto it = declaration.globalMatch(text); it.hasNext();)
				declared.add(it.next().captured(1));
			for (const Tok* d : passed)
				if (!declared.contains(d->text))
					issue("template.unknown-dtp", d->pos, QStringLiteral("Template '%1' has no design-time prompt '%2'%3 The value passed here is ignored.").arg(name, d->text,
						declared.isEmpty() ? QStringLiteral(" (it declares none).") : QStringLiteral(". It declares: %1.").arg(sortedCi(declared.items()).join(QStringLiteral(", ")))));
		}
	}

	// ---- "Mbr"( ... ) holds only formulas, IF and LOOP

	bool isHead(const Tok& t) const { return t.kind == Tok::String || (t.kind == Tok::Word && !_keywords.contains(t.text)); }

	void memberBlocks()
	{
		static const CiSet no = words("FIX FIXPARALLEL EXCLUDE SET CALC AGG CLEARDATA CLEARBLOCK DATACOPY DATAEXPORT DATAEXPORTCOND DATAIMPORTBIN DATAMERGE CCONV CLEARCCTRACK");
		for (qsizetype i = 0; i + 1 < _t.size(); ++i)
		{
			if (!isHead(_t[i]) || !op(i + 1, "(") || !statementStart(i))
				continue;
			const qsizetype close = matchParen(i + 1);
			if (close < 0)
				continue;
			int depth = 0;
			for (qsizetype k = i + 2; k < close; ++k)
				if (op(k, "("))
					++depth;
				else if (op(k, ")"))
					--depth;
				else if (depth == 0 && _t[k].in(no) && statementStart(k))
					issue("block.command-in-member-block", _t[k].pos, QStringLiteral("%1 can't be used inside the member block %2( … ): a member block holds formulas, IF and LOOP only.")
						.arg(_t[k].text.toUpper(), _t[i].show()));
			i = close;
		}
	}

	void ifConditions()
	{
		for (qsizetype i = 0; i + 1 < _t.size(); ++i)
			if ((_t[i].is("IF") || _t[i].is("ELSEIF")) && op(i + 1, "("))
				for (qsizetype k = i + 2, close = matchParen(i + 1); k < close; ++k)
					if (op(k, "="))
						issue("if.assignment", _t[k].pos, QStringLiteral("'=' in an %1 condition assigns a value; use '==' to compare.").arg(_t[i].text.toUpper()));
	}

	void fixParallel()
	{
		int depth = 0;
		bool any = false;
		for (const Tok& t : _t)
			if (t.is("FIXPARALLEL"))
			{
				any = true;
				if (depth++ > 0)
					issue("fixparallel.nested", t.pos, QStringLiteral("FIXPARALLEL can't be nested inside another FIXPARALLEL."));
			}
			else if (t.is("ENDFIXPARALLEL") && depth > 0)
				--depth;
		for (qsizetype i = 0; i < _t.size() && !any; ++i)
			if (_t[i].is("THREADVAR") && statementStart(i))
				issue("threadvar.outside-fixparallel", _t[i].pos, QStringLiteral("THREADVAR declares variables for FIXPARALLEL threads, but this script has no FIXPARALLEL — use VAR."));
	}

	void commands()
	{
		for (qsizetype i = 0; i < _t.size(); ++i)
		{
			const Tok& t = _t[i];
			if (t.kind != Tok::Word || !statementStart(i))
				continue;
			if (t.is("DATACOPY"))
			{
				bool to = false;
				for (qsizetype k = i + 1; k < _t.size() && !op(k, ";") && !to; ++k)
					to = _t[k].is("TO");
				if (!to)
					issue("datacopy.missing-to", t.pos, QStringLiteral("DATACOPY needs a source and a target: DATACOPY \"From\" TO \"To\";"));
			}
			else if ((t.is("FIX") || t.is("FIXPARALLEL") || t.is("EXCLUDE")) && op(i + 1, "(") && op(i + 2, ")"))
				issue("fix.empty", t.pos, t.text.toUpper() + QStringLiteral(" () has no members."));
		}
	}

	// ---- every statement ends with ';', blocks don't need one

	void statementEnds(bool isTemplate)
	{
		static const CiSet blockOpens = words("FIX FIXPARALLEL EXCLUDE LOOP IF ELSEIF"), blockEnds = words("ENDFIX ENDFIXPARALLEL ENDEXCLUDE ENDLOOP ENDIF ELSE"), joiners = words("AND OR NOT TO");
		QList<qsizetype> closers;                // the ')' of each open member block
		qsizetype open = -1, prev = -1;          // the first and the latest token of the open statement
		const auto missing = [&](const QString& where) {
			issue("syntax.missing-semicolon", _t[prev].pos, QStringLiteral("This statement doesn't end with ';' (%1). Every formula and command needs one; FIX, IF, LOOP and their ENDs, "
				"and \"Member\"( … ) blocks don't.").arg(where));
			open = -1;
		};
		const auto canEnd = [&](const Tok& t) {
			return t.op(")") || t.op("}") || (t.kind != Tok::Op && t.kind != Tok::Function && !t.in(joiners) && !t.in(_commandWords));
		};
		const auto canStart = [&](const Tok& t) {
			return t.kind == Tok::String || t.kind == Tok::Rtp || t.kind == Tok::Function || t.op("%") || (t.kind == Tok::Word && !joiners.contains(t.text));
		};
		const auto newLine = [&](const Tok& a, const Tok& b) {
			const qsizetype n = _s.indexOf(QLatin1Char('\n'), a.pos);
			return n >= 0 && n < b.pos;
		};
		for (qsizetype i = 0; i < _t.size();)
		{
			const Tok& t = _t[i];
			if (!closers.isEmpty() && i == closers.last())
			{
				if (open >= 0)
					missing(QStringLiteral("the member block closes on the next ')'"));
				closers.removeLast();
				++i;
				continue;
			}
			if (t.op(";"))
			{
				open = -1;
				++i;
				continue;
			}
			if (open >= 0)
			{
				if ((t.in(blockOpens) || t.in(blockEnds)) && !op(prev, "->"))
				{
					missing(t.text.toUpper() + QStringLiteral(" follows it"));
					continue; // the next statement starts here
				}
				if (canEnd(_t[prev]) && canStart(t) && newLine(_t[prev], t))
				{
					missing(QStringLiteral("the next line starts another statement"));
					continue;
				}
				if (t.op("(") || t.op("{"))
				{
					const qsizetype close = t.op("(") ? matchParen(i) : match(i, "{", "}");
					if (close < 0)
						return; // unbalanced: reported elsewhere
					prev = close;
				}
				else
					prev = i;
				i = prev + 1;
				continue;
			}
			if (t.in(blockOpens))
			{
				if (op(++i, "("))
				{
					const qsizetype close = matchParen(i);
					if (close < 0)
						return;
					i = close + 1;
				}
				continue;
			}
			if (t.in(blockEnds))
			{
				++i;
				continue;
			}
			if (isTemplateCall(i)) // it brings its own statements
			{
				const qsizetype close = matchParen(i + 2);
				if (close < 0)
					return;
				i = close + 1;
				continue;
			}
			if ((isHead(t) || t.kind == Tok::Rtp) && op(i + 1, "("))
			{
				const qsizetype close = matchParen(i + 1);
				if (close < 0)
					return;
				closers.append(close);
				i += 2;
				continue;
			}
			open = prev = i++;
		}
		if (open >= 0 && !isTemplate)
			missing(QStringLiteral("the script ends"));
	}

	// ---- characters pasted from a word processor

	void smartCharacters()
	{
		static const QRegularExpression text = rx("/\\*.*?\\*/|//[^\\n]*|\"[^\"\\n]*\"", QRegularExpression::DotMatchesEverythingOption);
		QString code = _s;
		for (auto it = text.globalMatch(_s); it.hasNext();)
		{
			const auto m = it.next();
			code.replace(m.capturedStart(), m.capturedLength(), QString(m.capturedLength(), QLatin1Char(' ')));
		}
		for (qsizetype i = 0; i < code.size(); ++i)
		{
			QString what;
			switch (code[i].unicode())
			{
			case 0x201c: case 0x201d: what = code[i] + QStringLiteral(" (curly quote) — use \""); break;
			case 0x2018: case 0x2019: what = code[i] + QStringLiteral(" (curly quote) — use '"); break;
			case 0x2013: what = QStringLiteral("– (en dash) — use -"); break;
			case 0x2014: what = QStringLiteral("— (em dash) — use -"); break;
			case 0xa0: what = QStringLiteral("a non-breaking space — use a normal space"); break;
			default: continue;
			}
			issue("text.smart-characters", i, QStringLiteral("Found %1. Essbase doesn't accept it in calc script code.").arg(what));
		}
	}

	// ---- what the last pull knows

	void substitutionVariables()
	{
		if (!_ctx.metadata || !_ctx.metadata->hasVariables)
			return;
		CiSet reported;
		for (const Tok& t : _t)
			if (t.kind == Tok::SubVar && reported.add(t.text))
				if (const QString p = subVarProblem(*_ctx.metadata, t.text, _ctx.cube); !p.isNull())
					issue(p.startsWith(QLatin1String("exists")) ? "subvar.wrong-cube" : "subvar.unknown", t.pos, QLatin1Char('&') + t.text + QLatin1Char(' ') + p);
	}

	CiSet declaredVariables() const
	{
		CiSet names;
		for (qsizetype i = 0; i < _t.size(); ++i)
		{
			if (!_t[i].is("VAR") && !_t[i].is("ARRAY") && !_t[i].is("THREADVAR"))
				continue;
			for (qsizetype k = i + 1; k < _t.size() && !op(k, ";"); ++k)
			{
				if (_t[k].kind == Tok::Word && (op(k - 1, ",") || k == i + 1))
					names.add(_t[k].text);
				if (op(k, "=") || op(k, "[")) // to the next comma
					while (k + 1 < _t.size() && !op(k + 1, ",") && !op(k + 1, ";"))
						++k;
			}
		}
		return names;
	}

	void members()
	{
		if (!_ctx.metadata || !_ctx.metadata->hasDimensions())
			return;
		const EpmMetadata& md = *_ctx.metadata;
		const CiSet variables = declaredVariables();
		CiSet reported;
		QList<std::pair<QString, int>> inside;   // the open functions with their depth
		int depth = 0, braces = 0;
		bool skip = false;
		qsizetype templateUntil = -1;
		for (qsizetype i = 0; i < _t.size(); ++i)
		{
			const Tok& t = _t[i];
			if (t.op("{") || t.op("}"))
			{
				braces = std::max(0, braces + (t.op("{") ? 1 : -1));
				continue;
			}
			if (braces == 0 && t.kind == Tok::Word && statementStart(i))
				skip = nonMemberStatements().contains(t.text);
			if (t.op(";"))
			{
				if (braces == 0)
					skip = false;
				continue;
			}
			if (braces > 0 || i <= templateUntil)
				continue;
			if (op(i, "%") && i + 2 < _t.size() && _t[i + 1].is("Template"))
			{
				templateUntil = matchParen(i + 2);
				continue;
			}
			if (t.op("("))
			{
				++depth;
				if (i > 0 && _t[i - 1].kind == Tok::Function)
					inside.append({ _t[i - 1].text, depth });
				continue;
			}
			if (t.op(")"))
			{
				if (!inside.isEmpty() && inside.last().second == depth)
					inside.removeLast();
				--depth;
				continue;
			}
			if (skip || (!inside.isEmpty() && !memberFunctions().contains(inside.last().first)))
				continue;
			const char* rule = "member.unknown";
			if (t.kind == Tok::String)
			{
				static const QRegularExpression notPlain = rx("[\\[{$&]"); // "[dtp]_x", "{Prompt}", "${groovy}", "[Dim].[Mbr]"
				if (t.text.isEmpty() || notPlain.match(t.text).hasMatch())
					continue;
			}
			else if (t.kind == Tok::Word)
			{
				if (_keywords.contains(t.text) || variables.contains(t.text) || op(i - 1, "[") || op(i + 1, ":"))
					continue;
				rule = "member.unknown-unquoted";
			}
			else
				continue;
			const bool cubeKnown = md.hasCube(_ctx.cube);
			if (!md.dimensionsOfMember(t.text, cubeKnown ? _ctx.cube : QString()).isEmpty() || !reported.add(QLatin1String(rule) + QLatin1Char(':') + t.text))
				continue;
			if (const QStringList elsewhere = cubeKnown ? md.dimensionsOfMember(t.text) : QStringList(); !elsewhere.isEmpty())
			{
				QStringList cubes;
				for (const auto& [cube, dims] : md.byCube)
					if (!md.dimensionsOfMember(t.text, cube).isEmpty())
						cubes.append(cube);
				issue("member.not-in-cube", t.pos, QStringLiteral("%1 is a member of %2 but not valid in %3 (it is in %4).").arg(t.show(), elsewhere.join(QStringLiteral(" / ")), _ctx.cube,
					sortedCi(cubes).join(QStringLiteral(", "))));
				continue;
			}
			issue(rule, t.pos, QStringLiteral("%1 is not a member or alias of any dimension (dimensions downloaded %2).").arg(t.show(),
				QLocale().toString(md.dimensionsPulled, QLocale::ShortFormat)));
		}
	}
};

} // namespace

QList<Issue> validateCalcScript(const QString& script, const CalcCatalog& catalog, const VariableDictionary* dictionary, bool isTemplate, const ValidationContext& context)
{
	return finishIssues(script, Checker(script, catalog, context).run(dictionary, isTemplate), [&](const QString& r) { return catalog.severityOf(r); });
}

} // namespace calc
