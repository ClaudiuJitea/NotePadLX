// Runtime prompts and %Template(...) calls. GPL v3, see CalcStudioEPM.cpp.

#include "Rules.h"

#include <QHash>

#include <algorithm>
#include <climits>

namespace calc
{

// ---- the dictionary

QString VariableEntry::labelFor(const QString& type)
{
	static const Kvs labels { { QStringLiteral("member"), QStringLiteral("Member") }, { QStringLiteral("members"), QStringLiteral("Members") },
		{ QStringLiteral("str"), QStringLiteral("String") }, { QStringLiteral("str_as_num"), QStringLiteral("Numeric string") },
		{ QStringLiteral("integer"), QStringLiteral("Integer") }, { QStringLiteral("percent"), QStringLiteral("Percent") },
		{ QStringLiteral("date_as_num"), QStringLiteral("Date") } };
	for (const auto& [k, v] : labels)
		if (same(k, type))
			return v;
	return type;
}

const VariableSample* VariableEntry::sampleFor(const QString& planType) const
{
	for (const VariableSample& s : samples)
		if (same(s.planType, planType))
			return &s;
	return samples.isEmpty() ? nullptr : &samples.first();
}

const VariableEntry* VariableDictionary::find(const QString& name) const
{
	for (const VariableEntry& v : variables)
		if (same(v.name, name))
			return &v;
	return nullptr;
}

QString VariableDictionary::path(const QString& localFolder) { return join(localFolder, paths::calcManagerDir, QStringLiteral("variables.json")); }

void VariableDictionary::save(const QString& localFolder) const
{
	QJsonArray list;
	for (const VariableEntry& v : variables)
	{
		QJsonArray samples;
		for (const VariableSample& s : v.samples)
			samples.append(QJsonObject { { QStringLiteral("PlanType"), s.planType }, { QStringLiteral("DefinitionXml"), s.definitionXml }, { QStringLiteral("ReferenceXml"), s.referenceXml } });
		list.append(QJsonObject { { QStringLiteral("Name"), v.name }, { QStringLiteral("Type"), v.type }, { QStringLiteral("Dimension"), v.dimension },
			{ QStringLiteral("PromptText"), v.promptText }, { QStringLiteral("UsedBy"), v.usedBy }, { QStringLiteral("UsedIn"), QJsonArray::fromStringList(v.usedIn) },
			{ QStringLiteral("PlanTypes"), QJsonArray::fromStringList(v.planTypes) }, { QStringLiteral("Samples"), samples } });
	}
	writeJson(path(localFolder), QJsonDocument(QJsonObject { { QStringLiteral("GeneratedUtc"), generated.toString(Qt::ISODate) }, { QStringLiteral("Variables"), list } }));
}

static QStringList stringList(const QJsonValue& v)
{
	QStringList out;
	for (const QJsonValue& s : v.toArray())
		out.append(s.toString());
	return out;
}

std::optional<VariableDictionary> VariableDictionary::loadOrRebuild(const QString& localFolder)
{
	if (blank(localFolder))
		return {};
	const QJsonObject o = readJson(path(localFolder)).object();
	if (o.value(QLatin1String("Variables")).isArray())
	{
		VariableDictionary d;
		d.generated = QDateTime::fromString(o.value(QLatin1String("GeneratedUtc")).toString(), Qt::ISODate);
		for (const QJsonValue& item : o.value(QLatin1String("Variables")).toArray())
		{
			const QJsonObject v = item.toObject();
			VariableEntry e { v.value(QLatin1String("Name")).toString(), v.value(QLatin1String("Type")).toString(), v.value(QLatin1String("Dimension")).toString(),
				v.value(QLatin1String("PromptText")).toString(), v.value(QLatin1String("UsedBy")).toInt(), stringList(v.value(QLatin1String("UsedIn"))),
				stringList(v.value(QLatin1String("PlanTypes"))), {} };
			for (const QJsonValue& s : v.value(QLatin1String("Samples")).toArray())
				e.samples.append({ s.toObject().value(QLatin1String("PlanType")).toString(), s.toObject().value(QLatin1String("DefinitionXml")).toString(),
					s.toObject().value(QLatin1String("ReferenceXml")).toString() });
			d.variables.append(e);
		}
		return d;
	}
	const QString resources = paths::resources(localFolder);
	if (!isDir(resources))
		return {};
	VariableDictionaryBuilder b;
	for (const QString& f : filesUnder(resources))
		b.addFile(f, paths::fromFileName(nameOf(f)));
	VariableDictionary built = b.build();
	try { built.save(localFolder); }
	catch (const EpmException&) {} // still usable
	return built;
}

void VariableDictionaryBuilder::addFile(const QString& file, const QString& artifact)
{
	try { add(loadXml(file), artifact); }
	catch (const EpmException&) {}
}

void VariableDictionaryBuilder::add(const El& root, const QString& artifact)
{
	const Els references = descendants(root, "variable_reference");
	for (const El& def : children(child(root, "variables"), "variable"))
	{
		const QString name = attr(def, "name");
		if (blank(name))
			continue;
		Acc& acc = _vars[name];
		const QString type = attr(def, "type"), planType = QStringLiteral("") + propOrNull(def, QStringLiteral("plantype"));
		++acc.types[type];
		if (!acc.byType.contains(type))
			acc.byType[type] = { propOrNull(def, QStringLiteral("dimension")), propOrNull(def, QStringLiteral("prompt_text")) };
		if (!planType.isEmpty())
			acc.planTypes.add(planType);
		if (!acc.samples.contains(planType))
			for (const El& r : references)
				if (same(attr(r, "name"), name))
				{
					acc.samples[planType] = { planType, toXml(def), toXml(r) };
					break;
				}
	}
	for (const El& r : references)
		if (const QString name = attr(r, "name"); !blank(name))
			_vars[name].usedIn.add(artifact);
}

VariableDictionary VariableDictionaryBuilder::build() const
{
	VariableDictionary d;
	d.generated = QDateTime::currentDateTimeUtc();
	for (const auto& [name, a] : _vars)
	{
		QString type;
		int most = 0;
		for (const auto& [t, n] : a.types)
			if (n > most)
			{
				most = n;
				type = t;
			}
		const auto [dimension, prompt] = a.byType.value(type);
		VariableEntry e { name, type, dimension, prompt, int(a.usedIn.size()), sortedCi(a.usedIn.items()), sortedCi(a.planTypes.items()), {} };
		for (const auto& [p, s] : a.samples)
			e.samples.append(s);
		d.variables.append(e);
	}
	std::stable_sort(d.variables.begin(), d.variables.end(), [](const VariableEntry& a, const VariableEntry& b) { return a.name.compare(b.name, Qt::CaseInsensitive) < 0; });
	return d;
}

// ---- references in a script

static const QRegularExpression& headerRx()
{
	static const QRegularExpression r = rx("/\\*\\s*RTPS:(.*?)\\*/", QRegularExpression::DotMatchesEverythingOption);
	return r;
}
static const QRegularExpression& tokenRx()
{
	static const QRegularExpression r = rx("\\{(\\w+)\\}");
	return r;
}

static QStringList tokens(const QString& s)
{
	QStringList out;
	for (auto it = tokenRx().globalMatch(s); it.hasNext();)
		out.append(it.next().captured(1));
	return out;
}

CiSet referencedNames(const QString& script, bool groovy)
{
	if (!groovy)
		return CiSet(tokens(script));
	static const QRegularExpression use = rx("\\brtps\\s*\\.\\s*(\\w+)");
	CiSet names;
	for (auto it = headerRx().globalMatch(script); it.hasNext();)
		for (const QString& t : tokens(it.next().captured(1)))
			names.add(t);
	for (auto it = use.globalMatch(script); it.hasNext();)
		names.add(it.next().captured(1));
	return names;
}

namespace rtpsHeader
{
QStringList names(const QString& script)
{
	const QRegularExpressionMatch m = headerRx().match(script);
	return m.hasMatch() ? tokens(m.captured(1)) : QStringList();
}

std::optional<Edit> planAdd(const QString& script, const QString& name, const QString& eol)
{
	const QRegularExpressionMatch m = headerRx().match(script);
	if (!m.hasMatch())
		return Edit { 0, 0, QStringLiteral("/*RTPS: {") + name + QStringLiteral("} */") + eol };
	QStringList all = tokens(m.captured(1));
	if (containsCi(all, name))
		return {};
	all.append(name);
	return Edit { m.capturedStart(), m.capturedEnd(), QStringLiteral("/*RTPS: {") + all.join(QStringLiteral("} {")) + QStringLiteral("} */") };
}
} // namespace rtpsHeader

static El ruleNamed(const El& root, const QString& name)
{
	const Els rules = children(child(root, "rules"), "rule");
	for (const El& r : rules)
		if (same(attr(r, "name"), name))
			return r;
	return rules.isEmpty() ? El() : rules.first();
}

QList<RuntimePrompt> promptsOf(const QString& ruleXml, const QString& ruleName)
{
	QList<RuntimePrompt> out;
	El root;
	try { root = parseXml(ruleXml); }
	catch (const EpmException&) { return out; }
	Els refs = children(child(ruleNamed(root, ruleName), "variable_references"), "variable_reference");
	const auto seq = [](const El& e) {
		bool ok = false;
		const int n = propOrNull(e, QStringLiteral("seq")).toInt(&ok);
		return ok ? n : INT_MAX;
	};
	std::stable_sort(refs.begin(), refs.end(), [&](const El& a, const El& b) { return seq(a) < seq(b); });
	for (const El& r : refs)
	{
		RuntimePrompt p;
		p.name = attr(r, "name");
		if (blank(p.name))
			continue;
		El def;
		for (const El& v : children(child(root, "variables"), "variable"))
			if (!def && same(attr(v, "name"), p.name))
				def = v;
		p.type = attr(def, "type");
		p.dimension = propOrNull(def, QStringLiteral("dimension"));
		p.text = propOrNull(def, QStringLiteral("prompt_text"));
		if (p.text.isNull())
			p.text = p.name;
		p.hidden = same(propOrNull(r, QStringLiteral("hidden")), QStringLiteral("true"));
		for (const QString& v : { propOrNull(r, QStringLiteral("value")), valueOf(child(def, "value")), propOrNull(r, QStringLiteral("validation_value")) })
			if (blank(p.defaultValue))
				p.defaultValue = v;
		out.append(p);
	}
	return out;
}

// ---- the calls of templates

namespace
{

struct Call { qsizetype start = 0, end = 0; QString name, application, planType; bool noPrompts = true; };

qsizetype matchingParen(const QString& s, qsizetype open)
{
	int depth = 0;
	bool quoted = false;
	for (qsizetype i = open; i < s.size(); ++i)
	{
		const QChar c = s[i];
		if (c == QLatin1Char('"'))
			quoted = !quoted;
		else if (quoted)
			continue;
		else if (c == QLatin1Char('('))
			++depth;
		else if (c == QLatin1Char(')') && --depth == 0)
			return i;
	}
	return -1;
}

QString argument(const char* name, const QString& args)
{
	const QRegularExpressionMatch m = rx(QStringLiteral("\\b%1\\s*:=\\s*\"([^\"]*)\"").arg(QLatin1String(name)), QRegularExpression::CaseInsensitiveOption).match(args);
	return m.hasMatch() ? QStringLiteral("") + m.captured(1) : QString();
}

bool withoutPrompts(const QString& args)
{
	const QRegularExpressionMatch m = rx("\\bdtps\\s*:=\\s*\\(", QRegularExpression::CaseInsensitiveOption).match(args);
	if (!m.hasMatch())
		return true;
	const qsizetype open = m.capturedEnd() - 1, close = matchingParen(args, open);
	return blank(close < 0 ? args.mid(open + 1) : args.mid(open + 1, close - open - 1));
}

QList<Call> findCalls(const QString& text)
{
	static const QLatin1String callStart("%Template(");
	QList<Call> out;
	for (qsizetype i = 0; i < text.size();)
	{
		if (text[i] == QLatin1Char('/') && i + 1 < text.size() && text[i + 1] == QLatin1Char('*'))
		{
			const qsizetype close = text.indexOf(QLatin1String("*/"), i + 2);
			i = close < 0 ? text.size() : close + 2;
			continue;
		}
		if (text[i] == QLatin1Char('%') && QStringView(text).mid(i).startsWith(callStart, Qt::CaseInsensitive))
		{
			const qsizetype open = i + callStart.size(), end = matchingParen(text, open - 1);
			if (end < 0)
			{
				i = open;
				continue;
			}
			const QString args = text.mid(open, end - open);
			out.append({ i, end + 1, argument("name", args), argument("application", args), argument("plantype", args), withoutPrompts(args) });
			i = end + 1;
			continue;
		}
		++i;
	}
	return out;
}

struct Loaded { QString script, problem; };

Loaded loadSimple(const QString& localFolder, const Call& c)
{
	if (blank(localFolder))
		return { {}, QStringLiteral("no local folder is configured, so the template can't be read") };
	const QString path = join(join(join(join(paths::resources(localFolder), paths::planningDir, c.application), c.planType), QStringLiteral("Templates")), paths::toFileName(c.name));
	if (!isFile(path))
		return { {}, QStringLiteral("the template was not found locally (run 'Pull Calculations' to fetch it)") };
	El root;
	try { root = loadXml(path); }
	catch (const EpmException& e) { return { {}, QStringLiteral("the pulled template could not be read: ") + e.message() }; }
	const Els all = descendants(root, "template", true);
	El t = all.isEmpty() ? El() : all.first();
	for (const El& x : all)
		if (same(attr(x, "name"), c.name))
		{
			t = x;
			break;
		}
	if (!t)
		return { {}, QStringLiteral("the pulled file holds no template definition") };
	if (!descendants(t, "template_prompt").isEmpty())
		return { {}, QStringLiteral("the template declares design-time prompts (DTPs)") };
	if (!descendants(t, "component").isEmpty() || !descendants(t, "statement").isEmpty())
		return { {}, QStringLiteral("it is a graphical template (components / conditions)") };
	const Els scripts = descendants(t, "script");
	if (scripts.size() != 1 || scripts.first()->parent != t.get())
		return { {}, QStringLiteral("the template is not a single plain script") };
	return { valueOf(scripts.first()), {} };
}

struct Expander
{
	QString localFolder;
	TemplateExpansion result;
	CiMap<Loaded> cache;
	QStringList chain;

