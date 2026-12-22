// NppFTP for NotePadLX: the SFTP client. GPL v3 or later.
// NPLX: the SFTP protocol (version 3) is spoken here, over the "sftp" subsystem of the system's ssh program, instead
//       of libssh. So the user's ~/.ssh/config, agent and hardware keys work too. The questions of ssh (host key,
//       password, passphrase, keyboard-interactive) come through SSH_ASKPASS: a small script in a private folder that
//       hands the question over in a file and gets the answer through a named pipe, so no password is written to disk
//       or put on a command line. New host keys are kept in the plugin's own known_hosts, like the original does;
//       the keys in ~/.ssh/known_hosts are accepted as well.

#include "Client.h"

#include <QDir>
#include <QFile>
#include <QHash>
#include <QProcess>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QtEndian>

#include <algorithm>
#include <cerrno>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace nppftp
{
namespace
{
enum Packet { Init = 1, Version = 2, Open = 3, Close = 4, Read = 5, Write = 6, SetStat = 9, OpenDir = 11, ReadDir = 12, Remove = 13, MkDir = 14, RmDir = 15,
	RealPath = 16, Stat = 17, Rename = 18, Status = 101, Handle = 102, Data = 103, Name = 104, Attrs = 105, Extended = 200 };
enum { StatusOk = 0, StatusEof = 1 };
enum { OpenRead = 1, OpenWrite = 2, OpenCreate = 8, OpenTruncate = 16 };

const char kAskPass[] = R"(#!/bin/sh
# NppFTP for NotePadLX: hands the questions of ssh to the editor
f="$(dirname "$0")/$$"
mkfifo -m 600 "$f.answer" || exit 1
printf '%s' "$1" > "$f.tmp" && mv "$f.tmp" "$f.ask" || exit 1
a=$(cat "$f.answer")
rm -f "$f.answer"
case $a in
1*) printf '%s\n' "${a#1}" ;;
*) exit 1 ;;
esac
)";

struct Reader
{
	const QByteArray& d;
	qsizetype pos = 0;
	bool ok = true;

	quint32 u32()
	{
		if (d.size() - pos < 4)
		{
			ok = false;
			return 0;
		}
		pos += 4;
		return qFromBigEndian<quint32>(d.constData() + pos - 4);
	}
	quint64 u64()
	{
		const quint64 high = u32();
		return high << 32 | u32();
	}
	QByteArray string()
	{
		const quint32 n = u32();
		if (!ok || d.size() - pos < qsizetype(n))
		{
			ok = false;
			return {};
		}
		pos += n;
		return d.mid(pos - n, n);
	}
};

QByteArray u32(quint32 v)
{
	char b[4];
	qToBigEndian(v, b);
	return QByteArray(b, 4);
}
QByteArray u64(quint64 v) { return u32(static_cast<quint32>(v >> 32)) + u32(static_cast<quint32>(v)); }
QByteArray str(const QByteArray& s) { return u32(static_cast<quint32>(s.size())) + s; }

struct Attributes
{
	qint64 size = -1;
	quint32 permissions = 0;
	qint64 modified = -1;
};

Attributes readAttributes(Reader& r)
{
	Attributes a;
	const quint32 flags = r.u32();
	if (flags & 1)
		a.size = static_cast<qint64>(r.u64());
	if (flags & 2)
	{
		r.u32();
		r.u32();
	}
	if (flags & 4)
		a.permissions = r.u32();
	if (flags & 8)
	{
		r.u32();
		a.modified = r.u32();
	}
	if (flags & 0x80000000u)
		for (quint32 n = r.u32(); n > 0 && r.ok; --n)
		{
			r.string();
			r.string();
		}
	return a;
}

