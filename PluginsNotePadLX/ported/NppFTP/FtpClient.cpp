// NppFTP for NotePadLX: the FTP client, plain (FTP) or with TLS (FTPES: AUTH TLS, FTPS: from the start).
// GPL v3 or later.
// NPLX: Qt's sockets instead of the UTCP library and OpenSSL. A certificate that isn't trusted is shown before the
//       user name and password are sent. The data connections resume the TLS session of the control connection, which
//       several servers require. The data address the server names is ignored in favour of the server's own.
// NPLX: in ASCII mode the lines end with CR LF on the wire and with LF in the local file.

#include "Client.h"

#include <QCryptographicHash>
#include <QHostAddress>
#include <QNetworkProxy>
#include <QRegularExpression>
#include <QSslConfiguration>
#include <QSslSocket>
#include <QTcpServer>
#include <QTimeZone>

#include <algorithm>

namespace nppftp
{
namespace
{
int monthOf(const QString& name)
{
	static const QStringList months { "jan", "feb", "mar", "apr", "may", "jun", "jul", "aug", "sep", "oct", "nov", "dec" };
	return static_cast<int>(months.indexOf(name.toLower())) + 1;
}

class DataServer : public QTcpServer // the active mode: the server connects to us
{
public:
	std::unique_ptr<QSslSocket> socket;
	QHostAddress peer;

protected:
	void incomingConnection(qintptr descriptor) override
	{
		auto s = std::make_unique<QSslSocket>();
		if (!s->setSocketDescriptor(descriptor))
			return;
		if (socket || !s->peerAddress().isEqual(peer, QHostAddress::TolerantConversion))
			return; // only the server we asked
		socket = std::move(s);
	}
};

class FtpClient : public Client
{
public:
	using Client::Client;
	~FtpClient() override { disconnectFromServer(); }

	bool connectToServer() override
	{
		if (connected())
			return true;
		for (int attempt = 0; attempt < 2; ++attempt)
		{
			_retry = false;
			if (open())
				return true;
			drop();
			if (!_retry || _aborted)
				break;
		}
		return false;
	}

	void disconnectFromServer() override
	{
		if (connected())
		{
			_control->write("QUIT\r\n");
			_control->flush();
		}
		drop();
	}

	bool connected() override { return _loggedIn && _control && _control->state() == QAbstractSocket::ConnectedState; }

	bool list(const QByteArray& dir, QList<RemoteFile>& files) override
	{
		if (!enter(dir) || !type(true))
			return false;
		QByteArray listing;
		const QByteArray params = _profile.listParams.trimmed().toUtf8();
		if (!transfer(params.isEmpty() ? QByteArray("LIST") : "LIST " + params, {}, [&](QSslSocket& data) {
				listing += data.readAll();
				return listing.size() < 256 * 1024 * 1024;
			}))
			return false;
		const QDate today = QDate::currentDate();
		for (QByteArray line : listing.split('\n'))
		{
			while (line.endsWith('\r'))
				line.chop(1);
			RemoteFile f;
			if (parseListLine(line, dir, today, f))
				files += f;
		}
		return true;
	}

	bool enter(const QByteArray& dir) override { return command("CWD " + dir) / 100 == 2; }

	QByteArray current() override
	{
		if (command("PWD") != 257)
			return {};
		const qsizetype first = _reply.indexOf('"');
		QByteArray path;
		for (qsizetype i = first + 1; first >= 0 && i < _reply.size(); ++i)
		{
			if (_reply[i] == '"' && (i + 1 >= _reply.size() || _reply[i + 1] != '"'))
				break;
			if (_reply[i] == '"')
				++i;
			path += _reply[i];
		}
		if (path.size() > 1 && path.endsWith('/'))
			path.chop(1);
		return path;
	}

