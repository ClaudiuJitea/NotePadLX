// NppFTP for NotePadLX: see Session.h. GPL v3 or later. After FTPSession.cpp, FTPQueue.cpp and QueueOperation.cpp.

#include "Session.h"

#include <QBuffer>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMutex>
#include <QSaveFile>
#include <QTemporaryFile>
#include <QThread>
#include <QWaitCondition>

#include <algorithm>
#include <deque>

namespace nppftp
{
struct Trusted
{
	QMutex mutex;
	QList<QSslCertificate> list;
};

template<class F> void Session::toGui(F f)
{
	const int generation = _generation;
	QMetaObject::invokeMethod(this, [this, generation, f = std::move(f)] {
		if (generation == _generation)
			f();
	}, Qt::QueuedConnection);
}

class Queue : public QThread
{
public:
	// held: nothing runs before release() (the transfers wait until the main connection stands, so that a question
	// about the server is asked once)
	Queue(Session& session, bool held) : _session(session), _held(held)
	{
		Services s = session.services();
		s.progress = [this](qint64 done, qint64 total) { progress(done, total); };
		_client = session._profile.security == ModeSftp ? makeSftpClient(session._profile, s) : makeFtpClient(session._profile, s);
		start();
	}

	~Queue() override
	{
		{
			QMutexLocker lock(&_mutex);
			_stopping = true;
			_client->abort();
			_wake.wakeAll();
		}
		wait();
	}

	bool add(const OperationPtr& op)
	{
		QMutexLocker lock(&_mutex);
		for (const OperationPtr& o : _operations)
			if (!o->running && o->same(*op))
				return false; // it waits already
		_operations.push_back(op);
		_wake.wakeAll();
		return true;
	}

	void release()
	{
		QMutexLocker lock(&_mutex);
		_held = false;
		_wake.wakeAll();
	}

	bool cancel(const OperationPtr& op)
	{
		QMutexLocker lock(&_mutex);
		const auto it = std::find(_operations.begin(), _operations.end(), op);
		if (it == _operations.end() || op->running)
			return false;
		_operations.erase(it);
		return true;
	}

	void abortRunning()
	{
		QMutexLocker lock(&_mutex);
		if (!_operations.empty() && _operations.front()->running)
			_client->abort();
	}

	bool idle() const
	{
		QMutexLocker lock(&_mutex);
		return _operations.empty();
	}
	int idleSeconds() const { return _client->secondsSinceLastAction(); }

protected:
	void run() override
	{
		for (;;)
		{
			OperationPtr op;
			{
				QMutexLocker lock(&_mutex);
				while ((_operations.empty() || _held) && !_stopping)
					_wake.wait(&_mutex);
				if (_stopping)
					break;
				op = _operations.front();
				op->running = true;
				_client->clearAbort();
			}
			_session.toGui([this, op] { _session.onStart(op); });
			_current = op.get();
			_shown.invalidate();
			QEventLoop().processEvents(); // learn that the server has closed the connection meanwhile
			op->ok = perform(*op);
			_current = nullptr;
			{
				QMutexLocker lock(&_mutex);
				op->running = false;
				_operations.pop_front();
			}
			_session.toGui([this, op] {
				_session.onRemoved(op);
				_session.onEnd(op);
			});
		}
		_client->clearAbort();
		_client->disconnectFromServer();
	}

private:
	void progress(qint64 done, qint64 total)
	{
		if (!_current)
			return;
		_current->progress = total > 0 ? std::min(100.0, 100.0 * double(done) / double(total)) : total == 0 ? 100.0 : -1.0;
		if (_shown.isValid() && _shown.elapsed() < 100)
			return;
		_shown.start();
		OperationPtr op;
		{
			QMutexLocker lock(&_mutex);
			op = _operations.front();
		}
		_session.toGui([this, op] { _session.onProgress(op); });
	}

	void error(const QString& text) { _session.toGui([this, text] { _session.onLog(LogKind::Error, text); }); }

