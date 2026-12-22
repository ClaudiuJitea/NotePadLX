// Rules and templates drawn in the designer of Calculation Manager, as a folder of step files. GPL v3, see CalcStudioEPM.cpp.
//
// NPLX: the length of a step file's name is limited to what Linux file systems take (255 bytes), not by the whole path.

#include "Rules.h"

#include <QFileInfo>

#include <algorithm>

namespace calc
{

QStringList repeatedKeys(const Kvs& rows)
{
	CiSet seen, repeated;
	for (const auto& [k, v] : rows)
		if (!seen.add(k))
			repeated.add(k);
	return repeated.items();
}

CiMap<Kvs> parseIni(const QString& text)
{
	CiMap<Kvs> result;
	Kvs* current = nullptr;
	const QStringList lines = lf(text).split(QLatin1Char('\n'));
	for (qsizetype i = 0; i < lines.size(); ++i)
	{
		const QString line = lines[i].trimmed();
		if (line.isEmpty() || line.startsWith(QLatin1Char(';')))
			continue;
		if (line.startsWith(QLatin1Char('[')))
		{
			if (!line.endsWith(QLatin1Char(']')))
				throw FormatError(QStringLiteral("line %1: a section header must end with ']'.").arg(i + 1));
			const QString name = line.mid(1, line.size() - 2).trimmed();
			if (result.contains(name))
				throw FormatError(QStringLiteral("line %1: [%2] appears twice.").arg(i + 1).arg(name));
			current = &result[name];
			continue;
		}
		const qsizetype eq = line.indexOf(QLatin1Char('='));
		if (eq <= 0)
			throw FormatError(QStringLiteral("line %1: expected 'Name = value'.").arg(i + 1));
		if (!current)
			throw FormatError(QStringLiteral("line %1: a value before any [section].").arg(i + 1));
		current->append({ line.left(eq).trimmed(), line.mid(eq + 1).trimmed() });
	}
	return result;
}

namespace graphical
{

namespace
{

const QString formulaExt = QStringLiteral(".formula.csc");

struct FileEntry { QString step, type, componentId; bool editable = true; };
struct SectionEntry { QString kind, path, prompt; };
struct Manifest
{
	QString rule;
	bool isTemplate = false;
	QList<std::pair<QString, FileEntry>> files;
	QList<std::pair<QString, SectionEntry>> sections;