QString modeText(quint32 p)
{
	QString s = QStringLiteral("-rwxrwxrwx");
	s[0] = QLatin1Char(S_ISDIR(p) ? 'd' : S_ISLNK(p) ? 'l' : S_ISCHR(p) ? 'c' : S_ISBLK(p) ? 'b' : S_ISFIFO(p) ? 'p' : S_ISSOCK(p) ? 's' : '-');
	for (int i = 0; i < 9; ++i)
		if (!(p >> (8 - i) & 1))
			s[i + 1] = QLatin1Char('-');
	if (p & S_ISUID)
		s[3] = QLatin1Char(p & S_IXUSR ? 's' : 'S');
	if (p & S_ISGID)
		s[6] = QLatin1Char(p & S_IXGRP ? 's' : 'S');
	if (p & S_ISVTX)
		s[9] = QLatin1Char(p & S_IXOTH ? 't' : 'T');
	return s;
}

class SftpClient : public Client
{
public:
	using Client::Client;
	~SftpClient() override { disconnectFromServer(); }

	bool connectToServer() override
	{
		if (connected())
			return true;
		if (open())
			return true;
		disconnectFromServer();
		return false;
	}

	void disconnectFromServer() override
	{
		_ready = false;
		if (_process)
		{
			_process->disconnect();
			if (_process->state() != QProcess::NotRunning)
			{
				_process->closeWriteChannel();
				_process->terminate();
				if (!_process->waitForFinished(500))
				{
					_process->kill();
					_process->waitForFinished(500);
				}
			}
			_process.reset();
		}
		refuseAll();
		_askDir.reset();
		_input.clear();
		_replies.clear();
	}

	bool connected() override { return _ready && _process && _process->state() == QProcess::Running; }

	bool list(const QByteArray& dir, QList<RemoteFile>& files) override
	{
		QByteArray handle;
		if (!open(OpenDir, str(dir), handle))
			return false;
		bool ok = true;
		while (ok)
		{
			const QByteArray r = request(ReadDir, str(handle));
			if (r.isEmpty())
				return false;
			if (quint8(r[0]) != Name)
			{
				ok = statusCode(r) == StatusEof || failed(r);
				break;
			}
			Reader in { r, 5 };
			for (quint32 n = in.u32(); n > 0 && in.ok; --n)
			{
				const QByteArray name = in.string(), longName = in.string();
				const Attributes a = readAttributes(in);
				if (!in.ok || !safeRemoteName(name))
					continue;
				RemoteFile f;
				f.path = joinRemote(dir, name);
				f.size = a.size;
				if (a.modified >= 0)
					f.modified = QDateTime::fromSecsSinceEpoch(a.modified);
				f.type = S_ISDIR(a.permissions) ? RemoteFile::Dir : S_ISLNK(a.permissions) ? RemoteFile::Link : RemoteFile::File;
				f.mode = a.permissions ? modeText(a.permissions) : QString();
				files += f;
			}
		}
		request(Close, str(handle));
		// what the links lead to
		QHash<quint32, qsizetype> links;
		for (qsizetype i = 0; i < files.size(); ++i)
			if (files[i].type == RemoteFile::Link)
				links.insert(post(Stat, str(files[i].path)), i);
		for (auto it = links.cbegin(); it != links.cend(); ++it)
		{
			const QByteArray r = answer(it.key());
			if (r.isEmpty())
				return false;
			if (quint8(r[0]) != Attrs)
				continue;
			Reader in { r, 5 };
			const Attributes a = readAttributes(in);
			files[it.value()].linkToFile = a.permissions && !S_ISDIR(a.permissions);
			if (files[it.value()].linkToFile)
				files[it.value()].size = a.size;
		}
		return ok;
	}

	bool enter(const QByteArray& dir) override
	{
		QByteArray handle;
		if (!open(OpenDir, str(dir), handle))
			return false;
		request(Close, str(handle));
		return true;
	}

	QByteArray current() override
	{
		const QByteArray r = request(RealPath, str("."));
		if (r.isEmpty() || quint8(r[0]) != Name)
			return {};
		Reader in { r, 5 };
		if (in.u32() < 1)
			return {};
		QByteArray path = in.string();
		if (path.size() > 1 && path.endsWith('/'))
			path.chop(1);
		return path;
	}

