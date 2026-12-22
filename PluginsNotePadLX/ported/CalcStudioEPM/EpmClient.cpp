// The REST client of EPM Cloud. GPL v3, see CalcStudioEPM.cpp.

#include "Epm.h"

#include <QElapsedTimer>
#include <QEventLoop>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QThread>
#include <QTimer>

#include <atomic>

namespace calc
{

static std::atomic<bool> g_cancelled { false };

void cancelNetwork(bool cancel) { g_cancelled = cancel; }

static void checkCancelled()
{
	if (g_cancelled)
		throw EpmException(QStringLiteral("NotePadLX is closing."));
}

void sleepMs(int ms)
{
	QElapsedTimer t;
	t.start();
	while (t.elapsed() < ms)
	{
		checkCancelled();
		QThread::msleep(static_cast<unsigned long>(qBound(qint64(1), qint64(ms) - t.elapsed(), qint64(100))));
	}
	checkCancelled();
}

static QString text(const QJsonValue& v) { return v.isString() ? QStringLiteral("") + v.toString() : v.isDouble() ? v.toVariant().toString() : QString(); }

Reply::Reply(const QJsonObject& o) : json(o), status(o.value(QLatin1String("status")).toInt()), details(text(o.value(QLatin1String("details"))))
{
	for (const QJsonValue& l : o.value(QLatin1String("links")).toArray())
		links.append({ text(l[QLatin1String("rel")]), text(l[QLatin1String("action")]), text(l[QLatin1String("href")]) });
}

QString Reply::jobStatusUrl() const
{
	for (const Link& l : links)
		if (same(l.rel, QStringLiteral("Job Status")))
			return l.href;
	return {};
}

PlanningJob::PlanningJob(const QJsonObject& o)
{
	const QString raw = text(o.value(QLatin1String("status"))), descriptive = text(o.value(QLatin1String("descriptiveStatus"))), job = text(o.value(QLatin1String("jobStatus")));
	id = o.value(QLatin1String("jobId")).toVariant().toLongLong();
	details = text(o.value(QLatin1String("details")));
	bool number = false;
	code = raw.toInt(&number);
	if (!number)
	{
		const QString s = !raw.isNull() ? raw : !descriptive.isNull() ? descriptive : job;
		code = s.contains(QLatin1String("progress"), Qt::CaseInsensitive) || s.contains(QLatin1String("process"), Qt::CaseInsensitive) ? -1
			: s.contains(QLatin1String("complete"), Qt::CaseInsensitive) ? 0 : 1;
	}
	statusText = !blank(descriptive) ? descriptive : !blank(job) ? job
		: code == -1 ? QStringLiteral("Processing") : code == 0 ? QStringLiteral("Completed") : code == 2 ? QStringLiteral("Cancel pending")
		: code == 3 ? QStringLiteral("Cancelled") : code == 4 ? QStringLiteral("Invalid parameter") : QStringLiteral("Error");
}

EpmClient::EpmClient(const Connection& c) : _c(c), _service(c.serviceUrl.trimmed(), QUrl::StrictMode)
{
	// checked here too: a connection can also come from a file, and the password goes with every request
	if (!_service.isValid() || _service.scheme() != QLatin1String("https") || _service.host().isEmpty())
		throw EpmException(QStringLiteral("The service URL of the connection '%1' must be an https:// address (it is '%2'). Correct it in Configure EPM Connection.").arg(c.name, c.serviceUrl));
	const QString password = credentials::password(c);
	if (password.isNull())
		throw EpmException(QStringLiteral("No password is available for the connection '%1'. Run the action again and enter it when asked.").arg(c.name));
	_authorization = "Basic " + (c.username + QLatin1Char(':') + password).toUtf8().toBase64();
	_network = std::make_unique<QNetworkAccessManager>();
}

EpmClient::~EpmClient() = default;

int EpmClient::pollInterval()
{
	const int ms = qEnvironmentVariableIntValue("NPLX_CALCSTUDIO_POLL_MS"); // for the tests
	return ms > 0 ? ms : 3000;
}

QString EpmClient::serviceUrl() const { return trimEndOf(_c.serviceUrl.trimmed(), "/"); }

static int portOf(const QUrl& u) { return u.port(443); }
static QString authority(const QUrl& u) { return u.toString(QUrl::RemovePath | QUrl::RemoveQuery | QUrl::RemoveFragment | QUrl::RemoveUserInfo); }

void EpmClient::ensureSameService(const QUrl& service, const QUrl& target)
{
	if (target.isValid() && target.scheme() == QLatin1String("https") && same(target.host(), service.host()) && portOf(target) == portOf(service))
		return;
	throw EpmException(QStringLiteral("Refused to send the EPM credentials to %1: it is not the connection's service %2.")
		.arg(target.isValid() && !target.isRelative() ? authority(target) : QStringLiteral("(no address)"), authority(service)));
}

QString EpmClient::full(const QString& relative) const
{
	if (relative.startsWith(QLatin1String("http://"), Qt::CaseInsensitive) || relative.startsWith(QLatin1String("https://"), Qt::CaseInsensitive))
		return relative;
	if (relative.startsWith(QLatin1String("/interop"), Qt::CaseInsensitive))
		return serviceUrl() + relative;
	const QString base = serviceUrl() + QStringLiteral("/HyperionPlanning/rest/v3/applications/") + QString::fromLatin1(QUrl::toPercentEncoding(_c.application));
	return relative.isEmpty() ? base : base + QLatin1Char('/') + relative;
}

EpmClient::Raw EpmClient::send(const char* verb, const QString& url, const QByteArray& body, int timeoutMs, const char* chunkRange)
{
	checkCancelled();
	const QUrl target(url, QUrl::StrictMode);
	ensureSameService(_service, target);
	QNetworkRequest request(target);
	request.setRawHeader("Authorization", _authorization);
	// a redirect may not take the credentials elsewhere
	request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::SameOriginRedirectPolicy);
	request.setAttribute(QNetworkRequest::Http2AllowedAttribute, false);
	request.setAttribute(QNetworkRequest::AuthenticationReuseAttribute, QNetworkRequest::Manual);
	request.setTransferTimeout(timeoutMs);
	if (chunkRange)
	{
		// EPM's own header: only "{start}-{end}", without "bytes" and a total
		request.setHeader(QNetworkRequest::ContentTypeHeader, QByteArray("application/octet-stream"));
		request.setRawHeader("Chunk-Range", chunkRange);
	}
	else
	{
		request.setRawHeader("Accept", "application/json");
		if (!body.isNull())
			request.setHeader(QNetworkRequest::ContentTypeHeader, QByteArray("application/json; charset=utf-8"));
	}
	const std::unique_ptr<QNetworkReply> reply(body.isNull() ? _network->sendCustomRequest(request, verb) : _network->sendCustomRequest(request, verb, body));
	QEventLoop loop;
	QTimer watch;
	QObject::connect(&watch, &QTimer::timeout, &loop, [&] {
		if (g_cancelled)
			reply->abort();
	});
	watch.start(100);
	QObject::connect(reply.get(), &QNetworkReply::finished, &loop, &QEventLoop::quit);
	if (!reply->isFinished())
		loop.exec();
	checkCancelled();
	Raw r;
	r.http = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
	r.reason = reply->attribute(QNetworkRequest::HttpReasonPhraseAttribute).toString();
	r.body = reply->readAll();
	const QNetworkReply::NetworkError e = reply->error();
	const bool answered = r.http >= 200 && (r.http < 300 || r.http >= 400);
	if (e != QNetworkReply::NoError && (!answered || r.http < 300))
	{
		if (e == QNetworkReply::OperationCanceledError || e == QNetworkReply::TimeoutError)
			throw EpmException(QStringLiteral("Request timed out calling %1 %2.").arg(QLatin1String(verb), url));
		throw EpmException(QStringLiteral("HTTP error calling %1 %2: %3").arg(QLatin1String(verb), url, reply->errorString()));
	}
	return r;
}

