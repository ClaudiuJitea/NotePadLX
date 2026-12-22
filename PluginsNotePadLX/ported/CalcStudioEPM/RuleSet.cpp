// RuleSets as .ini files, and their assembly for the deployment. GPL v3, see CalcStudioEPM.cpp.

#include "Rules.h"

#include <algorithm>
#include <climits>

namespace calc::ruleSet
{

namespace
{

struct Field { const char* key; const char* prop; bool isBool; bool onlyWhenSet = false; };
using Fields = QList<Field>;

const Fields setFields { { "Description", "description", false }, { "Merge variables", "mergeVars", true }, { "Run in parallel", "parallel", true },
	{ "Display label", "display_label", false, true } };
const Fields variableFields { { "Hidden", "hidden", true }, { "Value", "value", false }, { "Use as override value", "useAsOverrideValue", true },
	{ "Validation value", "validation_value", false } };
const QStringList setHidden { QStringLiteral("application"), QStringLiteral("seeded") };
const QStringList variableHidden { QStringLiteral("application"), QStringLiteral("plantype"), QStringLiteral("rule_name"), QStringLiteral("rule"),
	QStringLiteral("seq"), QStringLiteral("seq_index"), QStringLiteral("type"), QStringLiteral("hasvalue") };

QString p(const El& e, const char* name) { return prop(e, QString::fromLatin1(name)); }
El pe(const El& e, const char* name) { return propElement(e, QString::fromLatin1(name)); }

QString effective(const El& owner, const Field& f)
{
	const El e = pe(owner, f.prop);
	return e ? valueOf(e) : f.isBool ? QStringLiteral("false") : QStringLiteral("");
}

bool isField(const Fields& fields, const QString& prop)
{
	return std::any_of(fields.cbegin(), fields.cend(), [&](const Field& f) { return prop == QLatin1String(f.prop); });
}

QStringList rows(const El& owner, const Fields& fields, const QStringList& hidden)
{
	Kvs list;
	for (const Field& f : fields)
		if (!f.onlyWhenSet || pe(owner, f.prop))
			list.append({ QString::fromLatin1(f.key), effective(owner, f) });
	for (const El& e : children(owner, "property"))
		if (const QString n = attr(e, "name"); !hidden.contains(n) && !isField(fields, n))
			list.append({ n, valueOf(e) });
	qsizetype width = 0;
	for (const auto& [k, v] : list)
		width = std::max(width, k.size());
	QStringList out;
	for (const auto& [k, v] : list)
		out.append(trimEnd(k.leftJustified(int(width)) + QStringLiteral(" = ") + v));
	return out;
}

QList<std::pair<QString, El>> variableSections(const El& set)
{
	const Els refs = children(child(set, "variable_references"), "variable_reference");
	CiSet used({ QStringLiteral("RuleSet") });
	QList<std::pair<QString, El>> out;
	for (const El& r : refs)
	{
		const QString name = attr(r, "name");
		const auto n = std::count_if(refs.cbegin(), refs.cend(), [&](const El& x) { return same(attr(x, "name"), name); });
		const QString section = n > 1 ? name + QStringLiteral(" · ") + p(r, "rule_name") : name;
		QString unique = section;
		for (int i = 2; !used.add(unique); ++i)
			unique = QStringLiteral("%1 #%2").arg(section).arg(i);
		out.append({ unique, r });
	}
	return out;
}

Els steps(const El& set)
{
	Els s = children(set, "step");
	const auto seq = [](const El& e) {
		bool ok = false;
		const int n = attr(e, "seq").toInt(&ok);
		return ok ? n : INT_MAX;
	};
	std::stable_sort(s.begin(), s.end(), [&](const El& a, const El& b) { return seq(a) < seq(b); });
	return s;
}

QString problemsText(const QStringList& problems) { return QStringLiteral("The RuleSet can't be deployed:\n\n• ") + problems.join(QStringLiteral("\n• ")); }
QString show(const QString& v) { return v.isEmpty() ? QStringLiteral("(none)") : v; }

void setProp(const El& owner, const QString& name, const QString& value, bool removeWhenEmpty)
{
	El e = propElement(owner, name);
	if (removeWhenEmpty && value.isEmpty())
	{
		removeNode(e);
		return;
	}
	if (e)
	{
		setValue(e, value);
		return;
	}
	e = newElement(QStringLiteral("property"), { { QStringLiteral("name"), name } }, value);
	const Els all = children(owner, "property");
	El after;
	for (const El& x : all) // sorted by name
		if (attr(x, "name") < name)
			after = x;
	if (after)
		insertAfter(after, e);
	else if (!all.isEmpty())
		insertBefore(all.first(), e);
	else
		addFirst(owner, e);
}

void applyRows(const El& owner, const Kvs& given, const Fields& fields, const QStringList& hidden, const QString& section, QStringList& changes, QStringList& problems,
	const QString& file)
{
	QStringList raw, expected;
	for (const Field& f : fields)
		if (!f.onlyWhenSet || pe(owner, f.prop))
			expected.append(QString::fromLatin1(f.key));
	for (const El& e : children(owner, "property"))
		if (const QString n = attr(e, "name"); !hidden.contains(n) && !isField(fields, n))
			raw.append(n);
	expected += raw;
	const QString where = QStringLiteral("%1 [%2]: ").arg(file, section);
	for (const QString& k : repeatedKeys(given))
		problems.append(where + QStringLiteral("'%1' appears more than once.").arg(k));
	for (const auto& [key, text] : given)
	{
		const Field* field = nullptr;
		for (const Field& f : fields)
			if (same(QString::fromLatin1(f.key), key) && (!f.onlyWhenSet || pe(owner, f.prop)))
				field = &f;
		QString name;
		if (field)
			name = QString::fromLatin1(field->prop);
		else
			for (const QString& n : raw)
				if (name.isNull() && same(n, key))
					name = n;
		if (name.isNull())
		{
			problems.append(where + QStringLiteral("unknown key '%1' (expected %2).").arg(key, expected.join(QStringLiteral(", "))));
			continue;
		}
		QString value = text.trimmed();
		if (field && field->isBool)
		{
			value = value.toLower();
			if (value != QLatin1String("true") && value != QLatin1String("false"))
			{
				problems.append(where + QStringLiteral("%1 must be true or false, not '%2'.").arg(key, text));
				continue;
			}
		}
		const QString before = field ? effective(owner, *field) : prop(owner, name);
		if (value == before)
			continue;
		setProp(owner, name, value, field && !field->isBool);
		changes.append(QStringLiteral("[%1] %2: %3 → %4").arg(section, field ? QString::fromLatin1(field->key) : name, show(before), show(value)));
	}
}

// ---- putting a RuleSet together

struct Member { QString name, planType, newId; El rule, source; };
struct SetDefinition { QString name, newId; El def, source; };

Els rulesOf(const El& root) { return children(child(root, "rules"), "rule"); }
QString planTypeOf(const El& rule, const QString& fallback)
{
	const QString t = p(rule, "plantype");
	return t.isEmpty() ? fallback : t;
}

using Namer = std::function<QString(const QString&)>;
Namer ruleNamer(const El& root)
{
	QHash<QString, QString> names;
	for (const El& r : rulesOf(root))
		if (const QString id = attr(r, "id"); !names.contains(id))
			names.insert(id, attr(r, "name"));
	return [names](const QString& id) { return names.contains(id) ? names.value(id) : QLatin1Char('#') + id; };
}

QString variableKey(const El& v, const Namer& name)
{
	const El rule = pe(v, "rule");
	return QStringList { attr(v, "name"), p(v, "application"), p(v, "plantype"), p(v, "scope"), rule ? name(valueOf(rule)) : QString() }.join(QLatin1Char('|'));
}

El deployObject(const El& root, const char* type, const QString& name)
{
	for (const El& d : children(child(root, "deployobjects"), "deployobject"))
		if (attr(d, "obj_type") == QLatin1String(type) && same(attr(d, "name"), name))
			return d;
	return {};
}

QString undeployedNote(const QString& appDir, const Member& m, const QString& deployedPath)
{
	const QString deployed = readText(deployedPath);
	if (appDir.isNull() || deployed.isNull())
		return {};
	for (const char* ext : { ".csc", ".js" })
	{
		const QString file = join(join(join(appDir, m.planType), QStringLiteral("Rules")), paths::toFileName(m.name) + QString::fromLatin1(ext));
		if (isFile(file))
			return package::hasUndeployedChanges(readText(file), deployed)
				? QStringLiteral("'%1' has saved changes that aren't deployed: the RuleSet runs its deployed version.").arg(m.name) : QString();
	}
	return {};
}

struct Assembler
{
	QString localFolder, app, iniFolder, appDir;
	Assembled result;
	QStringList problems;
	QList<SetDefinition> sets;
	QList<Member> members;
	Els variables;
	CiMap<QString> idByKey;
	QHash<XNode*, QHash<QString, QString>> maps;