	const FileEntry* file(const QString& name) const
	{
		for (const auto& [n, e] : files)
			if (n == name)
				return &e;
		return nullptr;
	}
	const SectionEntry* section(const QString& name) const
	{
		for (const auto& [n, e] : sections)
			if (n == name)
				return &e;
		return nullptr;
	}
};

QByteArray toJson(const Manifest& m)
{
	QJsonObject files, sections;
	for (const auto& [n, e] : m.files)
		files.insert(n, QJsonObject { { QStringLiteral("Step"), e.step }, { QStringLiteral("Type"), e.type }, { QStringLiteral("ComponentId"), e.componentId },
			{ QStringLiteral("Editable"), e.editable } });
	for (const auto& [n, e] : m.sections)
		sections.insert(n, QJsonObject { { QStringLiteral("Kind"), e.kind }, { QStringLiteral("Path"), e.path },
			{ QStringLiteral("Prompt"), e.prompt.isNull() ? QJsonValue() : QJsonValue(e.prompt) } });
	return QJsonDocument(QJsonObject { { QStringLiteral("Rule"), m.rule }, { QStringLiteral("Version"), 1 }, { QStringLiteral("Template"), m.isTemplate },
		{ QStringLiteral("Files"), files }, { QStringLiteral("Sections"), sections } }).toJson();
}

std::optional<Manifest> readManifest(const QString& folder, QString* problem = nullptr)
{
	const QString text = readText(join(folder, manifestName));
	QJsonParseError error;
	const QJsonObject o = QJsonDocument::fromJson(text.toUtf8(), &error).object();
	if (text.isNull() || error.error != QJsonParseError::NoError)
	{
		if (problem)
			*problem = text.isNull() ? QStringLiteral("the file is missing") : error.errorString();
		return {};
	}
	Manifest m;
	m.rule = o.value(QLatin1String("Rule")).toString();
	m.isTemplate = o.value(QLatin1String("Template")).toBool();
	const QJsonObject files = o.value(QLatin1String("Files")).toObject(), sections = o.value(QLatin1String("Sections")).toObject();
	for (auto it = files.begin(); it != files.end(); ++it)
	{
		const QJsonObject e = it->toObject();
		m.files.append({ it.key(), { e.value(QLatin1String("Step")).toString(), e.value(QLatin1String("Type")).toString(),
			e.value(QLatin1String("ComponentId")).toString(), e.value(QLatin1String("Editable")).toBool(true) } });
	}
	for (auto it = sections.begin(); it != sections.end(); ++it)
	{
		const QJsonObject e = it->toObject();
		m.sections.append({ it.key(), { e.value(QLatin1String("Kind")).toString(), e.value(QLatin1String("Path")).toString(), e.value(QLatin1String("Prompt")).toString() } });
	}
	return m;
}

El ruleElement(const El& root) { return child(child(root, "rules"), "rule"); }

El templateElement(const El& root, const QString& name)
{
	for (const El& t : children(child(root, "templates"), "template"))
		if (same(attr(t, "name"), name))
			return t;
	return {};
}

QString userInput(const El& holder)
{
	const El e = child(child(holder, "expression"), "user_inp");
	return e ? valueOf(e) : QString();
}

El dimensionsOf(const El& holder)
{
	if (const El s = child(holder, "slice"))
		return s;
	return holder && (holder->name == QLatin1String("globalrange") || holder->name == QLatin1String("template_slice_prompt")) ? holder : El();
}

Kvs sliceOf(const El& holder)
{
	Kvs out;
	for (const El& d : children(dimensionsOf(holder), "dimension"))
		out.append({ attr(d, "name"), userInput(d).trimmed() });
	return out;
}

QString safeName(const QString& s)
{
	static const QString bad = QStringLiteral("/\\:*?\"<>|");
	QString r = s;
	for (QChar& c : r)
		if (bad.contains(c) || c.unicode() < 32)
			c = QLatin1Char('_');
	r = trimEndOf(r.trimmed(), ".");
	return r.isEmpty() ? QStringLiteral("Step") : r.size() > 80 ? trimEnd(r.left(80)) : r;
}

QString padded(const QString& s, qsizetype width) { return s.leftJustified(int(width)); }

QString promptDescription(const El& prompt, const El& definition)
{
	QStringList allowed;
	for (const El& i : children(definition, "restricted_prompt_item"))
		if (const QString p = prop(i, QStringLiteral("prompt")); !p.isEmpty())
			allowed.append(p);
	const QString asked = attr(prompt, "isPrompt");
	return attr(prompt, "type") + (allowed.isEmpty() ? QString() : QStringLiteral(": ") + allowed.join(QStringLiteral(" | ")))
		+ (asked == QLatin1String("true") || asked == QLatin1String("yes") ? QStringLiteral(", asked at run time") : QString());
}

bool isSystemPrompt(const El& p) { return p->name == QLatin1String("restricted_prompt") && attr(p, "type") != QLatin1String("Restricted List"); }
bool isSimplePrompt(const El& p)
{
	return (p->name == QLatin1String("template_prompt") || p->name == QLatin1String("restricted_prompt")) && !isSystemPrompt(p)
		&& attr(p, "type") != QLatin1String("Separator") && children(p, "value").size() <= 1 && !valueOf(child(p, "value")).contains(QLatin1Char('\n'));
}
bool isSlicePrompt(const El& p) { return p->name == QLatin1String("template_slice_prompt"); }

QStringList repeatedPrompts(const El& templateRef)
{
	Kvs names;
	for (const El& p : children(child(templateRef, "template_prompts")))
		names.append({ attr(p, "name"), {} });
	return repeatedKeys(names);
}

Els editablePrompts(const El& templateRef, bool (*kind)(const El&))
{
	const CiSet repeated(repeatedPrompts(templateRef));
	Els out;
	for (const El& p : children(child(templateRef, "template_prompts")))
		if (kind(p) && !repeated.contains(attr(p, "name")))
			out.append(p);
	return out;
}

QString renderCondition(const El& e)
{
	static const QHash<QString, QString> operators { { QStringLiteral("eq"), QStringLiteral("=") }, { QStringLiteral("ne"), QStringLiteral("<>") },
		{ QStringLiteral("gt"), QStringLiteral(">") }, { QStringLiteral("lt"), QStringLiteral("<") }, { QStringLiteral("ge"), QStringLiteral(">=") },
		{ QStringLiteral("le"), QStringLiteral("<=") }, { QStringLiteral("and"), QStringLiteral("AND") }, { QStringLiteral("or"), QStringLiteral("OR") } };
	if (!e)
		return {};
	if (e->name == QLatin1String("user_inp"))
		return oneLine(valueOf(e)).trimmed();
	if (e->name == QLatin1String("biop"))
	{
		Els parts = children(e, "expression");
		std::stable_sort(parts.begin(), parts.end(), [](const El& a, const El& b) { return attr(a, "seq").toInt() < attr(b, "seq").toInt(); });
		const QString type = attr(e, "type"), op = operators.value(type, type);
		const bool nested = std::any_of(parts.cbegin(), parts.cend(), [](const El& x) { return bool(child(x, "biop")); });
		QStringList text;
		for (const El& p : parts)
		{
			const QString s = renderCondition(p);
			text.append(nested && s.contains(QLatin1Char(' ')) ? QLatin1Char('(') + s + QLatin1Char(')') : s);
		}
		return text.join(QLatin1Char(' ') + op + QLatin1Char(' '));
	}
	const Els inner = children(e);
	return inner.isEmpty() ? oneLine(valueOf(e)).trimmed() : renderCondition(inner.first());
}

QString condition(const El& holder)
{
	const El e = child(holder, "expression");
	const QString text = renderCondition(e ? e : holder);
	return text.isEmpty() ? QStringLiteral("…") : text;
}

QString allText(const El& rule)
{
	QStringList t;
	for (const El& s : descendants(rule, "script"))
		t.append(valueOf(s));
	for (const El& u : descendants(rule, "user_inp"))
		t.append(valueOf(u));
	for (const El& p : descendants(rule, "template_prompts"))
		for (const El& v : descendants(p, "value"))
			t.append(valueOf(v));
	return t.join(QLatin1Char('\n'));
}

QString trimmedLines(const QString& s)
{
	QStringList lines = lf(s).split(QLatin1Char('\n'));
	for (QString& l : lines)
		l = trimEnd(l);
	return lines.join(QLatin1Char('\n')).trimmed();
}

QString canonical(const El& e)
{
	if (!e)
		return {};
	QString out = QLatin1Char('<') + e->name;
	auto attributes = e->attributes;
	std::sort(attributes.begin(), attributes.end());
	for (const auto& [n, v] : attributes)
		out += QLatin1Char(' ') + n + QLatin1Char('=') + v;
	out += QLatin1Char('>');
	const Els inner = children(e);
	if (inner.isEmpty())
		out += trimmedLines(valueOf(e));
	for (const El& c : inner)
		out += canonical(c);
	return out + QLatin1String("</>");
}

void addProp(const El& e, const char* name, const QString& value)
{
	if (!value.isEmpty())
		add(e, newElement(QStringLiteral("property"), { { QStringLiteral("name"), QString::fromLatin1(name) } }, lf(value)));
}

void setProp(const El& e, const char* name, const QString& value)
{
	El p = propElement(e, QString::fromLatin1(name));
	if (value.isEmpty())
	{
		removeNode(p);
		return;
	}
	if (!p)
	{
		p = newElement(QStringLiteral("property"), { { QStringLiteral("name"), QString::fromLatin1(name) } });
		const Els all = children(e, "property");
		if (all.isEmpty())
			addFirst(e, p);
		else
			insertAfter(all.last(), p);
	}
	if (valueOf(p).trimmed() != value.trimmed())
		setValue(p, lf(value));
}

QString esc(const QString& s) { return QString(s).replace(QLatin1String("*/"), QLatin1String("*\\/")); }
QString unesc(const QString& s) { return QString(s).replace(QLatin1String("*\\/"), QLatin1String("*/")); }

// ---- a formula step: rows of "Destination" = expression;

struct Formula
{
	struct Row { QString comment, destination, expression; }; // a null expression: the member's formula
	struct Block { QString label, member, condition, conditionComment, test; QList<Row> rows; };
	QString caption, description, comment;
	QList<Block> blocks;

