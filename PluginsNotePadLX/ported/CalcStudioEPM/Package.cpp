// The pulled scripts and the packages of the deployment. GPL v3, see CalcStudioEPM.cpp.

#include "Rules.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>

#include <algorithm>

#include "Epm.h"
#include "Ipm.h"

namespace calc
{

// ---- read only files, folders

namespace readOnlyScripts
{

QString pulledDir(const Connection& c) { return blank(c.folder) ? QString() : join(c.folder, paths::calcManagerDir); }

int apply(const QString& dir, bool readOnly)
{
	if (!isDir(dir))
		return 0;
	int changed = 0;
	const auto always = graphical::alwaysReadOnly();
	for (const QString& f : filesUnder(dir))
		if ((readOnly || !always(f)) && setReadOnly(f, readOnly))
			++changed;
	return changed;
}

static void removeFile(const QString& f)
{
	setReadOnly(f, false);
	if (!QFile::remove(f))
		throw EpmException(QStringLiteral("Could not delete the file '%1'.").arg(f));
}

void clearDirectory(const QString& dir, const QStringList& keep)
{
	if (!isDir(dir))
		return;
	for (const QString& sub : foldersIn(dir))
		if (!keep.contains(sub))
			deleteDirectory(sub);
	for (const QString& f : filesUnder(dir, false))
		if (!keep.contains(f))
			removeFile(f);
}

void clearFiles(const QString& dir, const QStringList& keep)
{
	if (!isDir(dir))
		return;
	const QSet<QString> kept(keep.cbegin(), keep.cend());
	for (const QString& f : filesUnder(dir))
		if (!kept.contains(f))
			removeFile(f);
}

int deleteEmptyFolders(const QString& dir)
{
	int deleted = 0;
	for (const QString& sub : foldersIn(dir))
	{
		if (QFileInfo(sub).isSymLink())
			continue;
		deleted += deleteEmptyFolders(sub);
		if (QDir().rmdir(sub)) // only empty ones
			++deleted;
	}
	return deleted;
}

void deleteDirectory(const QString& dir)
{
	if (isDir(dir) && !QDir(dir).removeRecursively())
		throw EpmException(QStringLiteral("Could not delete the folder '%1'.").arg(dir));
}

} // namespace readOnlyScripts

// ---- the pulled export -> files to edit

static QString artifactFile(const QString& dir, const QString& name)
{
	const QString direct = join(dir, paths::toFileName(name));
	if (isFile(direct))
		return direct;
	for (const QString& f : filesUnder(dir, false))
		if (paths::fromFileName(nameOf(f)) == name)
			return f;
	return {};
}

Extracted extractScripts(const QString& localFolder, const QString& connectionName, const Log& log)
{
	Extracted out;
	const QString dir = join(localFolder, paths::calcManagerDir);
	if (!isDir(dir))
	{
		say(log, QStringLiteral("CalcManager directory not found; nothing to parse."));
		return out;
	}
	const QStringList listings = filesUnder(dir, true, QStringLiteral("listing.xml"));
	if (listings.isEmpty())
	{
		say(log, QStringLiteral("listing.xml not found under CalcManager/; cannot determine artifacts."));
		return out;
	}
	const QString listingPath = listings.first(), resources = join(dirOf(dirOf(listingPath)), QStringLiteral("resource"));
	say(log, QStringLiteral("Found listing.xml: ") + listingPath);
	const QString scripts = paths::scriptsRoot(localFolder, connectionName);
	// the old scripts go, their folders stay (the workspace panel only sees files change); IPM is pulled on its own
	readOnlyScripts::clearFiles(scripts, QStringList { join(scripts, paths::workspaceSentinel) } + filesUnder(join(scripts, paths::ipmDir)));
	makeDir(scripts);
	out.scriptsDir = scripts;
	El listing;
	try { listing = loadXml(listingPath); }
	catch (const EpmException& e)
	{
		say(log, QStringLiteral("Failed to parse listing.xml: ") + e.message());
		return out;
	}
	const Els all = descendants(listing, "resource", true);
	say(log, QStringLiteral("Artifacts found in listing.xml: %1").arg(all.size()));
	VariableDictionaryBuilder variables;
	const auto metadata = EpmMetadata::load(localFolder);
	for (const El& res : all)
	{
		const QString name = attr(res, "name").trimmed(), type = attr(res, "type").trimmed(), artifactPath = attr(res, "path").trimmed();
		if (name.isEmpty() || artifactPath.isEmpty())
			continue;
		QString rel = artifactPath;
		while (rel.startsWith(QLatin1Char('/')))
			rel.remove(0, 1);
		// the path comes from the export: it must not lead outside
		if (!paths::isSafeRelative(resources, rel) || !paths::isSafeRelative(scripts, rel))
		{
			say(log, QStringLiteral("  [WARN] Skipped '%1': unexpected artifact path '%2'").arg(name, artifactPath));
			++out.skipped;
			continue;
		}
		const QString source = artifactFile(join(resources, rel), name);
		if (source.isNull())
		{
			say(log, QStringLiteral("  [WARN] Not found: ") + join(resources, rel, name));
			++out.skipped;
			continue;
		}
		const QString target = join(scripts, rel);
		makeDir(target);
		El root;
		try { root = loadXml(source); }
		catch (const EpmException&) {}
		if (root)
			variables.add(root, name);
		const bool isTemplate = same(type, QStringLiteral("Template"));
		QString what = QStringLiteral("file");
		try
		{
			if (same(type, QStringLiteral("RuleSet"))) // its XML has copies of its rules: never a script
			{
				what = QStringLiteral("RuleSet");
				if (!root)
					root = loadXml(source);
				writeText(join(target, paths::toFileName(name) + ruleSet::iniSuffix), ruleSet::toIni(root, name));
			}
			else if (root && (isTemplate ? graphical::isGraphicalTemplate(root, name) : graphical::isGraphical(root)))
			{
				what = isTemplate ? QStringLiteral("graphical template") : QStringLiteral("graphical rule");
				const QString folder = join(target, paths::toFileName(name));
				const QStringList parts = rel.split(QLatin1Char('/'), Qt::SkipEmptyParts); // Planning/{app}/{cube}/Rules
				const QStringList dims = metadata->hasDimensions() && parts.size() >= 3 ? metadata->cubes.value(parts[2]) : QStringList();
				const int files = isTemplate ? graphical::extractTemplate(root, name, folder, log, dims) : graphical::extract(root, name, folder, log, dims);
				say(log, QStringLiteral("  %1 '%2': %3 files in %4").arg(isTemplate ? QStringLiteral("Graphical template") : QStringLiteral("Graphical rule"), name).arg(files).arg(folder));
			}
			else
			{
				QString ext = same(type, QStringLiteral("Rule")) ? QStringLiteral(".js") : QStringLiteral(".csc");
				const El script = root ? findScript(root) : El();
				if (script)
				{
					const QString language = attr(script, "type").toLower();
					ext = language.contains(QLatin1String("groovy")) ? QStringLiteral(".js") : language.contains(QLatin1String("calc")) ? QStringLiteral(".csc") : ext;
				}
				const QString file = join(target, paths::toFileName(name) + ext);
				if (script)
					writeText(file, valueOf(script)); // the pulled XML stays as the base of the deployment
				else
					copyFile(source, file);
			}
			++out.copied;
		}
		catch (const EpmException& e)
		{
			say(log, QStringLiteral("  [WARN] Could not write %1 '%2': %3").arg(what, name, e.message()));
			++out.skipped;
		}
	}
	if (const int n = readOnlyScripts::deleteEmptyFolders(scripts))
		say(log, QStringLiteral("Removed %1 folder(s) left empty (rules or cubes no longer in the export).").arg(n));
	say(log, QStringLiteral("Scripts ready: %1 copied, %2 skipped. Output folder: %3").arg(out.copied).arg(out.skipped).arg(scripts));
	out.variables = variables.count();
	try
	{
		variables.build().save(localFolder);
		say(log, QStringLiteral("Variable dictionary: %1 variables → %2").arg(out.variables).arg(VariableDictionary::path(localFolder)));
	}
	catch (const EpmException& e) { say(log, QStringLiteral("  [WARN] Could not save the variable dictionary: ") + e.message()); }
	return out;
}

// ---- packages

namespace package
{

namespace
{

QString a(const QString& v) { return v.toHtmlEscaped(); } // & < > "
QString v(QString s) { return s.replace(QLatin1Char('&'), QLatin1String("&amp;")).replace(QLatin1Char('<'), QLatin1String("&lt;")).replace(QLatin1Char('>'), QLatin1String("&gt;")); }

const QString xmlHead = QStringLiteral("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<Package>\n  <LOCALE>en_GB</LOCALE>\n  <User name=\"\" password=\"\"/>\n");

struct Stamp { QString version, date, time, user; };

QString exported(const Stamp& s)
{
	return QStringLiteral("  <ExportedVersion>%1</ExportedVersion>\n  <ExportedDateUTC>%2</ExportedDateUTC>\n  <ExportedTimeUTC>%3</ExportedTimeUTC>\n"
		"  <ExportedBy>%4</ExportedBy>\n  <IDMDomain></IDMDomain>\n  <ServiceInstance></ServiceInstance>\n").arg(v(s.version), v(s.date), v(s.time), v(s.user));
}

Stamp stamp(const QString& localFolder, const QString& user)
{
	Stamp s { QStringLiteral("26.05.66"), QDateTime::currentDateTimeUtc().toString(QStringLiteral("yyyyMMdd")), QDateTime::currentDateTimeUtc().toString(QStringLiteral("HH:mm")), user };
	try
	{
		if (const QString n = valueOf(child(loadXml(join(localFolder, paths::calcManagerDir, QStringLiteral("Import.xml"))), "ExportedVersion")).trimmed(); !n.isEmpty())
			s.version = n;
	}
	catch (const EpmException&) {}
	return s;
}

const QString calcApp = QStringLiteral("type=\"Application\" product=\"CALC\" project=\"Foundation\" application=\"Calculation Manager\"");
QString hpApp(const QString& app) { return QStringLiteral("type=\"Application\" product=\"HP\" project=\"Default Application Group\" application=\"%1\"").arg(a(app)); }
QString fileSystem(const QString& folder) { return QStringLiteral("type=\"FileSystem\" filePath=\"/%1\"").arg(a(folder)); }

QString task(const QString& source, const QString& target, const QString& parentPath, const QString& name)
{
	return QStringLiteral("  <Task>\n    <Source ") + source + QStringLiteral("/>\n    <Target ") + target
		+ QStringLiteral("/>\n    <Artifact recursive=\"false\" parentPath=\"") + a(parentPath) + QStringLiteral("\" pattern=\"") + a(name) + QStringLiteral("\"/>\n  </Task>\n");
}

QString sourceInfo(const QString& localFolder, const QString& folder, const QString& application, const char* product, const char* project)
{
	const QString pulled = readText(join(join(localFolder, paths::calcManagerDir, folder), QStringLiteral("info"), QStringLiteral("sourceInfo.xml")));
	if (!pulled.isEmpty())
		return pulled;
	return QStringLiteral("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<sourceInfo>\n  <Application>%1</Application>\n  <Product>%2</Product>\n  <ProductVersion>11.1.2.3</ProductVersion>\n"
		"  <Project>%3</Project>\n  <usesFriendlyNames>false</usesFriendlyNames>\n  <metadataFileSupported>false</metadataFileSupported>\n  <groupingSupported>true</groupingSupported>\n"
		"  <LCMVersion>11.1.2</LCMVersion>\n</sourceInfo>").arg(a(application), QLatin1String(product), QLatin1String(project));
}

// the listing: the artifact, and each folder of its path; the last one has an alias like the artifact, except for RuleSets
QString listing(const QString& name, const char* type, const QString& parentPath, bool lastHasAlias)
{
	QString out = QStringLiteral("<?xml version=\"1.0\" encoding=\"utf-8\"?><artifactListing><resource name=\"%1\" id=\"%1\" type=\"%2\" cloneOnly=\"false\" size=\"\" path=\"%3\" "
		"pathAlias=\"%3\" modifiedBy=\"\" lastUpdated=\"%4\" description=\"\" />")
		.arg(a(name), QLatin1String(type), a(parentPath)).arg(QDateTime::currentMSecsSinceEpoch());
	QString path;
	const QStringList parts = parentPath.split(QLatin1Char('/'), Qt::SkipEmptyParts);
	for (const QString& p : parts)
	{
		path += QLatin1Char('/') + p;
		out += QStringLiteral("<folder name=\"") + a(p) + QStringLiteral("\" type=\"Folder\" size=\"\" id=\"\" path=\"") + a(path) + QStringLiteral("\" pathAlias=\"")
			+ (lastHasAlias && path == parentPath ? a(path) : QString()) + QStringLiteral("\" modifiedBy=\"\" lastUpdated=\"\" description=\"\" />");
	}
	return out + QStringLiteral("</artifactListing>");
}

using Zip = QList<std::pair<QString, QByteArray>>;

// the artifact's name in the zip, as EPM names files ("/" -> "%2F"); the manifests have the real one
void addScope(Zip& zip, const QString& folder, const QString& application, const QString& parentPath, const QString& name, const char* type, const Stamp& s,
	const QString& info, const QString& resource, const QString& xml, bool alias)
{
	zip.append({ folder + QStringLiteral("/Import.xml"), (xmlHead + exported(s) + task(QStringLiteral("type=\"FileSystem\" filePath=\"/\""), application, parentPath, name)
		+ QStringLiteral("</Package>")).toUtf8() });
	zip.append({ folder + QStringLiteral("/info/listing.xml"), listing(name, type, parentPath, alias).toUtf8() });
	zip.append({ folder + QStringLiteral("/info/sourceInfo.xml"), info.toUtf8() });
	zip.append({ folder + QStringLiteral("/resource") + parentPath + QLatin1Char('/') + resource, xml.toUtf8() });
}

El withScript(const El& root, const QString& text, bool alwaysCData)
{
	if (const El s = findScript(root))
	{
		const bool cdata = alwaysCData || std::any_of(s->nodes.cbegin(), s->nodes.cend(), [](const El& n) { return n->kind == XNode::CData; });
		setValue(s, {});
		add(s, newText(lf(text), cdata ? XNode::CData : XNode::Text));
	}
	return root;
}

bool is(const El& e, const QString& name) { return same(attr(e, "name"), name); }

void setIfPresent(const El& e, const char* prop, const QString& value)
{
	if (const El p = value.isNull() ? El() : propElement(e, QString::fromLatin1(prop), Qt::CaseInsensitive))
		setValue(p, value);
}

// runtime prompts for the references added to the script since the pull, and without the ones that are gone
bool syncPrompts(const El& root, const QString& original, const QString& edited, const ScriptPath& where, const QString& localFolder, const Log& log)
{
	const Els rules = children(child(root, "rules"), "rule");
	if (rules.isEmpty())
		return false;
	El rule = rules.first();
	for (const El& r : rules)
		if (is(r, where.rule))
		{
			rule = r;
			break;
		}
	const El script = child(rule, "script");
	const bool groovy = attr(script, "type").contains(QLatin1String("groovy"), Qt::CaseInsensitive);
	const CiSet before = referencedNames(original, groovy), after = referencedNames(edited, groovy);
	QStringList added, removed;
	for (const QString& n : after.items())
		if (!before.contains(n))
			added.append(n);
	for (const QString& n : before.items())
		if (!after.contains(n))
			removed.append(n);
	if (added.isEmpty() && removed.isEmpty())
		return false;
	El refs = child(rule, "variable_references");
	const auto reference = [&](const QString& n) {
		for (const El& r : children(refs, "variable_reference"))
			if (is(r, n))
				return r;
		return El();
	};
	bool changed = false;
	for (const QString& n : removed)
	{
		const El r = reference(n);
		if (!r)
			continue; // was never a prompt: {X} in a comment
		removeNode(r);
		const Els left = descendants(root, "variable_reference");
		if (std::none_of(left.cbegin(), left.cend(), [&](const El& x) { return is(x, n); }))
			for (const El& x : children(child(root, "variables"), "variable"))
				if (is(x, n))
					removeNode(x);
		say(log, QStringLiteral("Runtime prompt removed: %1 (no references left in the script)").arg(n));
		changed = true;
	}
	std::optional<VariableDictionary> dictionary;
	for (const QString& n : added)
	{
		if (reference(n))
			continue;
		if (!dictionary)
			dictionary = VariableDictionary::loadOrRebuild(localFolder).value_or(VariableDictionary());
		const VariableEntry* entry = dictionary->find(n);
		const VariableSample* sample = entry ? entry->sampleFor(where.cube) : nullptr;
		if (!sample)
		{
			say(log, QStringLiteral("[WARN] '%1' is referenced in the script but is not in this connection's variable dictionary, so it was not added as a runtime prompt. "
				"Create it in Calculation Manager (or Pull again if it is new) and redeploy.").arg(n));
			continue;
		}
		El variables = child(root, "variables");
		if (!variables)
			addFirst(root, variables = newElement(QStringLiteral("variables")));
		const auto adapt = [&](const El& e) {
			setIfPresent(e, "plantype", where.cube);
			setIfPresent(e, "rule_name", where.rule);
			setIfPresent(e, "rule", attr(rule, "id"));
		};
		El def;
		for (const El& x : children(variables, "variable"))
			if (!def && is(x, n))
				def = x;
		if (!def)
		{
			int last = 0;
			for (const El& e : descendants(root))
				if (e->name == QLatin1String("variable") || e->name == QLatin1String("variable_reference"))
					last = std::max(last, attr(e, "id").toInt());
			def = parseXml(sample->definitionXml);
			setAttr(def, "id", QString::number(last + 1));
			adapt(def);
			add(variables, def);
		}
		if (!refs)
		{
			refs = newElement(QStringLiteral("variable_references"));
			if (script)
				insertBefore(script, refs);
			else
				add(rule, refs);
		}
		const El r = parseXml(sample->referenceXml);
		setAttr(r, "id", attr(def, "id"));
		adapt(r);
		add(refs, r);
		say(log, QStringLiteral("Runtime prompt added: ") + n);
		changed = true;
	}
	if (changed && refs)
	{
		Els ordered = children(refs, "variable_reference");
		if (groovy) // in the order of the /*RTPS:*/ header
		{
			const QStringList header = rtpsHeader::names(edited);
			const auto place = [&](const El& e) {
				for (qsizetype i = 0; i < header.size(); ++i)
					if (is(e, header[i]))
						return i;
				return qsizetype(1) << 30;
			};
			std::stable_sort(ordered.begin(), ordered.end(), [&](const El& x, const El& y) { return place(x) < place(y); });
			for (const El& e : ordered)
				add(refs, e);
		}
		for (qsizetype i = 0; i < ordered.size(); ++i)
			setIfPresent(ordered[i], "seq", QString::number(i + 1));
	}
	return changed;
}

QString rebuiltXml(const QString& localFolder, const ScriptPath& rule, const QString& script, const Log& log, bool& promptsChanged)
{
	const QString path = blank(localFolder) ? QString() : deployedRulePath(localFolder, rule);
	const QString original = readText(path);
	if (original.isNull())
		throw EpmException(QStringLiteral("Could not find the original pulled artifact for this rule:\n%1\n\nRun 'Pull Calculations' again so the plugin has the original CALC "
			"metadata to merge your edited script back into.").arg(path.isNull() ? QStringLiteral("(no local folder configured for this connection)") : path));
	const El root = parseXml(original);
	promptsChanged = syncPrompts(root, valueOf(findScript(root)), script, rule, localFolder, log);
	return calcXml(withScript(root, script, false));
}

// Planning's copy: the pulled one with the new script, or made from Calculation Manager's
QString hpRuleXml(const QString& localFolder, const QString& hpFolder, const ScriptPath& rule, const QString& script, const QString& calc, bool fromCalc)
{
	if (!fromCalc)
	{
		const QString pulled = readText(join(join(join(join(localFolder, paths::calcManagerDir, hpFolder), QStringLiteral("resource/Cube"), rule.cube),
			QStringLiteral("Calculation Manager Rules")), paths::toFileName(rule.rule) + QStringLiteral(".xml")));
		if (!pulled.isNull())
		{
			try { return hpXml(withScript(parseXml(pulled), script, true)); }
			catch (const EpmException&) {}
		}
	}
	try
	{
		const El root = parseXml(calc);
		for (const El& d : descendants(root, "deployobjects"))
			removeNode(d);
		root->attributes.clear();
		QHash<QString, QString> ids; // 1..n, as EPM does
		int next = 1;
		for (const El& x : children(child(root, "variables"), "variable"))
		{
			const QString old = attr(x, "id"), id = QString::number(next++);
			if (!old.isNull() && !ids.contains(old))
				ids.insert(old, id);
			setAttr(x, "id", id);
		}
		for (const El& r : descendants(root, "variable_reference"))
			if (const auto it = ids.constFind(attr(r, "id")); it != ids.cend())
				setAttr(r, "id", *it);
		return hpXml(withScript(root, script, true));
	}
	catch (const EpmException& e) { throw EpmException(QStringLiteral("Could not convert the rebuilt CALC XML to HP format.\n\n") + e.message()); }
}

void needed(const QString& value, const char* what)
{
	if (blank(value))
		throw EpmException(QStringLiteral("The package needs a value for: %1.").arg(QLatin1String(what)));
}

} // namespace

QByteArray build(const QString& application, const ScriptPath& rule, const DeployPlan& plan, const QString& user, const QString& localFolder, QString& deployedXml, const Log& log)
{
	needed(application, "application");
	needed(rule.planType, "plan type");
	needed(rule.cube, "cube");
	needed(rule.rule, "rule name");
	if (plan.ruleXml.isNull())
		needed(plan.content, "script");
	const QString hpFolder = QStringLiteral("HP-") + application, calcPath = QStringLiteral("/Planning/%1/%2/Rules").arg(rule.planType, rule.cube),
		hpPath = QStringLiteral("/Cube/%1/Calculation Manager Rules").arg(rule.cube);
	const Stamp s = stamp(localFolder, user);
	const bool hp = plan.includesPlanning();
	bool promptsChanged = false;
	deployedXml = plan.ruleXml.isNull() ? rebuiltXml(localFolder, rule, resolveScript(plan.content), log, promptsChanged) : plan.ruleXml;
	Zip zip;
	zip.append({ QStringLiteral("Export.xml"), (xmlHead + (hp ? task(hpApp(application), fileSystem(hpFolder), hpPath, rule.rule) : QString())
		+ task(calcApp, fileSystem(paths::calcFolder), calcPath, rule.rule) + QStringLiteral("</Package>")).toUtf8() });
	zip.append({ QStringLiteral("Import.xml"), (xmlHead + exported(s) + (hp ? task(fileSystem(hpFolder), hpApp(application), hpPath, rule.rule) : QString())
		+ task(fileSystem(paths::calcFolder), calcApp, calcPath, rule.rule) + QStringLiteral("</Package>")).toUtf8() });
	const QString file = paths::toFileName(rule.rule);
	if (hp)
		addScope(zip, hpFolder, hpApp(application), hpPath, rule.rule, "Rule", s, sourceInfo(localFolder, hpFolder, application, "HP", "Default Application Group"),
			file + QStringLiteral(".xml"), hpRuleXml(localFolder, hpFolder, rule, lf(plan.planningScript), deployedXml, promptsChanged), true);
	addScope(zip, paths::calcFolder, calcApp, calcPath, rule.rule, "Rule", s, sourceInfo(localFolder, paths::calcFolder, QStringLiteral("CalcApp"), "CALC", "Foundation"), file, deployedXml, true);
	return zipBytes(zip);
}

QByteArray buildRuleSet(const QString& application, const QString& name, const QString& xml, const QString& user, const QString& localFolder)
{
	needed(application, "application");
	needed(name, "RuleSet name");
	needed(xml, "definition");
	const QString path = QStringLiteral("/Planning/%1/%2").arg(application, ruleSet::folderName);
	const Stamp s = stamp(localFolder, user);
	Zip zip;
	zip.append({ QStringLiteral("Export.xml"), (xmlHead + task(calcApp, fileSystem(paths::calcFolder), path, name) + QStringLiteral("</Package>")).toUtf8() });
	zip.append({ QStringLiteral("Import.xml"), (xmlHead + exported(s) + task(fileSystem(paths::calcFolder), calcApp, path, name) + QStringLiteral("</Package>")).toUtf8() });
	addScope(zip, paths::calcFolder, calcApp, path, name, "RuleSet", s, sourceInfo(localFolder, paths::calcFolder, QStringLiteral("CalcApp"), "CALC", "Foundation"),
		paths::toFileName(name), xml, false);
	return zipBytes(zip);
}

QString deployedRulePath(const QString& localFolder, const ScriptPath& r)
{
	return join(join(join(join(paths::resources(localFolder), paths::planningDir, r.planType), r.cube), QStringLiteral("Rules")), paths::toFileName(r.rule));
}

QString readDeployedRuleXml(const QString& localFolder, const ScriptPath& rule) { return blank(localFolder) ? QString() : readText(deployedRulePath(localFolder, rule)); }

void saveDeployedRuleXml(const QString& localFolder, const ScriptPath& rule, const QString& xml)
{
	const QString path = deployedRulePath(localFolder, rule);
	makeDir(dirOf(path));
	writeText(path, xml);
}

QString buildRuleXml(const QString& localFolder, const ScriptPath& rule, const QString& edited, const Log& log)
{
	bool changed = false;
	return rebuiltXml(localFolder, rule, resolveScript(edited), log, changed);
}

QString scriptOf(const QString& ruleXml)
{
	try { return QStringLiteral("") + valueOf(findScript(parseXml(ruleXml))); }
	catch (const EpmException&) { return QStringLiteral(""); }
}

bool hasScript(const QString& ruleXml)
{
	try { return bool(findScript(parseXml(ruleXml))); }
	catch (const EpmException&) { return false; }
}

QString resolveScript(const QString& edited)
{
	if (edited.trimmed().startsWith(QLatin1Char('<')))
	{
		try
		{
			if (const El s = findScript(parseXml(edited)))
				return valueOf(s);
		}
		catch (const EpmException&) {} // a plain script after all
	}
	return edited;
}

bool hasUndeployedChanges(const QString& edited, const QString& deployedXml)
{
	return trimEnd(lf(resolveScript(edited))) != trimEnd(lf(scriptOf(deployedXml)));
}

ScriptPath parseScriptPath(const QString& path)
{
	if (blank(path) || !path.contains(QLatin1Char('/')))
		throw EpmException(QStringLiteral("No file is open in NotePadLX. Please open a .csc or .js rule file first."));
	static const QString marker = QStringLiteral(".Scripts/Planning/");
	const qsizetype at = path.indexOf(marker, 0, Qt::CaseInsensitive);
	if (at < 0)
		throw EpmException(QStringLiteral("The active file does not appear to be inside a connection scripts folder.\n\nExpected a path like:\n"
			"  …/{Connection}.Scripts/Planning/{planType}/{cube}/Rules/{ruleName}.csc\n  …/{Connection}.Scripts/Planning/{planType}/{cube}/Rules/{ruleName}.js\n\n"
			"Actual path: %1\n\nRun 'Pull Calculations' first to download the scripts, then open one of those files.").arg(path));
	const QStringList parts = path.mid(at + marker.size()).split(QLatin1Char('/'));
	if (parts.size() < 4 || !same(parts[2], QStringLiteral("Rules")))
		throw EpmException(QStringLiteral("Unexpected path structure under scripts/Planning.\nExpected …/Planning/{planType}/{cube}/Rules/{ruleName}.csc\n\nActual path: %1").arg(path));
	ScriptPath r { parts[0], parts[1], {} };
	// a step of a graphical rule belongs to the rule its folder is named after
	r.rule = parts.size() >= 5 && !graphical::ruleFolderOf(path).isNull() ? paths::fromFileName(parts[3]) : paths::fromFileName(stemOf(parts[3]));
	if (blank(r.rule))
		throw EpmException(QStringLiteral("Could not determine rule name from file path: ") + path);
	return r;
}

} // namespace package

// ---- files changed since the pull

namespace localChanges
{

bool isLocalCopy(const QString& path)
{
	static const QRegularExpression r = rx("\\.local\\.\\d{3}\\.[^./]+$", QRegularExpression::CaseInsensitiveOption);
	return r.match(nameOf(path)).hasMatch();
}

QList<Change> sorted(QList<Change> list)
{
	std::stable_sort(list.begin(), list.end(), [](const Change& x, const Change& y) { return x.relative.compare(y.relative, Qt::CaseInsensitive) < 0; });
	return list;
}

QList<Change> scan(const Connection& c)
{
	QList<Change> out;
	const QString root = paths::scriptsRoot(c.folder, c.name), resources = paths::resources(c.folder);
	if (!isDir(root))
		return out;
	const auto rel = [&](const QString& f) { return f.mid(root.size() + 1); };
	const QString missing = QStringLiteral("not in the last pull"), changed = QStringLiteral("changed");
	QStringList folders;
	for (const QString& f : filesUnder(root, true, graphical::manifestName))
		if (!ipm::isInEditDir(root, f))
			folders.append(dirOf(f));
	for (const QString& dir : folders)
	{
		if (graphical::isTemplateFolder(dir))
			continue;
		const QString xml = readText(join(resources, rel(dir)));
		QStringList files;
		bool readable = false;
		if (!xml.isNull())
		{
			try
			{
				for (const QString& ch : graphical::apply(xml, dir).changes)
					if (const QString f = join(dir, ch.section(QStringLiteral(" ["), 0, 0)); isFile(f) && !files.contains(f))
						files.append(f);
				readable = true;
			}
			catch (const EpmException&) {} // files it can't read back: all of them
		}
		if (!readable)
			for (const QString& f : filesUnder(dir, false))
				if (nameOf(f) != graphical::manifestName && !isLocalCopy(f))
					files.append(f);
		for (const QString& f : files)
			out.append({ f, rel(f), xml.isNull() ? missing : changed });
	}
	for (const QString& f : filesUnder(root))
	{
		if (isLocalCopy(f) || nameOf(f).startsWith(QLatin1Char('.')) || ipm::isInEditDir(root, f)
			|| std::any_of(folders.cbegin(), folders.cend(), [&](const QString& g) { return f.startsWith(g + QLatin1Char('/')); }))
			continue;
		const QString r = rel(f), dir = dirOf(r);
		if (ruleSet::isIni(f))
		{
			const QString file = nameOf(f), artifact = file.chopped(ruleSet::iniSuffix.size()), xml = join(resources, dir, artifact);
			if (!isFile(xml))
			{
				out.append({ f, r, missing });
				continue;
			}
			bool differs = true; // also when it can't be read back
			try
			{
				const El def = ruleSet::definition(loadXml(xml), paths::fromFileName(artifact));
				differs = !def || !ruleSet::applyIni(clone(def), readTextOrThrow(f), file).isEmpty();
			}
			catch (const EpmException&) {}
			if (differs)
				out.append({ f, r, changed });
			continue;
		}
		const QString xml = readText(join(resources, dir, stemOf(f)));
		if (xml.isNull())
		{
			out.append({ f, r, missing });
			continue;
		}
		const QString text = readText(f);
		if (package::hasScript(xml) ? package::hasUndeployedChanges(text, xml) : trimEnd(lf(text)) != trimEnd(lf(xml)))
			out.append({ f, r, changed });
	}
	return sorted(out);
}

QList<Change> copies(const Connection& c)
{
	const QString root = paths::scriptsRoot(c.folder, c.name);
	QList<Change> out;
	for (const QString& f : filesUnder(root))
		if (isLocalCopy(f) && !ipm::isInEditDir(root, f))
			out.append({ f, f.mid(root.size() + 1), QStringLiteral("local copy") });
	return out;
}

QString backup(const Connection& c, const QList<Change>& files)
{
	const QString dir = join(EpmMetadata::folder(c.folder), QStringLiteral("backup"), QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-HHmmss")));
	for (const Change& f : files)
	{
		const QString target = join(dir, f.relative);
		makeDir(dirOf(target));
		copyFile(f.file, target);
		setReadOnly(target, false);
	}
	return dir;
}

static QString put(const QString& from, const QString& to)
{
	makeDir(dirOf(to));
	copyFile(from, to);
	setReadOnly(to, false); // the user's own copy
	return to;
}

QStringList restoreAfterPull(const Connection& c, const QString& backupDir, const QList<Change>& keepBoth, const QList<Change>& copyList)
{
	const QString root = paths::scriptsRoot(c.folder, c.name);
	QStringList written;
	for (const Change& f : copyList)
		written.append(put(join(backupDir, f.relative), join(root, f.relative)));
	for (const Change& f : keepBoth)
	{
		const QString original = join(root, f.relative);
		written.append(put(join(backupDir, f.relative), isFile(original) ? nextLocalName(original) : original));
	}
	return written;
}

QStringList restoreAfterFailedPull(const Connection& c, const QString& backupDir, const QList<Change>& files)
{
	const QString root = paths::scriptsRoot(c.folder, c.name);
	QStringList written;
	for (const Change& f : files)
		if (const QString original = join(root, f.relative); !isFile(original))
			written.append(put(join(backupDir, f.relative), original));
	return written;
}

QString nextLocalName(const QString& path)
{
	const QString stem = join(dirOf(path), stemOf(path)), ext = extOf(path);
	for (int i = 1; i < 1000; ++i)
		if (const QString f = QStringLiteral("%1.local.%2%3").arg(stem).arg(i, 3, 10, QLatin1Char('0')).arg(ext); !isFile(f))
			return f;
	return stem + QStringLiteral(".local.") + QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMddHHmmss")) + ext;
}

} // namespace localChanges

QString graphical::finish(const Applied& a, const QString& localFolder, const ScriptPath& rule)
{
	package::syncPrompts(a.root, a.textBefore, a.textAfter, rule, localFolder, {});
	return calcXml(a.root);
}

} // namespace calc