	bool rename(const QByteArray& from, const QByteArray& to) override { return command("RNFR " + from) == 350 && command("RNTO " + to) / 100 == 2; }
	bool chmod(const QByteArray& path, const QByteArray& octal) override { return command("SITE CHMOD " + octal + ' ' + path) / 100 == 2; }
	bool makeDir(const QByteArray& path) override { return command("MKD " + path) / 100 == 2; }
	bool removeDir(const QByteArray& path) override { return command("RMD " + path) / 100 == 2; }
	bool removeFile(const QByteArray& path) override { return command("DELE " + path) / 100 == 2; }
	bool noop() override { return command("NOOP") / 100 == 2; }

	bool send(QIODevice& from, const QByteArray& to, bool ascii) override
	{
		if (!type(ascii))
			return false;
		const qint64 total = from.size();
		qint64 done = 0;
		char previous = 0;
		return transfer("STOR " + to, [&](QSslSocket& data) {
			while (!from.atEnd() || from.bytesAvailable())
			{
				if (!wait([&] { return data.bytesToWrite() + data.encryptedBytesToWrite() < 256 * 1024 || data.state() != QAbstractSocket::ConnectedState; }))
					return false;
				if (data.state() != QAbstractSocket::ConnectedState)
					return false;
				const QByteArray block = from.read(64 * 1024);
				if (block.isEmpty())
					return from.atEnd();
				done += block.size();
				if (ascii)
				{
					QByteArray out;
					out.reserve(block.size() + block.size() / 16);
					for (const char c : block)
					{
						if (c == '\n' && previous != '\r')
							out += '\r';
						out += c;
						previous = c;
					}
					data.write(out);
				}
				else
					data.write(block);
				_services.progress(done, total);
			}
			return true;
		}, {});
	}

	bool receive(const QByteArray& from, QIODevice& to, bool ascii) override
	{
		if (!type(false))
			return false;
		qint64 total = -1, done = 0;
		if (command("SIZE " + from, false) == 213)
			total = _reply.mid(4).trimmed().toLongLong();
		if (_aborted || !type(ascii))
			return false;
		bool cr = false;
		const bool ok = transfer("RETR " + from, {}, [&](QSslSocket& data) {
			const QByteArray block = data.readAll();
			done += block.size();
			_services.progress(done, total);
			if (!ascii)
				return to.write(block) == block.size();
			QByteArray out;
			out.reserve(block.size() + 1);
			for (const char c : block)
			{
				if (cr && c != '\n')
					out += '\r';
				cr = c == '\r';
				if (!cr)
					out += c;
			}
			return to.write(out) == out.size();
		});
		if (ok && cr)
			to.write("\r", 1);
		return ok;
	}

private:
	bool open()
	{
		_control = std::make_unique<QSslSocket>();
		_control->setProxy(QNetworkProxy(QNetworkProxy::DefaultProxy));
		_input.clear();
		_type = -1;
		watch(*_control);
		_control->connectToHost(_profile.host, static_cast<quint16>(_profile.port));
		if (!wait([this] { return _control->state() == QAbstractSocket::ConnectedState || _control->state() == QAbstractSocket::UnconnectedState; }))
			return false;
		if (_control->state() != QAbstractSocket::ConnectedState)
		{
			error(QStringLiteral("Unable to connect: %1").arg(_control->errorString()));
			return false;
		}
		_control->setSocketOption(QAbstractSocket::KeepAliveOption, 1);
		_control->setSocketOption(QAbstractSocket::LowDelayOption, 1);
		_tls = _profile.security == ModeFtps;
		if (_tls && !encryptControl())
			return false;
		int code = 0;
		do
			code = reply();
		while (code == 120);
		if (code / 100 != 2)
			return false;
		if (_profile.security == ModeFtpes)
		{
			if (command("AUTH TLS") != 234 && command("AUTH SSL") / 100 != 2 && _replyCode != 334)
			{
				error(QStringLiteral("The server doesn't offer an encrypted connection."));
				return false;
			}
			if (!_input.isEmpty() || _control->bytesAvailable()) // nothing may come before the encryption
				return false;
			_tls = true;
			if (!encryptControl())
				return false;
		}
		const QByteArray user = _profile.user.isEmpty() ? QByteArray("anonymous") : _profile.user.toUtf8();
		code = command("USER " + user);
		if (code == 331)
			code = command("PASS " + _profile.password.toUtf8());
		if (code / 100 != 2)
			return false;
		if (_tls && (command("PBSZ 0") / 100 != 2 || command("PROT P") / 100 != 2))
			return false; // the files would travel in the clear
		if (command("FEAT", false) == 211 && _reply.toUpper().contains("UTF8"))
			command("OPTS UTF8 ON", false);
		_loggedIn = !_aborted && _control->state() == QAbstractSocket::ConnectedState;
		return _loggedIn;
	}