	bool rename(const QByteArray& from, const QByteArray& to) override
	{
		if (_posixRename) // replaces the target, as FTP servers do
			return done(request(Extended, str("posix-rename@openssh.com") + str(from) + str(to)));
		return done(request(Rename, str(from) + str(to)));
	}
	bool chmod(const QByteArray& path, const QByteArray& octal) override
	{
		bool ok = false;
		const quint32 mode = octal.toUInt(&ok, 8);
		if (!ok || mode > 07777)
		{
			error(QStringLiteral("Not an octal mode: %1").arg(display(octal)));
			return false;
		}
		return done(request(SetStat, str(path) + u32(4) + u32(mode)));
	}
	bool makeDir(const QByteArray& path) override { return done(request(MkDir, str(path) + u32(0))); }
	bool removeDir(const QByteArray& path) override { return done(request(RmDir, str(path))); }
	bool removeFile(const QByteArray& path) override { return done(request(Remove, str(path))); }
	bool noop() override { return !request(RealPath, str(".")).isEmpty(); }

	bool send(QIODevice& from, const QByteArray& to, bool) override
	{
		QByteArray handle;
		if (!open(Open, str(to) + u32(OpenWrite | OpenCreate | OpenTruncate) + u32(0), handle))
			return false;
		const qint64 total = from.size();
		qint64 offset = 0, confirmed = 0;
		std::vector<std::pair<quint32, qint64>> waiting;
		bool ok = true, end = false;
		while (ok && (!end || !waiting.empty()))
		{
			while (!end && waiting.size() < 32)
			{
				const QByteArray block = from.read(kBlock);
				if (block.isEmpty())
				{
					ok = from.atEnd();
					end = true;
					break;
				}
				waiting.emplace_back(post(Write, str(handle) + u64(static_cast<quint64>(offset)) + str(block)), block.size());
				offset += block.size();
			}
			if (waiting.empty())
				break;
			const auto [id, size] = waiting.front();
			waiting.erase(waiting.begin());
			ok = done(answer(id)) && ok;
			confirmed += size;
			_services.progress(confirmed, total);
		}
		return finish(handle, waiting, ok);
	}

	bool receive(const QByteArray& from, QIODevice& to, bool) override
	{
		QByteArray handle;
		if (!open(Open, str(from) + u32(OpenRead) + u32(0), handle))
			return false;
		qint64 total = -1;
		if (const QByteArray r = request(Stat, str(from)); !r.isEmpty() && quint8(r[0]) == Attrs)
		{
			Reader in { r, 5 };
			total = readAttributes(in).size;
		}
		// Several reads are under way; a short answer is completed before the next block is written
		std::vector<std::pair<quint32, qint64>> waiting;
		qint64 next = 0, received = 0;
		bool ok = true, end = false;
		while (ok && !end)
		{
			while (waiting.size() < 32 && (waiting.empty() || total < 0 || next < total))
			{
				waiting.emplace_back(post(Read, str(handle) + u64(static_cast<quint64>(next)) + u32(kBlock)), 0);
				next += kBlock;
			}
			quint32 id = waiting.front().first;
			waiting.erase(waiting.begin());
			for (qint64 missing = kBlock; ok && missing > 0;)
			{
				const QByteArray r = answer(id);
				if (r.isEmpty())
					ok = false;
				else if (quint8(r[0]) == Data)
				{
					Reader in { r, 5 };
					const QByteArray block = in.string();
					if (!in.ok || block.isEmpty() || block.size() > missing || to.write(block) != block.size())
					{
						error(QStringLiteral("The file can't be written: %1").arg(to.errorString()));
						ok = false;
						break;
					}
					received += block.size();
					missing -= block.size();
					_services.progress(received, total);
					if (missing > 0)
						id = post(Read, str(handle) + u64(static_cast<quint64>(received)) + u32(static_cast<quint32>(missing)));
				}
				else
				{
					end = statusCode(r) == StatusEof;
					ok = end || failed(r);
					break;
				}
			}
		}
		return finish(handle, waiting, ok);
	}

private:
	static constexpr int kBlock = 32 * 1024;