QByteArray EpmClient::checked(const Raw& r)
{
	if (r.http >= 200 && r.http < 300)
		return r.body;
	if (r.http == 401) // a wrong password isn't kept: the next action asks again
		credentials::forget(_c);
	const QString body = QString::fromUtf8(r.body);
	throw EpmException(QStringLiteral("EPM API returned HTTP %1: %2").arg(r.http).arg(blank(body) ? r.reason : body), r.http);
}

static QJsonObject object(const QByteArray& body, const QString& url)
{
	if (body.trimmed().isEmpty())
		return {};
	QJsonParseError e;
	const QJsonDocument d = QJsonDocument::fromJson(body, &e);
	if (e.error != QJsonParseError::NoError)
		throw EpmException(QStringLiteral("The answer of %1 is not JSON: %2").arg(url, e.errorString()));
	return d.object();
}

static constexpr int apiTimeout = 30'000, largeTimeout = 120'000;

QJsonObject EpmClient::get(const QString& relative, bool large)
{
	const QString url = full(relative);
	return object(checked(send("GET", url, {}, large ? largeTimeout : apiTimeout)), url);
}

QJsonObject EpmClient::post(const QString& relative, const QJsonObject& body, bool large)
{
	const QString url = full(relative);
	return object(checked(send("POST", url, QJsonDocument(body).toJson(QJsonDocument::Compact), large ? largeTimeout : apiTimeout)), url);
}