	void watch(QSslSocket& s)
	{
		QObject::connect(&s, &QIODevice::readyRead, &s, [this] { active(); });
		QObject::connect(&s, &QIODevice::bytesWritten, &s, [this] { active(); });
		QObject::connect(&s, &QSslSocket::encryptedBytesWritten, &s, [this] { active(); });
	}

	bool encryptControl()
	{
		QSslConfiguration config = QSslConfiguration::defaultConfiguration();
		config.setSslOption(QSsl::SslOptionDisableSessionTickets, false);
		config.setSslOption(QSsl::SslOptionDisableSessionSharing, false);
		config.setSslOption(QSsl::SslOptionDisableSessionPersistence, false);
		_control->setSslConfiguration(config);
		const QList<QSslCertificate> trusted = _services.certificates();
		QList<QSslError> errors;
		QSslCertificate certificate;
		QObject::connect(_control.get(), &QSslSocket::sslErrors, _control.get(), [&](const QList<QSslError>& list) {
			certificate = _control->peerCertificate();
			if (!certificate.isNull() && trusted.contains(certificate))
				_control->ignoreSslErrors(); // the user accepted exactly this one
			else
				errors = list;
		}, Qt::DirectConnection);
		_control->setPeerVerifyName(_profile.host);
		_control->startClientEncryption();
		const bool finished = wait([this] { return _control->isEncrypted() || _control->state() != QAbstractSocket::ConnectedState; });
		QObject::disconnect(_control.get(), &QSslSocket::sslErrors, nullptr, nullptr);
		if (finished && _control->isEncrypted())
		{
			_certificate = _control->peerCertificate();
			debug(QStringLiteral("Certificate valid."));
			return true;
		}
		if (_aborted)
			return false;
		if (errors.isEmpty() || certificate.isNull())
		{
			error(QStringLiteral("The encrypted connection failed: %1").arg(_control->errorString()));
			return false;
		}
		QStringList reasons;
		for (const QSslError& e : std::as_const(errors))
			reasons += e.errorString();
		reasons.removeDuplicates();
		error(QStringLiteral("Certificate invalid: %1").arg(reasons.join(QStringLiteral("; "))));
		const QString fingerprint = QString::fromLatin1(certificate.digest(QCryptographicHash::Sha256).toHex(':').toUpper());
		const Question q { Question::YesNo, QStringLiteral("FTP(E)S certificate verification"),
			QStringLiteral("The certificate is invalid because of the following reason:\n%1\n\nServer: %2\nIssued to: %3\nIssued by: %4\nSHA-256: %5\n\nDo you accept it anyway? Please note that it may have other errors as well.")
				.arg(reasons.join(QLatin1Char('\n')), _profile.host, certificate.subjectDisplayName(), certificate.issuerDisplayName(), fingerprint) };
		if (_services.ask(q, nullptr, _aborted))
		{
			_services.trust(certificate);
			_retry = true; // Qt ended this connection: connect again
		}
		return false;
	}

	void drop()
	{
		_loggedIn = false;
		if (_control)
		{
			_control->disconnect();
			_control->abort();
		}
		_control.reset();
	}