	bool perform(Operation& op)
	{
		Client& c = *_client;
		if (op.type == Operation::NoOp)
			return !c.connected() || c.noop();
		if (!c.connected() && !c.connectToServer())
			return false;
		switch (op.type)
		{
			case Operation::Connect:
			{
				const QByteArray initial = _session._profile.initialDir.trimmed().toUtf8();
				op.path = initial.startsWith('/') && c.enter(initial) ? initial : c.current();
				if (!op.path.startsWith('/'))
					op.path = "/";
				while (op.path.size() > 1 && op.path.endsWith('/'))
					op.path.chop(1);
				if (!c.connected() || c.aborted())
					return false;
				_session._transfers->release();
				return true;
			}
			case Operation::GetDir:
				for (const QByteArray& dir : op.parents + QList<QByteArray> { op.path })
				{
					QList<RemoteFile> files;
					if (!c.list(dir, files))
						return false;
					op.dirs.emplaceBack(dir, files);
				}
				return true;
			case Operation::Download:
			{
				QDir().mkpath(QFileInfo(op.local).absolutePath());
				QSaveFile file(op.local); // an unfinished download doesn't replace the file
				if (!file.open(QIODevice::WriteOnly))
				{
					error(QStringLiteral("%1: %2").arg(op.local, file.errorString()));
					return false;
				}
				if (!c.receive(op.path, file, op.ascii))
					return false;
				if (file.commit())
					return true;
				error(QStringLiteral("%1: %2").arg(op.local, file.errorString()));
				return false;
			}
			case Operation::Upload:
			{
				QFile file(op.local);
				if (!QFileInfo(op.local).isFile() || !file.open(QIODevice::ReadOnly))
				{
					error(QStringLiteral("%1: %2").arg(op.local, file.errorString()));
					return false;
				}
				return c.send(file, op.path, op.ascii);
			}
			case Operation::Copy:
			{
				QTemporaryFile file(QDir::tempPath() + QStringLiteral("/NppFtp-XXXXXX"));
				return file.open() && c.receive(op.path, file, false) && file.seek(0) && c.send(file, op.target, false);
			}
			case Operation::MakeDir:    return c.makeDir(op.path);
			case Operation::RemoveDir:  return c.removeDir(op.path);
			case Operation::RemoveFile: return c.removeFile(op.path);
			case Operation::Rename:     return c.rename(op.path, op.target);
			case Operation::Chmod:      return c.chmod(op.path, op.target);
			case Operation::MakeFile:
			{
				QBuffer empty;
				empty.open(QIODevice::ReadOnly);
				return c.send(empty, op.path, false);
			}
			case Operation::NoOp: break;
		}
		return true;
	}

	Session& _session;
	std::unique_ptr<Client> _client;
	mutable QMutex _mutex;
	QWaitCondition _wake;
	std::deque<OperationPtr> _operations;
	Operation* _current = nullptr; // worker thread only
	QElapsedTimer _shown;
	bool _held;
	bool _stopping = false;
};

Session::Session()
{
	connect(&_keepAlive, &QTimer::timeout, this, [this] { keepAlive(); });
}

Session::~Session() { stop(); }

Services Session::services()
{
	Services s;
	s.log = [this](LogKind kind, const QString& text) { toGui([this, kind, text] { onLog(kind, text); }); };
	s.knownHosts = _knownHosts;
	const auto trusted = _trusted;
	s.certificates = [trusted] {
		QMutexLocker lock(&trusted->mutex);
		return trusted->list;
	};
	s.trust = [this, trusted](const QSslCertificate& c) {
		{
			QMutexLocker lock(&trusted->mutex);
			trusted->list += c;
		}
		toGui([this, c] { onTrust(c); });
	};
	s.ask = [this](const Question& question, QString* answer, const std::atomic<bool>& aborted) {
		struct State
		{
			QMutex mutex;
			QWaitCondition answered;
			bool done = false, ok = false, dropped = false;
			QString text;
		};
		const auto state = std::make_shared<State>();
		toGui([this, state, question] {
			{
				QMutexLocker lock(&state->mutex);
				if (state->dropped)
					return;
			}
			QString text;
			const bool ok = onQuestion(question, &text);
			QMutexLocker lock(&state->mutex);
			state->ok = ok;
			state->text = text;
			state->done = true;
			state->answered.wakeAll();
		});
		QMutexLocker lock(&state->mutex);
		while (!state->done && !aborted)
			state->answered.wait(&state->mutex, 100);
		state->dropped = !state->done;
		if (answer)
			*answer = state->text;
		return state->done && state->ok;
	};
	return s;
}

void Session::start(const Profile& profile, const QList<QSslCertificate>& certificates, const QString& knownHosts)
{
	if (running())
		return;
	_profile = profile;
	_knownHosts = knownHosts;
	_trusted = std::make_shared<Trusted>();
	_trusted->list = certificates;
	_main = std::make_unique<Queue>(*this, false);
	_transfers = std::make_unique<Queue>(*this, true);
	if (_profile.noop > 0)
		_keepAlive.start(_profile.noop * 1000 + 1000);
	auto op = std::make_shared<Operation>();
	op->type = Operation::Connect;
	add(op);
}

void Session::stop()
{
	if (!running())
		return;
	++_generation;
	_keepAlive.stop();
	_main.reset(); // first: it uses _transfers
	_transfers.reset();
	++_generation; // again: what the workers have posted while they stopped refers to the queues that are gone now
}

bool Session::transfersLeft() const { return _transfers && !_transfers->idle(); }

void Session::add(const OperationPtr& op)
{
	if (running() && (op->transfer() ? _transfers : _main)->add(op))
		onQueued(op);
}

void Session::abortTransfer()
{
	if (_transfers)
		_transfers->abortRunning();
}

void Session::cancel(const OperationPtr& op)
{
	if (_transfers && _transfers->cancel(op))
		onRemoved(op);
}

void Session::keepAlive()
{
	if (!running() || !_main->idle() || _main->idleSeconds() < _profile.noop)
		return;
	auto op = std::make_shared<Operation>();
	op->type = Operation::NoOp;
	add(op);
}
}
