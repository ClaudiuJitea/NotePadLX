// Pull, deploy and run. GPL v3, see CalcStudioEPM.cpp.

#include "Epm.h"
#include "Ipm.h"

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QLocale>
#include <QTemporaryDir>
#include <QTimeZone>
#include <QUrl>

#include <atomic>
#include <thread>

namespace calc
{

static QString lastSegment(const QString& url) { return nameOf(trimEndOf(url, "/")); }
static QString orNone(const QString& s) { return s.isNull() ? QStringLiteral("(no details)") : s; }
static void sayLinks(const Log& log, const char* what, const QList<Link>& links)
{
	for (const Link& l : links)
		say(log, QStringLiteral("  %1 rel='%2' action='%3' href='%4'").arg(QLatin1String(what), l.rel, l.action, l.href));
}

// ---- what changed in EPM since the pull

namespace changeCheck
{

namespace
{

const QString category = QStringLiteral("Calculation Manager");

struct Store
{
	QDateTime pulledAt;
	QList<ArtifactUpdate> baseline;
	CiMap<ArtifactUpdate> deployed;
	CiSet pendingOwn;
};

QString file(const QString& localFolder) { return join(EpmMetadata::folder(localFolder), QStringLiteral("rule_changes.json")); }

QJsonObject toJson(const ArtifactUpdate& u)
{
	return { { QStringLiteral("ArtifactName"), u.name }, { QStringLiteral("ArtifactType"), u.type }, { QStringLiteral("ModifiedBy"), u.modifiedBy },
		{ QStringLiteral("ModifiedDate"), u.modifiedDate }, { QStringLiteral("Path"), u.path } };
}
ArtifactUpdate fromJson(const QJsonObject& o)
{
	return { o.value(QLatin1String("ArtifactName")).toString(), o.value(QLatin1String("ArtifactType")).toString(), o.value(QLatin1String("ModifiedBy")).toString(),
		o.value(QLatin1String("ModifiedDate")).toString(), o.value(QLatin1String("Path")).toString() };
}

std::optional<Store> load(const QString& localFolder)
{
	const QJsonObject o = readJson(file(localFolder)).object();
	if (o.isEmpty())
		return {};
	Store s;
	s.pulledAt = QDateTime::fromString(o.value(QLatin1String("PulledAtUtc")).toString(), Qt::ISODate).toUTC();
	for (const QJsonValue& v : o.value(QLatin1String("Baseline")).toArray())
		s.baseline.append(fromJson(v.toObject()));
	const QJsonObject d = o.value(QLatin1String("Deployed")).toObject();
	for (auto it = d.begin(); it != d.end(); ++it)
		s.deployed[it.key()] = fromJson(it->toObject());
	for (const QJsonValue& v : o.value(QLatin1String("PendingOwn")).toArray())
		s.pendingOwn.add(v.toString());
	return s;
}

void save(const QString& localFolder, const Store& s)
{
	QJsonArray b;
	QJsonObject d;
	for (const ArtifactUpdate& u : s.baseline)
		b.append(toJson(u));
	for (const auto& [k, u] : s.deployed)
		d.insert(k, toJson(u));
	writeJson(file(localFolder), QJsonDocument(QJsonObject { { QStringLiteral("PulledAtUtc"), s.pulledAt.toUTC().toString(Qt::ISODate) }, { QStringLiteral("Baseline"), b },
		{ QStringLiteral("Deployed"), d }, { QStringLiteral("PendingOwn"), QJsonArray::fromStringList(s.pendingOwn.items()) } }));
}

QDateTime parsed(const QString& s)
{
	for (const char* f : { "MM/dd/yyyy HH:mm:ss", "M/d/yyyy H:mm:ss", "MM/dd/yyyy hh:mm:ss AP", "M/d/yyyy h:mm:ss AP", "MM/dd/yyyy HH:mm", "MM/dd/yyyy", "yyyy-MM-dd HH:mm:ss",
			 "yyyy-MM-dd HH:mm:ss.zzz", "yyyy-MM-ddTHH:mm:ss", "yyyy-MM-dd HH:mm", "yyyy-MM-dd" })
		if (QDateTime d = QLocale::c().toDateTime(s.trimmed(), QString::fromLatin1(f)); d.isValid())
		{
			d.setTimeZone(QTimeZone::UTC);
			return d;
		}
	return {};
}

bool newer(const QString& a, const QString& b)
{
	const QDateTime x = parsed(a), y = parsed(b);
	return x.isValid() && y.isValid() ? x > y : a > b;
}

bool sameUser(const QString& a, const QString& b)
{
	const auto n = [](const QString& s) {
		const QString t = s.trimmed();
		const qsizetype at = t.indexOf(QLatin1Char('@'));
		return at > 0 ? t.left(at) : t;
	};
	return same(n(a), n(b));
}

QList<ArtifactUpdate> query(EpmClient& client, const QString& name, const QDate& from, const QDate& to)
{
	const QJsonObject o = client.post(QStringLiteral("/interop/rest/v2/migration/artifactupdates"), {
		{ QStringLiteral("artifactName"), name }, { QStringLiteral("artifactType"), QStringLiteral("*") }, { QStringLiteral("modifiedBy"), QStringLiteral("*") },
		{ QStringLiteral("startDate"), from.toString(Qt::ISODate) }, { QStringLiteral("endDate"), to.toString(Qt::ISODate) }, { QStringLiteral("categories"), QJsonArray { category } } });
	if (o.isEmpty())
		throw EpmException(QStringLiteral("empty response from List Updated Artifacts"));
	const Reply r(o);
	if (r.status != 0)
		throw EpmException(QStringLiteral("List Updated Artifacts returned status %1: %2").arg(r.status).arg(r.details));
	QList<ArtifactUpdate> out;
	for (const QJsonValue& v : o.value(QLatin1String("items")).toArray())
	{
		const QJsonObject i = v.toObject();
		const auto t = [&](const char* k) { return i.value(QLatin1String(k)).toString(); };
		if (!t("artifactName").isEmpty())
			out.append({ t("artifactName"), i.contains(QLatin1String("artifactType")) ? t("artifactType") : t("artifacttype"), t("modifiedBy"), t("modifiedDate"), t("path") });
	}
	return out;
}

std::optional<ArtifactUpdate> latestOf(const QList<ArtifactUpdate>& items, const QString& rule, const QString& cube)
{
	QList<ArtifactUpdate> named, inCube;
	for (const ArtifactUpdate& u : items)
		if (same(u.name, rule))
		{
			named.append(u);
			if (!cube.isEmpty() && containsCi(u.path.split(QLatin1Char('/')), cube))
				inCube.append(u);
		}
	std::optional<ArtifactUpdate> best;
	for (const ArtifactUpdate& u : inCube.isEmpty() ? named : inCube)
		if (!best || newer(u.modifiedDate, best->modifiedDate))
			best = u;
	return best;
}

QString keyOf(const ScriptPath& r) { return QStringLiteral("%1/%2/%3").arg(r.planType, r.cube, r.rule); }
QDate today() { return QDateTime::currentDateTimeUtc().date(); }

} // namespace

QString showDate(const QString& s)
{
	const QDateTime d = parsed(s);
	return d.isValid() ? d.toString(QStringLiteral("yyyy-MM-dd HH:mm")) + QStringLiteral(" UTC") : s;
}

void recordBaseline(EpmClient& client, const Connection& c, const Log& log)
{
	constexpr int days = 180;
	try
	{
		Store s;
		s.baseline = query(client, QStringLiteral("*"), today().addDays(-days), today().addDays(1));
		s.pulledAt = QDateTime::currentDateTimeUtc();
		save(c.folder, s);
		say(log, QStringLiteral("Change tracking: %1 Calculation Manager change(s) in the last %2 days recorded (Deploy warns about newer ones).").arg(s.baseline.size()).arg(days));
	}
	catch (const EpmException& e)
	{
		say(log, QStringLiteral("[WARN] Change tracking unavailable (%1): Deploy can't warn about rules changed in EPM after this pull.").arg(e.message()));
		QFile::remove(file(c.folder)); // an older one wouldn't match the pulled files
	}
}

Result check(const Connection& c, const ScriptPath& rule)
{
	Result r;
	auto store = load(c.folder);
	if (!store)
	{
		r.note = QStringLiteral("not checked: no change-tracking data — pull once with this version");
		return r;
	}
	r.pulledAt = store->pulledAt;
	EpmClient client(c);
	const auto latest = latestOf(query(client, rule.rule, store->pulledAt.date().addDays(-2), today().addDays(1)), rule.rule, rule.cube);
	const QString key = keyOf(rule), nothing = QStringLiteral("no change since the pull");
	if (!latest)
	{
		r.note = nothing;
		return r;
	}
	// deployed from here, but EPM hadn't listed it then
	if (store->pendingOwn.contains(key) && sameUser(latest->modifiedBy, c.username))
	{
		store->pendingOwn.remove(key);
		store->deployed[key] = *latest;
		save(c.folder, *store);
		r.note = QStringLiteral("the latest change is this PC's deploy");
		return r;
	}
	const ArtifactUpdate* own = store->deployed.find(key);
	const auto baseline = own ? std::optional(*own) : latestOf(store->baseline, rule.rule, rule.cube);
	if (!baseline || newer(latest->modifiedDate, baseline->modifiedDate))
		r.conflict = latest;
	else
		r.note = nothing;
	return r;
}

std::optional<SincePull> changesSincePull(const Connection& c)
{
	const auto store = load(c.folder);
	if (!store)
		return {};
	EpmClient client(c);
	CiMap<ArtifactUpdate> latest;
	const auto id = [](const ArtifactUpdate& u) { return u.name + QChar(1) + u.path; };
	for (const ArtifactUpdate& u : query(client, QStringLiteral("*"), store->pulledAt.date().addDays(-2), today().addDays(1)))
		if (const ArtifactUpdate* known = latest.find(id(u)); !known || newer(u.modifiedDate, known->modifiedDate))
			latest[id(u)] = u;
	SincePull out { store->pulledAt, {} };
	for (const auto& [k, u] : latest)
	{
		const ArtifactUpdate* baseline = nullptr;
		for (const ArtifactUpdate& b : store->baseline)
			if (same(b.name, u.name) && same(b.path, u.path) && (!baseline || newer(b.modifiedDate, baseline->modifiedDate)))
				baseline = &b;
		if (baseline && !newer(u.modifiedDate, baseline->modifiedDate))
			continue;
		bool own = false;
		for (const auto& [dk, d] : store->deployed)
			own = own || (same(d.name, u.name) && !newer(u.modifiedDate, d.modifiedDate));
		if (sameUser(u.modifiedBy, c.username))
			for (const QString& p : store->pendingOwn.items())
				own = own || p.endsWith(QLatin1Char('/') + u.name, Qt::CaseInsensitive);
		if (!own)
			out.changed.append(u);
	}
	return out;
}

void recordOwnDeploy(EpmClient& client, const Connection& c, const ScriptPath& rule, const Log& log)
{
	auto store = load(c.folder);
	if (!store)
		return;
	const QString key = keyOf(rule);
	try
	{
		const auto latest = latestOf(query(client, rule.rule, today().addDays(-1), today().addDays(1)), rule.rule, rule.cube);
		if (latest && sameUser(latest->modifiedBy, c.username))
		{
			store->deployed[key] = *latest;
			store->pendingOwn.remove(key);
		}
		else
			store->pendingOwn.add(key);
	}
	catch (const EpmException& e)
	{
		store->pendingOwn.add(key);
		say(log, QStringLiteral("  Change tracking: could not read the rule's new change date (%1).").arg(e.message()));
	}
	try { save(c.folder, *store); }
	catch (const EpmException& e) { say(log, QStringLiteral("  [WARN] ") + e.message()); }
}

} // namespace changeCheck

// ---- pull

QString removeSnapshot(EpmClient& client, const QString& snapshot, const Log& log)
{
	say(log, QStringLiteral("Deleting server snapshot '%1'…").arg(snapshot));
	try
	{
		const bool deleted = client.deleteSnapshot(snapshot, log);
		say(log, deleted ? QStringLiteral("Server snapshot deleted.") : QStringLiteral("Note: snapshot not found on server (may have been deleted already)."));
		return deleted ? QString() : QStringLiteral("EPM Cloud reported the snapshot as not found.");
	}
	catch (const EpmException& e)
	{
		say(log, QStringLiteral("[WARN] Could not delete server snapshot: ") + e.message());
		return e.message();
	}
}

void downloadSnapshot(EpmClient& client, const QString& snapshot, const QString& zip, const Log& log)
{
	say(log, QStringLiteral("Requesting download of '%1.zip'…").arg(snapshot));
	const QJsonObject o = client.post(QStringLiteral("/interop/rest/v2/files/download"), { { QStringLiteral("fileName"), snapshot + QStringLiteral(".zip") } });
	if (o.isEmpty())
		throw EpmException(QStringLiteral("EPM Cloud returned an empty response to the download request."));
	const Reply r(o);
	say(log, QStringLiteral("Download response: status=%1, links=%2").arg(r.status).arg(r.links.size()));
	sayLinks(log, "Download link", r.links);
	QString url;
	if (r.status == -1)
	{
		const QString status = r.jobStatusUrl();
		if (blank(status))
			throw EpmException(QStringLiteral("Download response had status=-1 but no 'Job Status' link to poll."));
		say(log, QStringLiteral("Download job accepted (ID: %1). Waiting for file to be ready…").arg(lastSegment(status)));
		const Reply done = client.poll(status, 10);
		sayLinks(log, "Completed link", done.links);
		for (const Link& l : done.links)
			if (url.isEmpty() && same(l.action, QStringLiteral("GET")) && !same(l.rel, QStringLiteral("Job Status")) && !same(l.rel, QStringLiteral("self")))
				url = l.href;
	}
	else if (r.status != 0)
		throw EpmException(QStringLiteral("Download request returned unexpected status %1.").arg(r.status));
	if (blank(url))
	{
		url = client.serviceUrl() + QStringLiteral("/interop/rest/v1/files/outbox/") + QString::fromLatin1(QUrl::toPercentEncoding(snapshot + QStringLiteral(".zip")));
		say(log, QStringLiteral("No GET link in completed status. Trying v1 outbox: ") + url);
	}
	else
		say(log, QStringLiteral("Fetching file from completed-status link: ") + url);
	client.download(url, zip);
	QFile f(zip);
	if (!f.open(QIODevice::ReadOnly))
		throw EpmException(QStringLiteral("Could not open '%1': %2").arg(zip, f.errorString()));
	say(log, QStringLiteral("Fetch complete (%1 bytes). Validating…").arg(f.size()));
	const QByteArray start = f.read(4000);
	if (!start.startsWith("PK"))
		throw EpmException(QStringLiteral("Downloaded file is not a valid ZIP (%1 bytes). Server response:\n%2").arg(f.size()).arg(QString::fromUtf8(start)));
	say(log, QStringLiteral("ZIP valid (%1 KB).").arg(f.size() / 1024));
}

static void pullIpm(const Connection& c, PullResult& result, const Log& log, const std::function<void(PullStep)>& step, bool alone)
{
	step(PullStep::Ipm);
	try { result.ipm = ipm::pull(c, log); }
	catch (const EpmException& e)
	{
		if (alone)
			throw PullException(PullStep::Ipm, e.message(), {});
		result.ipmError = e.message();
		say(log, QStringLiteral("[IPM] [WARN] ") + e.message());
	}
}

PullResult pullCalculations(const Connection& c, const PullOptions& options, const Log& log, const std::function<void(PullStep)>& stepped, const Log& metadataStatus,
	const std::function<void(const MetadataResult&)>& metadataDone)
{
	if (!options.calculations && !options.metadata && !options.ipm)
		throw EpmException(QStringLiteral("Nothing to pull."));
	PullResult result;
	const auto step = [&](PullStep s) { if (stepped) stepped(s); };
	// beside everything else
	MetadataResult metadata;
	std::atomic<bool> metadataReady { false };
	struct Joined
	{
		std::thread t;
		~Joined() { if (t.joinable()) t.join(); }
	} worker;
	if (options.metadata)
		worker.t = std::thread([&] {
			metadata.dimensionsRequested = options.dimensions;
			try { metadata = pullMetadata(c, options.dimensions, log, metadataStatus); }
			catch (const std::exception& e) { metadata.variablesError = messageOf(e); }
			metadataReady = true;
			if (metadataDone)
				metadataDone(metadata);
		});
	const auto takeMetadata = [&] {
		if (!options.metadata)
			return;
		worker.t.join();
		result.metadata = metadata;
	};
	if (!options.calculations)
	{
		if (options.metadata)
		{
			step(PullStep::Metadata);
			takeMetadata();
			say(log, QStringLiteral("Variables%1 updated; the calculation scripts were left as they are.").arg(options.dimensions ? QStringLiteral(", dimensions and members") : QString()));
		}
		if (options.ipm)
			pullIpm(c, result, log, step, true);
		return result;
	}
	const QString snapshot = QStringLiteral("AllCalcArtifacts_") + QDateTime::currentDateTimeUtc().toString(QStringLiteral("yyyyMMdd_HHmmss"));
	const QTemporaryDir temp;
	const QString zip = temp.filePath(snapshot + QStringLiteral(".zip"));
	EpmClient client(c);
	bool accepted = false, cleaned = false;
	PullStep current = PullStep::RequestExport;
	try
	{
		step(current);
		say(log, QStringLiteral("Submitting 'Calculation Manager' export (snapshot: %1)…").arg(snapshot));
		const Reply r = client.exportArtifacts(snapshot, changeCheck::category);
		if (r.json.isEmpty())
			throw EpmException(QStringLiteral("EPM Cloud returned an empty response to the export request."));
		say(log, QStringLiteral("Export response: status=%1, links=%2").arg(r.status).arg(r.links.size()));
		sayLinks(log, "Link", r.links);
		const QString status = r.jobStatusUrl();
		if (blank(status))
			throw EpmException(QStringLiteral("Export response did not include a 'Job Status' link. Cannot poll for completion."));
		accepted = true; // a snapshot may exist from here on
		say(log, QStringLiteral("Export job accepted (ID: %1). Polling for completion…").arg(lastSegment(status)));
		step(current = PullStep::WaitForExport);
		const Reply done = client.poll(status, 30);
		say(log, QStringLiteral("Export job %1 completed. details='%2'").arg(lastSegment(status), done.details));
		sayLinks(log, "Export-done link", done.links);
		try
		{
			if (const auto since = changeCheck::changesSincePull(c))
			{
				result.previousPull = since->pulledAt;
				result.changesChecked = true;
				QStringList names, shown;
				for (const ArtifactUpdate& u : since->changed)
				{
					names.append(u.name);
					if (shown.size() < 20)
						shown.append(QStringLiteral("%1 (%2, %3)").arg(u.name, u.modifiedBy, changeCheck::showDate(u.modifiedDate)));
				}
				result.changedSincePull = distinctCi(names);
				say(log, QStringLiteral("Change check: %1 Calculation Manager change(s) since the last pull").arg(result.changedSincePull.size())
					+ (shown.isEmpty() ? QStringLiteral(".") : QStringLiteral(": ") + shown.join(QStringLiteral("; "))));
			}
		}
		catch (const EpmException& e) { say(log, QStringLiteral("Change check not possible: ") + e.message()); }
		changeCheck::recordBaseline(client, c, log);
		step(current = PullStep::Download);
		QString problem;
		for (int attempt = 1; attempt <= 2; ++attempt)
		{
			try
			{
				downloadSnapshot(client, snapshot, zip, log);
				problem = QString();
				break;
			}
			catch (const EpmException& e)
			{
				problem = e.message();
				if (attempt == 1)
				{
					say(log, QStringLiteral("[WARN] Download failed: %1\nRetrying the download once in 5 s…").arg(problem));
					sleepMs(std::min(5000, EpmClient::pollInterval() * 2));
				}
			}
		}
		step(PullStep::CleanUp);
		result.cleanupError = removeSnapshot(client, snapshot, log);
		cleaned = true;
		if (!problem.isNull())
			throw PullException(PullStep::Download, QStringLiteral("The download failed twice: %1 (%2)").arg(problem, result.cleanupError.isNull()
				? QStringLiteral("the export was removed from EPM Cloud") : QStringLiteral("the export could not be removed from EPM Cloud: ") + result.cleanupError), result.cleanupError);
		step(PullStep::ExtractScripts);
		const QString dir = join(c.folder, paths::calcManagerDir);
		unzip([&] { // a damaged file is noticed before the old ones are gone
			QFile f(zip);
			return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
		}());
		readOnlyScripts::clearDirectory(dir, { paths::scriptsRoot(c.folder, c.name) });
		makeDir(dir);
		unzipTo(zip, dir);
		say(log, QStringLiteral("Extraction complete. Parsing Calculation Manager XML files…"));
		const Extracted x = extractScripts(c.folder, c.name, log);
		result.copied = x.copied;
		result.skipped = x.skipped;
		result.scriptsDir = x.scriptsDir;
		result.variables = x.variables;
		if (c.readOnly)
			say(log, QStringLiteral("Read-only connection: %1 pulled files marked read-only.").arg(readOnlyScripts::apply(dir, true)));
		if (options.metadata && !metadataReady)
		{
			step(PullStep::Metadata);
			say(log, QStringLiteral("Scripts ready; waiting for the metadata download to finish…"));
		}
		takeMetadata();
	}
	catch (const PullException&) { throw; }
	catch (const EpmException& e)
	{
		if (!accepted || cleaned)
			throw;
		say(log, QStringLiteral("The pull stopped (%1). Removing the export from EPM Cloud so it isn't left behind…").arg(e.message()));
		throw PullException(current, e.message(), removeSnapshot(client, snapshot, log));
	}
	say(log, QStringLiteral("Pull complete. All Calculation Manager scripts are up to date."));
	if (options.ipm)
		pullIpm(c, result, log, step, false);
	return result;
}

// ---- deploy

QString snapshotName(const QString& user)
{
	QString part = user.isEmpty() ? QStringLiteral("User") : user;
	if (const qsizetype at = part.indexOf(QLatin1Char('@')); at > 0)
		part.truncate(at);
	part.replace(rx("[^\\w-]"), QStringLiteral("_")); // no dot either: EPM takes the name up to the first one
	return QStringLiteral("NPP_%1_%2").arg(part, QDateTime::currentDateTimeUtc().toString(QStringLiteral("yyyyMMddHHmmss")));
}

void uploadAndImport(EpmClient& client, const QString& snapshot, const QByteArray& zip, const QString& what, DeployResult& result, const Log& log, const DeploySteps& step)
{
	say(log, QStringLiteral("Package built (%1 KB). Proceeding with upload…").arg(zip.size() / 1024));
	if (step)
		step(DeployStep::Upload);
	try { client.upload(snapshot, zip, log); }
	catch (const EpmException& e) { throw EpmException(QStringLiteral("Upload failed: ") + e.message(), e.http()); }
	say(log, QStringLiteral("Upload complete."));
	if (step)
		step(DeployStep::Import);
	say(log, QStringLiteral("Starting migration import job…"));
	Reply r;
	try { r = Reply(client.post(QStringLiteral("/interop/rest/v2/snapshots/import"), { { QStringLiteral("snapshotName"), snapshot } })); }
	catch (const EpmException& e) { throw EpmException(QStringLiteral("Failed to start import: ") + e.message(), e.http()); }
	if (r.json.isEmpty())
		throw EpmException(QStringLiteral("EPM Cloud returned an empty response to the import request."));
	if (r.status > 0)
		throw EpmException(QStringLiteral("EPM rejected the import (status %1): %2").arg(r.status).arg(orNone(r.details)));
	if (r.status == 0)
	{
		say(log, what + QStringLiteral(" deployed successfully to EPM Cloud (synchronous)."));
		return;
	}
	const QString status = r.jobStatusUrl();
	if (blank(status))
		throw EpmException(QStringLiteral("Import response did not include a 'Job Status' link. Cannot poll for completion."));
	result.jobId = lastSegment(status);
	say(log, QStringLiteral("Import job accepted (ID: %1). Waiting for completion…").arg(result.jobId));
	QString details;
	try { details = client.poll(status, 30).details; }
	catch (const EpmException& e) { throw EpmException(QStringLiteral("Import job %1 failed: %2").arg(result.jobId, e.message()), e.http()); }
	if (blank(details))
		say(log, QStringLiteral("%1 deployed successfully to EPM Cloud (job %2).").arg(what, result.jobId));
	else
	{
		result.importDetails = details;
		say(log, QStringLiteral("%1 deployed (job %2): %3").arg(what, result.jobId, details));
	}
}

DeployResult deployRule(const Connection& c, const ScriptPath& rule, const DeployPlan& plan, const Log& log, const DeploySteps& step)
{
	DeployResult result;
	const QString snapshot = snapshotName(c.username);
	say(log, QStringLiteral("Snapshot name: %1.zip").arg(snapshot));
	EpmClient client(c);
	if (step)
		step(DeployStep::BuildPackage);
	say(log, QStringLiteral("Building deployment package for %1…").arg(plan.targets()));
	for (const QString& t : plan.inlinedTemplates)
		say(log, QStringLiteral("  Planning copy: inlined template ") + t);
	for (const QString& b : plan.planningBlockers)
		say(log, QStringLiteral("  [ACTION NEEDED] Not deployable to Planning: ") + b);
	QString xml;
	const QByteArray zip = package::build(c.application, rule, plan, c.username, c.folder, xml, log);
	uploadAndImport(client, snapshot, zip, QStringLiteral("Rule '%1'").arg(rule.rule), result, log, step);
	try { package::saveDeployedRuleXml(c.folder, rule, xml); } // Execute reads the prompts from it
	catch (const EpmException& e) { say(log, QStringLiteral("  [WARN] Could not record the deployed version locally: ") + e.message()); }
	planningPending::set(c.folder, rule.planType, rule.cube, rule.rule, !plan.includesPlanning());
	changeCheck::recordOwnDeploy(client, c, rule, log);
	if (step)
		step(DeployStep::CleanUp);
	result.cleanupError = removeSnapshot(client, snapshot, log);
	return result;
}

DeployResult deployRuleSet(const Connection& c, const QString& application, const QString& name, const DeployPlan& plan, const Log& log, const DeploySteps& step)
{
	DeployResult result;
	const QString snapshot = snapshotName(c.username);
	say(log, QStringLiteral("Snapshot name: %1.zip").arg(snapshot));
	EpmClient client(c);
	if (step)
		step(DeployStep::BuildPackage);
	say(log, QStringLiteral("Building the deployment package for RuleSet '%1' (Calculation Manager only)…").arg(name));
	uploadAndImport(client, snapshot, package::buildRuleSet(application, name, plan.ruleXml, c.username, c.folder), QStringLiteral("RuleSet '%1'").arg(name), result, log, step);
	try
	{
		const QString pulled = ruleSet::pulledPath(c.folder, application, name);
		makeDir(dirOf(pulled));
		writeText(pulled, plan.ruleXml);
	}
	catch (const EpmException& e) { say(log, QStringLiteral("  [WARN] Could not record the deployed version locally: ") + e.message()); }
	changeCheck::recordOwnDeploy(client, c, { application, ruleSet::folderName, name }, log);
	if (step)
		step(DeployStep::CleanUp);
	result.cleanupError = removeSnapshot(client, snapshot, log);
	return result;
}

// ---- run

QString extractResponse(const QString& details)
{
	static const QRegularExpression label = rx("^\\s*Log messages\\s*:[ \\t]*\\n?", QRegularExpression::CaseInsensitiveOption);
	return trimEndOf(lf(details).remove(label), "\n \t");
}

ExecuteResult executeJob(const Connection& c, const QString& jobType, const QString& name, const QJsonObject& parameters, const QString& what, const Log& log, const ExecuteSteps& step)
{
	if (blank(name))
		throw EpmException(QStringLiteral("Job name must not be empty."));
	const QString lower = what.toLower();
	ExecuteResult result;
	EpmClient client(c);
	if (step)
		step(ExecuteStep::Submit);
	say(log, QStringLiteral("Submitting %1 job '%2'…").arg(jobType, name));
	for (auto it = parameters.begin(); it != parameters.end(); ++it)
		say(log, QStringLiteral("  %1 = %2").arg(it.key(), ipm::show(*it)));
	QJsonObject o;
	try { o = client.post(QStringLiteral("jobs"), { { QStringLiteral("jobType"), jobType }, { QStringLiteral("jobName"), name }, { QStringLiteral("parameters"), parameters } }); }
	catch (const EpmException& e) { throw EpmException(QStringLiteral("EPM Cloud did not accept the %1: %2").arg(lower, e.message()), e.http()); }
	if (o.isEmpty())
		throw EpmException(QStringLiteral("EPM Cloud returned an empty response to the job submission."));
	const auto compact = [](const QJsonObject& j) { return QString::fromUtf8(QJsonDocument(j).toJson(QJsonDocument::Compact)); };
	say(log, QStringLiteral("  Response: ") + compact(o));
	PlanningJob job(o);
	const qint64 id = result.jobId = job.id;
	say(log, QStringLiteral("%1 job %2 submitted — %3.").arg(what).arg(id).arg(job.statusText));
	if (step)
		step(ExecuteStep::Run);
	QElapsedTimer t;
	t.start();
	QString last = job.statusText, final;
	while (job.running() && id > 0)
	{
		if (t.elapsed() > 30 * 60'000)
			throw EpmException(QStringLiteral("%1 job %2 did not finish within 30 minutes. It may still be running — check the Jobs console in EPM Cloud.").arg(what).arg(id));
		sleepMs(EpmClient::pollInterval());
		const QJsonObject s = client.get(QStringLiteral("jobs/%1").arg(id));
		if (s.isEmpty())
			throw EpmException(QStringLiteral("Received an empty status response for job %1.").arg(id));
		final = compact(s);
		job = PlanningJob(s);
		if (job.statusText != last)
			say(log, QStringLiteral("%1 job %2: %3").arg(what).arg(id).arg(job.statusText));
		last = job.statusText;
	}
	if (!final.isNull())
		say(log, QStringLiteral("  Final status: ") + final);
	result.statusText = job.statusText;
	result.details = job.details;
	result.response = extractResponse(job.details);
	say(log, QString());
	say(log, QStringLiteral("──────── %1 output ────────").arg(what));
	if (result.response.isEmpty())
		say(log, QStringLiteral("» (the %1 returned no messages)").arg(lower));
	else
		for (const QString& line : result.response.split(QLatin1Char('\n')))
			say(log, QStringLiteral("» ") + line);
	say(log, QStringLiteral("─────────────────────────────"));
	if (job.code != 0)
		throw RuleFailed(QStringLiteral("The %1 finished with status '%2'.").arg(lower, job.statusText)
			+ (result.response.isEmpty() ? QString() : QStringLiteral(" See the response below.")), result);
	return result;
}

} // namespace calc