	// one answer of the server, with all its lines in _reply; 0 when the connection is lost
	int reply()
	{
		_reply.clear();
		_replyCode = 0;
		QByteArray last;
		for (;;)
		{
			qsizetype end;
			if (!_control || !wait([&] {
					_input += _control->readAll();
					return (end = _input.indexOf('\n')) >= 0 || _control->state() != QAbstractSocket::ConnectedState || _input.size() > 1024 * 1024;
				}))
				return lost();
			if (end < 0)
			{
				error(QStringLiteral("The server closed the connection."));
				return lost();
			}
			QByteArray line = _input.left(end);
			_input.remove(0, end + 1);
			while (line.endsWith('\r'))
				line.chop(1);
			_services.log(LogKind::Client, display(line));
			_reply += line + '\n';
			if (_reply.size() > 1024 * 1024)
				return lost();
			const bool numbered = line.size() >= 3 && std::all_of(line.begin(), line.begin() + 3, [](char c) { return c >= '0' && c <= '9'; });
			if (last.isEmpty() && numbered && line.size() > 3 && line[3] == '-')
				last = line.left(3);
			else if (numbered && (line.size() == 3 || line[3] == ' ') && (last.isEmpty() || line.startsWith(last)))
			{
				_replyCode = line.left(3).toInt();
				if (_replyCode == 421)
					_loggedIn = false;
				return _replyCode;
			}
		}
	}

	int lost()
	{
		// the next answer could be taken for another command's: start afresh
		if (_control)
			_control->abort();
		_loggedIn = false;
		return 0;
	}

	bool sendLine(const QByteArray& text)
	{
		if (!_control || _control->state() != QAbstractSocket::ConnectedState || text.contains('\r') || text.contains('\n') || text.contains('\0'))
			return false;
		_services.log(LogKind::Client, QStringLiteral("-> ") + (text.startsWith("PASS") ? QStringLiteral("PASS *HIDDEN*") : display(text)));
		acted();
		_control->write(text + "\r\n");
		return true;
	}

	int command(const QByteArray& text, bool important = true)
	{
		if (!sendLine(text))
			return 0;
		const int code = reply();
		if (important && code >= 400)
			error(display(_reply.trimmed()));
		return code;
	}

	bool type(bool ascii)
	{
		if (_type == int(ascii))
			return true;
		if (command(ascii ? "TYPE A" : "TYPE I") / 100 != 2)
			return false;
		_type = ascii;
		return true;
	}

	std::unique_ptr<QSslSocket> openPassive()
	{
		quint16 port = 0;
		const bool v6 = _control->peerAddress().protocol() == QAbstractSocket::IPv6Protocol && !isMappedV4(_control->peerAddress());
		if (!v6 && command("PASV", false) == 227)
		{
			static const QRegularExpression numbers(QStringLiteral("(\\d+),(\\d+),(\\d+),(\\d+),(\\d+),(\\d+)"));
			const auto m = numbers.match(QString::fromLatin1(_reply));
			if (m.hasMatch())
				port = static_cast<quint16>((m.captured(5).toInt() & 255) << 8 | (m.captured(6).toInt() & 255));
		}
		if (!port && !_aborted && command("EPSV") == 229)
		{
			static const QRegularExpression number(QStringLiteral("\\(.{3}(\\d+).\\)"));
			port = static_cast<quint16>(number.match(QString::fromLatin1(_reply)).captured(1).toUInt());
		}
		if (!port)
			return {};
		auto data = std::make_unique<QSslSocket>();
		watch(*data);
		data->setProxy(_control->proxy());
		data->connectToHost(_control->peerAddress(), port);
		if (!wait([&] { return data->state() == QAbstractSocket::ConnectedState || data->state() == QAbstractSocket::UnconnectedState; }) || data->state() != QAbstractSocket::ConnectedState)
		{
			if (!_aborted)
				error(QStringLiteral("Unable to open the data connection: %1").arg(data->errorString()));
			return {};
		}
		return data;
	}

	static bool isMappedV4(const QHostAddress& a)
	{
		bool ok = false;
		a.toIPv4Address(&ok);
		return ok;
	}

