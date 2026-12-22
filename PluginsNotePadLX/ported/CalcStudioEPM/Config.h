// CalcStudio's settings, in the files of the original under <plugins config>/CalcStudioEPM. GPL v3, see CalcStudioEPM.cpp.

#pragma once

#include <QDateTime>

#include "Base.h"

namespace calc
{

inline constexpr const char* pluginName = "CalcStudio for Oracle EPM";
inline constexpr const char* repositoryUrl = "https://github.com/rlorenzoni/CalcStudioEPM";

// ---- folders and file names of a connection

namespace paths
{
inline const QString epmDir = QStringLiteral(".epm");
inline const QString calcManagerDir = QStringLiteral("CalcManager");
inline const QString calcFolder = QStringLiteral("CALC-Calculation Manager");
inline const QString planningDir = QStringLiteral("Planning");
inline const QString ipmDir = QStringLiteral("IPM");
inline const QString workspaceSentinel = QStringLiteral(".epm_workspace");
QString scriptsDirName(const QString& connectionName);                        // "{Name}.Scripts"
QString scriptsRoot(const QString& localFolder, const QString& connectionName);
QString resources(const QString& localFolder);                                // the pulled export
QString toFileName(const QString& artifact);                                  // "/" -> "%2F", as EPM names its files
QString fromFileName(const QString& file);
bool isSafeRelative(const QString& root, const QString& relative);
} // namespace paths

// ---- connections

enum class DeployMethod { CmOnly, CmAndHp };
QString deployMethodLong(DeployMethod m);
QString deployMethodShort(DeployMethod m);
QString deployMethodId(DeployMethod m);
DeployMethod deployMethodFrom(const QJsonValue& v);

struct Connection
{
	QString name, serviceUrl, application, username, encryptedPassword, folder;
	bool savePassword = true;
	DeployMethod deployMethod = DeployMethod::CmOnly;
	bool pullDimensions = false;
	bool readOnly = false;
	bool pullIpm = false;
	QString display() const { return blank(name) ? folder : name; }
	QString title() const { return blank(name) ? serviceUrl : name; }
};

namespace config
{
void setDir(const QString& dir);                 // <plugins config>/CalcStudioEPM
QString dir();
QString file(const char* name);
QList<Connection> all();
std::optional<Connection> active();
void upsert(const Connection& c, const QString& replacingFolder = {});
void remove(const QString& folder);
void setActive(const QString& folder);
bool sameFolder(const QString& a, const QString& b);
QString folderConflict(const QString& folder, const QString& ignore = {}, const QList<Connection>* connections = nullptr); // null = none
QString encrypt(const QString& password);
QString decrypt(const QString& stored);          // throws EpmException
} // namespace config

namespace credentials
{
bool isSaved(const Connection& c);
QString password(const Connection& c);           // null when it has to be asked for
void useForThisAction(const Connection& c, const QString& password);
void endAction();
void rememberForSession(const Connection& c, const QString& password);
void forget(const Connection& c);
} // namespace credentials

// connections in a file, with their passwords only under a key the user gives
namespace transfer
{
struct Exported
{
	Connection connection;
	QString password; // encrypted, null = none
};
struct File
{
	QList<Exported> connections;
	bool isProtected = false;
	int iterations = 0;
	QString salt, keyCheck;
	QString exportedAt;
	bool hasPasswords() const;
};
int write(const QString& path, const QList<Connection>& connections, const QString& key); // the number of passwords
File read(const QString& path);
bool isKeyCorrect(const File& f, const QString& key);
Connection toConnection(const File& f, const Exported& e, const QString& key);
} // namespace transfer

// ---- small settings files

struct PluginSettings
{
	bool installCalcScriptLanguage = true, handleCalcScriptComments = true, autoCompleteCalcScript = true, autoCompleteGroovy = true,
		checkForUpdates = false; // NPLX: off until the user turns it on
	static PluginSettings load();
	static PluginSettings& current();
	void save() const;
};

struct UiState
{
	struct GeneratedFile { QString hash; int version = 0; };
	int noticeCount = 0;
	bool noticeDismissed = false;
	QHash<QString, GeneratedFile> languageFiles;
	QHash<QString, QList<int>> windowSizes;
	QHash<QString, QString> passwordKeep;
	QDateTime lastUpdateCheck;
	QString updateNotifiedVersion;
	static UiState load();
	void save() const;
};

namespace planningPending
{
bool isPending(const QString& key, const QString& planType, const QString& cube, const QString& rule);
void set(const QString& key, const QString& planType, const QString& cube, const QString& rule, bool pending);
int count();
void clear();
} // namespace planningPending

namespace promptValues
{
CiMap<QString> load(const QString& key);
void save(const QString& key, const CiMap<QString>& values);
int count();
void clear();
} // namespace promptValues

struct SortKey { QString column; bool ascending = true; };
namespace variablesView
{
QList<SortKey> defaultSort();
QList<SortKey> loadSort(const QString& key);
void saveSort(const QString& key, const QList<SortKey>& sort);
int count();
void clear();
} // namespace variablesView

// how a runtime prompt is written in Groovy
struct SyntaxHelper
{
	QString name, text;
	CiMap<QString> typeTemplates;
	QString templateFor(const QString& type) const;
	QString format(const QString& variable, const QString& type) const { return templateFor(type).replace(QLatin1String("{name}"), variable); }
	static QStringList knownTypes();
	static QList<SyntaxHelper> defaults();
	static QList<SyntaxHelper> load();
	static void save(const QList<SyntaxHelper>& helpers);
};

// ---- what the local validation knows

struct CalcFunction { QString name; int minArgs = 0, maxArgs = -1; QString syntax, source; };
struct CalcBlock { QString open, close; QStringList middle; bool requiresMemberBlock = false; };

struct CalcCatalog
{
	CiMap<QString> rules;
	QList<CalcFunction> functions;
	QStringList constants, commands, setOptions;
	QList<CalcBlock> blocks;
	QString severityOf(const QString& rule) const;
	static const Kvs& ruleDescriptions();
	static CalcCatalog defaults();
	static QString path();
	static CalcCatalog load();
	void save() const;
};
QList<CalcFunction> builtinCalcFunctions();      // CalcFunctions.cpp, the tables of the original

struct RestrictedPattern { QString pattern, message, severity = QStringLiteral("warning"); };

struct GroovyRules
{
	CiMap<QString> rules;
	QStringList knownGlobals, knownFunctions, knownApiMembers;
	QList<RestrictedPattern> restricted;
	int restrictedDefaultsVersion = 0;
	QString severityOf(const QString& rule) const;
	static const Kvs& ruleDescriptions();
	static GroovyRules defaults();
	static QString path();
	static GroovyRules load();
	void save() const;
};

// the user defined language of .csc files
namespace calcLanguage
{
inline const QString name = QStringLiteral("Calc Script - Essbase");
inline const QString darkName = QStringLiteral("Calc Script - Essbase (dark mode)");
struct Installed { bool installed = false, updated = false; QStringList othersForCsc; };
struct Files { QString light, dark; bool lightExists = false, darkExists = false; };
Installed ensureInstalled(const QString& settingsDir, const Log& log);
Files files(const QString& settingsDir);
QStringList othersForCsc(const QString& settingsDir);
void reinstall(const QString& settingsDir, const Log& log);
void remove(const QString& settingsDir, const Log& log);
QString build(const CalcCatalog& c, bool dark);
} // namespace calcLanguage

} // namespace calc