	static Formula fromXml(const El& component)
	{
		Formula m;
		m.caption = prop(component, QStringLiteral("caption"));
		m.description = prop(component, QStringLiteral("description"));
		m.comment = prop(component, QStringLiteral("comment"));
		for (const El& cb : children(child(component, "formulae"), "conditionblock"))
		{
			Block b;
			b.label = prop(cb, QStringLiteral("commentblock"));
			b.member = prop(cb, QStringLiteral("memberblock")).trimmed();
			b.condition = prop(cb, QStringLiteral("condition")).trimmed();
			b.conditionComment = prop(cb, QStringLiteral("comment"));
			b.test = userInput(child(cb, "test")).trimmed();
			for (const El& f : children(cb, "formula"))
			{
				Row r;
				r.comment = prop(f, QStringLiteral("comment"));
				r.destination = valueOf(child(child(f, "destination"), "user_inp")).trimmed();
				if (const El x = child(f, "expression"))
					r.expression = QStringLiteral("") + valueOf(child(x, "user_inp")).trimmed();
				if (child(f, "expression") && r.expression.isNull())
					r.expression = QStringLiteral("");
				b.rows.append(r);
			}
			m.blocks.append(b);
		}
		return m;
	}

	static QStringList commentLines(const QString& comment, const QString& indent)
	{
		QStringList out;
		const QStringList lines = lf(comment).split(QLatin1Char('\n'));
		for (qsizetype i = 0; i < lines.size(); ++i)
			out.append(indent + (i == 0 ? QStringLiteral("/* ") : QStringLiteral("   ")) + esc(lines[i]) + (i == lines.size() - 1 ? QStringLiteral(" */") : QString()));
		return out;
	}

	QString render(const QString& rule) const
	{
		QStringList o {
			QStringLiteral("/* Formula step \"%1\" of the graphical rule %2.").arg(esc(caption), esc(rule)),
			QStringLiteral("   One  \"Destination\" = expression;  per row, or  \"Member\";  to calculate a member's formula."),
			QStringLiteral("   A comment just above a row (or an IF) is its comment. Keep the lines starting /*# : they"),
			QStringLiteral("   map this file back to the step. Inside comments, *\\/ stands for the characters * and /. */"),
		};
		if (!caption.isEmpty())
			o.append(QStringLiteral("/*# caption: %1 */").arg(esc(caption)));
		if (!description.isEmpty())
			o.append(QStringLiteral("/*# description: %1 */").arg(esc(oneLine(description))));
		if (!comment.isEmpty())
			o.append(QStringLiteral("/*# comment: %1 */").arg(esc(oneLine(comment))));
		for (qsizetype i = 0; i < blocks.size(); ++i)
		{
			const Block& b = blocks[i];
			o.append(QString());
			o.append(QStringLiteral("/*# block %1").arg(i + 1) + (b.label.isEmpty() ? QString() : QStringLiteral(": ") + esc(oneLine(b.label))) + QStringLiteral(" */"));
			QString ind;
			if (!b.member.isEmpty())
			{
				o.append(b.member + QStringLiteral(" ("));
				ind = QStringLiteral("    ");
			}
			if (!b.condition.isEmpty())
			{
				if (!b.conditionComment.isEmpty())
					o += commentLines(b.conditionComment, ind);
				o.append(ind + (same(b.condition, QStringLiteral("ELSE")) ? b.condition : b.condition + QStringLiteral(" (") + b.test + QLatin1Char(')')));
				ind += QStringLiteral("    ");
			}
			for (const Row& r : b.rows)
			{
				if (!r.comment.isEmpty())
					o += commentLines(r.comment, ind);
				o.append(ind + (r.expression.isNull() ? r.destination + QLatin1Char(';') : r.destination + QStringLiteral(" = ") + r.expression + QLatin1Char(';')));
			}
			const bool chain = i + 1 < blocks.size() && (same(blocks[i + 1].condition, QStringLiteral("ELSEIF")) || same(blocks[i + 1].condition, QStringLiteral("ELSE")));
			if (!b.condition.isEmpty() && !chain)
				o.append(ind.mid(4) + QStringLiteral("ENDIF"));
			if (!b.member.isEmpty())
				o.append(QStringLiteral(")"));
		}
		return o.join(QLatin1Char('\n')) + QLatin1Char('\n');
	}