	Member* find(const QString& rule, const QString& planType)
	{
		for (Member& m : members)
			if (same(m.name, rule) && (planType.isNull() || same(m.planType, planType)))
				return &m;
		return nullptr;
	}

	// its own deployed file when it was pulled, else the copy inside the file that calls it; then the rules it calls
	void addRule(const QString& name, const QString& planType, const El& embeddedIn, const El& embedded, const QString& calledBy)
	{
		if (find(name, planType))
			return;
		const QString path = package::deployedRulePath(localFolder, { app, planType, name });
		El source, rule;
		if (isFile(path))
		{
			source = loadXml(path);
			for (const El& r : rulesOf(source))
				if (!rule && same(attr(r, "name"), name))
					rule = r;
		}
		if (!rule)
		{
			source = embeddedIn;
			rule = embedded;
		}
		if (!rule)
		{
			problems.append(QStringLiteral("Rule '%1' (%2) isn't in the last pull — pull again.").arg(name, planType));
			return;
		}
		const Member m { attr(rule, "name"), planType.isNull() ? QStringLiteral("") : planType, {}, rule, source };
		members.append(m);
		result.rules.append(QStringLiteral("%1 (%2)").arg(m.name, planType) + (calledBy.isNull() ? QString() : QStringLiteral(" — called by ") + calledBy));
		if (source != embeddedIn || !embeddedIn)
			if (const QString note = undeployedNote(appDir, m, path); !note.isEmpty())
				result.notes.append(note);
		for (const El& other : rulesOf(source))
			if (other != rule)
				addRule(attr(other, "name"), planTypeOf(other, planType), source, other, m.name);
	}

