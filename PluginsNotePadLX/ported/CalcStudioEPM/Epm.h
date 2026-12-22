// The REST services of EPM Cloud and what is downloaded from them. GPL v3, see CalcStudioEPM.cpp.
//
// NPLX: the calls are synchronous and run in a worker thread (see Tasks.h), instead of .NET's async methods.

#pragma once

#include <QUrl>

#include <memory>

#include "Rules.h"

class QNetworkAccessManager;
class QNetworkReply;
class QNetworkRequest;

namespace calc
{

void cancelNetwork(bool cancel);                 // at the end of NotePadLX: every request fails at once
void sleepMs(int ms);                            // throws when the network was cancelled

struct Link { QString rel, action, href; };

struct Reply // the common answer of the interop services
{
	QJsonObject json;
	int status = 0;
	QString details;                             // null when missing
	QList<Link> links;
	explicit Reply(const QJsonObject& o = {});
	QString jobStatusUrl() const;
};

struct PlanningJob
{
	qint64 id = 0;
	int code = 0;
	QString statusText, details;
	explicit PlanningJob(const QJsonObject& o = {});
	bool running() const { return code == -1 || code == 2; }
};

class EpmClient
{
public:
	explicit EpmClient(const Connection& c);     // throws without https:// or a password
	~EpmClient();
	QJsonObject get(const QString& relativeUrl, bool large = false);
	QJsonObject post(const QString& relativeUrl, const QJsonObject& body, bool large = false);
	void download(const QString& url, const QString& path);
	void test();
	Reply exportArtifacts(const QString& snapshot, const QString& category, const QStringList& artifacts = {});
	Reply poll(const QString& statusUrl, int minutes);
	void upload(const QString& snapshot, const QByteArray& zip, const Log& log);
	bool deleteSnapshot(const QString& snapshot, const Log& log);
	QString serviceUrl() const;
	static void ensureSameService(const QUrl& service, const QUrl& target);
	static int pollInterval();

private:
	struct Raw { int http = 0; QByteArray body; QString reason; };
	Raw send(const char* verb, const QString& url, const QByteArray& body, int timeoutMs, const char* chunkRange = nullptr);
	QByteArray checked(const Raw& r);
	QString full(const QString& relativeUrl) const;

	Connection _c;
	QUrl _service;
	QByteArray _authorization;
	std::unique_ptr<QNetworkAccessManager> _network;
};

// ---- variables, cubes, dimensions and members, for the validation and the completion

struct SubstitutionVariable { QString name, value, planType; };
struct UserVariable { QString name, dimension, definition; };
struct MemberNode
{
	QString name, alias, parent;
	Kvs fields;
	QString id() const;
};

struct DimensionInfo
{
	QString name, dimType, density;
	QStringList members, aliases;
	QList<MemberNode> nodes;
	Kvs fields;
	QList<const MemberNode*> childrenOf(const QString& parent) const;
	QList<const MemberNode*> positionsOf(const QString& member) const;
	QStringList pathOf(const MemberNode& node) const;

private:
	mutable QHash<QString, QList<int>> _children, _positions;
	mutable bool _indexed = false;
	void index() const;
};
using Dimension = std::shared_ptr<const DimensionInfo>;

class EpmMetadata
{
public:
	bool hasVariables = false;
	QDateTime variablesPulled, dimensionsPulled;
	QList<SubstitutionVariable> substitution;
	QList<UserVariable> user;
	CiMap<QStringList> cubes;                    // the dimensions of each
	CiMap<CiMap<Dimension>> byCube;
	CiMap<Dimension> byName;                     // of all cubes together

	bool hasDimensions() const { return !byName.isEmpty(); }
	bool hasCube(const QString& cube) const { return byCube.contains(cube); }
	Dimension get(const QString& cube, const QString& dimension) const;
	QStringList dimensionsOfMember(const QString& name, const QString& cube = {}) const;
	struct Hit { Dimension dimension; const MemberNode* node = nullptr; };
	Hit memberById(const QString& id) const;
	QList<SubstitutionVariable> substitutionNamed(const QString& name) const;
	const UserVariable* userNamed(const QString& name) const;
	void buildUnion();