	bool open()
	{
		const QByteArray host = _profile.host.toUtf8();
		if (host.isEmpty() || host.startsWith('-') || _profile.user.startsWith(QLatin1Char('-')))
		{
			error(QStringLiteral("The host or user name isn't valid."));
			return false;
		}
		const QString ssh = QStandardPaths::findExecutable(QStringLiteral("ssh"));
		if (ssh.isEmpty())
		{
			error(QStringLiteral("The ssh program (OpenSSH client) isn't installed."));
			return false;
		}
		_askDir = std::make_unique<QTemporaryDir>(QDir::tempPath() + QStringLiteral("/nppftp-XXXXXX"));
		QFile script(_askDir->filePath(QStringLiteral("askpass")));
		if (!_askDir->isValid() || !script.open(QIODevice::WriteOnly) || script.write(kAskPass) < 0
			|| !script.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner))
		{
			error(QStringLiteral("The question script can't be written: %1").arg(script.errorString()));
			return false;
		}
		script.close();

		QStringList methods;
		if (_profile.methods & MethodKey)
			methods += QStringLiteral("publickey");
		if (_profile.methods & MethodInteractive)
			methods += QStringLiteral("keyboard-interactive");
		if (_profile.methods & MethodPassword)
			methods += QStringLiteral("password");
		if (methods.isEmpty())
		{
			error(QStringLiteral("No authentication method is chosen in the profile."));
			return false;
		}
		QStringList args { QStringLiteral("-T"), QStringLiteral("-x"), QStringLiteral("-a"), QStringLiteral("-p"), QString::number(_profile.port) };
		const auto option = [&args](const QString& o) { args << QStringLiteral("-o") << o; };
		option(QStringLiteral("PreferredAuthentications=") + methods.join(QLatin1Char(',')));
		option(QStringLiteral("PubkeyAuthentication=") + QLatin1String(_profile.methods & MethodKey ? "yes" : "no"));
		option(QStringLiteral("StrictHostKeyChecking=ask"));
		option(QStringLiteral("UserKnownHostsFile=\"%1\" ~/.ssh/known_hosts").arg(QString(_services.knownHosts).replace(QLatin1Char('%'), QLatin1String("%%"))));
		option(QStringLiteral("ConnectTimeout=%1").arg(_profile.timeout));
		option(QStringLiteral("NumberOfPasswordPrompts=1"));
		option(QStringLiteral("ClearAllForwardings=yes"));
		option(QStringLiteral("PermitLocalCommand=no"));
		option(QStringLiteral("ControlPath=none"));
		option(QStringLiteral("LogLevel=ERROR"));
		if (_profile.noop > 0)
			option(QStringLiteral("ServerAliveInterval=%1").arg(_profile.noop));
		if ((_profile.methods & MethodKey) && !_profile.keyFile.isEmpty())
		{
			args << QStringLiteral("-i") << _profile.keyFile;
			if (!_profile.useAgent)
				option(QStringLiteral("IdentitiesOnly=yes"));
		}
		if (!_profile.user.isEmpty())
			args << QStringLiteral("-l") << _profile.user;
		args << QStringLiteral("-s") << QStringLiteral("--") << _profile.host << QStringLiteral("sftp");

		QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
		env.insert(QStringLiteral("SSH_ASKPASS"), script.fileName());
		env.insert(QStringLiteral("SSH_ASKPASS_REQUIRE"), QStringLiteral("force"));
		_process = std::make_unique<QProcess>();
		_process->setProcessEnvironment(env);
		_stderr.clear();
		_passwordUsed = _passphraseUsed = false;
		QObject::connect(_process.get(), &QProcess::readyReadStandardOutput, _process.get(), [this] { active(); });
		QObject::connect(_process.get(), &QProcess::bytesWritten, _process.get(), [this] { active(); });
		QObject::connect(_process.get(), &QProcess::readyReadStandardError, _process.get(), [this] { _stderr = (_stderr + _process->readAllStandardError()).right(8192); });
		_process->start(ssh, args);
		put(Init, u32(3));
		bool version = false;
		if (!wait([&] {
				answerQuestions();
				read();
				version = !_version.isEmpty();
				return version || _process->state() == QProcess::NotRunning;
			}))
			return false;
		if (!version)
		{
			const QString text = QString::fromUtf8(_stderr + _process->readAllStandardError()).trimmed();
			error(QStringLiteral("Connection failed: %1").arg(text.isEmpty() ? _process->errorString() : text));
			return false;
		}
		Reader in { _version, 1 };
		if (in.u32() < 3)
		{
			error(QStringLiteral("The server's SFTP version isn't supported."));
			return false;
		}
		while (in.ok && in.pos < _version.size())
		{
			const QByteArray name = in.string();
			in.string();
			if (name == "posix-rename@openssh.com")
				_posixRename = true;
		}
		_version.clear();
		_ready = true;
		acted();
		return true;
	}

	// --- questions of ssh
	void answerQuestions()
	{
		const QStringList asks = QDir(_askDir->path()).entryList({ QStringLiteral("*.ask") }, QDir::Files);
		for (const QString& name : asks)
		{
			QFile f(_askDir->filePath(name));
			if (!f.open(QIODevice::ReadOnly))
				continue;
			const QString prompt = QString::fromUtf8(f.read(16 * 1024));
			f.close();
			f.remove();
			QString answer;
			const bool ok = answerTo(prompt, answer);
			reply(_askDir->filePath(name.chopped(4)) + QStringLiteral(".answer"), ok, answer);
			active(); // the time the user took doesn't count
		}
	}

	bool answerTo(const QString& prompt, QString& answer)
	{
		const QString text = prompt.trimmed();
		if (text.contains(QLatin1String("(yes/no")))
		{
			const bool yes = _services.ask({ Question::YesNo, QStringLiteral("SFTP host verification"), text.left(text.lastIndexOf(QLatin1String("Are you sure"))).trimmed() + QStringLiteral("\n\nDo you trust this host and want to continue connecting?") }, nullptr, _aborted);
			answer = yes ? QStringLiteral("yes") : QStringLiteral("no");
			return true;
		}
		if (text.startsWith(QLatin1String("Enter passphrase for")))
		{
			if (!_profile.passphrase.isEmpty() && !_passphraseUsed)
			{
				_passphraseUsed = true;
				answer = _profile.passphrase;
				return true;
			}
			return _services.ask({ Question::Password, QStringLiteral("Enter passphrase"), text }, &answer, _aborted);
		}
		if (text.endsWith(QLatin1String("'s password:")) && !text.startsWith(QLatin1Char('(')))
		{
			if (!_passwordUsed)
			{
				_passwordUsed = true;
				answer = _profile.password;
				return true;
			}
			return false; // refused already
		}
		return _services.ask({ Question::Password, QStringLiteral("SFTP Keyboard interactive authentication"), text }, &answer, _aborted);
	}

	static void reply(const QString& fifo, bool ok, const QString& answer)
	{
		// the script opens the pipe right after it has asked
		int fd = -1;
		for (int i = 0; i < 100 && (fd = ::open(QFile::encodeName(fifo).constData(), O_WRONLY | O_NONBLOCK | O_NOFOLLOW | O_CLOEXEC)) < 0 && errno == ENXIO; ++i)
			::usleep(10000);
		if (fd < 0)
			return;
		const QByteArray data = ok ? "1" + answer.toUtf8() : QByteArray("0");
		[[maybe_unused]] const auto n = ::write(fd, data.constData(), static_cast<size_t>(data.size()));
		::close(fd);
	}

	void refuseAll() // scripts still waiting when ssh is stopped
	{
		if (!_askDir)
			return;
		const QStringList left = QDir(_askDir->path()).entryList({ QStringLiteral("*.answer") }, QDir::System | QDir::Files);
		for (const QString& name : left)
			reply(_askDir->filePath(name), false, {});
	}

	// --- packets
	void put(int type, const QByteArray& body) { _process->write(u32(static_cast<quint32>(body.size() + 1)) + char(type) + body); }

	quint32 post(int type, const QByteArray& body)
	{
		const quint32 id = ++_lastId;
		if (_process)
			put(type, u32(id) + body);
		return id;
	}

	void read()
	{
		_input += _process->readAllStandardOutput();
		qsizetype pos = 0;
		while (_input.size() - pos >= 5)
		{
			const quint32 size = qFromBigEndian<quint32>(_input.constData() + pos);
			if (size < 5 || size > 8 * 1024 * 1024) // not SFTP: some text of the login shell
			{
				error(QStringLiteral("The server sent something else than SFTP: %1").arg(QString::fromLatin1(_input.mid(pos, 200)).simplified()));
				_process->kill();
				_input.clear();
				return;
			}
			if (_input.size() - pos - 4 < qsizetype(size))
				break;
			const QByteArray packet = _input.mid(pos + 4, size);
			pos += 4 + size;
			if (quint8(packet[0]) == Version)
				_version = packet;
			else
				_replies.insert(qFromBigEndian<quint32>(packet.constData() + 1), packet);
		}
		_input.remove(0, pos);
	}

	// the packet answering a request; empty when the connection is lost
	QByteArray answer(quint32 id)
	{
		QByteArray r;
		if (!_process || !wait([&] {
				read();
				r = _replies.take(id);
				return !r.isEmpty() || _process->state() == QProcess::NotRunning;
			}))
		{
			if (!_aborted) // time-out
				drop();
			return {};
		}
		if (r.isEmpty())
		{
			error(QStringLiteral("The connection was lost: %1").arg(QString::fromUtf8(_stderr).trimmed()));
			drop();
		}
		acted();
		return r;
	}

	void drop()
	{
		_ready = false;
		if (_process)
			_process->kill();
	}

	QByteArray request(int type, const QByteArray& body) { return _process ? answer(post(type, body)) : QByteArray(); }

	static quint32 statusCode(const QByteArray& r)
	{
		if (r.isEmpty() || quint8(r[0]) != Status)
			return 4;
		Reader in { r, 5 };
		return in.u32();
	}

	bool failed(const QByteArray& r) // reports, returns false
	{
		if (r.isEmpty())
			return false;
		static const char* const names[] = { "OK", "End of file", "No such file", "Permission denied", "Failure", "Bad message", "No connection", "Connection lost", "Operation unsupported" };
		const quint32 code = statusCode(r);
		Reader in { r, 9 };
		const QString text = quint8(r[0]) == Status ? QString::fromUtf8(in.string()) : QString();
		error(QStringLiteral("SFTP: %1").arg(!text.isEmpty() ? text : QString::fromLatin1(code < std::size(names) ? names[code] : "error")));
		return false;
	}

	bool done(const QByteArray& r) { return (!r.isEmpty() && statusCode(r) == StatusOk) || failed(r); }

	bool open(int type, const QByteArray& body, QByteArray& handle)
	{
		const QByteArray r = request(type, body);
		if (r.isEmpty() || quint8(r[0]) != Handle)
			return failed(r);
		Reader in { r, 5 };
		handle = in.string();
		return in.ok;
	}

	bool finish(const QByteArray& handle, const std::vector<std::pair<quint32, qint64>>& waiting, bool ok)
	{
		if (_aborted) // the answers under way don't matter any more; the next operation connects again
		{
			drop();
			return false;
		}
		for (const auto& w : waiting)
			if (answer(w.first).isEmpty())
				return false;
		return done(request(Close, str(handle))) && ok;
	}

	std::unique_ptr<QProcess> _process;
	std::unique_ptr<QTemporaryDir> _askDir;
	QByteArray _input, _stderr, _version;
	QHash<quint32, QByteArray> _replies;
	quint32 _lastId = 0;
	bool _ready = false, _posixRename = false, _passwordUsed = false, _passphraseUsed = false;
};
}

std::unique_ptr<Client> makeSftpClient(const Profile& profile, Services services) { return std::make_unique<SftpClient>(profile, std::move(services)); }
}