	void addSet(const QString& name)
	{
		for (const SetDefinition& s : sets) // repeats and loops
			if (same(s.name, name))
				return;
		const QString pulled = pulledPath(localFolder, app, name);
		if (!isFile(pulled))
		{
			problems.append(QStringLiteral("RuleSet '%1' isn't in the last pull — pull again.").arg(name));
			return;
		}
		const El source = loadXml(pulled), def = definition(source, name);
		if (!def)
		{
			problems.append(QStringLiteral("RuleSet '%1': its pulled file has no definition — pull again.").arg(name));
			return;
		}
		const SetDefinition set { attr(def, "name"), {}, clone(def), source };
		sets.append(set);
		result.ruleSets.append(set.name);
		const QString ini = join(iniFolder, paths::toFileName(set.name) + iniSuffix);
		if (isFile(ini))
		{
			try { result.changes += applyIni(set.def, readTextOrThrow(ini), nameOf(ini)); }
			catch (const EpmException& e) { problems.append(QString(e.message()).remove(problemsText({})).replace(QStringLiteral("\n• "), QStringLiteral("\n  "))); }
		}
		else
			result.notes.append(QStringLiteral("%1 wasn't found: '%2' keeps the settings of the last pull.").arg(nameOf(ini), set.name));
		for (const El& step : steps(set.def))
		{
			const QString stepName = attr(step, "name"), stepApp = p(step, "application");
			if (attr(step, "type") == QLatin1String("ruleset"))
				addSet(stepName);
			else if (!stepApp.isEmpty() && !same(stepApp, app))
				problems.append(QStringLiteral("'%1' runs '%2' of application %3; only rules of %4 can be put together here.").arg(set.name, stepName, stepApp, app));
			else
				addRule(stepName, p(step, "plantype"), {}, {}, {});
		}
	}

	QString newRuleId(const El& source, const QString& old)
	{
		for (const El& r : rulesOf(source))
			if (attr(r, "id") == old)
			{
				const QString type = p(r, "plantype");
				Member* m = type.isEmpty() ? nullptr : find(attr(r, "name"), type);
				if (!m)
					m = find(attr(r, "name"), {});
				return m ? m->newId : old;
			}
		return old;
	}

	void remapRule(const El& e, const El& source)
	{
		if (const El r = pe(e, "rule"))
			setValue(r, newRuleId(source, valueOf(r)));
	}

