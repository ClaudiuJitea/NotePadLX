// LogRAM for NotePadLX: the ssh side. MIT license.
// NPLX: after SshSession.cs, SshLogDocument.cs and SshConfig.cs. The worker is the original's Python one
//       (ssh_agent.py, Python 3.7+ on the other computer), put in ~/.cache/logram-ssh there by ssh_bootstrap.sh like
//       the original does. The "Native" worker is a .NET program, so it isn't offered.

#include "SshLog.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSet>

#include <algorithm>

namespace logram
{
namespace
{
const char kVersion[] = "1.6.3"; // of the worker: what replaces __LOGRAM_VERSION__ in the script

QByteArray readFile(const QString& path)
{
	QFile f(path);
	return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
}
}

QString sshConfigPath() { return QDir::homePath() + QStringLiteral("/.ssh/config"); }

QStringList sshHosts(const QString& configPath)
{
	QStringList hosts;
	QSet<QString> visited;
	const QDir base = QFileInfo(configPath).absoluteDir();
	std::function<void(const QString&)> read = [&](const QString& path) {
		if (visited.contains(path))
			return;
		visited.insert(path);
		static const QRegularExpression token(QStringLiteral("\"[^\"]*\"|'[^']*'|#[^\\r\\n]*|[^\\s#=]+"));
		const QStringList lines = QString::fromUtf8(readFile(path)).split(QLatin1Char('\n'));
		for (const QString& l : lines)
		{
			QStringList words;
			for (auto it = token.globalMatch(l); it.hasNext();)
			{
				QString w = it.next().captured();
				if (w.startsWith(QLatin1Char('#')))
					break;
				if (w.size() > 1 && (w[0] == QLatin1Char('"') || w[0] == QLatin1Char('\'')))
					w = w.mid(1, w.size() - 2);
				words += w;
			}
			if (words.size() < 2)
				continue;
			const QString key = words.takeFirst();
			if (key.compare(QLatin1String("Host"), Qt::CaseInsensitive) == 0)
			{
				for (const QString& h : std::as_const(words))
					if (!h.startsWith(QLatin1Char('!')) && !h.contains(QLatin1Char('*')) && !h.contains(QLatin1Char('?')) && !hosts.contains(h, Qt::CaseInsensitive))
						hosts += h;
			}
			else if (key.compare(QLatin1String("Include"), Qt::CaseInsensitive) == 0)
				for (QString inc : std::as_const(words))
				{
					if (inc.startsWith(QLatin1String("~/")))
						inc = QDir::homePath() + inc.mid(1);
					const QFileInfo fi(base, inc);
					const QStringList files = fi.dir().entryList({ fi.fileName() }, QDir::Files | QDir::Hidden, QDir::Name);
					for (const QString& f : files)
						read(fi.dir().absoluteFilePath(f));
				}
		}
	};
	read(QFileInfo(configPath).absoluteFilePath());
	hosts.sort(Qt::CaseInsensitive);
	return hosts;
}

bool SshTarget::parse(const QString& uri, SshTarget& t)
{
	if (!uri.startsWith(QLatin1String("ssh://"), Qt::CaseInsensitive))
		return false;
	const QString rest = uri.mid(6);
	const qsizetype slash = rest.indexOf(QLatin1Char('/'));
	if (slash <= 0 || slash >= rest.size() - 1)
		return false;
	t.host = rest.left(slash);
	t.path = rest.mid(slash);
	return true;
}

SshSession::SshSession(QString workerDir) : _workerDir(std::move(workerDir))
{
	_startLimit.setSingleShot(true);
	_cancelLimit.setSingleShot(true);
	connect(&_startLimit, &QTimer::timeout, this, [this] { fail(QStringLiteral("The connection timed out.")); });
	connect(&_cancelLimit, &QTimer::timeout, this, [this] { fail(QStringLiteral("The remote worker doesn't answer.")); });
	connect(&_process, &QProcess::readyReadStandardOutput, this, [this] { readOutput(); });
	connect(&_process, &QProcess::readyReadStandardError, this, [this] { _stderr = (_stderr + _process.readAllStandardError()).right(4096); });
	connect(&_process, &QProcess::finished, this, [this] {
		readOutput();
		fail(QStringLiteral("SSH connection closed."));
	});
	connect(&_process, &QProcess::errorOccurred, this, [this](QProcess::ProcessError e) {
		if (e == QProcess::FailedToStart)
			fail(QStringLiteral("ssh: %1").arg(_process.errorString()));
	});
}

SshSession::~SshSession() { shutdown(); }

void SshSession::shutdown()
{
	_failed = true;
	_ready = false;
	_startLimit.stop();
	_cancelLimit.stop();
	_started = {};
	std::deque<Request> dropped;
	dropped.swap(_requests);
	_process.disconnect(this);
	if (_process.state() != QProcess::NotRunning)
	{
		_process.closeWriteChannel(); // the worker ends with its input
		_process.terminate();
		if (!_process.waitForFinished(500))
		{
			_process.kill();
			_process.waitForFinished(500);
		}
	}
}

QString SshSession::errors(const QString& fallback) const
{
	const QString e = QString::fromUtf8(_stderr).trimmed();
	return e.isEmpty() ? fallback : e;
}

void SshSession::connectTo(const QString& host, Started started)
{
	_host = host;
	_started = std::move(started);
	static const QRegularExpression bad(QStringLiteral("^-|\\s"));
	if (host.isEmpty() || host.contains(bad))
	{
		QTimer::singleShot(0, this, [this] { fail(QStringLiteral("Enter a valid SSH host.")); });
		return;
	}
	_worker = readFile(_workerDir + QStringLiteral("/ssh_agent.py")).replace("__LOGRAM_VERSION__", kVersion);
	QString bootstrap = QString::fromUtf8(readFile(_workerDir + QStringLiteral("/ssh_bootstrap.sh")));
	if (_worker.isEmpty() || bootstrap.isEmpty())
	{
		QTimer::singleShot(0, this, [this] { fail(QStringLiteral("The files of the SSH worker are missing in %1.").arg(_workerDir)); });
		return;
	}
	bootstrap.replace(QLatin1Char('\''), QLatin1String("'\\''"));
	QStringList args { QStringLiteral("-T") };
	if (QFileInfo::exists(sshConfigPath()))
		args << QStringLiteral("-F") << sshConfigPath();
	args << QStringLiteral("-o") << QStringLiteral("BatchMode=yes") << QStringLiteral("-o") << QStringLiteral("ConnectTimeout=10")
		 << QStringLiteral("-o") << QStringLiteral("ServerAliveInterval=15") << QStringLiteral("-o") << QStringLiteral("ServerAliveCountMax=2")
		 << QStringLiteral("--") << host << QStringLiteral("exec sh -c '%1' logram python").arg(bootstrap);
	_startLimit.start(25000);
	_process.start(QStringLiteral("ssh"), args);
}

void SshSession::readOutput()
{
	_buffer += _process.readAllStandardOutput();
	qsizetype from = 0, nl;
	while (!_failed && (nl = _buffer.indexOf('\n', from)) >= 0)
	{
		const QByteArray l = _buffer.mid(from, nl - from);
		from = nl + 1;
		line(l);
	}
	_buffer.remove(0, from);
}

void SshSession::line(const QByteArray& l)
{
	switch (_step)
	{
		case Step::Platform:
			if (l.trimmed() != "python")
				return fail(QStringLiteral("Unsupported SSH worker platform."));
			_process.write(QCryptographicHash::hash(_worker, QCryptographicHash::Sha256).toHex() + '\n');
			_step = Step::Cache;
			return;
		case Step::Cache:
			if (l.trimmed() == "upload")
			{
				_startLimit.start(120000);
				_process.write(QByteArray::number(_worker.size()) + '\n' + _worker);
			}
			else if (l.trimmed() != "cached")
				return fail(QStringLiteral("Unsupported SSH worker deployment response."));
			_step = Step::Hello;
			return;
		case Step::Hello:
		{
			const QJsonObject o = QJsonDocument::fromJson(l).object();
			if (o.value(QLatin1String("ready")).toInt() != 1)
				return fail(QStringLiteral("Unsupported SSH worker response."));
			_version = o.value(QLatin1String("version")).toString();
			_startLimit.stop();
			_worker.clear();
			_step = Step::Ready;
			_ready = true;
			if (const Started s = std::exchange(_started, {}))
				s({});
			sendNext();
			return;
		}
		case Step::Ready:
			break;
	}
	const QJsonObject o = QJsonDocument::fromJson(l).object();
	if (!_busy || _requests.empty() || o.value(QLatin1String("id")).toInteger(-1) != _requests.front().id)
		return fail(QStringLiteral("Unexpected SSH response."));
	if (const QJsonObject m = o.value(QLatin1String("memory")).toObject(); !m.isEmpty())
	{
		_free = m.value(QLatin1String("availableBytes")).toInteger();
		_used = m.value(QLatin1String("processBytes")).toInteger();
	}
	if (o.contains(QLatin1String("progress")))
	{
		const QJsonObject p = o.value(QLatin1String("progress")).toObject();
		if (_requests.front().progress)
			_requests.front().progress(static_cast<quint64>(p.value(QLatin1String("bytesRead")).toInteger()), static_cast<quint64>(p.value(QLatin1String("totalBytes")).toInteger()));
		return;
	}
	_cancelLimit.stop();
	const Request r = std::move(_requests.front());
	_requests.pop_front();
	_busy = false;
	sendNext();
	if (r.cancelled || o.contains(QLatin1String("cancelled")))
		r.reply({}, {}, true);
	else if (o.contains(QLatin1String("error")))
		r.reply({}, o.value(QLatin1String("error")).toString(), false);
	else
		r.reply(o.value(QLatin1String("result")).toObject(), {}, false);
}

qint64 SshSession::request(const QString& op, const QJsonObject& arguments, Reply reply, Progress progress)
{
	const qint64 id = ++_nextId;
	if (_failed)
	{
		QTimer::singleShot(0, this, [reply] { reply({}, QStringLiteral("SSH connection closed."), false); });
		return id;
	}
	_requests.push_back({ id, op, arguments, std::move(reply), std::move(progress) });
	sendNext();
	return id;
}

void SshSession::sendNext()
{
	if (!_ready || _busy || _requests.empty())
		return;
	_busy = true;
	const Request& r = _requests.front();
	const QJsonObject o { { QStringLiteral("id"), r.id }, { QStringLiteral("op"), r.op }, { QStringLiteral("arguments"), r.arguments } };
	_process.write(QJsonDocument(o).toJson(QJsonDocument::Compact) + '\n');
}

void SshSession::cancel(qint64 id)
{
	for (auto it = _requests.begin(); it != _requests.end(); ++it)
		if (it->id == id)
		{
			if (_busy && it == _requests.begin())
			{
				it->cancelled = true;
				_process.write(QJsonDocument(QJsonObject { { QStringLiteral("id"), id }, { QStringLiteral("op"), QStringLiteral("cancel") } }).toJson(QJsonDocument::Compact) + '\n');
				_cancelLimit.start(5000);
			}
			else
			{
				const Reply reply = it->reply;
				_requests.erase(it);
				reply({}, {}, true);
			}
			return;
		}
}

void SshSession::fail(const QString& message)
{
	if (_failed)
		return;
	_failed = true;
	_ready = false;
	_startLimit.stop();
	_cancelLimit.stop();
	const QString text = QStringLiteral("SSH connection failed. Check the host key, key/ssh-agent authentication and remote worker.\n") + errors(message);
	if (_process.state() != QProcess::NotRunning)
		_process.kill();
	std::deque<Request> waiting;
	waiting.swap(_requests);
	// the answers may delete this session
	if (const Started s = std::exchange(_started, {}))
		s(text);
	for (const Request& r : waiting)
		r.reply({}, r.cancelled ? QString() : text, r.cancelled);
}

void SshLog::metadata(const QJsonObject& o)
{
	target.path = o.value(QLatin1String("path")).toString(target.path);
	size = static_cast<quint64>(o.value(QLatin1String("fileSize")).toInteger());
	lineCount = static_cast<quint64>(o.value(QLatin1String("lineCount")).toInteger());
}

void SshLog::open(std::function<void(const QString&, bool)> done, qint64* id)
{
	const qint64 r = session->request(QStringLiteral("open"),
		{ { QStringLiteral("path"), target.path }, { QStringLiteral("encoding"), encoding == Encoding::Gbk ? QStringLiteral("gbk") : QStringLiteral("utf8") } },
		[this, done](const QJsonObject& o, const QString& error, bool cancelled) {
			if (error.isEmpty() && !cancelled)
				metadata(o);
			done(error, cancelled);
		});
	if (id)
		*id = r;
}

QJsonObject SshLog::searchArguments(quint64 startLine, bool pageOnly) const
{
	return { { QStringLiteral("pattern"), query.pattern }, { QStringLiteral("useRegex"), query.regex },
		{ QStringLiteral("caseSensitive"), query.caseSensitive }, { QStringLiteral("includes"), QJsonArray::fromStringList(query.includes) },
		{ QStringLiteral("includeAll"), QJsonArray() }, { QStringLiteral("excludes"), QJsonArray::fromStringList(query.excludes) },
		{ QStringLiteral("startLine"), static_cast<qint64>(startLine) }, { QStringLiteral("maxReplyBytes"), 10 * 1024 * 1024 },
		{ QStringLiteral("pageOnly"), pageOnly } };
}
}