	static Formula parse(const QString& text)
	{
		static const QRegularExpression metaRx = rx("^#\\s*(caption|description|comment):\\s?(.*)$", QRegularExpression::CaseInsensitiveOption | QRegularExpression::DotMatchesEverythingOption);
		static const QRegularExpression blockRx = rx("^#\\s*block\\s*\\d*\\s*(?::\\s?(.*))?$", QRegularExpression::CaseInsensitiveOption | QRegularExpression::DotMatchesEverythingOption);
		static const QRegularExpression condRx = rx("^(IF|ELSEIF)\\s*\\((.*)\\)$|^(ELSE)$", QRegularExpression::CaseInsensitiveOption);
		static const QRegularExpression memberRx = rx("^(.*\\S)\\s*\\($");
		static const QRegularExpression assignRx = rx("^(.*?)(?<![=!<>])=(?!=)(.*)$");
		Formula m;
		const QStringList lines = lf(text).split(QLatin1Char('\n'));
		QString pending; // the comment waiting for its row or IF
		qsizetype pendingLine = 0;
		bool seen = false;
		const auto dangling = [&] {
			if (!pending.isNull())
				throw FormatError(QStringLiteral("line %1: a comment must be followed by a row or an IF.").arg(pendingLine));
		};
		for (qsizetype i = 0; i < lines.size(); ++i)
		{
			const QString raw = lines[i], line = raw.trimmed();
			if (line.isEmpty())
				continue;
			if (line.startsWith(QLatin1String("/*")))
			{
				const qsizetype start = i, col = raw.indexOf(QLatin1String("/*"));
				const QString indent = raw.left(col), lead = indent + QStringLiteral("   ");
				QStringList parts;
				QString rest = raw.mid(col + 2);
				for (;;)
				{
					const qsizetype close = rest.indexOf(QLatin1String("*/"));
					if (close >= 0)
					{
						if (!blank(rest.mid(close + 2)))
							throw FormatError(QStringLiteral("line %1: put nothing after */ on the same line.").arg(i + 1));
						parts.append(rest.left(close));
						break;
					}
					parts.append(rest);
					if (++i >= lines.size())
						throw FormatError(QStringLiteral("line %1: this /* comment is never closed with */.").arg(start + 1));
					rest = lines[i];
					if (rest.startsWith(lead))
						rest = rest.mid(lead.size());
					else if (rest.startsWith(indent))
						rest = rest.mid(indent.size());
				}
				if (parts.first().startsWith(QLatin1Char(' ')))
					parts.first().remove(0, 1);
				if (parts.last().endsWith(QLatin1Char(' ')))
					parts.last().chop(1);
				const QString body = unesc(parts.join(QLatin1Char('\n')));
				if (body.startsWith(QLatin1Char('#')))
				{
					const QRegularExpressionMatch block = blockRx.match(body), meta = metaRx.match(body);
					if (block.hasMatch())
					{
						dangling();
						Block b;
						b.label = block.captured(1);
						m.blocks.append(b);
						seen = true;
					}
					else if (meta.hasMatch() && m.blocks.isEmpty())
					{
						const QString key = meta.captured(1).toLower(), v = meta.captured(2);
						(key == QLatin1String("caption") ? m.caption : key == QLatin1String("description") ? m.description : m.comment)
							= key == QLatin1String("caption") ? v.trimmed() : v;
					}
					else
						throw FormatError(QStringLiteral("line %1: unknown /*# line (use caption:, description:, comment: or block).").arg(start + 1));
					continue;
				}
				// the explanation (or the read only note) before anything else
				if (!seen && m.caption.isEmpty() && m.blocks.isEmpty() && (body.startsWith(QLatin1String("Formula step")) || body.startsWith(QLatin1String("READ ONLY"))))
					continue;
				dangling();
				pending = body.isNull() ? QStringLiteral("") : body;
				pendingLine = start + 1;
				continue;
			}
			if (line.startsWith(QLatin1String("//")))
				throw FormatError(QStringLiteral("line %1: write comments as /* … */ (a // line is not a comment in Calc Script).").arg(i + 1));
			seen = true;
			if (m.blocks.isEmpty())
				m.blocks.append(Block());
			Block& b = m.blocks.last();
			if (const QRegularExpressionMatch cond = condRx.match(line); cond.hasMatch())
			{
				if (!b.condition.isEmpty() || !b.rows.isEmpty())
					throw FormatError(QStringLiteral("line %1: one IF / ELSEIF / ELSE per block — start a new block with /*# block */.").arg(i + 1));
				b.condition = (cond.captured(1).isEmpty() ? cond.captured(3) : cond.captured(1)).toUpper();
				b.test = cond.captured(2).trimmed();
				b.conditionComment = pending;
				pending = QString();
				continue;
			}
			if (same(line, QStringLiteral("ENDIF")) || same(line, QStringLiteral("ENDIF;")) || line == QLatin1String(")") || line == QLatin1String(");"))
				continue;
			if (const QRegularExpressionMatch member = memberRx.match(line); member.hasMatch() && b.member.isEmpty() && b.condition.isEmpty() && b.rows.isEmpty())
			{
				dangling();
				b.member = member.captured(1).trimmed();
				continue;
			}
			if (!line.endsWith(QLatin1Char(';')))
				throw FormatError(QStringLiteral("line %1: a row ends with ';' — one  \"Destination\" = expression;  per line.").arg(i + 1));
			const QString row = line.chopped(1).trimmed();
			const QRegularExpressionMatch assign = assignRx.match(row);
			Row r;
			r.comment = pending;
			r.destination = (assign.hasMatch() ? assign.captured(1) : row).trimmed();
			if (assign.hasMatch())
				r.expression = QStringLiteral("") + assign.captured(2).trimmed();
			if (assign.hasMatch() && r.expression.isNull())
				r.expression = QStringLiteral("");
			pending = QString();
			if (r.destination.isEmpty())
				throw FormatError(QStringLiteral("line %1: the row has no destination member.").arg(i + 1));
			b.rows.append(r);
		}
		dangling();
		return m;
	}

	void toXml(const El& component) const
	{
		setProp(component, "caption", caption);
		setProp(component, "description", description);
		setProp(component, "comment", comment);
		El formulae = child(component, "formulae");
		if (!formulae)
			add(component, formulae = newElement(QStringLiteral("formulae")));
		setValue(formulae, {});
		const auto holder = [](const char* name, const QString& input) {
			const El e = newElement(QString::fromLatin1(name));
			add(e, newElement(QStringLiteral("user_inp"), {}, input));
			return e;
		};
		for (const Block& b : blocks)
		{
			const El cb = newElement(QStringLiteral("conditionblock"));
			addProp(cb, "comment", b.conditionComment);
			addProp(cb, "commentblock", b.label);
			addProp(cb, "condition", b.condition);
			addProp(cb, "memberblock", b.member);
			if (!b.condition.isEmpty() && !same(b.condition, QStringLiteral("ELSE")))
			{
				const El test = newElement(QStringLiteral("test"));
				add(test, holder("expression", b.test));
				add(cb, test);
			}
			for (const Row& r : b.rows)
			{
				const El f = newElement(QStringLiteral("formula"));
				addProp(f, "comment", r.comment);
				addProp(f, "formulatype", r.expression.isNull() ? QStringLiteral("Member Formula") : QStringLiteral("Formula"));
				add(f, holder("destination", r.destination));
				if (!r.expression.isNull())
					add(f, holder("expression", r.expression));
				add(cb, f);
			}
			add(formulae, cb);
		}
	}

	QString key() const
	{
		const QChar s1(1), s2(2), s3(3);
		QString k = trimmedLines(caption) + s1 + trimmedLines(description) + s1 + trimmedLines(comment);
		for (const Block& b : blocks)
		{
			k += s2 + trimmedLines(b.label) + s1 + trimmedLines(b.member) + s1 + trimmedLines(b.condition).toUpper() + s1 + trimmedLines(b.conditionComment) + s1 + trimmedLines(b.test);
			for (const Row& r : b.rows)
				k += s3 + trimmedLines(r.comment) + s1 + trimmedLines(r.destination) + s1 + (r.expression.isNull() ? QString(QChar(4)) : trimmedLines(r.expression));
		}
		return k;
	}

	static bool roundTrips(const El& component, const QString& rendered)
	{
		try
		{
			const Formula original = fromXml(component);
			if (parse(rendered).key() != original.key())
				return false;
			static const QStringList known { QStringLiteral("caption"), QStringLiteral("description"), QStringLiteral("comment"), QStringLiteral("application"), QStringLiteral("plantype") };
			for (const El& e : children(component))
				if ((e->name != QLatin1String("property") && e->name != QLatin1String("formulae")) || (e->name == QLatin1String("property") && !known.contains(attr(e, "name"))))
					return false;
			const El copy = clone(component);
			original.toXml(copy);
			return canonical(child(copy, "formulae")) == canonical(child(component, "formulae"));
		}
		catch (const EpmException&) { return false; }
	}
};

// ---- pull

struct Section { QString title; QStringList notes; Kvs values; };

struct Extractor
{
	QString folder, rule;
	Log log;
	QStringList cubeDimensions, flow, readOnlyFiles;
	El root;
	bool isTemplate = false;
	Manifest manifest;
	QList<Section> sections;