	static QString folder(const QString& localFolder);
	static std::shared_ptr<const EpmMetadata> load(const QString& localFolder); // never null
	void saveVariables(const QString& localFolder) const;
	void saveDimensions(const QString& localFolder) const;
	static QDateTime dimensionsPulledAt(const QString& localFolder);

private:
	mutable QHash<QString, QHash<QString, QStringList>> _index;
	mutable QHash<QString, Hit> _ids;
	mutable bool _idsReady = false;
};

namespace density
{
bool isAttribute(const Dimension& d);
bool isChosen(const QString& localFolder, const QString& cube);
bool fromEpm(const EpmMetadata& md, const QString& cube, const QString& dimension);
bool isDense(const QString& localFolder, const EpmMetadata& md, const QString& cube, const QString& dimension);
void setDense(const QString& localFolder, const EpmMetadata& md, const QString& cube, const QString& dimension, bool dense);
QList<std::pair<QString, bool>> fixDimensions(const QString& localFolder, const EpmMetadata& md, const QString& cube); // name, dense; sparse ones first
} // namespace density

struct MetadataResult
{
	int substitution = 0, user = 0, cubes = 0, dimensions = 0, members = 0;
	bool dimensionsRequested = false;
	QString variablesError, dimensionsError;
};
MetadataResult pullMetadata(const Connection& c, bool dimensions, const Log& log, const Log& status);

// ---- pull

struct ArtifactUpdate { QString name, type, modifiedBy, modifiedDate, path; };

namespace changeCheck
{
struct Result
{
	std::optional<ArtifactUpdate> conflict;
	QDateTime pulledAt;
	QString note;
};
struct SincePull { QDateTime pulledAt; QList<ArtifactUpdate> changed; };
void recordBaseline(EpmClient& client, const Connection& c, const Log& log);
Result check(const Connection& c, const ScriptPath& rule);
std::optional<SincePull> changesSincePull(const Connection& c);
void recordOwnDeploy(EpmClient& client, const Connection& c, const ScriptPath& rule, const Log& log);
QString showDate(const QString& s);
} // namespace changeCheck

struct IpmPullResult { int jobs = 0, calendars = 0, skipped = 0; bool events = false; QString folder, cleanupError; };

enum class PullStep { RequestExport, WaitForExport, Download, CleanUp, ExtractScripts, Metadata, Ipm };
class PullException : public EpmException
{
public:
	PullException(PullStep s, const QString& message, const QString& cleanup) : EpmException(message), step(s), cleanupError(cleanup) {}
	PullStep step;
	QString cleanupError;                        // null: the export was removed from EPM
};
struct PullOptions { bool calculations = true, metadata = true, dimensions = false, ipm = false; };
struct PullResult
{
	int copied = 0, skipped = 0, variables = 0;
	QString scriptsDir, cleanupError;
	std::optional<MetadataResult> metadata;
	bool changesChecked = false;
	QStringList changedSincePull;
	QDateTime previousPull;
	std::optional<IpmPullResult> ipm;
	QString ipmError;
};
PullResult pullCalculations(const Connection& c, const PullOptions& options, const Log& log, const std::function<void(PullStep)>& step, const Log& metadataStatus,
	const std::function<void(const MetadataResult&)>& metadataDone);
void downloadSnapshot(EpmClient& client, const QString& snapshot, const QString& zip, const Log& log);
QString removeSnapshot(EpmClient& client, const QString& snapshot, const Log& log); // the problem, null when it was removed

// ---- deploy

enum class DeployStep { BuildPackage, Upload, Import, CleanUp };
struct DeployResult { QString jobId, importDetails, cleanupError; };
using DeploySteps = std::function<void(DeployStep)>;
DeployResult deployRule(const Connection& c, const ScriptPath& rule, const DeployPlan& plan, const Log& log, const DeploySteps& step);
DeployResult deployRuleSet(const Connection& c, const QString& application, const QString& name, const DeployPlan& plan, const Log& log, const DeploySteps& step);
void uploadAndImport(EpmClient& client, const QString& snapshot, const QByteArray& zip, const QString& what, DeployResult& result, const Log& log, const DeploySteps& step);
QString snapshotName(const QString& user);

// ---- run

enum class ExecuteStep { Deploy, Submit, Run };
struct ExecuteResult { qint64 jobId = 0; QString statusText, details, response; };
class RuleFailed : public EpmException
{
public:
	RuleFailed(const QString& message, const ExecuteResult& r) : EpmException(message), result(r) {}
	ExecuteResult result;
};
using ExecuteSteps = std::function<void(ExecuteStep)>;
ExecuteResult executeJob(const Connection& c, const QString& jobType, const QString& name, const QJsonObject& parameters, const QString& what, const Log& log, const ExecuteSteps& step);
QString extractResponse(const QString& details);

} // namespace calc