	QString newVariableId(const El& source, const QString& old)
	{
		QHash<QString, QString>& map = maps[source.get()];
		if (const auto it = map.constFind(old); it != map.cend())
			return *it;
		El v;
		for (const El& x : children(child(source, "variables")))
			if (attr(x, "id") == old)
			{
				v = x;
				break;
			}
		if (!v)
			return old; // dangling in EPM's own file too
		const QString key = variableKey(v, ruleNamer(source));
		QString id = idByKey.value(key);
		if (id.isEmpty())
		{
			id = QString::number(variables.size() + 1);
			const El copy = clone(v);
			setAttr(copy, "id", id);
			remapRule(copy, source);
			variables.append(copy);
			idByKey[key] = id;
		}
		map.insert(old, id);
		return id;
	}

	void remapVariables(const El& e, const El& source)
	{
		for (const El& r : descendants(e, "variable_reference"))
		{
			setAttr(r, "id", newVariableId(source, attr(r, "id")));
			remapRule(r, source);
		}
	}
};

El section(const char* name, Els items, bool byName)
{
	if (byName)
		std::stable_sort(items.begin(), items.end(), [](const El& a, const El& b) { return attr(a, "name").compare(attr(b, "name"), Qt::CaseInsensitive) < 0; });
	const El e = newElement(QString::fromLatin1(name));
	for (const El& i : items)
		add(e, i);
	return e;
}

QMap<QString, QString> canonical(const El& root)
{
	QMap<QString, QString> out;
	const Namer name = ruleNamer(root);
	QHash<QString, QString> keys;
	for (const El& v : children(child(root, "variables")))
		if (!keys.contains(attr(v, "id")))
			keys.insert(attr(v, "id"), variableKey(v, name));
	const auto clean = [&](const El& e, bool withSteps) {
		const El c = clone(e);
		setAttr(c, "id", {});
		for (const El& v : descendants(c, nullptr, true))
		{
			if (v->name == QLatin1String("variable_reference"))
				setAttr(v, "id", keys.contains(attr(v, "id")) ? keys.value(attr(v, "id")) : QLatin1Char('?') + attr(v, "id"));
			else if (v->name == QLatin1String("template_ref"))
				setAttr(v, "id", {});
			if (v->name == QLatin1String("variable_reference") || v->name == QLatin1String("variable"))
				if (const El r = pe(v, "rule"))
					setValue(r, name(valueOf(r)));
		}
		if (withSteps)
			for (const El& s : children(c, "step"))
			{
				setAttr(s, "id", {});
				setAttr(s, "name", attr(s, "name").toUpper());
			}
		return toXml(c);
	};
	for (const El& v : children(child(root, "variables")))
		out[QStringLiteral("variable '%1'").arg(variableKey(v, name))] = clean(v, false);
	for (const El& r : rulesOf(root))
		out[QStringLiteral("rule '%1'").arg(attr(r, "name"))] = clean(r, false);
	for (const El& t : children(child(root, "templates"), "template"))
		out[QStringLiteral("template '%1'").arg(attr(t, "name"))] = clean(t, false);
	for (const El& s : children(child(root, "rulesets"), "ruleset"))
		out[QStringLiteral("RuleSet '%1'").arg(attr(s, "name"))] = clean(s, true);
	for (const El& d : children(child(root, "deployobjects"), "deployobject"))
	{
		const El c = clone(d);
		setAttr(c, "obj_id", {});
		out[QStringLiteral("deploy object %1 '%2' %3").arg(attr(d, "obj_type"), attr(d, "name"), attr(d, "plantype"))] = toXml(c);
	}
	return out;
}

} // namespace

bool isIni(const QString& path) { return path.endsWith(iniSuffix, Qt::CaseInsensitive); }

QString pulledPath(const QString& localFolder, const QString& app, const QString& name)
{
	return join(join(join(paths::resources(localFolder), paths::planningDir, app), folderName), paths::toFileName(name));
}

std::pair<QString, QString> parseIniPath(const QString& path)
{
	const QString dir = dirOf(path), file = nameOf(path);
	if (!isIni(file) || !same(nameOf(dir), folderName))
		throw EpmException(QStringLiteral("'%1' is not a RuleSet file (…/Planning/{application}/RuleSets/{name}%2).").arg(file, iniSuffix));
	return { nameOf(dirOf(dir)), paths::fromFileName(file.chopped(iniSuffix.size())) };
}

El definition(const El& root, const QString& name)
{
	for (const El& r : children(child(root, "rulesets"), "ruleset"))
		if (same(attr(r, "name"), name))
			return r;
	return {};
}

QString toIni(const El& root, const QString& name)
{
	const El set = definition(root, name);
	if (!set)
		throw EpmException(QStringLiteral("the file has no RuleSet '%1'.").arg(name));
	QStringList lines {
		QStringLiteral("; %1 — RuleSet · %2").arg(attr(set, "name"), p(set, "application")),
		QStringLiteral("; A RuleSet runs existing rules: edit them in their own files. Here you change the RuleSet's"),
		QStringLiteral("; settings and its runtime prompts. Which rules it runs, and their order, change in"),
		QStringLiteral("; Calculation Manager."),
		QStringLiteral("; Deploy (from this file) puts the RuleSet together from the deployed version of each rule it"),
		QStringLiteral("; runs and sends it to Calculation Manager only: deploy it to Planning from Calculation Manager."),
		QStringLiteral(";"),
		QStringLiteral("; Runs, in this order%1:").arg(p(set, "parallel") == QLatin1String("true") ? QStringLiteral(" (in parallel)") : QString()),
	};
	for (const El& step : steps(set))
	{
		const bool isSet = attr(step, "type") == QLatin1String("ruleset");
		QString shown = attr(step, "name");
		for (const El& e : children(child(root, isSet ? "rulesets" : "rules")))
			if (same(attr(e, "name"), shown))
			{
				shown = attr(e, "name");
				break;
			}
		const QString type = p(step, "plantype");
		lines.append(QStringLiteral(";  %1  %2  %3").arg(attr(step, "seq").rightJustified(3), (isSet ? QStringLiteral("RuleSet") : QStringLiteral("Rule")).leftJustified(7), shown)
			+ (type.isEmpty() ? QString() : QStringLiteral("  · ") + type));
	}
	lines << QString() << QStringLiteral("[RuleSet]");
	lines += rows(set, setFields, setHidden);
	lines << QString();
	const auto sections = variableSections(set);
	if (!sections.isEmpty())
		lines << QStringLiteral("; Runtime prompts. Hidden, Use as override value: true or false. Value, Validation value: as")
			  << QStringLiteral("; Calculation Manager shows them (member names in \"quotes\"); empty = none.") << QString();
	for (const auto& [title, ref] : sections)
	{
		const QString type = p(ref, "plantype");
		lines << QLatin1Char('[') + title + QLatin1Char(']');
		lines << QStringLiteral("; Scope: %1 · from rule %2").arg(type.isEmpty() ? QStringLiteral("Application") : QStringLiteral("Cube ") + type, p(ref, "rule_name"));
		lines += rows(ref, variableFields, variableHidden);
		lines << QString();
	}
	return lines.join(QLatin1Char('\n'));
}

QStringList applyIni(const El& def, const QString& text, const QString& file)
{
	CiMap<Kvs> ini;
	try { ini = parseIni(text); }
	catch (const FormatError& e) { throw EpmException(file + QStringLiteral(": ") + e.message()); }
	QStringList problems, changes;
	const auto sections = variableSections(def);
	CiSet known({ QStringLiteral("RuleSet") });
	for (const auto& [title, ref] : sections)
		known.add(title);
	for (const QString& extra : ini.keys())
		if (!known.contains(extra))
			problems.append(QStringLiteral("%1: [%2] is not a runtime prompt of this RuleSet (they come from its rules; change them in Calculation Manager).").arg(file, extra));
	if (const Kvs* r = ini.find(QStringLiteral("RuleSet")))
		applyRows(def, *r, setFields, setHidden, QStringLiteral("RuleSet"), changes, problems, file);
	else
		problems.append(file + QStringLiteral(": section [RuleSet] is missing."));
	for (const auto& [title, ref] : sections)
	{
		if (const Kvs* r = ini.find(title))
			applyRows(ref, *r, variableFields, variableHidden, title, changes, problems, file);
		else
			problems.append(QStringLiteral("%1: section [%2] is missing (restore it, or pull again).").arg(file, title));
	}
	if (!problems.isEmpty())
		throw EpmException(problemsText(problems));
	for (QString& c : changes)
		c.prepend(file + QLatin1Char(' '));
	return changes;
}

Assembled assemble(const QString& localFolder, const QString& app, const QString& name, const QString& iniFolder)
{
	Assembler a;
	a.localFolder = localFolder;
	a.app = app;
	a.iniFolder = iniFolder;
	a.appDir = dirOf(iniFolder);
	a.addSet(name);
	if (!a.problems.isEmpty())
		throw EpmException(problemsText(a.problems));
	for (qsizetype i = 0; i < a.members.size(); ++i)
		a.members[i].newId = QString::number(i + 1);
	for (qsizetype i = 0; i < a.sets.size(); ++i)
		a.sets[i].newId = QString::number(i + 1);
	for (const Member& m : a.members) // templates use variables by name: all of them stay
		for (const El& v : children(child(m.source, "variables")))
			a.newVariableId(m.source, attr(v, "id"));

	Els rules, templates, deployObjects, definitions;
	CiMap<QString> templateIds;
	CiSet deployKeys;
	const auto addDeployObject = [&](const El& d, const QString& id) {
		if (!d || !deployKeys.add(QStringList { attr(d, "obj_type"), attr(d, "name"), attr(d, "plantype") }.join(QLatin1Char('|'))))
			return;
		const El copy = clone(d);
		setAttr(copy, "obj_id", id);
		deployObjects.append(copy);
	};
	const auto remapTemplates = [&](const El& e) {
		for (const El& t : descendants(e, "template_ref"))
			if (const QString* id = templateIds.find(attr(t, "name")))
				setAttr(t, "id", *id);
	};
	for (const Member& m : a.members)
		for (const El& t : children(child(m.source, "templates"), "template"))
		{
			const QString n = attr(t, "name");
			if (templateIds.contains(n))
				continue;
			const QString id = templateIds[n] = QString::number(templates.size() + 1);
			const El copy = clone(t);
			setAttr(copy, "id", id);
			templates.append(copy);
			a.remapVariables(copy, m.source);
		}
	for (const El& t : templates)
		remapTemplates(t);
	for (const Member& m : a.members)
	{
		for (const El& t : children(child(m.source, "templates"), "template"))
			addDeployObject(deployObject(m.source, "19", attr(t, "name")), templateIds.value(attr(t, "name")));
		const El rule = clone(m.rule);
		setAttr(rule, "id", m.newId);
		a.remapVariables(rule, m.source);
		remapTemplates(rule);
		rules.append(rule);
		addDeployObject(deployObject(m.source, "1", m.name), m.newId);
	}
	for (const SetDefinition& s : a.sets)
	{
		const El def = clone(s.def);
		setAttr(def, "id", s.newId);
		a.remapVariables(def, s.source);
		for (const El& step : children(def, "step"))
		{
			const QString n = attr(step, "name");
			if (attr(step, "type") == QLatin1String("ruleset"))
			{
				for (const SetDefinition& other : a.sets)
					if (same(other.name, n))
						setAttr(step, "id", other.newId);
			}
			else if (const Member* m = a.find(n, p(step, "plantype")))
				setAttr(step, "id", m->newId);
		}
		definitions.append(def);
		addDeployObject(deployObject(s.source, "2", s.name), s.newId); // EPM leaves it out for some
	}
	const El root = newElement(QStringLiteral("HBRRepo"));
	add(root, section("variables", a.variables, false));
	add(root, section("rulesets", definitions, true));
	add(root, section("rules", rules, true));
	add(root, section("components", {}, false));
	add(root, section("deployobjects", deployObjects, false));
	add(root, section("templates", templates, true));
	a.result.root = root;
	a.result.xml = calcXml(root);
	return a.result;
}

QStringList differences(const El& a, const El& b)
{
	const auto ca = canonical(a), cb = canonical(b);
	QStringList out;
	QStringList keys = ca.keys() + cb.keys();
	keys.removeDuplicates();
	keys.sort();
	for (const QString& k : keys)
	{
		if (!ca.contains(k))
			out.append(k + QStringLiteral(": only in the second"));
		else if (!cb.contains(k))
			out.append(k + QStringLiteral(": only in the first"));
		else if (ca.value(k) != cb.value(k))
			out.append(k + QStringLiteral(": changed"));
	}
	return out;
}

} // namespace calc::ruleSet