	QString expand(const QString& text, bool top)
	{
		QString out;
		qsizetype at = 0;
		for (const Call& c : findCalls(text))
		{
			out += QStringView(text).mid(at, c.start - at);
			at = c.end;
			const int line = top ? int(text.left(c.start).count(QLatin1Char('\n'))) + 1 : 0;
			const QString key = QStringLiteral("%1.%2.%3").arg(c.application, c.planType, c.name);
			QString shown = c.name.isNull() ? QStringLiteral("(unnamed)") : c.name, problem, body;
			if (c.name.isNull() || c.application.isNull() || c.planType.isNull())
				problem = QStringLiteral("could not read the template's name, application and plan type");
			else if (!c.noPrompts)
				problem = QStringLiteral("it is called with design-time prompts (DTPs)");
			else if (chain.size() >= 10 || containsCi(chain, key))
				problem = QStringLiteral("templates call each other in a loop");
			else
			{
				if (!cache.contains(key))
					cache[key] = loadSimple(localFolder, c);
				const Loaded t = cache.value(key);
				problem = t.problem;
				if (problem.isNull())
				{
					chain.append(key);
					body = expand(t.script, false);
					chain.removeLast();
				}
			}
			if (!problem.isNull())
			{
				if (!top)
					shown += QStringLiteral(" (called from template '%1')").arg(chain.last().section(QLatin1Char('.'), -1));
				if (std::none_of(result.issues.cbegin(), result.issues.cend(), [&](const TemplateIssue& i) { return i.name == shown && i.reason == problem && i.line == line; }))
					result.issues.append({ shown, line, problem });
				out += QStringView(text).mid(c.start, c.end - c.start);
				continue;
			}
			if (!containsCi(result.inlined, key))
				result.inlined.append(key);
			// as EPM writes an inlined template
			body = lf(body);
			if (body.endsWith(QLatin1Char('\n')))
				body.chop(1);
			if (!body.endsWith(QLatin1Char('\n')))
				body += QLatin1Char('\n');
			out += QStringLiteral("/* Start Template:") + key + QStringLiteral("*/\n") + body + QStringLiteral("/* End Template:") + key + QStringLiteral("*/\n");
		}
		return out + text.mid(at);
	}
};

} // namespace

TemplateExpansion expandTemplates(const QString& localFolder, const QString& script)
{
	Expander e;
	e.localFolder = localFolder;
	e.result.script = QStringLiteral("") + e.expand(script, true);
	return e.result;
}

bool hasTemplateCalls(const QString& script) { return !findCalls(script).isEmpty(); }

DeployPlan DeployPlan::create(const QString& localFolder, const QString& content, DeployMethod method)
{
	DeployPlan plan;
	plan.content = content;
	plan.requested = method;
	if (method != DeployMethod::CmAndHp)
		return plan;
	const TemplateExpansion x = expandTemplates(localFolder, package::resolveScript(content));
	if (x.issues.isEmpty())
	{
		plan.planningScript = x.script.isNull() ? QStringLiteral("") : x.script;
		plan.inlinedTemplates = x.inlined;
		return plan;
	}
	// a line per template and reason, with the lines it is called from
	QList<TemplateIssue> seen;
	for (const TemplateIssue& i : x.issues)
	{
		if (std::any_of(seen.cbegin(), seen.cend(), [&](const TemplateIssue& s) { return s.name == i.name && s.reason == i.reason; }))
			continue;
		seen.append(i);
		QStringList lines;
		for (const TemplateIssue& o : x.issues)
			if (o.name == i.name && o.reason == i.reason && o.line > 0 && !lines.contains(QString::number(o.line)))
				lines.append(QString::number(o.line));
		const QString where = lines.isEmpty() ? QString() : (lines.size() == 1 ? QStringLiteral(" (line ") : QStringLiteral(" (lines ")) + lines.join(QStringLiteral(", ")) + QLatin1Char(')');
		plan.planningBlockers.append(QStringLiteral("'%1'%2 — %3").arg(i.name, where, i.reason));
	}
	return plan;
}

DeployPlan DeployPlan::forGraphical(const QString& ruleXml)
{
	DeployPlan p;
	p.content = QStringLiteral("(graphical rule)");
	p.ruleXml = ruleXml;
	return p;
}

DeployPlan DeployPlan::forRuleSet(const QString& xml)
{
	DeployPlan p;
	p.content = QStringLiteral("(RuleSet)");
	p.ruleXml = xml;
	p.isRuleSet = true;
	return p;
}

} // namespace calc
