// NppFTP for NotePadLX: what the FTP and the SFTP client have in common. GPL v3 or later.
// A client lives in a worker thread and its calls block it; abort() may be called from any thread.

#pragma once

#include "Profile.h"

#include <QDateTime>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QTimer>

#include <atomic>
#include <chrono>

class QIODevice;

namespace nppftp
{
struct RemoteFile
{
	enum Type { File, Dir, Link };
	QByteArray path;
	Type type = File;
	bool linkToFile = false; // Link: known to lead to a file (SFTP)
	qint64 size = -1;
	QDateTime modified;
	QString mode; // "-rw-r--r--"
};

enum class LogKind { Message, Client, Error, Debug };

struct Question // from a worker to the user
{
	enum Kind { YesNo, Password, Text } kind = YesNo;
	QString title, text;
};

struct Services // how a client reaches the plugin; every function may be called from a worker thread
{
	std::function<void(LogKind, const QString&)> log;
	std::function<void(qint64 done, qint64 total)> progress; // total -1: not known
	std::function<bool(const Question&, QString* answer, const std::atomic<bool>& aborted)> ask;
	std::function<QList<QSslCertificate>()> certificates;
	std::function<void(const QSslCertificate&)> trust;
	QString knownHosts;
};

class Client
{
public:
	Client(const Profile& profile, Services services) : _profile(profile), _services(std::move(services)) { acted(); }
	virtual ~Client() = default;

	virtual bool connectToServer() = 0;
	virtual void disconnectFromServer() = 0;
	virtual bool connected() = 0;
	virtual bool list(const QByteArray& dir, QList<RemoteFile>& files) = 0;
	virtual bool enter(const QByteArray& dir) = 0; // false when it isn't a folder one can read
	virtual QByteArray current() = 0;              // "" on failure
	virtual bool rename(const QByteArray& from, const QByteArray& to) = 0;
	virtual bool chmod(const QByteArray& path, const QByteArray& octal) = 0;
	virtual bool makeDir(const QByteArray& path) = 0;
	virtual bool removeDir(const QByteArray& path) = 0;
	virtual bool removeFile(const QByteArray& path) = 0;
	virtual bool send(QIODevice& from, const QByteArray& to, bool ascii) = 0;
	virtual bool receive(const QByteArray& from, QIODevice& to, bool ascii) = 0;
	virtual bool noop() = 0;

	void abort() { _aborted = true; }
	void clearAbort() { _aborted = false; }
	bool aborted() const { return _aborted; }
	int secondsSinceLastAction() const { return static_cast<int>((now() - _last) / 1000); }

protected:
	// Runs this thread's events until done() or the time-out (counted from the last activity) or an abort
	template<class Done> bool wait(Done done)
	{
		QEventLoop loop;
		QTimer tick;
		tick.start(100);
		QElapsedTimer idle;
		idle.start();
		_active = false;
		while (!done())
		{
			if (_aborted)
				return false;
			if (_active.exchange(false))
				idle.restart();
			else if (idle.elapsed() > qint64(_profile.timeout) * 1000)
			{
				error(QStringLiteral("The server doesn't answer (timeout of %1 seconds).").arg(_profile.timeout));
				return false;
			}
			loop.processEvents(QEventLoop::WaitForMoreEvents);
		}
		return true;
	}
	void active() { _active = true; }
	void acted() { _last = now(); }
	void error(const QString& text) { _services.log(LogKind::Error, text); }
	void debug(const QString& text) { _services.log(LogKind::Debug, text); }

	const Profile _profile;
	Services _services;
	std::atomic<bool> _aborted = false;

private:
	std::atomic<bool> _active = false;
	static qint64 now() { return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
	std::atomic<qint64> _last = 0;
};

std::unique_ptr<Client> makeFtpClient(const Profile& profile, Services services);
std::unique_ptr<Client> makeSftpClient(const Profile& profile, Services services);

// one line of the answer to LIST (Unix or DOS); false for lines that aren't entries
bool parseListLine(const QByteArray& line, const QByteArray& dir, const QDate& today, RemoteFile& file);
}
