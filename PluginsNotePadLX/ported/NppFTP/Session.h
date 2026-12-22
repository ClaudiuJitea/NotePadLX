// NppFTP for NotePadLX: a connection to a server: one queue for folders and commands, one for transfers, each with its
// own client in its own thread. GPL v3 or later. The callbacks run in the GUI thread.

#pragma once

#include "Client.h"

#include <QObject>
#include <QTimer>

namespace nppftp
{
struct Operation
{
	enum Type { Connect, GetDir, Download, Upload, Copy, MakeDir, RemoveDir, MakeFile, RemoveFile, Rename, Chmod, NoOp } type = NoOp;
	QByteArray path;            // the remote file or folder
	QByteArray target;          // the new path; the mode of Chmod
	QString local;
	QList<QByteArray> parents;  // GetDir: folders to read first
	bool ascii = false;
	bool openAfter = false;     // Download: into the cache, opened at once

	std::atomic<bool> running = false;
	bool ok = false;            // results
	QList<std::pair<QByteArray, QList<RemoteFile>>> dirs;
	std::atomic<double> progress = 0; // %, -1: not known

	bool transfer() const { return type == Download || type == Upload || type == Copy; }
	bool same(const Operation& o) const { return type == o.type && path == o.path && target == o.target && local == o.local && parents == o.parents; }
};
using OperationPtr = std::shared_ptr<Operation>;

class Queue;

class Session : public QObject
{
public:
	Session();
	~Session() override;

	std::function<void(LogKind, const QString&)> onLog;
	std::function<void(const OperationPtr&)> onQueued, onStart, onProgress, onEnd, onRemoved;
	std::function<bool(const Question&, QString* answer)> onQuestion;
	std::function<void(const QSslCertificate&)> onTrust;

	bool running() const { return _main != nullptr; }
	const Profile& profile() const { return _profile; }
	void start(const Profile& profile, const QList<QSslCertificate>& certificates, const QString& knownHosts);
	void stop();
	bool transfersLeft() const;

	void add(const OperationPtr& op); // to the queue of its type
	void abortTransfer();
	void cancel(const OperationPtr& op);

private:
	void keepAlive();
	Services services();
	template<class F> void toGui(F f);

	Profile _profile;
	QString _knownHosts;
	std::shared_ptr<struct Trusted> _trusted;
	std::unique_ptr<Queue> _main, _transfers;
	std::atomic<int> _generation = 0; // what a stopped session still has to say is dropped
	QTimer _keepAlive;
	friend class Queue;
};
}
