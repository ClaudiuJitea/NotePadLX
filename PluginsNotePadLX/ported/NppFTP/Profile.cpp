// NppFTP for NotePadLX: see Profile.h. GPL v3 or later.
// After FTPProfile.cpp, FTPSettings.cpp, FTPCache.cpp and SSLCertificates.cpp of the original.

#include "Profile.h"

#include "Crypt.h"

#include <QDir>
#include <QFile>
#include <QSaveFile>
#include <QStringDecoder>
#include <QXmlStreamReader>
#include <QXmlStreamWriter>

#include <algorithm>

namespace nppftp
{
QString display(const QByteArray& remote)
{
	QStringDecoder decoder(QStringDecoder::Utf8);
	const QString text = decoder(remote);
	return decoder.hasError() ? QString::fromLatin1(remote) : text;
}

QByteArray joinRemote(const QByteArray& dir, const QByteArray& name)
{
	return dir.endsWith('/') ? dir + name : dir + '/' + name;
}

QByteArray remoteName(const QByteArray& path) { return path.mid(path.lastIndexOf('/') + 1); }

QByteArray remoteParent(const QByteArray& path)
{
	const qsizetype slash = path.lastIndexOf('/');
	return slash <= 0 ? QByteArray("/") : path.left(slash);
}

bool safeRemoteName(const QByteArray& name)
{
	return !name.isEmpty() && name != "." && name != ".." && !name.contains('/') && !name.contains('\r') && !name.contains('\n') && !name.contains('\0');
}

namespace
{
QString plainPart(QString s) // a value put in a local path stays one folder name
{
	s.replace(QLatin1Char('/'), QLatin1Char('_'));
	return s == QLatin1String("..") || s == QLatin1String(".") ? QStringLiteral("_") : s;
}

bool isTrue(QStringView v) { return v == QLatin1String("1") || v.compare(QLatin1String("true"), Qt::CaseInsensitive) == 0 || v.compare(QLatin1String("yes"), Qt::CaseInsensitive) == 0; }

QStringList splitTypes(QStringView v)
{
	QStringList types;
	for (const auto part : v.split(QLatin1Char('|'), Qt::SkipEmptyParts))
		types += part.toString();
	return types;
}
}

QString expandLocal(const QString& path, const Environment& env)
{
	QString p = path;
	p.replace(QLatin1Char('\\'), QLatin1Char('/'));
	const std::pair<QLatin1String, QString> values[] = { { QLatin1String("%CONFIGDIR%"), env.configDir }, { QLatin1String("%USERNAME%"), plainPart(env.user) },
		{ QLatin1String("%HOSTNAME%"), plainPart(env.host) }, { QLatin1String("%PORT%"), QString::number(env.port) } };
	QString result;
	for (qsizetype i = 0; i < p.size();) // one pass: a value isn't expanded again
	{
		bool found = false;
		for (const auto& [name, value] : values)
			if (QStringView(p).mid(i).startsWith(name, Qt::CaseInsensitive))
			{
				result += value;
				i += name.size();
				found = true;
				break;
			}
		if (!found)
			result += p[i++];
	}
	if (result.startsWith(QLatin1String("~/")))
		result = QDir::homePath() + result.mid(1);
	return QDir::cleanPath(result);
}

QString localFromExternal(const QList<PathMap>& maps, const QByteArray& external, const Environment& env)
{
	for (const PathMap& map : maps)
	{
		QByteArray prefix = map.external;
		if (!prefix.endsWith('/'))
			prefix += '/';
		if (map.local.isEmpty() || !external.startsWith(prefix))
			continue;
		const QString root = expandLocal(map.local, env);
		const QString local = QDir::cleanPath(root + QLatin1Char('/') + display(external.mid(prefix.size())));
		if (QDir::isAbsolutePath(root) && local.startsWith(root.endsWith(QLatin1Char('/')) ? root : root + QLatin1Char('/')))
			return local;
	}
	return {};
}

QByteArray externalFromLocal(const QList<PathMap>& maps, const QString& local, const Environment& env)
{
	const QString path = QDir::cleanPath(local);
	for (const PathMap& map : maps)
	{
		if (map.local.isEmpty())
			continue;
		QString root = expandLocal(map.local, env);
		if (!root.endsWith(QLatin1Char('/')))
			root += QLatin1Char('/');
		if (QDir::isAbsolutePath(root) && path.startsWith(root))
			return joinRemote(map.external.isEmpty() ? QByteArray("/") : map.external, path.mid(root.size()).toUtf8());
	}
	return {};
}

void Profile::clamp()
{
	port = std::clamp(port, 1, 65535);
	timeout = std::clamp(timeout, 1, 3600);
	noop = std::clamp(noop, 0, 86400);
	security = security < ModeFtp || security > ModeSftp ? int(ModeFtp) : security;
	transfer = transfer == ModeAscii ? ModeAscii : ModeBinary;
	connection = connection == ModeActive ? ModeActive : ModePassive;
	portMin = std::clamp(portMin, 1000, 65001);
	portMax = std::clamp(portMax, portMin, 65001);
	methods &= MethodAll;
}

bool Profile::ascii(const QString& fileName) const
{
	const auto matches = [&](const QStringList& types) {
		return std::any_of(types.begin(), types.end(), [&](const QString& t) { return fileName.endsWith(t, Qt::CaseInsensitive); });
	};
	return matches(asciiTypes) || (!matches(binaryTypes) && transfer == ModeAscii);
}

bool Profile::addType(QStringList& types, const QString& type) const
{
	const QString t = type.trimmed();
	if (t.size() < 2 || !t.startsWith(QLatin1Char('.')) || t.contains(QLatin1Char('|')) || asciiTypes.contains(t, Qt::CaseInsensitive) || binaryTypes.contains(t, Qt::CaseInsensitive))
		return false;
	types += t;
	return true;
}

void Settings::sort()
{
	std::stable_sort(profiles.begin(), profiles.end(), [](const ProfilePtr& a, const ProfilePtr& b) { return a->name.compare(b->name, Qt::CaseInsensitive) < 0; });
}

void Settings::load(const QString& configDir, const std::function<QString(bool)>& askMaster, const std::function<void()>& masterFailed)
{
	dir = configDir + QStringLiteral("/NppFTP");
	key = defaultKey();
	QDir().mkpath(dir);
	QFile certs(dir + QStringLiteral("/Certificates.xml"));
	if (certs.open(QIODevice::ReadOnly))
	{
		QXmlStreamReader xml(&certs);
		while (!xml.atEnd())
			if (xml.readNext() == QXmlStreamReader::StartElement && xml.name() == QLatin1String("Certificate"))
				certificates += QSslCertificate::fromData(QByteArray::fromHex(xml.attributes().value(QLatin1String("DER")).toLatin1()), QSsl::Der);
	}

	QFile file(dir + QStringLiteral("/NppFTP.xml"));
	if (!file.open(QIODevice::ReadOnly))
		return;
	QXmlStreamReader xml(&file);
	ProfilePtr current;
	while (!xml.atEnd())
	{
		if (xml.readNext() != QXmlStreamReader::StartElement)
			continue;
		const auto a = xml.attributes();
		const auto text = [&](const char* n) { return a.value(QLatin1String(n)).toString(); };
		const auto number = [&](const char* n, int def) {
			bool ok = false;
			const int v = a.value(QLatin1String(n)).toInt(&ok);
			return ok ? v : def;
		};
		const auto name = xml.name();
		if (name == QLatin1String("NppFTP"))
		{
			outputShown = number("outputShown", 0) != 0;
			debugMode = number("debugMode", 0) != 0;
			clearCache = number("clearCache", 0) != 0;
			clearCachePermanent = number("clearCachePermanent", 0) != 0;
			bool ok = false;
			const double ratio = a.value(QLatin1String("windowRatio")).toDouble(&ok);
			if (ok && ratio > 0.0 && ratio < 1.0)
				splitRatio = ratio;
			if (!text("defaultCache").isEmpty())
				globalCache = text("defaultCache");
			if (const QByteArray challenge = text("MasterPass").toLatin1(); !challenge.isEmpty())
				for (bool again = false;; again = true)
				{
					const QString pass = askMaster(again);
					if (pass.isNull())
					{
						masterFailed();
						break;
					}
					if (decrypt(pass.toUtf8(), challenge) == "NppFTP")
					{
						key = pass.toUtf8().left(8);
						break;
					}
				}
		}
		else if (name == QLatin1String("Profile"))
		{
			current = std::make_shared<Profile>();
			Profile& p = *current;
			p.name = text("name");
			p.parent = text("parent");
			p.host = text("hostname");
			p.port = number("port", 21);
			p.user = text("username");
			p.askPassword = isTrue(a.value(QLatin1String("askPassword")));
			p.password = QString::fromUtf8(decrypt(key, text("password").toLatin1()));
			p.timeout = number("timeout", 30);
			p.noop = number("noop", 0);
			p.security = number("securityMode", ModeFtp);
			p.transfer = number("transferMode", ModeBinary);
			p.connection = number("connectionMode", ModePassive);
			p.portMin = number("dataPortMin", 10000);
			p.portMax = number("dataPortMax", 32000);
			p.listParams = text("listParams");
			p.initialDir = text("initialDir");
			p.keyFile = text("keyFile");
			p.passphrase = QString::fromUtf8(decrypt(key, text("passphrase").toLatin1()));
			p.askPassphrase = isTrue(a.value(QLatin1String("askPassphrase")));
			p.useAgent = isTrue(a.value(QLatin1String("useAgent")));
			p.methods = number("acceptedMethods", MethodPassword);
			p.clamp();
			profiles += current;
		}
		else if (name == QLatin1String("Location") && current)
			current->cache += PathMap { text("localpath"), text("externalpath").toUtf8() };
		else if (name == QLatin1String("FileTypes") && current)
		{
			current->asciiTypes = splitTypes(a.value(QLatin1String("asciiTypes")));
			current->binaryTypes = splitTypes(a.value(QLatin1String("binaryTypes")));
		}
	}
	sort();
}

bool Settings::save() const
{
	QDir().mkpath(dir);
	const auto write = [this](const char* fileName, const std::function<void(QXmlStreamWriter&)>& body) {
		QSaveFile file(dir + QLatin1Char('/') + QLatin1String(fileName));
		if (!file.open(QIODevice::WriteOnly))
			return false;
		file.setPermissions(QFile::ReadOwner | QFile::WriteOwner); // the passwords are only lightly hidden
		QXmlStreamWriter xml(&file);
		xml.setAutoFormatting(true);
		xml.writeStartDocument();
		xml.writeStartElement(QStringLiteral("NppFTP"));
		body(xml);
		xml.writeEndDocument();
		return file.commit();
	};
	const bool ok = write("NppFTP.xml", [this](QXmlStreamWriter& xml) {
		const auto attr = [&xml](const char* n, const QString& v) { xml.writeAttribute(QLatin1String(n), v); };
		const auto num = [&attr](const char* n, int v) { attr(n, QString::number(v)); };
		attr("defaultCache", globalCache);
		num("outputShown", outputShown);
		attr("windowRatio", QString::number(splitRatio));
		if (key != defaultKey())
			attr("MasterPass", QString::fromLatin1(encrypt(key, "NppFTP")));
		num("debugMode", debugMode);
		num("clearCache", clearCache);
		num("clearCachePermanent", clearCachePermanent);
		xml.writeStartElement(QStringLiteral("Profiles"));
		for (const ProfilePtr& ptr : profiles)
		{
			const Profile& p = *ptr;
			xml.writeStartElement(QStringLiteral("Profile"));
			attr("name", p.name);
			attr("parent", p.parent);
			attr("hostname", p.host);
			num("port", p.port);
			attr("username", p.user);
			attr("password", p.askPassword ? QString() : QString::fromLatin1(encrypt(key, p.password.toUtf8())));
			num("askPassword", p.askPassword);
			num("timeout", p.timeout);
			num("noop", p.noop);
			num("securityMode", p.security);
			num("transferMode", p.transfer);
			num("connectionMode", p.connection);
			num("dataPortMin", p.portMin);
			num("dataPortMax", p.portMax);
			attr("listParams", p.listParams);
			attr("initialDir", p.initialDir);
			attr("keyFile", p.keyFile);
			attr("passphrase", p.askPassphrase ? QString() : QString::fromLatin1(encrypt(key, p.passphrase.toUtf8())));
			num("askPassphrase", p.askPassphrase);
			num("useAgent", p.useAgent);
			num("acceptedMethods", p.methods);
			xml.writeStartElement(QStringLiteral("Cache"));
			for (const PathMap& map : p.cache)
			{
				xml.writeStartElement(QStringLiteral("Location"));
				attr("localpath", map.local);
				attr("externalpath", display(map.external));
				xml.writeEndElement();
			}
			xml.writeEndElement();
			xml.writeStartElement(QStringLiteral("FileTypes"));
			attr("asciiTypes", p.asciiTypes.join(QLatin1Char('|')));
			attr("binaryTypes", p.binaryTypes.join(QLatin1Char('|')));
			xml.writeEndElement();
			xml.writeEndElement();
		}
		xml.writeEndElement();
	});
	return write("Certificates.xml", [this](QXmlStreamWriter& xml) {
		xml.writeStartElement(QStringLiteral("Certificates"));
		for (const QSslCertificate& c : certificates)
		{
			xml.writeStartElement(QStringLiteral("Certificate"));
			xml.writeAttribute(QStringLiteral("DER"), QString::fromLatin1(c.toDer().toHex().toUpper()));
			xml.writeEndElement();
		}
		xml.writeEndElement();
	}) && ok;
}
}