	Kvs allDimensions(const Kvs& used) const
	{
		if (cubeDimensions.isEmpty())
			return used;
		CiMap<QString> byName;
		for (const auto& [k, v] : used)
			if (!byName.contains(k))
				byName[k] = v;
		Kvs all;
		for (const QString& d : cubeDimensions)
			all.append({ d, byName.value(d) });
		for (const Kv& u : used)
			if (!containsCi(cubeDimensions, u.first))
				all.append(u);
		return all;
	}

	static QString fileName(QString num, const QString& label, const QString& ext)
	{
		constexpr qsizetype most = 250; // bytes
		if (num.toUtf8().size() + ext.size() > most - 40)
		{
			const QString full = num;
			num.replace(QLatin1String(" 1-THEN "), QLatin1String("-T")).replace(QLatin1String(" 2-ELSE "), QLatin1String("-E"));
			if (num.toUtf8().size() + ext.size() > most - 40)
			{
				quint32 h = 2166136261u;
				for (const QChar c : full)
					h = (h ^ c.unicode()) * 16777619u;
				num = QStringLiteral("step-%1").arg(h, 8, 16, QLatin1Char('0'));
			}
		}
		QString safe = safeName(label);
		while (!safe.isEmpty() && (num + safe + ext).toUtf8().size() + 3 > most)
			safe.chop(1);
		return num + QStringLiteral(" - ") + trimEnd(safe) + ext;
	}

	void addSection(const QString& title, const Kvs& values, const char* kind, const QString& path, const QStringList& notes = {}, const QString& prompt = {})
	{
		sections.append({ title, notes, values });
		manifest.sections.append({ title, { QString::fromLatin1(kind), path, prompt } });
	}

	void walk(const Els& statements, const QString& prefix, const QString& path, int depth)
	{
		for (const El& st : statements)
		{
			const QString seq = attr(st, "seq").isNull() ? QStringLiteral("0") : attr(st, "seq");
			bool number = false;
			const int n = seq.toInt(&number);
			const QString num = prefix + (number ? QStringLiteral("%1").arg(n, 2, 10, QLatin1Char('0')) : safeName(seq));
			const QString here = path + seq, pad(depth * 2, QLatin1Char(' ')), type = attr(st, "type");
			const QString kind = type == QLatin1String("component") ? attr(st, "kind") : type;
			QString off;
			for (const El& e : children(st))
				if (prop(e, QStringLiteral("disabled")) == QLatin1String("true"))
					off = QStringLiteral("  (disabled)");
			const QString head = QStringLiteral(";  ") + pad + num + QStringLiteral("  ");
			if (kind == QLatin1String("script") || kind == QLatin1String("formula"))
			{
				const El comp = child(st, "component");
				const bool script = kind == QLatin1String("script");
				const QString caption = prop(comp, QStringLiteral("caption"));
				const El test = child(comp, "test");
				const QString when = test ? QStringLiteral("  when ") + condition(test) : QString();
				const QString what = script ? QStringLiteral("Script") : QStringLiteral("Formula");
				const QString file = fileName(num, blank(caption) ? what : caption, script ? QStringLiteral(".csc") : formulaExt);
				FileEntry entry { num, kind, attr(comp, "id"), true };
				if (script)
					writeText(join(folder, file), valueOf(child(comp, "script")));
				else
				{
					QString text = Formula::fromXml(comp).render(rule);
					entry.editable = Formula::roundTrips(comp, text);
					if (!entry.editable && !isTemplate)
					{
						text = QStringLiteral("/* READ ONLY: this formula step has settings this file format can't hold, so it is edited\n"
							"   in Calculation Manager only. */\n") + text;
						readOnlyFiles.append(join(folder, file));
						say(log, QStringLiteral("  Graphical rule '%1': formula step %2 is read only (settings this format can't hold).").arg(rule, num));
					}
					writeText(join(folder, file), text);
				}
				manifest.files.append({ file, entry });
				flow.append(head + what + (blank(caption) ? QString() : QStringLiteral(" «") + caption + QStringLiteral("»")) + QStringLiteral("  →  ") + file
					+ (entry.editable || isTemplate ? QString() : QStringLiteral("  (read only)")) + when + off);
			}
			else if (kind == QLatin1String("loop"))
			{
				const El loop = child(st, "loop");
				const Kvs used = sliceOf(child(child(child(loop, "test"), "expression"), "source"));
				const QString caption = prop(loop, QStringLiteral("caption"));
				QStringList fixed;
				for (const auto& [d, v] : used)
					if (!v.isEmpty())
						fixed.append(d);
				flow.append(head + QStringLiteral("FIX") + (blank(caption) ? QString() : QStringLiteral(" «") + caption + QStringLiteral("»")) + QStringLiteral("  (")
					+ fixed.join(QStringLiteral(", ")) + QLatin1Char(')') + off);
				addSection(num + QStringLiteral(" FIX"), allDimensions(used), "loop", here);
				walk(children(loop, "statement"), num + QLatin1Char('.'), here + QLatin1Char('/'), depth + 1);
			}
			else if (kind == QLatin1String("memberblock"))
			{
				const El mb = child(st, "memberblock");
				const QString member = prop(mb, QStringLiteral("memberblock")).trimmed();
				flow.append(head + QStringLiteral("Member block  ") + member + QStringLiteral("( … )") + off);
				addSection(num + QStringLiteral(" Member block"), { { QStringLiteral("Member"), member } }, "memberblock", here);
				walk(children(mb, "statement"), num + QLatin1Char('.'), here + QLatin1Char('/'), depth + 1);
			}
			else if (kind == QLatin1String("if"))
			{
				const El iff = child(st, "if"), test = child(iff, "test");
				// a typed test is edited here, a built condition only shown
				const QString typed = userInput(test);
				flow.append(head + QStringLiteral("IF (") + (typed.isNull() ? condition(test) : typed).trimmed() + QLatin1Char(')') + off);
				if (!typed.isNull())
					addSection(num + QStringLiteral(" IF"), { { QStringLiteral("Test"), typed.trimmed() } }, "if", here);
				for (const char* branch : { "then", "else" })
				{
					const El br = child(iff, branch);
					if (!br)
						continue;
					const QString b = QString::fromLatin1(branch);
					flow.append(QStringLiteral(";  ") + pad + QStringLiteral("    ") + b.toUpper());
					walk(children(br, "statement"), num + (b == QLatin1String("then") ? QStringLiteral(" 1-THEN ") : QStringLiteral(" 2-ELSE ")),
						here + QLatin1Char('/') + b + QLatin1Char('/'), depth + 2);
				}
				flow.append(QStringLiteral(";  ") + pad + QStringLiteral("    ENDIF"));
			}
			else if (type == QLatin1String("template"))
			{
				const El tr = child(st, "template_ref");
				flow.append(head + QStringLiteral("Template «") + attr(tr, "name") + QStringLiteral("»") + off);
				addTemplatePrompts(num, attr(tr, "name"), tr, here);
			}
			else if (type == QLatin1String("rule"))
			{
				QString name = attr(st, "name");
				for (const El& r : children(child(root, "rules"), "rule"))
					if (same(attr(r, "name"), name))
					{
						name = attr(r, "name");
						break;
					}
				flow.append(head + QStringLiteral("Rule «") + name + QStringLiteral("»  (runs that rule)") + off);
			}
			else
				flow.append(head + (kind.isNull() ? type : kind) + QStringLiteral(" (edited in Calculation Manager)") + off);
		}
	}

