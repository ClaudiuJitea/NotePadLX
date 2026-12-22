// The completion lists and parameter hints of Calc Script, Groovy and the .ini files. GPL v3, see CalcStudioEPM.cpp.

#include "Editor.h"
#include "Ipm.h"

#include <algorithm>

namespace calc::autoComplete
{

namespace
{

using editor::sci;

const QString separator = QStringLiteral("──────────────────"); // without spaces, Scintilla splits on them

enum class Kind { None, CalcFunctions, CalcSetOptions, CalcVariables, Members, FixTemplate, GroovyMembers, GroovyRtps };
enum class Lang { None, CalcScript, Groovy };

Kind kind = Kind::None;
QString groovyType, selected;                    // the type whose members the open list shows; the line that was picked
LRESULT previousIgnoreCase = 0, previousOrder = 0;

QString dimensionOfLine;                         // of a "Dimension = " line in an .ini
QHash<QString, QString> memberPicks;             // a line of the list -> the member
Sci_Position memberStart = -1;
QString memberOpen, memberClose = QStringLiteral("\"");

QList<std::pair<QString, bool>> fixDimensions;
QString fixIndent;

bool hintActive = false;
QString hintText;
Sci_Position hintPos = 0;

// ---- context

bool isRuleIni(const QString& path) { return same(nameOf(path), graphical::ruleIni) && !graphical::ruleFolderOf(path).isNull(); }

Lang currentLang(QString& path)
{
	path = QString::fromStdString(nplx::host().currentPath());
	const QString ext = extOf(path).toLower();
	if (ext == QLatin1String(".csc") || isRuleIni(path)) // the values of a Rule.ini are Calc Script
		return Lang::CalcScript;
	if (ext == QLatin1String(".groovy") || (ext == QLatin1String(".js") && path.contains(QLatin1String(".Scripts/"), Qt::CaseInsensitive) && connectionOf(path)))
		return Lang::Groovy;
	return Lang::None;
}

QString lastLine(const QString& s) { return s.mid(s.lastIndexOf(QLatin1Char('\n')) + 1); }

bool inCommentOrString(const QString& text, Lang lang)
{
	const qsizetype open = text.lastIndexOf(QLatin1String("/*"));
	if (open >= 0 && text.indexOf(QLatin1String("*/"), open) < 0)
		return true;
	const QString line = lastLine(text);
	if (lang == Lang::Groovy)
	{
		const qsizetype comment = line.indexOf(QLatin1String("//"));
		if (comment >= 0 && line.left(comment).count(QLatin1Char('"')) % 2 == 0)
			return true;
		if (line.count(QLatin1Char('\'')) % 2 == 1)
			return true;
	}
	return line.count(QLatin1Char('"')) % 2 == 1;
}

QString cubeOf(const QString& path)
{
	try { return package::parseScriptPath(path).cube; }
	catch (const std::exception&) { return {}; }
}

QString sectionBefore(const QString& before, const QString& line)
{
	static const QRegularExpression header(QStringLiteral("^[ \\t]*\\[([^\\]\\r\\n]*)\\]"), QRegularExpression::MultilineOption);
	QString section;
	auto it = header.globalMatch(before.left(before.size() - line.size()));
	while (it.hasNext())
		section = it.next().captured(1).trimmed();
	return section;
}

// ---- the list

void close(NppHandle view)
{
	if (kind == Kind::None)
		return;
	if (kind == Kind::Members || kind == Kind::FixTemplate)
		sci(view, SCI_AUTOCSETSEPARATOR, ' '); // NotePadLX's own lists use spaces
	kind = Kind::None;
	sci(view, SCI_AUTOCSETIGNORECASE, previousIgnoreCase);
	sci(view, SCI_AUTOCSETORDER, previousOrder);
}

void show(NppHandle view, Kind k, int entered, const QStringList& items, char sep = ' ')
{
	QStringList usable;
	for (const QString& i : items)
		if (!i.isEmpty() && !i.contains(QLatin1Char(sep)))
			usable << i;
	if (usable.isEmpty())
		return;
	close(view); // a list that was still open: its settings back first
	previousIgnoreCase = sci(view, SCI_AUTOCGETIGNORECASE);
	previousOrder = sci(view, SCI_AUTOCGETORDER);
	sci(view, SCI_AUTOCCANCEL);
	sci(view, SCI_AUTOCSETSEPARATOR, sep);
	sci(view, SCI_AUTOCSETIGNORECASE, 1);
	sci(view, SCI_AUTOCSETCASEINSENSITIVEBEHAVIOUR, SC_CASEINSENSITIVEBEHAVIOUR_IGNORECASE);
	sci(view, SCI_AUTOCSETORDER, SC_ORDER_CUSTOM); // our groups stay
	sci(view, SCI_AUTOCSETAUTOHIDE, 1);
	sci(view, SCI_AUTOCSETMAXHEIGHT, 12);
	sci(view, SCI_CALLTIPCANCEL);
	kind = k;
	selected.clear();
	const QByteArray list = usable.join(QLatin1Char(sep)).toUtf8();
	sci(view, SCI_AUTOCSHOW, entered, reinterpret_cast<LPARAM>(list.constData()));
}

void showTip(NppHandle view, Sci_Position pos, const QString& text, qsizetype from = -1, qsizetype to = -1)
{
	const int bg = int(sci(view, SCI_STYLEGETBACK, STYLE_DEFAULT)); // 0xBBGGRR
	const int r = bg & 0xFF, g = (bg >> 8) & 0xFF, b = (bg >> 16) & 0xFF;
	const bool dark = (r * 299 + g * 587 + b * 114) / 1000 < 128;
	const auto lift = [](int v) { return qMin(255, v + 0x22); };
	sci(view, SCI_CALLTIPSETBACK, dark ? lift(r) | (lift(g) << 8) | (lift(b) << 16) : 0xE1FFFF);
	sci(view, SCI_CALLTIPSETFORE, dark ? 0xDCDCDC : 0x202020);
	sci(view, SCI_CALLTIPSETFOREHLT, dark ? 0xFFB66C : 0xC05000);
	const QByteArray t = text.toUtf8();
	sci(view, SCI_CALLTIPSHOW, pos, reinterpret_cast<LPARAM>(t.constData()));
	if (from >= 0 && to > from)
		sci(view, SCI_CALLTIPSETHLT, from, to);
}

void showVariables(NppHandle view, const QString& path, const QStringList& usedNames, Kind k)
{
	QStringList used, others;
	for (const QString& n : sortedCi(distinctCi(usedNames)))
		if (!n.isEmpty())
			used << n;
	if (const auto c = connectionOf(path))
		if (const auto dictionary = VariableDictionary::loadOrRebuild(c->folder))
		{
			for (const VariableEntry& v : dictionary->variables)
				if (!v.name.isEmpty() && !v.name.contains(QLatin1Char(' ')) && !containsCi(used, v.name))
					others << v.name;
			others = sortedCi(distinctCi(others));
		}
	if (!used.isEmpty() && !others.isEmpty())
		used << separator;
	show(view, k, 0, used + others);
}

// ---- members of the downloaded dimensions

struct MemberIndex
{
	std::shared_ptr<const EpmMetadata> metadata;
	QString cube, dimension;
	QStringList names;                           // sorted
	QHash<QString, QString> aliasOf;             // lowercase member -> alias
	QList<Kv> aliases;                           // alias, member; sorted
};

const MemberIndex& indexFor(const std::shared_ptr<const EpmMetadata>& md, const QString& cube, const QString& dimension)
{
	static MemberIndex ix;
	if (ix.metadata == md && same(ix.cube, cube) && same(ix.dimension, dimension))
		return ix;
	QList<Dimension> dims;
	for (const auto& [name, d] : cube.isEmpty() ? md->byName : md->byCube.value(cube))
		dims << d;
	const auto wanted = [&](const Dimension& d) { return same(d->name, dimension); };
	if (!dimension.isEmpty() && std::any_of(dims.cbegin(), dims.cend(), wanted))
		dims.removeIf([&](const Dimension& d) { return !wanted(d); });
	const auto usable = [](const QString& s) { return !s.isEmpty() && !s.contains(QLatin1Char('\n')); };
	ix = {};
	ix.metadata = md;
	ix.cube = cube;
	ix.dimension = dimension;
	QStringList names;
	for (const Dimension& d : dims)
	{
		names << d->name;
		names += d->members;
		for (const MemberNode& n : d->nodes)
			if (usable(n.name) && usable(n.alias) && !same(n.alias, n.name) && !ix.aliasOf.contains(n.name.toLower()))
			{
				ix.aliasOf.insert(n.name.toLower(), n.alias);
				ix.aliases.append({ n.alias, n.name });
			}
	}
	names.removeIf([&](const QString& n) { return !usable(n); });
	ix.names = distinctCi(names);
	const auto less = [](const QString& a, const QString& b) { return a.compare(b, Qt::CaseInsensitive) < 0; };
	std::sort(ix.names.begin(), ix.names.end(), less);
	std::stable_sort(ix.aliases.begin(), ix.aliases.end(), [&](const Kv& a, const Kv& b) { return less(a.first, b.first); });
	return ix;
}

bool showMembers(NppHandle view, const QString& path, const QString& prefix, bool inRuleCube)
{
	constexpr int maxItems = 400;
	const auto c = connectionOf(path);
	if (!c)
		return false;
	const auto md = EpmMetadata::load(c->folder);
	if (!md->hasDimensions())
		return false;
	const QString cube = inRuleCube ? cubeOf(path) : QString();
	const MemberIndex& ix = indexFor(md, !cube.isEmpty() && md->hasCube(cube) ? cube : QString(), dimensionOfLine);

	// by name first, then (after a separator) those found by their alias
	QStringList byName, byAlias;
	CiSet seen;
	const auto less = [](const QString& a, const QString& b) { return a.compare(b, Qt::CaseInsensitive) < 0; };
	for (auto i = std::lower_bound(ix.names.cbegin(), ix.names.cend(), prefix, less); i != ix.names.cend() && byName.size() < maxItems && i->startsWith(prefix, Qt::CaseInsensitive); ++i)
		if (seen.add(*i))
			byName << *i;
	for (auto i = std::lower_bound(ix.aliases.cbegin(), ix.aliases.cend(), prefix, [&](const Kv& a, const QString& p) { return less(a.first, p); });
		i != ix.aliases.cend() && byName.size() + byAlias.size() < maxItems && i->first.startsWith(prefix, Qt::CaseInsensitive); ++i)
		if (seen.add(i->second))
			byAlias << i->second;
	if (byName.isEmpty() && byAlias.isEmpty())
		return true;
	memberPicks.clear();
	const auto line = [&ix](const QString& member) {
		const QString alias = ix.aliasOf.value(member.toLower());
		const QString text = alias.isEmpty() ? member : member + QStringLiteral(" - ") + alias;
		if (!memberPicks.contains(text))
			memberPicks.insert(text, member);
		return text;
	};
	QStringList items;
	for (const QString& m : byName)
		items << line(m);
	if (!byName.isEmpty() && !byAlias.isEmpty())
		items << separator;
	for (const QString& m : byAlias)
		items << line(m);
	// nothing counts as entered: a line found by its alias doesn't start with what was typed; the pick replaces it
	const Sci_Position pos = sci(view, SCI_GETCURRENTPOS);
	show(view, Kind::Members, 0, items, '\n');
	memberStart = pos - prefix.toUtf8().size();
	return true;
}

qsizetype openCalcQuote(const QString& line) { return line.count(QLatin1Char('"')) % 2 == 1 ? line.lastIndexOf(QLatin1Char('"')) : -1; }

qsizetype openGroovyQuote(const QString& line)
{
	QString l = line;
	l.replace(QLatin1String("\"\"\""), QLatin1String("   ")).replace(QLatin1String("'''"), QLatin1String("   "));
	const qsizetype q = qMax(l.lastIndexOf(QLatin1Char('"')), l.lastIndexOf(QLatin1Char('\'')));
	if (q < 0)
		return -1;
	const qsizetype comment = l.indexOf(QLatin1String("//"));
	if (comment >= 0 && comment < q && (l.left(comment).count(QLatin1Char('"')) + l.left(comment).count(QLatin1Char('\''))) % 2 == 0)
		return -1;
	if (q > 0 && l[q - 1] == QLatin1Char('\\'))
		return q;
	int count = 0;
	for (qsizetype i = 0; i <= q; ++i)
		if (l[i] == l[q] && (i == 0 || l[i - 1] != QLatin1Char('\\')))
			++count;
	return count % 2 == 1 ? q : -1;
}

qsizetype innermostParen(const QString& text, Lang lang, int& argument)
{
	argument = 0;
	int depth = 0;
	const qsizetype stop = qMax<qsizetype>(0, text.size() - 8000);
	for (qsizetype i = text.size() - 1; i >= stop; --i)
	{
		const char16_t c = text[i].unicode();
		if (c == '/' && i > 0 && text[i - 1] == QLatin1Char('*')) // the end of a comment
		{
			const qsizetype open = i < 2 ? -1 : text.lastIndexOf(QLatin1String("/*"), i - 2);
			if (open < 0)
				return -1;
			i = open;
			continue;
		}
		if (c == '"' || (c == '\'' && lang == Lang::Groovy))
		{
			const qsizetype open = i == 0 ? -1 : text.lastIndexOf(QChar(c), i - 1);
			if (open < 0)
				return -1;
			i = open;
			continue;
		}
		if (c == ')' || c == ']')
			++depth;
		else if (c == '(')
		{
			if (depth == 0)
				return i;
			--depth;
		}
		else if (c == '[')
		{
			if (depth == 0)
				return -1;
			--depth;
		}
		else if (c == ',' && depth == 0)
			++argument;
		else if (depth == 0 && (c == ';' || (lang == Lang::Groovy && (c == '{' || c == '}'))))
			return -1;
	}
	return -1;
}

bool hasAny(const QString& s, const char* chars)
{
	return std::any_of(s.begin(), s.end(), [chars](QChar c) { return c.unicode() < 128 && c.unicode() && std::strchr(chars, char(c.unicode())); });
}

// a "Member" or "Alias" being typed; true when the character needs nothing else
bool memberCompletion(NppHandle view, const QString& path, const QString& before, Lang lang)
{
	memberOpen.clear();
	const qsizetype open = before.lastIndexOf(QLatin1String("/*"));
	if (open >= 0 && before.indexOf(QLatin1String("*/"), open) < 0)
		return false;
	const QString line = lastLine(before);
	const qsizetype quote = lang == Lang::Groovy ? openGroovyQuote(line) : openCalcQuote(line);
	if (quote < 0)
		return false;
	const QString prefix = line.mid(quote + 1);
	if (prefix.isEmpty() || prefix.size() > 80 || hasAny(prefix, "{[&$"))
		return true;
	memberClose = (quote > 0 && line[quote - 1] == QLatin1Char('\\') ? QStringLiteral("\\") : QString()) + line[quote];
	if (lang == Lang::Groovy)
		return showMembers(view, path, prefix, false);

	// where a member belongs, as the validation of member names
	const QString beforeQuote = before.left(before.size() - prefix.size() - 1);
	const qsizetype statement = qMax(beforeQuote.lastIndexOf(QLatin1Char(';')), beforeQuote.lastIndexOf(QLatin1String("*/")) + 1);
	static const QRegularExpression firstWord(QStringLiteral("^\\s*([A-Za-z_]\\w*)")), function(QStringLiteral("@(\\w+)$"));
	const auto first = firstWord.match(beforeQuote.mid(statement + 1));
	if (first.hasMatch() && nonMemberStatements().contains(first.captured(1)))
		return true;
	int argument = 0;
	const qsizetype paren = innermostParen(beforeQuote, Lang::CalcScript, argument);
	if (paren >= 0)
	{
		const QString head = trimEnd(beforeQuote.left(paren));
		if (head.endsWith(QLatin1String("%Template"), Qt::CaseInsensitive))
			return true;
		const auto fn = function.match(head);
		if (fn.hasMatch() && !memberFunctions().contains(fn.captured(1)))
			return true;
	}
	return showMembers(view, path, prefix, true);
}

// the value after "Name =" in a 00 - Rule.ini, when it takes members; dimension: the only one, for a line of a range
bool ruleIniValue(const QString& before, QString& value, QString& dimension)
{
	const QString line = lastLine(before), t = line.trimmed();
	const qsizetype equals = line.indexOf(QLatin1Char('='));
	if (t.startsWith(QLatin1Char(';')) || t.startsWith(QLatin1Char('[')) || equals < 0)
		return false;
	const QString key = line.left(equals).trimmed();
	value = line.mid(equals + 1);
	const QString section = sectionBefore(before, line);
	if (same(section, QStringLiteral("Global range")) || section.endsWith(QLatin1String(" FIX"), Qt::CaseInsensitive))
	{
		dimension = key;
		return !key.isEmpty();
	}
	return same(key, QStringLiteral("Member")) || same(key, QStringLiteral("Test"));
}

bool bareMemberCompletion(NppHandle view, const QString& path, const QString& value)
{
	QString v = value;
	while (!v.isEmpty() && v[0].isSpace())
		v.remove(0, 1);
	if (v.isEmpty() || v.size() > 80 || hasAny(v, "\"@(),{}&[]:#->"))
		return false;
	memberOpen = memberClose = QStringLiteral("\"");
	return showMembers(view, path, v, true);
}

void ipmCompletion(NppHandle view, const QString& path)
{
	if (!PluginSettings::current().autoCompleteCalcScript)
		return;
	if (kind == Kind::Members && sci(view, SCI_AUTOCACTIVE))
		sci(view, SCI_AUTOCCANCEL); // made again for the longer prefix
	const Sci_Position pos = sci(view, SCI_GETCURRENTPOS);
	const QString before = editor::range(view, qMax<Sci_Position>(0, pos - 40000), pos);
	const QString line = lastLine(before), t = line.trimmed();
	const qsizetype equals = line.indexOf(QLatin1Char('='));
	if (t.startsWith(QLatin1Char(';')) || t.startsWith(QLatin1Char('[')) || equals < 0)
		return;
	const QString key = line.left(equals).trimmed(), value = line.mid(equals + 1);
	int depth = 0;
	qsizetype comma = -1;
	bool quoted = false;
	for (qsizetype i = 0; i < value.size(); ++i)
	{
		const char16_t c = value[i].unicode();
		if (c == '"')
			quoted = !quoted;
		else if (quoted)
			continue;
		else if (c == '(' || c == '[')
			++depth;
		else if (c == ')' || c == ']')
			depth = qMax(0, depth - 1);
		else if (depth == 0 && c == ',')
			comma = i;
	}
	QString prefix = value.mid(comma + 1);
	while (!prefix.isEmpty() && prefix[0].isSpace())
		prefix.remove(0, 1);
	if (quoted || depth > 0 || prefix.isEmpty() || prefix.size() > 80 || hasAny(prefix, "\"(){}[]&@"))
		return;
	memberOpen = memberClose = QStringLiteral("");
	dimensionOfLine.clear();
	if (same(key, QStringLiteral("Calendar")))
	{
		const auto c = connectionOf(path);
		if (!c)
			return;
		QStringList names;
		memberPicks.clear();
		for (const ipm::Calendar& cal : ipm::Context::of(*c).calendars)
			if (cal.name.startsWith(prefix, Qt::CaseInsensitive))
			{
				names << cal.name;
				memberPicks.insert(cal.name, cal.name);
			}
		if (names.isEmpty())
			return;
		show(view, Kind::Members, 0, names, '\n');
		memberStart = pos - prefix.toUtf8().size();
		return;
	}
	if (ipm::isMemberLine(sectionBefore(before, line), key, dimensionOfLine))
		showMembers(view, path, prefix, false);
}

// ---- FIX( : the dimensions of the cube, as comments

bool offerFixTemplate(NppHandle view, const QString& path, const QString& before, Sci_Position pos)
{
	static const QRegularExpression re(QStringLiteral("^([ \\t]*)(?:.*?[\\s;)])?(FIX|EXCLUDE)\\s*\\($"), QRegularExpression::CaseInsensitiveOption);
	const auto m = re.match(lastLine(before));
	if (!m.hasMatch() || inCommentOrString(before.chopped(1), Lang::CalcScript))
		return false;
	const QString after = editor::range(view, pos, sci(view, SCI_GETLINEENDPOSITION, sci(view, SCI_LINEFROMPOSITION, pos))).trimmed();
	const auto c = after.isEmpty() || after == QLatin1String(")") ? connectionOf(path) : std::nullopt;
	const QString cube = cubeOf(path);
	if (!c || cube.isEmpty())
		return false;
	const auto dims = density::fixDimensions(c->folder, *EpmMetadata::load(c->folder), cube);
	if (dims.isEmpty())
		return false;
	fixDimensions = dims;
	fixIndent = m.captured(1);
	const auto dense = std::count_if(dims.begin(), dims.end(), [](const auto& d) { return d.second; });
	show(view, Kind::FixTemplate, 0, { QStringLiteral("Dimensions of %1 (%2 sparse, %3 dense)").arg(cube).arg(dims.size() - dense).arg(dense) }, '\n');
	return true;
}

QString fixTemplate(bool closeBracket, qsizetype& caret)
{
	const auto comment = [](const std::pair<QString, bool>& d) { return QStringLiteral("/*") + d.first + (d.second ? QStringLiteral(" - Dense") : QString()) + QStringLiteral("*/"); };
	qsizetype width = 0;
	bool anySparse = false;
	for (const auto& d : fixDimensions)
	{
		width = qMax(width, comment(d).size() + 1);
		anySparse = anySparse || !d.second;
	}
	QString s;
	caret = -1;
	bool firstDense = true;
	for (const auto& d : fixDimensions)
	{
		if (d.second && firstDense && anySparse)
			s += QLatin1Char('\n'); // an empty line before the dense ones
		if (d.second)
			firstDense = false;
		s += QLatin1Char('\n') + fixIndent + QLatin1Char('\t') + comment(d).leftJustified(width);
		if (caret < 0)
			caret = s.size();
	}
	s += QLatin1Char('\n') + fixIndent;
	if (closeBracket)
		s += QLatin1Char(')');
	return s;
}

// ---- Groovy

void groovyDot(NppHandle view, const QString& path, const QString& before)
{
	const auto chain = groovyTypes::parseChain(before);
	if (chain.isEmpty())
		return; // after a number or a string
	if (chain.size() == 1 && chain[0].name == QLatin1String("rtps") && !chain[0].call)
	{
		static const QRegularExpression header(QStringLiteral("/\\*\\s*RTPS:([^*]*)\\*/")), name(QStringLiteral("\\{(\\w+)\\}")), use(QStringLiteral("\\brtps\\.(\\w+)"));
		const QString text = editor::text(view);
		QStringList used;
		for (const auto& h : header.globalMatch(text))
			for (const auto& n : name.globalMatch(h.captured(1)))
				used << n.captured(1);
		for (const auto& u : use.globalMatch(text))
			used << u.captured(1);
		return showVariables(view, path, used, Kind::GroovyRtps);
	}
	const GroovyApi& api = GroovyApi::instance();
	const GroovyApi::Type* type = api.find(groovyTypes::resolve(chain, before));
	QStringList first;
	if (type)
	{
		const bool isStatic = chain.size() == 1 && !chain[0].call && api.find(chain[0].name) == type && !groovyTypes::isLocalName(chain[0].name, before);
		if (isStatic)
			first = type->constants;
		for (const GroovyApi::Method* m : api.allMethods(type))
			if (m->isStatic == isStatic)
			{
				if (const QString p = isStatic ? QString() : GroovyApi::propertyOf(*m); !p.isNull())
					first << p;
				first << m->name;
			}
		first.removeDuplicates();
		first = sortedCi(first);
	}
	QStringList rest;
	const QSet<QString> shown(first.begin(), first.end());
	for (const QString& n : sortedCi(api.allMethodNames()))
		if (!shown.contains(n))
			rest << n;
	groovyType = type ? type->name : QString();
	if (!first.isEmpty())
		first << separator;
	show(view, Kind::GroovyMembers, 0, first + rest);
}

// ---- parameter hints

QList<std::pair<qsizetype, qsizetype>> parameterRanges(const QString& signature)
{
	QList<std::pair<qsizetype, qsizetype>> result;
	const qsizetype open = signature.indexOf(QLatin1Char('(')), last = signature.lastIndexOf(QLatin1Char(')'));
	if (open < 0 || last <= open + 1)
		return result;
	int depth = 0;
	qsizetype start = open + 1;
	for (qsizetype i = open + 1; i <= last; ++i)
	{
		const char16_t c = i < last ? signature[i].unicode() : u',';
		if (c == '(' || c == '<')
			++depth;
		else if (c == ')' || c == '>')
			--depth;
		else if (c == ',' && depth == 0)
		{
			qsizetype a = start, b = i;
			while (a < b && (signature[a] == QLatin1Char(' ') || signature[a] == QLatin1Char('[')))
				++a;
			while (b > a && (signature[b - 1] == QLatin1Char(' ') || signature[b - 1] == QLatin1Char(']')))
				--b;
			if (b > a)
				result.append({ a, b });
			start = i + 1;
		}
	}
	return result;
}

QString calcSyntax(const QString& function)
{
	for (const CalcFunction& f : CalcCatalog::load().functions)
		if (same(f.name, function))
			return f.syntax;
	return {};
}

void parameterHint(NppHandle view, Lang lang, const QString& before, Sci_Position caret)
{
	int argument = 0;
	const qsizetype open = innermostParen(before, lang, argument);
	QStringList lines;
	QString head;
	qsizetype nameLength = 0;
	if (open >= 0)
	{
		head = trimEnd(before.left(open));
		if (lang == Lang::CalcScript)
		{
			static const QRegularExpression function(QStringLiteral("@\\w+$"));
			if (const auto m = function.match(head); m.hasMatch())
			{
				nameLength = m.capturedLength();
				if (const QString s = calcSyntax(m.captured()); !blank(s))
					lines << s;
			}
		}
		else if (auto chain = groovyTypes::parseChain(head); !chain.isEmpty())
		{
			const GroovyApi& api = GroovyApi::instance();
			const QString method = chain.takeLast().name;
			nameLength = method.size();
			if (const GroovyApi::Type* receiver = chain.isEmpty() ? nullptr : api.find(groovyTypes::resolve(chain, head)))
				for (const GroovyApi::Method* m : api.allMethods(receiver))
					if (m->name == method)
						lines << m->show();
			if (lines.isEmpty())
				for (const GroovyApi::Type& t : api.types)
					for (const GroovyApi::Method& m : t.methods)
						if (m.name == method)
							lines << m.show();
			lines.removeDuplicates();
			lines = lines.mid(0, 8);
		}
	}
	if (lines.isEmpty())
	{
		if (hintActive)
			sci(view, SCI_CALLTIPCANCEL);
		hintActive = false;
		return;
	}
	// the parameter in the first signature that has that many
	qsizetype pick = 0, lineStart = 0;
	for (qsizetype i = 0; i < lines.size(); ++i)
		if (parameterRanges(lines[i]).size() > argument)
		{
			pick = i;
			break;
		}
	for (qsizetype i = 0; i < pick; ++i)
		lineStart += lines[i].size() + 1;
	const QString text = lines.join(QLatin1Char('\n'));
	const auto ranges = parameterRanges(lines[pick]);
	qsizetype from = -1, to = -1;
	if (!ranges.isEmpty())
	{
		const auto& r = ranges[qMin<qsizetype>(argument, ranges.size() - 1)];
		from = text.left(lineStart + r.first).toUtf8().size();
		to = text.left(lineStart + r.second).toUtf8().size();
	}
	const Sci_Position at = caret - before.mid(qMax<qsizetype>(0, head.size() - nameLength)).toUtf8().size();
	if (hintActive && hintText == text && hintPos == at && sci(view, SCI_CALLTIPACTIVE))
		sci(view, SCI_CALLTIPSETHLT, from, to); // only another parameter
	else
		showTip(view, at, text, from, to);
	hintActive = true;
	hintText = text;
	hintPos = at;
}

// ---- notifications

void onChar(NppHandle view, int ch)
{
	const bool trigger = ch == '@' || ch == ' ' || ch == '{' || ch == '.' || ch == '(' || ch == ',' || ch == ')';
	const bool memberChar = ch >= 0x20 && ch != '"';
	if (!trigger && !memberChar)
		return;
	QString path;
	const Lang lang = currentLang(path);
	if (lang == Lang::None)
	{
		if (memberChar && ipm::kindOf(path) == ipm::Kind::AutoPredict)
			ipmCompletion(view, path);
		return;
	}
	if (!(lang == Lang::CalcScript ? PluginSettings::current().autoCompleteCalcScript : PluginSettings::current().autoCompleteGroovy))
		return;
	// an open list of members is made again for the longer prefix: it has aliases too, which Scintilla can't narrow by
	if (memberChar && kind == Kind::Members && sci(view, SCI_AUTOCACTIVE))
		sci(view, SCI_AUTOCCANCEL);

	const Sci_Position pos = sci(view, SCI_GETCURRENTPOS);
	QString before = editor::range(view, qMax<Sci_Position>(0, pos - 40000), pos);
	if (before.isEmpty())
		return;
	dimensionOfLine.clear();
	const bool ini = isRuleIni(path);
	if (ini)
	{
		QString value;
		if (!ruleIniValue(before, value, dimensionOfLine) || value.isEmpty())
			return;
		before = value;
		if (memberChar && bareMemberCompletion(view, path, value))
			return;
	}
	if (memberChar && memberCompletion(view, path, before, lang))
		return;
	if (!trigger || inCommentOrString(before.chopped(1), lang))
		return;
	if (ch == '(' && lang == Lang::CalcScript && !ini && offerFixTemplate(view, path, before, pos))
		return;
	if (ch == '(' || ch == ',' || ch == ')')
		return parameterHint(view, lang, before, pos);
	if (lang == Lang::Groovy)
	{
		if (ch == '.')
			groovyDot(view, path, before.chopped(1));
		return;
	}
	static const QRegularExpression set(QStringLiteral("(^|[;\\s])SET $"), QRegularExpression::CaseInsensitiveOption), variable(QStringLiteral("\\{\\s*(\\w+)\\s*\\}"));
	QStringList items;
	if (ch == '@')
	{
		for (const CalcFunction& f : CalcCatalog::load().functions)
			items << f.name.toUpper();
		items.removeDuplicates();
		items.sort();
		show(view, Kind::CalcFunctions, 1, items);
	}
	else if (ch == ' ' && set.match(before).hasMatch())
	{
		for (const QString& o : CalcCatalog::load().setOptions)
			items << o.toUpper();
		items.removeDuplicates();
		items.sort();
		show(view, Kind::CalcSetOptions, 0, items);
	}
	else if (ch == '{')
	{
		for (const auto& m : variable.globalMatch(editor::text(view)))
			items << m.captured(1);
		showVariables(view, path, items, Kind::CalcVariables);
	}
}

void onCompleted(NppHandle view, Sci_Position wordStart)
{
	const Kind k = kind;
	const QString picked = selected, type = groovyType;
	close(view);
	if (picked.isEmpty())
		return;
	const Sci_Position pos = sci(view, SCI_GETCURRENTPOS);
	switch (k)
	{
		case Kind::CalcFunctions:
			if (const QString s = calcSyntax(picked); !blank(s))
				showTip(view, wordStart, s);
			break;
		case Kind::Members:
		{
			// what was typed and the "Member - Alias" that Scintilla put there become the member; then the closing quote: the one that is there, or a new one
			const auto it = memberPicks.constFind(picked);
			if (it == memberPicks.cend() || memberStart < 0 || memberStart > pos)
				break;
			const QString member = memberOpen + *it;
			editor::replace(view, memberStart, pos, member);
			const Sci_Position end = memberStart + member.toUtf8().size(), closing = memberClose.toUtf8().size();
			if (editor::range(view, end, qMin<Sci_Position>(end + closing, sci(view, SCI_GETLENGTH))) != memberClose)
				editor::replace(view, end, end, memberClose);
			sci(view, SCI_GOTOPOS, end + closing);
			break;
		}
		case Kind::FixTemplate:
		{
			if (fixDimensions.isEmpty() || wordStart < 0 || wordStart > pos)
				break;
			qsizetype caret = 0;
			const QString text = fixTemplate(sci(view, SCI_GETCHARAT, pos) != ')', caret); // a ")" that NotePadLX added closes the FIX
			editor::replace(view, wordStart, pos, text);
			sci(view, SCI_GOTOPOS, wordStart + text.left(caret).toUtf8().size());
			break;
		}
		case Kind::CalcVariables:
			if (sci(view, SCI_GETCHARAT, pos) != '}')
				editor::replace(view, pos, pos, QStringLiteral("}"));
			sci(view, SCI_GOTOPOS, pos + 1);
			break;
		case Kind::GroovyMembers:
		{
			const GroovyApi& api = GroovyApi::instance();
			const GroovyApi::Type* t = api.find(type);
			QStringList signatures;
			if (t)
				for (const GroovyApi::Method* m : api.allMethods(t))
					if (m->name == picked || GroovyApi::propertyOf(*m) == picked)
						signatures << m->show();
			if (signatures.isEmpty()) // from the other options: which types have it
				for (const GroovyApi::Type& x : api.types)
					for (const GroovyApi::Method& m : x.methods)
						if (m.name == picked)
							signatures << (t ? x.name + QStringLiteral(": ") : QString()) + m.show();
			if (signatures.isEmpty() && t && t->constants.contains(picked))
				signatures << t->name + QLatin1Char('.') + picked;
			signatures.removeDuplicates();
			if (!signatures.isEmpty())
				showTip(view, wordStart, signatures.mid(0, 8).join(QLatin1Char('\n')));
			break;
		}
		default:
			break;
	}
}

} // namespace

void notify(const SCNotification* n)
{
	const NppHandle view = n->nmhdr.hwndFrom;
	const NppData& d = nplx::host().data();
	if (view != d._scintillaMainHandle && view != d._scintillaSecondHandle)
		return;
	switch (n->nmhdr.code)
	{
		case SCN_CHARADDED:
			onChar(view, n->ch);
			break;
		case SCN_AUTOCSELECTION:
			if (kind == Kind::None)
				break;
			selected = QString::fromUtf8(n->text);
			if (selected == separator) // not a value
			{
				sci(view, SCI_AUTOCCANCEL);
				close(view);
			}
			break;
		case SCN_AUTOCCOMPLETED:
			onCompleted(view, n->position);
			break;
		case SCN_AUTOCCANCELLED:
			close(view);
			break;
		default:
			break;
	}
}

} // namespace calc::autoComplete
