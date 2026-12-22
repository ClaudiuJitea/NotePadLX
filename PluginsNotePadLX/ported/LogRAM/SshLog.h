// LogRAM for NotePadLX: logs on another computer, read there by a small worker over ssh. MIT license.
#pragma once

#include "LogEngine.h"

#include <QByteArray>
#include <QJsonArray>
#include <QJsonObject>
#include <QObject>
#include <QProcess>
#include <QString>
#include <QTimer>

#include <deque>
#include <functional>
#include <memory>

namespace logram
{
QString sshConfigPath();                 // ~/.ssh/config
QStringList sshHosts(const QString& configPath); // the hosts of the file and of its includes, without patterns

struct SshTarget
{
	QString host;
	QString path;
	QString uri() const { return QStringLiteral("ssh://%1%2%3").arg(host, path.startsWith(QLatin1Char('/')) ? QString() : QStringLiteral("/"), path); }
	static bool parse(const QString& uri, SshTarget& t);
};

// one ssh process with the worker; one request at a time, the others wait. Everything runs on the GUI thread.
class SshSession : public QObject
{
public:
	using Reply = std::function<void(const QJsonObject& result, const QString& error, bool cancelled)>;
	using Started = std::function<void(const QString& error)>;

	explicit SshSession(QString workerDir);
	~SshSession() override;

	void connectTo(const QString& host, Started started);
	bool connected() const { return _ready && _process.state() == QProcess::Running; }
	const QString& host() const { return _host; }
	const QString& version() const { return _version; }
	qint64 freeMemory() const { return connected() ? _free : -1; }
	qint64 workerMemory() const { return _used; }

	qint64 request(const QString& op, const QJsonObject& arguments, Reply reply, Progress progress = {});
	void cancel(qint64 id);
	void shutdown(); // ends it without answering what waits

private:
	struct Request
	{
		qint64 id;
		QString op;
		QJsonObject arguments;
		Reply reply;
		Progress progress;
		bool cancelled = false;
	};
	void readOutput();
	void line(const QByteArray& l);
	void fail(const QString& message);
	void sendNext();
	QString errors(const QString& fallback) const;

	QString _workerDir, _host, _version;
	QProcess _process;
	QTimer _startLimit, _cancelLimit;
	Started _started;
	QByteArray _worker, _stderr, _buffer;
	enum class Step { Platform, Cache, Hello, Ready } _step = Step::Platform;
	std::deque<Request> _requests; // the first one is running when _busy
	bool _busy = false;
	bool _ready = false;
	bool _failed = false;
	qint64 _nextId = 0;
	qint64 _free = -1, _used = 0;
};

// a log that the worker has open, and the matches it returned
struct SshLog
{
	std::shared_ptr<SshSession> session;
	SshTarget target;
	Encoding encoding = Encoding::Utf8;
	quint64 size = 0;
	quint64 lineCount = 0;

	Query query;
	bool hasQuery = false;
	quint64 matchCount = 0; // on the other computer
	quint64 returned = 0;
	quint64 lastReturnedLine = 0; // from 1
	quint64 searchedThrough = 0;
	bool lastLineMatched = false;
	bool hasMore() const { return hasQuery && returned < matchCount; }

	void open(std::function<void(const QString& error, bool cancelled)> done, qint64* id = nullptr);
	QJsonObject searchArguments(quint64 startLine, bool pageOnly) const;
	void metadata(const QJsonObject& o);
};
}
