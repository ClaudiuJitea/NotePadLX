// The pulled rules, their files and the packages for the deployment. GPL v3, see CalcStudioEPM.cpp.

#pragma once

#include <QDateTime>

#include "Config.h"

namespace calc
{

// a mistake in a file the user edits; its message gets the file's name in front
class FormatError : public EpmException
{
public:
	using EpmException::EpmException;
};

CiMap<Kvs> parseIni(const QString& text); // throws FormatError
QStringList repeatedKeys(const Kvs& rows);

struct ScriptPath { QString planType, cube, rule; };

// ---- a rule drawn in the designer: a folder with a file per step

namespace graphical
{
inline const QString manifestName = QStringLiteral(".flow.json");
inline const QString ruleIni = QStringLiteral("00 - Rule.ini");
inline const QString templateIni = QStringLiteral("00 - Template.ini");
bool isGraphical(const El& root);
bool isGraphicalTemplate(const El& root, const QString& name);
QString ruleFolderOf(const QString& path);       // null when the file isn't of such a rule
bool isTemplateFolder(const QString& folder);
int extract(const El& root, const QString& rule, const QString& folder, const Log& log, const QStringList& cubeDimensions = {});
int extractTemplate(const El& root, const QString& name, const QString& folder, const Log& log, const QStringList& cubeDimensions = {});
struct Applied
{
	El root;
	QStringList changes, ignored;
	QString textBefore, textAfter;
};
Applied apply(const QString& ruleXml, const QString& folder);
QString finish(const Applied& a, const QString& localFolder, const ScriptPath& rule); // the XML, with the prompts of its texts (Package.cpp)
QStringList stepFiles(const QString& folder);
std::function<bool(const QString&)> alwaysReadOnly();
} // namespace graphical

// ---- RuleSets

namespace ruleSet
{
inline const QString iniSuffix = QStringLiteral(".ruleset.ini");
inline const QString folderName = QStringLiteral("RuleSets");
bool isIni(const QString& path);
QString pulledPath(const QString& localFolder, const QString& app, const QString& name);
std::pair<QString, QString> parseIniPath(const QString& path); // application, name
El definition(const El& root, const QString& name);
QString toIni(const El& root, const QString& name);
QStringList applyIni(const El& definition, const QString& ini, const QString& fileName);
struct Assembled
{
	El root;
	QString xml;
	QStringList changes, notes, rules, ruleSets;
};
Assembled assemble(const QString& localFolder, const QString& app, const QString& name, const QString& iniFolder);
QStringList differences(const El& a, const El& b); // by name: the ids are per file
} // namespace ruleSet

// ---- the runtime prompts of all rules

struct VariableSample { QString planType, definitionXml, referenceXml; };
struct VariableEntry
{
	QString name, type, dimension, promptText;
	int usedBy = 0;
	QStringList usedIn, planTypes;
	QList<VariableSample> samples;
	QString typeLabel() const { return labelFor(type); }
	static QString labelFor(const QString& type);
	const VariableSample* sampleFor(const QString& planType) const;
};
struct VariableDictionary
{
	QDateTime generated;
	QList<VariableEntry> variables;
	const VariableEntry* find(const QString& name) const;
	static QString path(const QString& localFolder);
	void save(const QString& localFolder) const;
	static std::optional<VariableDictionary> loadOrRebuild(const QString& localFolder);
};
CiSet referencedNames(const QString& script, bool groovy);

class VariableDictionaryBuilder
{
public:
	void addFile(const QString& file, const QString& artifact);
	void add(const El& root, const QString& artifact);
	int count() const { return int(_vars.size()); }
	VariableDictionary build() const;

private:
	struct Acc
	{
		CiMap<int> types;
		CiMap<std::pair<QString, QString>> byType;
		CiSet usedIn, planTypes;
		CiMap<VariableSample> samples;
	};
	CiMap<Acc> _vars;
};

namespace rtpsHeader
{
QStringList names(const QString& script);
struct Edit { qsizetype start = 0, end = 0; QString text; };
std::optional<Edit> planAdd(const QString& script, const QString& name, const QString& eol);
} // namespace rtpsHeader

struct RuntimePrompt
{
	QString name, type, dimension, text, defaultValue;
	bool hidden = false;
};
QList<RuntimePrompt> promptsOf(const QString& ruleXml, const QString& ruleName);

// ---- %Template(...) calls

struct TemplateIssue { QString name; int line = 0; QString reason; };
struct TemplateExpansion
{
	QString script;
	QStringList inlined;
	QList<TemplateIssue> issues;
};
TemplateExpansion expandTemplates(const QString& localFolder, const QString& script);
bool hasTemplateCalls(const QString& script);

struct DeployPlan
{
	QString content, ruleXml, planningScript; // null when not used
	DeployMethod requested = DeployMethod::CmOnly;
	QStringList inlinedTemplates, planningBlockers;
	bool isRuleSet = false;
	bool includesPlanning() const { return !planningScript.isNull(); }
	bool actionNeeded() const { return requested == DeployMethod::CmAndHp && !includesPlanning(); }
	QString targets() const { return includesPlanning() ? QStringLiteral("Calculation Manager and Planning") : QStringLiteral("Calculation Manager only"); }
	static DeployPlan create(const QString& localFolder, const QString& content, DeployMethod method);
	static DeployPlan forGraphical(const QString& ruleXml);
	static DeployPlan forRuleSet(const QString& xml);
};

// ---- packages

namespace package
{
QByteArray build(const QString& application, const ScriptPath& rule, const DeployPlan& plan, const QString& user, const QString& localFolder,
	QString& deployedXml, const Log& log);
QByteArray buildRuleSet(const QString& application, const QString& name, const QString& xml, const QString& user, const QString& localFolder);
QString deployedRulePath(const QString& localFolder, const ScriptPath& rule);
QString readDeployedRuleXml(const QString& localFolder, const ScriptPath& rule); // null when it was never pulled
void saveDeployedRuleXml(const QString& localFolder, const ScriptPath& rule, const QString& xml);
QString buildRuleXml(const QString& localFolder, const ScriptPath& rule, const QString& edited, const Log& log);
QString scriptOf(const QString& ruleXml);
bool hasScript(const QString& ruleXml);
QString resolveScript(const QString& edited); // a file with the whole rule XML: its script
bool hasUndeployedChanges(const QString& edited, const QString& deployedXml);
ScriptPath parseScriptPath(const QString& path); // throws when the file isn't a pulled rule
} // namespace package

struct Extracted { int copied = 0, skipped = 0; QString scriptsDir; int variables = 0; };
Extracted extractScripts(const QString& localFolder, const QString& connectionName, const Log& log);

// ---- files changed since the pull

struct Change { QString file, relative, reason; };
namespace localChanges
{
bool isLocalCopy(const QString& path);
QList<Change> scan(const Connection& c);
QList<Change> copies(const Connection& c);
QString backup(const Connection& c, const QList<Change>& files);
QStringList restoreAfterPull(const Connection& c, const QString& backupDir, const QList<Change>& keepBoth, const QList<Change>& copies);
QStringList restoreAfterFailedPull(const Connection& c, const QString& backupDir, const QList<Change>& files);
QString nextLocalName(const QString& path);
QList<Change> sorted(QList<Change> list);
} // namespace localChanges

namespace readOnlyScripts
{
QString pulledDir(const Connection& c);
int apply(const QString& dir, bool readOnly);
void clearDirectory(const QString& dir, const QStringList& keep = {});
void clearFiles(const QString& dir, const QStringList& keep = {});
int deleteEmptyFolders(const QString& dir);
void deleteDirectory(const QString& dir);
} // namespace readOnlyScripts

} // namespace calc