void EpmClient::download(const QString& url, const QString& path)
{
	const QByteArray body = checked(send("GET", url, {}, largeTimeout));
	makeDir(dirOf(path));
	writeBytes(path, body);
}

void EpmClient::test()
{
	try { checked(send("GET", full({}), {}, apiTimeout)); }
	catch (const EpmException& e)
	{
		if (e.http())
			throw;
		throw EpmException(QStringLiteral("Connection test failed: ") + e.message());
	}
}

Reply EpmClient::exportArtifacts(const QString& snapshot, const QString& category, const QStringList& artifacts)
{
	QJsonObject one { { QStringLiteral("categoryName"), category } };
	if (!artifacts.isEmpty())
		one.insert(QStringLiteral("selectedArtifacts"), QJsonArray::fromStringList(artifacts));
	return Reply(post(QStringLiteral("/interop/rest/v2/migration/categories/artifacts/export"), { { QStringLiteral("snapshotName"), snapshot }, { QStringLiteral("categories"), QJsonArray { one } } }));
}

Reply EpmClient::poll(const QString& statusUrl, int minutes)
{
	QElapsedTimer t;
	t.start();
	while (t.elapsed() < qint64(minutes) * 60'000)
	{
		sleepMs(pollInterval());
		const QJsonObject o = get(statusUrl);
		if (o.isEmpty())
			throw EpmException(QStringLiteral("Received empty status response while polling interop job."));
		const Reply s(o);
		if (s.status == 0)
			return s;
		if (s.status != -1)
			throw EpmException(QStringLiteral("Interop job ended with status %1: %2").arg(s.status).arg(s.details.isNull() ? QStringLiteral("(no details)") : s.details));
	}
	throw EpmException(QStringLiteral("Interop job did not complete within %1 minutes.").arg(minutes));
}

void EpmClient::upload(const QString& snapshot, const QByteArray& zip, const Log& log)
{
	const QString base = serviceUrl() + QStringLiteral("/interop/rest/v2/files/upload");
	say(log, QStringLiteral("Creating upload session…"));
	const Reply session(post(base, { { QStringLiteral("fileName"), snapshot + QStringLiteral(".zip") }, { QStringLiteral("fileSize"), zip.size() } }));
	if (session.status == 1) // an error with HTTP 200
		throw EpmException(QStringLiteral("EPM rejected upload session creation: %1\nThe previous deploy may have left a partial upload. "
			"Try again — the timestamp-based name ensures a fresh session.").arg(session.details.isNull() ? QStringLiteral("unknown error") : session.details));
	QString patchUrl;
	for (const Link& l : session.links)
		if (patchUrl.isEmpty() && same(l.action, QStringLiteral("PATCH")))
			patchUrl = l.href;
	qint64 job = 0;
	for (const char* k : { "jobId", "id", "uploadId", "jobID", "job_id", "sessionId" })
		if (job <= 0)
			job = session.json.value(QLatin1String(k)).toVariant().toLongLong();
	if (job <= 0)
		job = nameOf(trimEndOf(patchUrl, "/")).toLongLong();
	if (job <= 0)
		throw EpmException(QStringLiteral("Upload session did not return a job ID.\nRaw session response: ") + QString::fromUtf8(QJsonDocument(session.json).toJson(QJsonDocument::Compact)));
	if (patchUrl.isEmpty())
		patchUrl = QStringLiteral("%1/%2").arg(base).arg(job);
	const QByteArray range = "0-" + QByteArray::number(zip.size() - 1);
	say(log, QStringLiteral("Uploading %1 KB (session %2)…").arg(zip.size() / 1024).arg(job));
	say(log, QStringLiteral("  PATCH %1  Chunk-Range: %2").arg(patchUrl, QLatin1String(range)));
	const Raw r = send("PATCH", patchUrl, zip, largeTimeout, range.constData());
	const QByteArray body = checked(r);
	const QJsonDocument d = QJsonDocument::fromJson(body);
	const Reply patched(d.object());
	say(log, QStringLiteral("  → HTTP %1, status=%2").arg(r.http).arg(d.isObject() ? QString::number(patched.status) : QStringLiteral("?")));
	if (patched.status != 0)
		throw EpmException(QStringLiteral("EPM rejected the uploaded content (status %1): %2").arg(patched.status).arg(patched.details.isNull() ? QString::fromUtf8(body) : patched.details));
	say(log, QStringLiteral("Triggering extraction…"));
	const Reply done(post(QStringLiteral("%1/%2/complete").arg(base).arg(job), {}));
	const qint64 extract = done.json.value(QLatin1String("jobId")).toVariant().toLongLong();
	const QString status = done.jobStatusUrl();
	say(log, QStringLiteral("Waiting for extraction (job %1)…").arg(extract > 0 ? extract : job));
	poll(status.isNull() ? QStringLiteral("%1/interop/rest/v2/status/jobs/%2").arg(serviceUrl()).arg(extract > 0 ? extract : job) : status, 5);
}

bool EpmClient::deleteSnapshot(const QString& snapshot, const Log& log)
{
	const QString url = serviceUrl() + QStringLiteral("/interop/rest/v2/files/delete");
	const QByteArray body = QJsonDocument(QJsonObject { { QStringLiteral("fileName"), snapshot } }).toJson(QJsonDocument::Compact);
	const Raw r = send("DELETE", url, body, apiTimeout);
	const QJsonDocument d = QJsonDocument::fromJson(r.body);
	const Reply s(d.object());
	const QString status = d.isObject() ? QString::number(s.status) : QStringLiteral("?");
	say(log, QStringLiteral("  DELETE %1 %2 → HTTP %3, status=%4, details='%5'").arg(url, QString::fromUtf8(body)).arg(r.http).arg(status, s.details));
	if (r.http >= 200 && r.http < 300 && d.isObject() && s.status == 0)
		return true;
	const QString details = s.details.isNull() ? QString::fromUtf8(r.body) : s.details;
	if (r.http == 404 || s.status == 8 || details.contains(QLatin1String("not found"), Qt::CaseInsensitive) || details.contains(QLatin1String("not exist"), Qt::CaseInsensitive))
		return false;
	throw EpmException(QStringLiteral("Could not delete '%1' (HTTP %2, status %3): %4").arg(snapshot).arg(r.http).arg(status, details), r.http);
}

} // namespace calc