	bool listenActive(DataServer& server)
	{
		const QHostAddress local = _control->localAddress();
		server.peer = _control->peerAddress();
		server.setProxy(QNetworkProxy(QNetworkProxy::NoProxy));
		const int count = _profile.portMax - _profile.portMin + 1;
		bool listening = false;
		for (int i = 0; i < count && !listening; ++i)
			listening = server.listen(local, static_cast<quint16>(_profile.portMin + (_nextPort + i) % count));
		if (!listening)
		{
			error(QStringLiteral("No free port for the active mode."));
			return false;
		}
		_nextPort = (server.serverPort() - _profile.portMin + 1) % count;
		const int port = server.serverPort();
		if (isMappedV4(local))
		{
			const quint32 ip = local.toIPv4Address();
			return command("PORT " + QStringLiteral("%1,%2,%3,%4,%5,%6").arg(ip >> 24).arg(ip >> 16 & 255).arg(ip >> 8 & 255).arg(ip & 255).arg(port >> 8).arg(port & 255).toLatin1()) / 100 == 2;
		}
		QHostAddress plain = local;
		plain.setScopeId({});
		return command("EPRT |2|" + plain.toString().toLatin1() + '|' + QByteArray::number(port) + '|') / 100 == 2;
	}

	bool encryptData(QSslSocket& data)
	{
		QSslConfiguration config = _control->sslConfiguration(); // with the session to resume
		data.setSslConfiguration(config);
		data.setPeerVerifyName(_profile.host);
		QObject::connect(&data, &QSslSocket::sslErrors, &data, [this, &data] {
			if (!data.peerCertificate().isNull() && data.peerCertificate() == _certificate)
				data.ignoreSslErrors(); // the one already accepted for the control connection
		}, Qt::DirectConnection);
		data.startClientEncryption();
		if (wait([&] { return data.isEncrypted() || data.state() != QAbstractSocket::ConnectedState; }) && data.isEncrypted())
			return true;
		if (!_aborted)
			error(QStringLiteral("The encrypted data connection failed: %1").arg(data.errorString()));
		return false;
	}

	// One transfer: writer sends everything on the data connection, or reader takes what has arrived
	bool transfer(const QByteArray& text, const std::function<bool(QSslSocket&)>& writer, const std::function<bool(QSslSocket&)>& reader)
	{
		std::unique_ptr<QSslSocket> data;
		DataServer server;
		if (_profile.connection == ModeActive)
		{
			if (!listenActive(server))
				return false;
		}
		else if (!(data = openPassive()))
			return false;
		const int code = command(text);
		if (code / 100 != 1)
			return false;
		bool ok = true;
		if (!data)
		{
			ok = wait([&] { return server.socket != nullptr; });
			data = std::move(server.socket);
			if (data)
				watch(*data);
			server.close();
		}
		if (ok && _tls)
			ok = encryptData(*data);
		if (ok && writer)
			ok = writer(*data);
		if (ok && reader)
		{
			bool more = true;
			while (more && ok)
			{
				// the end is the end of TLS: some servers close the connection only after our answer to it
				ok = wait([&] { return data->bytesAvailable() > 0 || data->state() == QAbstractSocket::UnconnectedState || data->error() == QAbstractSocket::RemoteHostClosedError; });
				if (ok && data->bytesAvailable())
					ok = reader(*data);
				else
					more = false;
			}
			if (ok && data->error() != QAbstractSocket::RemoteHostClosedError && data->error() != QAbstractSocket::UnknownSocketError)
			{
				error(QStringLiteral("The data connection failed: %1").arg(data->errorString()));
				ok = false;
			}
		}
		if (data)
		{
			if (ok)
			{
				data->disconnectFromHost(); // after what is still to be written
				ok = wait([&] { return data->state() == QAbstractSocket::UnconnectedState; });
			}
			data->disconnect();
			data->abort();
		}
		if (_aborted)
		{
			lost(); // the simplest way to stop the server too; the next operation connects again
			return false;
		}
		const int end = reply();
		if (end / 100 != 2)
		{
			if (end)
				error(display(_reply.trimmed()));
			return false;
		}
		acted();
		return ok;
	}