	void addTemplatePrompts(const QString& num, const QString& name, const El& tr, const QString& here)
	{
		const El definitions = child(templateElement(root, name), "template_prompts");
		const auto definition = [&](const El& p) {
			for (const El& d : children(definitions))
				if (attr(d, "name") == attr(p, "name"))
					return d;
			return El();
		};
		QStringList system;
		for (const El& p : children(child(tr, "template_prompts")))
			if (isSystemPrompt(p))
				system.append(attr(p, "name") + QStringLiteral(" = ") + valueOf(child(p, "value")));
		const Els simple = editablePrompts(tr, isSimplePrompt);
		const QStringList repeated = repeatedPrompts(tr);
		if (!simple.isEmpty() || !system.isEmpty())
		{
			QStringList notes;
			if (!system.isEmpty())
				notes.append(QStringLiteral("; Template for: ") + system.join(QStringLiteral(" · ")));
			if (!repeated.isEmpty())
				notes.append(QStringLiteral("; Listed more than once in this step, so changed in Calculation Manager: ") + repeated.join(QStringLiteral(", ")));
			// by description, in the order of the template
			QList<std::pair<QString, Kvs>> groups;
			for (const El& p : simple)
			{
				const QString d = promptDescription(p, definition(p));
				auto g = std::find_if(groups.begin(), groups.end(), [&](const auto& x) { return x.first == d; });
				if (g == groups.end())
				{
					groups.append({ d, {} });
					g = groups.end() - 1;
				}
				g->second.append({ attr(p, "name"), oneLine(valueOf(child(p, "value"))) });
			}
			Kvs values;
			for (const auto& [d, rows] : groups)
			{
				values.append({ QStringLiteral("; ") + d, {} });
				values += rows;
			}
			addSection(num + QStringLiteral(" Template ") + name, values, "template", here, notes);
		}
		for (const El& p : editablePrompts(tr, isSlicePrompt))
			addSection(num + QStringLiteral(" Template ") + name + QStringLiteral(" · ") + attr(p, "name"), sliceOf(p), "templateslice", here,
				{ QStringLiteral("; ") + promptDescription(p, definition(p)) + QStringLiteral(" — Dimension = members, one line per dimension") }, attr(p, "name"));
	}
};

int extractOwner(const El& root, const El& rule, const QString& name, const QString& folder, const Log& log, const QStringList& cubeDimensions, bool isTemplate)
{
	makeDir(folder);
	Extractor w;
	w.folder = folder;
	w.rule = name;
	w.log = log;
	w.cubeDimensions = cubeDimensions;
	w.root = root;
	w.isTemplate = w.manifest.isTemplate = isTemplate;
	w.manifest.rule = name;
	if (const El global = child(rule, "globalrange"))
	{
		const Kvs dims = w.allDimensions(sliceOf(global));
		QStringList fixed;
		for (const auto& [d, v] : dims)
			if (!v.isEmpty())
				fixed.append(d + QStringLiteral(" = ") + v);
		w.flow.append(QStringLiteral(";  Global range  FIX (") + fixed.join(QStringLiteral(", ")) + QLatin1Char(')'));
		w.addSection(QStringLiteral("Global range"), dims, "globalrange", QStringLiteral("globalrange"));
	}
	w.walk(children(rule, "statement"), {}, {}, 0);
	const QString app = prop(rule, QStringLiteral("application")), plan = prop(rule, QStringLiteral("plantype"));
	QStringList ini;
	if (isTemplate)
		ini = { QStringLiteral("; %1 — graphical template · %2 / %3  (READ ONLY)").arg(name, app, plan),
			QStringLiteral("; Templates are changed in Calculation Manager: these files show what this one does. Rules"),
			QStringLiteral("; pass values to its design-time prompts in their own 00 - Rule.ini."), QStringLiteral(";") };
	else
		ini = { QStringLiteral("; %1 — graphical rule · %2 / %3").arg(name, app, plan),
			QStringLiteral("; The steps and their order are changed in Calculation Manager. Here you can change"),
			QStringLiteral("; the values in the [sections] below; each step's code is in its numbered file."),
			QStringLiteral("; Under each FIX, one line per dimension of the cube: Dimension = members (empty = not fixed)."),
			QStringLiteral("; Under each template step, the values it passes to the template's design-time prompts."),
			QStringLiteral("; Deploy (from any of these files) sends the rule to Calculation Manager only:"),
			QStringLiteral("; deploy it to Planning from Calculation Manager."), QStringLiteral(";") };
	if (isTemplate)
	{
		Els defs;
		qsizetype width = 0;
		for (const El& p : children(child(rule, "template_prompts")))
			if (attr(p, "type") != QLatin1String("Separator"))
			{
				defs.append(p);
				width = std::max(width, attr(p, "name").size());
			}
		if (!defs.isEmpty())
		{
			ini.append(QStringLiteral("; Design-time prompts"));
			for (const El& p : defs)
			{
				const QString value = valueOf(child(p, "value"));
				ini.append(QStringLiteral(";   ") + padded(attr(p, "name"), width) + QStringLiteral("  ") + promptDescription(p, p)
					+ (value.isEmpty() ? QString() : QStringLiteral("  · default ") + oneLine(value)));
			}
			ini.append(QStringLiteral(";"));
		}
	}
	ini.append(QStringLiteral("; Flow"));
	ini += w.flow;
	ini.append(QString());
	for (const Section& s : w.sections)
	{
		ini.append(QLatin1Char('[') + s.title + QLatin1Char(']'));
		ini += s.notes;
		qsizetype width = 0;
		for (const auto& [k, v] : s.values)
			if (!k.startsWith(QLatin1Char(';')))
				width = std::max(width, k.size());
		for (const auto& [k, v] : s.values)
			ini.append(k.startsWith(QLatin1Char(';')) ? k : padded(k, width) + QStringLiteral(" = ") + v);
		ini.append(QString());
	}
	const QString iniPath = join(folder, isTemplate ? templateIni : ruleIni);
	writeText(iniPath, ini.join(QLatin1Char('\n')));
	writeBytes(join(folder, manifestName), toJson(w.manifest));
	QStringList readOnly = w.readOnlyFiles;
	if (isTemplate)
	{
		readOnly = { iniPath };
		for (const auto& [f, e] : w.manifest.files)
			readOnly.append(join(folder, f));
	}
	for (const QString& f : readOnly)
		setReadOnly(f, true);
	return int(w.manifest.files.size()) + 1;
}

// ---- deploy

El resolve(const El& rule, const QString& path)
{
	El container = rule, statement;
	for (const QString& part : path.split(QLatin1Char('/')))
	{
		if (part == QLatin1String("then") || part == QLatin1String("else"))
		{
			container = child(child(statement, "if"), part.toLatin1().constData());
			if (!container)
				return {};
			continue;
		}
		statement = {};
		for (const El& s : children(container, "statement"))
			if (attr(s, "seq") == part)
			{
				statement = s;
				break;
			}
		if (!statement)
			return {};
		const El inner = child(statement, attr(statement, "type").toLatin1().constData());
		container = inner ? inner : statement;
	}
	return statement;
}

void noRepeats(const Kvs& values)
{
	if (const QStringList twice = repeatedKeys(values); !twice.isEmpty())
		throw FormatError(twice.join(QStringLiteral(", ")) + QStringLiteral(" appears more than once."));
}

bool applySlice(const El& holder, const Kvs& values)
{
	const El slice = dimensionsOf(holder);
	if (!slice)
		throw FormatError(QStringLiteral("the pulled rule has no member selection here — pull again."));
	noRepeats(values);
	const auto selected = [](const Kvs& kv) {
		CiMap<QString> m;
		for (const auto& [k, v] : kv)
			if (!blank(v))
				m[k] = v.trimmed();
		return m;
	};
	const CiMap<QString> before = selected(sliceOf(holder)), after = selected(values);
	bool equal = before.size() == after.size();
	for (const auto& [k, v] : before)
		equal = equal && after.contains(k) && after.value(k) == v;
	if (equal)
		return false;
	CiMap<El> existing;
	bool numbered = slice->name != QLatin1String("template_slice_prompt");
	for (const El& d : children(slice, "dimension"))
	{
		existing[attr(d, "name")] = d;
		numbered = numbered || !attr(d, "seq").isNull();
	}
	Els rebuilt;
	for (const auto& [name, value] : values)
	{
		const QString members = value.trimmed();
		El d = existing.value(name);
		if (members.isEmpty())
		{
			if (!d)
				continue;
			removeNode(child(d, "expression"));
			rebuilt.append(d);
			continue;
		}
		if (!d)
			d = newElement(QStringLiteral("dimension"), { { QStringLiteral("name"), name } });
		if (const El ui = child(child(d, "expression"), "user_inp"))
		{
			if (valueOf(ui).trimmed() != members)
				setValue(ui, members);
		}
		else
		{
			removeNode(child(d, "expression"));
			const El e = newElement(QStringLiteral("expression"));
			add(e, newElement(QStringLiteral("user_inp"), {}, members));
			add(d, e);
		}
		rebuilt.append(d);
	}
	if (numbered)
		for (qsizetype i = 0; i < rebuilt.size(); ++i)
			setAttr(rebuilt[i], "seq", QString::number(i + 1));
	for (const El& d : children(slice, "dimension"))
		removeNode(d);
	for (const El& d : rebuilt)
		add(slice, d);
	return true;
}

bool applyTemplatePrompts(const El& templateRef, const Kvs& values)
{
	CiMap<El> prompts;
	for (const El& p : editablePrompts(templateRef, isSimplePrompt))
		prompts[attr(p, "name")] = p;
	noRepeats(values);
	bool changed = false;
	for (const auto& [k, v] : values)
	{
		const El p = prompts.value(k);
		if (!p)
			throw FormatError(QStringLiteral("'%1' is not a prompt of this template step (expected %2).").arg(k, prompts.keys().join(QStringLiteral(", "))));
		const QString now = v.trimmed();
		const El value = child(p, "value");
		if (valueOf(value).trimmed() == now)
			continue;
		if (now.isEmpty())
			removeNode(value);
		else if (value)
			setValue(value, now);
		else
			add(p, newElement(QStringLiteral("value"), {}, now));
		changed = true;
	}
	return changed;
}

QString only(const Kvs& values, const QString& key)
{
	noRepeats(values);
	QString found;
	for (const auto& [k, v] : values)
	{
		if (!same(k, key))
			throw FormatError(QStringLiteral("unknown key '%1' (expected %2).").arg(k, key));
		found = v.isNull() ? QStringLiteral("") : v;
	}
	if (found.isNull())
		throw FormatError(QStringLiteral("'%1 = …' is missing.").arg(key));
	return found.trimmed();
}

bool applySection(const El& rule, const SectionEntry& sec, const Kvs& values)
{
	if (sec.kind == QLatin1String("globalrange"))
		return applySlice(child(rule, "globalrange"), values);
	const El st = resolve(rule, sec.path);
	if (!st)
		throw FormatError(QStringLiteral("its step is no longer in the rule — pull again."));
	if (sec.kind == QLatin1String("loop"))
		return applySlice(child(child(child(child(st, "loop"), "test"), "expression"), "source"), values);
	if (sec.kind == QLatin1String("memberblock") || sec.kind == QLatin1String("if"))
	{
		const bool member = sec.kind == QLatin1String("memberblock");
		const QString value = only(values, member ? QStringLiteral("Member") : QStringLiteral("Test"));
		const El e = member ? propElement(child(st, "memberblock"), QStringLiteral("memberblock")) : child(child(child(child(st, "if"), "test"), "expression"), "user_inp");
		if (!e || valueOf(e).trimmed() == value)
			return false;
		setValue(e, value);
		return true;
	}
	if (sec.kind == QLatin1String("template"))
		return applyTemplatePrompts(child(st, "template_ref"), values);
	if (sec.kind == QLatin1String("templateslice"))
	{
		for (const El& p : editablePrompts(child(st, "template_ref"), isSlicePrompt))
			if (attr(p, "name") == sec.prompt)
				return applySlice(p, values);
		throw FormatError(QStringLiteral("the template step no longer has the prompt '%1' — pull again.").arg(sec.prompt));
	}
	return false;
}

} // namespace

bool isGraphical(const El& root) { return bool(child(ruleElement(root), "statement")); }
bool isGraphicalTemplate(const El& root, const QString& name) { return bool(child(templateElement(root, name), "statement")); }

QString ruleFolderOf(const QString& path)
{
	const QString dir = dirOf(path);
	return !dir.isEmpty() && isFile(join(dir, manifestName)) ? dir : QString();
}

bool isTemplateFolder(const QString& folder)
{
	const auto m = readManifest(folder);
	return m && m->isTemplate;
}

int extract(const El& root, const QString& rule, const QString& folder, const Log& log, const QStringList& cubeDimensions)
{
	return extractOwner(root, ruleElement(root), rule, folder, log, cubeDimensions, false);
}

int extractTemplate(const El& root, const QString& name, const QString& folder, const Log& log, const QStringList& cubeDimensions)
{
	return extractOwner(root, templateElement(root, name), name, folder, log, cubeDimensions, true);
}

std::function<bool(const QString&)> alwaysReadOnly()
{
	auto cache = std::make_shared<QHash<QString, std::optional<Manifest>>>();
	return [cache](const QString& file) {
		const QString dir = dirOf(file);
		auto it = cache->find(dir);
		if (it == cache->end())
			it = cache->insert(dir, readManifest(dir));
		if (!*it)
			return false;
		const QString name = nameOf(file);
		if ((*it)->isTemplate)
			return name != manifestName;
		const FileEntry* e = (*it)->file(name);
		return e && !e->editable;
	};
}

Applied apply(const QString& ruleXml, const QString& folder)
{
	Applied result;
	result.root = parseXml(ruleXml);
	const El rule = ruleElement(result.root);
	if (!rule)
		throw EpmException(QStringLiteral("The pulled rule XML has no <rule> element."));
	if (!isGraphical(result.root))
		throw EpmException(QStringLiteral("The pulled rule is not a graphical rule any more: pull again."));
	QString problem;
	const auto manifest = readManifest(folder, &problem);
	if (!manifest)
		throw EpmException(QStringLiteral("Could not read %1 in %2: %3. Pull again.").arg(manifestName, folder, problem));
	if (manifest->isTemplate)
		throw EpmException(QStringLiteral("'%1' is a template: templates are changed in Calculation Manager. "
			"Its values are set in the 00 - Rule.ini of the rules that use it.").arg(manifest->rule));
	result.textBefore = allText(rule);
	QStringList problems;
	for (const auto& [name, entry] : manifest->files)
	{
		const QString file = join(folder, name);
		El comp;
		for (const El& c : descendants(rule, "component"))
			if (attr(c, "id") == entry.componentId)
			{
				comp = c;
				break;
			}
		if (!comp)
		{
			problems.append(QStringLiteral("%1: its step (component %2) is no longer in the rule — pull again.").arg(name, entry.componentId));
			continue;
		}
		if (!isFile(file))
		{
			problems.append(name + QStringLiteral(" is missing: every step needs its file (restore it, or pull again)."));
			continue;
		}
		const QString text = readTextOrThrow(file);
		if (entry.type == QLatin1String("script"))
		{
			const El script = child(comp, "script");
			if (!script)
			{
				problems.append(name + QStringLiteral(": the step has no script in the pulled rule."));
				continue;
			}
			if (trimEnd(lf(text)) == trimEnd(lf(valueOf(script))))
				continue;
			const bool cdata = std::any_of(script->nodes.cbegin(), script->nodes.cend(), [](const El& n) { return n->kind == XNode::CData; });
			setValue(script, {});
			add(script, newText(lf(text), cdata ? XNode::CData : XNode::Text));
			result.changes.append(name);
			continue;
		}
		Formula edited;
		try { edited = Formula::parse(text); }
		catch (const FormatError& e)
		{
			problems.append(name + QStringLiteral(": ") + e.message());
			continue;
		}
		if (edited.key() == Formula::fromXml(comp).key())
			continue;
		if (!entry.editable)
		{
			problems.append(name + QStringLiteral(" is read only (edit this formula step in Calculation Manager)."));
			continue;
		}
		edited.toXml(comp);
		result.changes.append(name);
	}
	if (!manifest->sections.isEmpty())
	{
		const QString iniPath = join(folder, ruleIni);
		if (!isFile(iniPath))
			problems.append(ruleIni + QStringLiteral(" is missing (restore it, or pull again)."));
		else
			try
			{
				const CiMap<Kvs> ini = parseIni(readTextOrThrow(iniPath));
				for (const QString& extra : ini.keys())
					if (!manifest->section(extra))
						problems.append(QStringLiteral("%1: [%2] is not a section of this rule (steps are added in Calculation Manager).").arg(ruleIni, extra));
				for (const auto& [title, sec] : manifest->sections)
				{
					const Kvs* values = ini.find(title);
					if (!values)
					{
						problems.append(QStringLiteral("%1: section [%2] is missing.").arg(ruleIni, title));
						continue;
					}
					try
					{
						if (applySection(rule, sec, *values))
							result.changes.append(QStringLiteral("%1 [%2]").arg(ruleIni, title));
					}
					catch (const FormatError& e) { problems.append(QStringLiteral("%1 [%2]: %3").arg(ruleIni, title, e.message())); }
				}
			}
			catch (const FormatError& e) { problems.append(ruleIni + QStringLiteral(": ") + e.message()); }
	}
	for (const QString& f : filesUnder(folder, false))
		if (const QString n = nameOf(f); !manifest->file(n) && n != ruleIni && n != manifestName)
			result.ignored.append(n);
	if (!problems.isEmpty())
		throw EpmException(QStringLiteral("The graphical rule can't be deployed:\n\n• ") + problems.join(QStringLiteral("\n• ")));
	result.textAfter = allText(rule);
	return result;
}

QStringList stepFiles(const QString& folder)
{
	QStringList out;
	if (const auto m = readManifest(folder))
		for (const auto& [f, e] : m->files)
			out.append(join(folder, f));
	out.sort();
	return out;
}

} // namespace graphical

} // namespace calc