	std::unique_ptr<QSslSocket> _control;
	QSslCertificate _certificate;
	QByteArray _input, _reply;
	int _replyCode = 0;
	int _type = -1;
	int _nextPort = 0;
	bool _tls = false, _loggedIn = false, _retry = false;
};
}

bool parseListLine(const QByteArray& line, const QByteArray& dir, const QDate& today, RemoteFile& file)
{
	// Latin-1 keeps the bytes of the names
	static const QRegularExpression unixLine(QStringLiteral(
		"^([a-zA-Z-])([rwxsStTlL-]{9})\\S?\\s*(.*?)\\s(\\d+)\\s+(?:([A-Za-z]{3})\\s+(\\d{1,2})|(\\d{1,2})\\s+([A-Za-z]{3})|(\\d{4})-(\\d\\d)-(\\d\\d))\\s+(?:(\\d{1,2}):(\\d\\d)(?::\\d\\d)?|(\\d{4}))\\s(.+)$"),
		QRegularExpression::DotMatchesEverythingOption);
	static const QRegularExpression dosLine(QStringLiteral(
		"^(\\d\\d)[-/](\\d\\d)[-/](\\d{2}|\\d{4})\\s+(\\d\\d):(\\d\\d)\\s*([AaPp][Mm])?\\s+(<[A-Z]+>|[\\d.,]+)\\s+(.+)$"));
	const QString text = QString::fromLatin1(line);
	QByteArray name;
	QDate date;
	QTime time(0, 0);
	if (const auto m = unixLine.match(text); m.hasMatch())
	{
		const QChar kind = m.captured(1).at(0).toLower();
		file.type = kind == QLatin1Char('d') ? RemoteFile::Dir : kind == QLatin1Char('l') ? RemoteFile::Link : RemoteFile::File;
		file.mode = m.captured(1) + m.captured(2);
		file.size = m.captured(4).toLongLong();
		int year = 0;
		const bool iso = m.hasCaptured(9);
		const int month = iso ? m.captured(10).toInt() : monthOf(m.hasCaptured(5) ? m.captured(5) : m.captured(8));
		const int day = iso ? m.captured(11).toInt() : (m.hasCaptured(6) ? m.captured(6) : m.captured(7)).toInt();
		if (m.hasCaptured(12))
			time = QTime(m.captured(12).toInt(), m.captured(13).toInt());
		if (iso)
			year = m.captured(9).toInt();
		else if (m.hasCaptured(14) && !m.captured(14).isEmpty())
			year = m.captured(14).toInt();
		else // without a year: the last twelve months
		{
			year = today.year();
			if (QDate(year, month, day) > today.addDays(1))
				--year;
		}
		date = QDate(year, month, day);
		name = m.captured(15).toLatin1();
		if (file.type == RemoteFile::Link)
			if (const qsizetype arrow = name.indexOf(" -> "); arrow > 0)
				name.truncate(arrow);
	}
	else if (const auto d = dosLine.match(text); d.hasMatch())
	{
		int year = d.captured(3).toInt();
		if (year < 100)
			year += year < 70 ? 2000 : 1900;
		int hour = d.captured(4).toInt();
		if (!d.captured(6).isEmpty())
			hour = hour % 12 + (d.captured(6).at(0).toLower() == QLatin1Char('p') ? 12 : 0);
		date = QDate(year, d.captured(1).toInt(), d.captured(2).toInt());
		time = QTime(hour, d.captured(5).toInt());
		const QString size = d.captured(7);
		file.type = size == QLatin1String("<DIR>") ? RemoteFile::Dir : size.startsWith(QLatin1Char('<')) ? RemoteFile::Link : RemoteFile::File;
		if (file.type == RemoteFile::File)
			file.size = QString(size).remove(QLatin1Char(',')).remove(QLatin1Char('.')).toLongLong();
		name = d.captured(8).toLatin1();
	}
	if (!safeRemoteName(name))
		return false;
	file.path = joinRemote(dir, name);
	file.modified = QDateTime(date, time, QTimeZone::UTC);
	return true;
}

std::unique_ptr<Client> makeFtpClient(const Profile& profile, Services services) { return std::make_unique<FtpClient>(profile, std::move(services)); }
}
