// CalcStudio's settings, see Config.h. GPL v3, see CalcStudioEPM.cpp.

#include "Config.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMutex>
#include <QPasswordDigestor>
#include <QUrl>

#include <algorithm>
#include <cstdlib>
#include <cstring>

#include <dlfcn.h>

#include "RuleTables.h"

namespace calc
{

// ---- folders

namespace paths
{

static const QString forbidden = QStringLiteral("/\\:*?\"<>|"); // what the original encodes: the files are the same on both systems

QString scriptsDirName(const QString& connectionName)
{
	if (blank(connectionName))
		return QStringLiteral("scripts");
	QString safe = connectionName;
	for (QChar& c : safe)
		if (forbidden.contains(c))
			c = QLatin1Char('_');
	safe = safe.trimmed();
	return (safe.isEmpty() ? QStringLiteral("scripts") : safe) + QStringLiteral(".Scripts");
}

QString scriptsRoot(const QString& localFolder, const QString& connectionName)
{
	return join(localFolder, calcManagerDir, scriptsDirName(connectionName));
}

QString resources(const QString& localFolder) { return join(join(localFolder, calcManagerDir, calcFolder), QStringLiteral("resource")); }

QString toFileName(const QString& artifact)
{
	if (trimEndOf(artifact, ".").isEmpty()) // "." and ".." are folders
		return QString(artifact).replace(QLatin1Char('.'), QLatin1String("%2E"));
	QString out;
	for (const QChar c : artifact)
	{
		if (forbidden.contains(c))
			out += QLatin1Char('%') + QString::number(c.unicode(), 16).toUpper();
		else
			out += c;
	}
	return out;
}

QString fromFileName(const QString& file)
{
	static const QRegularExpression coded(QStringLiteral("%(2F|5C|3A|2A|3F|22|3C|3E|7C)"), QRegularExpression::CaseInsensitiveOption);
	QString out;
	qsizetype at = 0;
	for (auto it = coded.globalMatch(file); it.hasNext();)
	{
		const QRegularExpressionMatch m = it.next();
		out += file.mid(at, m.capturedStart() - at) + QChar(m.captured(1).toInt(nullptr, 16));
		at = m.capturedEnd();
	}
	return out + file.mid(at);
}

bool isSafeRelative(const QString& root, const QString& relative)
{
	if (relative.isEmpty() || relative.startsWith(QLatin1Char('/')) || relative.contains(QLatin1Char(':')) || relative.contains(QLatin1Char('\\'))
		|| relative.contains(QChar(0)))
		return false;
	for (const QString& part : relative.split(QLatin1Char('/')))
		if (trimEndOf(part, ".").isEmpty())
			return false;
	return QDir::cleanPath(join(root, relative)).startsWith(QDir::cleanPath(root) + QLatin1Char('/'));
}

} // namespace paths

// ---- deploy methods

QString deployMethodLong(DeployMethod m)
{
	return m == DeployMethod::CmAndHp ? QStringLiteral("Try to Deploy also Planning Final Calculation (Limited for complex templates)")
									  : QStringLiteral("Deploy Calculation Manager Only");
}
QString deployMethodShort(DeployMethod m) { return m == DeployMethod::CmAndHp ? QStringLiteral("Deploy CM+HP") : QStringLiteral("Deploy CM"); }
QString deployMethodId(DeployMethod m) { return m == DeployMethod::CmAndHp ? QStringLiteral("CmAndHp") : QStringLiteral("CmOnly"); }
DeployMethod deployMethodFrom(const QJsonValue& v)
{
	return same(v.toString(), QStringLiteral("CmAndHp")) || v.toInt() == 1 ? DeployMethod::CmAndHp : DeployMethod::CmOnly;
}

// ---- the key of the saved passwords
//
// NPLX: the original uses Windows' DPAPI. Here the passwords are encrypted (AES-256, HMAC-SHA256) with a random key that
//       is kept in the Secret Service (GNOME Keyring, KWallet...) through libsecret, loaded at run time. Without it, or
//       with NPLX_CALCSTUDIO_NO_KEYRING=1, the key is in <settings>/secret.key, readable only by the user.

namespace
{

QString g_dir;

struct SchemaAttribute { const char* name; int type; };
struct Schema // the parts of libsecret's SecretSchema used here
{
	const char* name;
	int flags;
	SchemaAttribute attributes[32];
	int reserved;
	void* reserved1[7];
};
const Schema secretSchema = { "org.notepadlx.CalcStudio", 0, { { "key", 0 }, { nullptr, 0 } }, 0, {} };

struct Secret
{
	int (*store)(const Schema*, const char*, const char*, const char*, void*, void**, ...) = nullptr;
	char* (*lookup)(const Schema*, void*, void**, ...) = nullptr;
	void (*free)(char*) = nullptr;
	bool ok = false;
};

const Secret& secretService()
{
	static const Secret s = [] {
		Secret r;
		if (qEnvironmentVariableIntValue("NPLX_CALCSTUDIO_NO_KEYRING"))
			return r;
		void* lib = dlopen("libsecret-1.so.0", RTLD_NOW | RTLD_LOCAL);
		if (!lib)
			return r;
		r.store = reinterpret_cast<decltype(r.store)>(dlsym(lib, "secret_password_store_sync"));
		r.lookup = reinterpret_cast<decltype(r.lookup)>(dlsym(lib, "secret_password_lookup_sync"));
		r.free = reinterpret_cast<decltype(r.free)>(dlsym(lib, "secret_password_free"));
		r.ok = r.store && r.lookup && r.free;
		return r;
	}();
	return s;
}

QByteArray keyFromFile()
{
	QFile f(config::file("secret.key"));
	return f.open(QIODevice::ReadOnly) ? QByteArray::fromBase64(f.readAll().trimmed()) : QByteArray();
}

// the 64 bytes; empty when there are none yet and create is false
QByteArray passwordKey(bool create)
{
	static QMutex mutex;
	static QByteArray key;
	const QMutexLocker lock(&mutex);
	if (key.size() == 64)
		return key;
	key = keyFromFile();
	if (key.size() == 64)
		return key;
	const Secret& s = secretService();
	if (s.ok)
		if (char* found = s.lookup(&secretSchema, nullptr, nullptr, "key", "passwords", nullptr))
		{
			key = QByteArray::fromBase64(found);
			std::memset(found, 0, std::strlen(found));
			s.free(found);
			if (key.size() == 64)
				return key;
		}
	if (!create)
		return {};
	key = randomBytes(64);
	if (s.ok && s.store(&secretSchema, "default", "CalcStudio for Oracle EPM (NotePadLX)", key.toBase64().constData(), nullptr, nullptr, "key", "passwords", nullptr))
		return key;
	makeDir(config::dir());
	const QString path = config::file("secret.key");
	QFile f(path);
	if (!f.open(QIODevice::WriteOnly) || !f.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner) || f.write(key.toBase64()) <= 0)
	{
		key.clear();
		throw EpmException(QStringLiteral("Could not save the key of the passwords in '%1'.").arg(path));
	}
	return key;
}

QByteArray seal(const QByteArray& encKey, const QByteArray& macKey, const QByteArray& plain)
{
	const QByteArray iv = randomBytes(16), body = iv + aesCbc(encKey, iv, plain, true);
	return body + hmacSha256(macKey, body);
}

// null when the key is wrong or the data is damaged
QByteArray unseal(const QByteArray& encKey, const QByteArray& macKey, const QByteArray& sealed)
{
	if (sealed.size() < 64)
		return {};
	const QByteArray body = sealed.chopped(32);
	if (!fixedEquals(hmacSha256(macKey, body), sealed.right(32)))
		return {};
	return aesCbc(encKey, body.left(16), body.mid(16), false);
}

QJsonObject toJson(const Connection& c)
{
	return {
		{ QStringLiteral("Name"), c.name }, { QStringLiteral("ServiceBaseUrl"), c.serviceUrl }, { QStringLiteral("Application"), c.application },
		{ QStringLiteral("Username"), c.username }, { QStringLiteral("EncryptedPassword"), c.encryptedPassword },
		{ QStringLiteral("SavePassword"), c.savePassword }, { QStringLiteral("LocalFolderPath"), c.folder },
		{ QStringLiteral("DefaultDeployMethod"), deployMethodId(c.deployMethod) }, { QStringLiteral("PullDimensionMembers"), c.pullDimensions },
		{ QStringLiteral("ReadOnly"), c.readOnly }, { QStringLiteral("PullIpm"), c.pullIpm },
	};
}

Connection fromJson(const QJsonObject& o)
{
	Connection c;
	c.name = o.value(QLatin1String("Name")).toString();
	c.serviceUrl = o.value(QLatin1String("ServiceBaseUrl")).toString();
	c.application = o.value(QLatin1String("Application")).toString();
	c.username = o.value(QLatin1String("Username")).toString();
	c.encryptedPassword = o.value(QLatin1String("EncryptedPassword")).toString();
	c.savePassword = o.value(QLatin1String("SavePassword")).toBool(true);
	c.folder = o.value(QLatin1String("LocalFolderPath")).toString();
	c.deployMethod = deployMethodFrom(o.value(QLatin1String("DefaultDeployMethod")));
	c.pullDimensions = o.value(QLatin1String("PullDimensionMembers")).toBool();
	c.readOnly = o.value(QLatin1String("ReadOnly")).toBool();
	c.pullIpm = o.value(QLatin1String("PullIpm")).toBool();
	return c;
}

struct Store
{
	QString active;
	QList<Connection> connections;
};

Store loadStore()
{
	Store s;
	const QString path = config::file("connections.json");
	const QString text = readText(path);
	if (text.isNull())
		return s;
	QJsonParseError error;
	const QJsonDocument doc = QJsonDocument::fromJson(text.toUtf8(), &error);
	if (!doc.isObject())
	{
		// an unreadable file (a typo in an edit by hand) is kept, the next save would replace it with an empty list
		QFile::rename(path, path + QStringLiteral(".unreadable-") + QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-HHmmss")));
		return s;
	}
	s.active = doc.object().value(QLatin1String("ActiveFolderPath")).toString();
	for (const QJsonValue& v : doc.object().value(QLatin1String("Connections")).toArray())
		s.connections.append(fromJson(v.toObject()));
	return s;
}

void saveStore(const Store& s)
{
	QJsonArray list;
	for (const Connection& c : s.connections)
		list.append(toJson(c));
	const QJsonObject o { { QStringLiteral("ActiveFolderPath"), s.active }, { QStringLiteral("Connections"), list } };
	// beside the file, then put in its place
	const QString path = config::file("connections.json"), tmp = path + QStringLiteral(".tmp");
	writeJson(tmp, QJsonDocument(o));
	QFile::setPermissions(tmp, QFileDevice::ReadOwner | QFileDevice::WriteOwner);
	if (std::rename(QFile::encodeName(tmp).constData(), QFile::encodeName(path).constData()) != 0)
		throw EpmException(QStringLiteral("Could not write the file '%1'.").arg(path));
}

QString normalFolder(const QString& path)
{
	return path.trimmed().isEmpty() ? QString() : QDir::cleanPath(QFileInfo(path.trimmed()).absoluteFilePath());
}

} // namespace

namespace config
{

void setDir(const QString& dir) { g_dir = dir; }
QString dir() { return g_dir; }
QString file(const char* name) { return join(g_dir, QString::fromLatin1(name)); }

QList<Connection> all() { return loadStore().connections; }

std::optional<Connection> active()
{
	const Store s = loadStore();
	if (s.connections.isEmpty())
		return {};
	for (const Connection& c : s.connections)
		if (!s.active.isEmpty() && c.folder == s.active)
			return c;
	return s.connections.first();
}

void upsert(const Connection& c, const QString& replacingFolder)
{
	if (blank(c.folder))
		throw EpmException(QStringLiteral("LocalFolderPath must be set before saving."));
	Store s = loadStore();
	if (!blank(replacingFolder) && !sameFolder(replacingFolder, c.folder))
		s.connections.removeIf([&](const Connection& o) { return sameFolder(o.folder, replacingFolder); });
	bool found = false;
	for (Connection& o : s.connections)
		if (sameFolder(o.folder, c.folder))
		{
			o = c;
			found = true;
			break;
		}
	if (!found)
		s.connections.append(c);
	s.active = c.folder;
	saveStore(s);
}

void remove(const QString& folder)
{
	if (blank(folder))
		return;
	Store s = loadStore();
	s.connections.removeIf([&](const Connection& o) { return o.folder == folder; });
	if (s.active == folder)
		s.active = s.connections.isEmpty() ? QString() : s.connections.first().folder;
	saveStore(s);
}

void setActive(const QString& folder)
{
	Store s = loadStore();
	s.active = folder;
	saveStore(s);
}

bool sameFolder(const QString& a, const QString& b) { return !blank(a) && !blank(b) && normalFolder(a) == normalFolder(b); }

QString folderConflict(const QString& folder, const QString& ignore, const QList<Connection>* connections)
{
	if (blank(folder))
		return {};
	const QString f = normalFolder(folder);
	for (const Connection& c : connections ? *connections : all())
	{
		if (blank(c.folder) || (!ignore.isNull() && sameFolder(c.folder, ignore)))
			continue;
		const QString o = normalFolder(c.folder), name = blank(c.name) ? c.folder : QStringLiteral("'%1'").arg(c.name);
		if (f == o)
			return QStringLiteral("The folder is already used by the connection %1.").arg(name);
		if (f.startsWith(o + QLatin1Char('/')))
			return QStringLiteral("The folder is inside the folder of the connection %1 (%2). Connection folders can't be nested.").arg(name, c.folder);
		if (o.startsWith(f + QLatin1Char('/')))
			return QStringLiteral("The folder contains the folder of the connection %1 (%2). Connection folders can't be nested.").arg(name, c.folder);
	}
	return {};
}

QString encrypt(const QString& password)
{
	if (password.isEmpty())
		return QStringLiteral("");
	const QByteArray key = passwordKey(true);
	return QStringLiteral("nplx1:") + QString::fromLatin1(seal(key.left(32), key.right(32), password.toUtf8()).toBase64());
}

QString decrypt(const QString& stored)
{
	if (stored.isEmpty())
		return QStringLiteral("");
	const QByteArray key = passwordKey(false);
	QByteArray plain;
	if (stored.startsWith(QLatin1String("nplx1:")) && key.size() == 64)
		plain = unseal(key.left(32), key.right(32), QByteArray::fromBase64(stored.mid(6).toLatin1()));
	if (plain.isNull())
		throw EpmException(QStringLiteral("Failed to decrypt password: it was saved by another user or on another computer."));
	return QString::fromUtf8(plain);
}

} // namespace config

// ---- passwords of this session

namespace credentials
{

namespace
{
QMutex g_mutex;
struct Sealed { QByteArray data; };
QHash<QString, QByteArray> g_session, g_action;
// in memory only as ciphertext, so a core file or a swapped page doesn't have it in clear
const QByteArray& memoryKey()
{
	static const QByteArray k = randomBytes(64);
	return k;
}
QString key(const Connection& c) { return QStringLiteral("%1|%2|%3").arg(c.folder, c.serviceUrl, c.username).toLower(); }
QByteArray hide(const QString& p) { return seal(memoryKey().left(32), memoryKey().right(32), p.toUtf8()); }
QString show(const QByteArray& b) { return QString::fromUtf8(unseal(memoryKey().left(32), memoryKey().right(32), b)); }
} // namespace

bool isSaved(const Connection& c) { return c.savePassword && !c.encryptedPassword.isEmpty(); }

QString password(const Connection& c)
{
	if (isSaved(c))
	{
		try { return config::decrypt(c.encryptedPassword); }
		catch (const EpmException&) {} // of another user or computer: it is asked for
	}
	const QMutexLocker lock(&g_mutex);
	if (const auto it = g_session.constFind(key(c)); it != g_session.cend())
		return show(*it);
	if (const auto it = g_action.constFind(key(c)); it != g_action.cend())
		return show(*it);
	return {};
}

void useForThisAction(const Connection& c, const QString& password)
{
	if (password.isEmpty())
		return;
	const QMutexLocker lock(&g_mutex);
	g_action.insert(key(c), hide(password));
}

void endAction()
{
	const QMutexLocker lock(&g_mutex);
	g_action.clear();
}

void rememberForSession(const Connection& c, const QString& password)
{
	if (password.isEmpty())
		return;
	const QMutexLocker lock(&g_mutex);
	g_session.insert(key(c), hide(password));
}

void forget(const Connection& c)
{
	const QMutexLocker lock(&g_mutex);
	g_session.remove(key(c));
	g_action.remove(key(c));
}

} // namespace credentials

// ---- connections in a file

namespace transfer
{

namespace
{

constexpr int iterations = 200'000;
const QByteArray keyCheckLabel("CalcStudio key check");

QByteArray derived(const QString& key, const QByteArray& salt, int rounds)
{
	static QHash<QString, QByteArray> cache; // GUI thread only
	const QString id = QString::fromLatin1(salt.toBase64()) + QChar(1) + QString::number(rounds) + QChar(1) + key;
	QByteArray& k = cache[id];
	if (k.isEmpty())
		k = QPasswordDigestor::deriveKeyPbkdf2(QCryptographicHash::Sha256, key.toUtf8(), salt, rounds, 64);
	return k;
}

} // namespace

bool File::hasPasswords() const
{
	return isProtected && std::any_of(connections.cbegin(), connections.cend(), [](const Exported& e) { return !e.password.isEmpty(); });
}

int write(const QString& path, const QList<Connection>& connections, const QString& key)
{
	const QByteArray salt = randomBytes(16), keys = key.isEmpty() ? QByteArray() : derived(key, salt, iterations);
	QJsonArray list;
	int passwords = 0;
	for (const Connection& c : connections)
	{
		QJsonObject o = toJson(c);
		o.remove(QStringLiteral("EncryptedPassword"));
		if (!keys.isEmpty() && credentials::isSaved(c))
		{
			try
			{
				o.insert(QStringLiteral("Password"), QString::fromLatin1(seal(keys.left(32), keys.right(32), config::decrypt(c.encryptedPassword).toUtf8()).toBase64()));
				++passwords;
			}
			catch (const EpmException&) {} // of another user: exported without it
		}
		list.append(o);
	}
	QJsonObject root { { QStringLiteral("format"), QStringLiteral("CalcStudio.Connections") }, { QStringLiteral("version"), 1 },
		{ QStringLiteral("exportedAt"), QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs) }, { QStringLiteral("connections"), list } };
	if (passwords)
		root.insert(QStringLiteral("passwordProtection"), QJsonObject {
			{ QStringLiteral("kdf"), QStringLiteral("PBKDF2-SHA256") }, { QStringLiteral("iterations"), iterations },
			{ QStringLiteral("salt"), QString::fromLatin1(salt.toBase64()) }, { QStringLiteral("cipher"), QStringLiteral("AES-256-CBC+HMAC-SHA256") },
			{ QStringLiteral("keyCheck"), QString::fromLatin1(hmacSha256(keys.right(32), keyCheckLabel).toBase64()) } });
	writeBytes(path, QJsonDocument(root).toJson());
	return passwords;
}

File read(const QString& path)
{
	QJsonParseError error;
	const QJsonObject root = QJsonDocument::fromJson(readTextOrThrow(path).toUtf8(), &error).object();
	if (error.error != QJsonParseError::NoError)
		throw EpmException(QStringLiteral("The file is not a CalcStudio connections export: ") + error.errorString());
	if (root.value(QLatin1String("format")).toString() != QLatin1String("CalcStudio.Connections") || !root.value(QLatin1String("connections")).isArray())
		throw EpmException(QStringLiteral("The file is not a CalcStudio connections export."));
	const int version = root.value(QLatin1String("version")).toInt();
	if (version > 1)
		throw EpmException(QStringLiteral("The file was exported by a newer CalcStudio (format %1). Update the plugin to import it.").arg(version));
	File f;
	f.exportedAt = root.value(QLatin1String("exportedAt")).toString();
	for (const QJsonValue& v : root.value(QLatin1String("connections")).toArray())
	{
		Exported e;
		e.connection = fromJson(v.toObject());
		e.password = v.toObject().value(QLatin1String("Password")).toString();
		// the password goes to the service URL: a file can't bring in a plain http one
		const QUrl url(e.connection.serviceUrl.trimmed(), QUrl::StrictMode);
		if (!url.isValid() || url.scheme() != QLatin1String("https") || url.host().isEmpty())
			throw EpmException(QStringLiteral("The connection '%1' in the file has no https:// service URL ('%2'), so it can't be imported.")
				.arg(e.connection.name, e.connection.serviceUrl));
		f.connections.append(e);
	}
	const QJsonObject p = root.value(QLatin1String("passwordProtection")).toObject();
	if (!p.isEmpty())
	{
		f.isProtected = true;
		f.iterations = p.value(QLatin1String("iterations")).toInt();
		f.salt = p.value(QLatin1String("salt")).toString();
		f.keyCheck = p.value(QLatin1String("keyCheck")).toString();
		if (f.iterations < 10'000 || f.iterations > 5'000'000) // a huge count would hang NotePadLX
			throw EpmException(QStringLiteral("The file's password protection settings are not valid."));
	}
	return f;
}

bool isKeyCorrect(const File& f, const QString& key)
{
	return f.isProtected && !key.isEmpty()
		&& fixedEquals(hmacSha256(derived(key, QByteArray::fromBase64(f.salt.toLatin1()), f.iterations).right(32), keyCheckLabel), QByteArray::fromBase64(f.keyCheck.toLatin1()));
}

Connection toConnection(const File& f, const Exported& e, const QString& key)
{
	Connection c = e.connection;
	c.savePassword = false;
	c.encryptedPassword.clear();
	if (!e.password.isEmpty() && !key.isEmpty() && f.isProtected)
	{
		const QByteArray k = derived(key, QByteArray::fromBase64(f.salt.toLatin1()), f.iterations);
		const QByteArray plain = unseal(k.left(32), k.right(32), QByteArray::fromBase64(e.password.toLatin1()));
		if (plain.isNull())
			throw EpmException(QStringLiteral("Wrong encryption key, or the exported password is damaged."));
		c.savePassword = true;
		c.encryptedPassword = config::encrypt(QString::fromUtf8(plain));
	}
	return c;
}

} // namespace transfer

// ---- small settings files

PluginSettings PluginSettings::load()
{
	const QJsonObject o = readJson(config::file("settings.json")).object();
	PluginSettings s;
	s.installCalcScriptLanguage = o.value(QLatin1String("InstallCalcScriptLanguage")).toBool(s.installCalcScriptLanguage);
	s.handleCalcScriptComments = o.value(QLatin1String("HandleCalcScriptComments")).toBool(s.handleCalcScriptComments);
	s.autoCompleteCalcScript = o.value(QLatin1String("AutoCompleteCalcScript")).toBool(s.autoCompleteCalcScript);
	s.autoCompleteGroovy = o.value(QLatin1String("AutoCompleteGroovy")).toBool(s.autoCompleteGroovy);
	s.checkForUpdates = o.value(QLatin1String("CheckForUpdates")).toBool(s.checkForUpdates);
	return s;
}

PluginSettings& PluginSettings::current()
{
	static PluginSettings s = load();
	return s;
}

void PluginSettings::save() const
{
	writeJson(config::file("settings.json"), QJsonDocument(QJsonObject {
		{ QStringLiteral("InstallCalcScriptLanguage"), installCalcScriptLanguage }, { QStringLiteral("HandleCalcScriptComments"), handleCalcScriptComments },
		{ QStringLiteral("AutoCompleteCalcScript"), autoCompleteCalcScript }, { QStringLiteral("AutoCompleteGroovy"), autoCompleteGroovy },
		{ QStringLiteral("CheckForUpdates"), checkForUpdates } }));
	current() = *this;
}

UiState UiState::load()
{
	const QJsonObject o = readJson(config::file("ui_state.json")).object();
	UiState s;
	s.noticeCount = o.value(QLatin1String("LocalValidationNoticeCount")).toInt();
	s.noticeDismissed = o.value(QLatin1String("LocalValidationNoticeDismissed")).toBool();
	const QJsonObject files = o.value(QLatin1String("LanguageFiles")).toObject();
	for (auto it = files.begin(); it != files.end(); ++it)
		s.languageFiles.insert(it.key(), { it->toObject().value(QLatin1String("Hash")).toString(), it->toObject().value(QLatin1String("Version")).toInt() });
	const QJsonObject sizes = o.value(QLatin1String("WindowSizes")).toObject();
	for (auto it = sizes.begin(); it != sizes.end(); ++it)
	{
		QList<int> v;
		for (const QJsonValue& n : it->toArray())
			v.append(n.toInt());
		s.windowSizes.insert(it.key(), v);
	}
	const QJsonObject keep = o.value(QLatin1String("PasswordKeep")).toObject();
	for (auto it = keep.begin(); it != keep.end(); ++it)
		s.passwordKeep.insert(it.key(), it->toString());
	s.lastUpdateCheck = QDateTime::fromString(o.value(QLatin1String("LastUpdateCheckUtc")).toString(), Qt::ISODate);
	s.updateNotifiedVersion = o.value(QLatin1String("UpdateNotifiedVersion")).toString();
	return s;
}

void UiState::save() const
{
	QJsonObject files, sizes, keep;
	for (auto it = languageFiles.begin(); it != languageFiles.end(); ++it)
		files.insert(it.key(), QJsonObject { { QStringLiteral("Hash"), it->hash }, { QStringLiteral("Version"), it->version } });
	for (auto it = windowSizes.begin(); it != windowSizes.end(); ++it)
	{
		QJsonArray a;
		for (const int n : *it)
			a.append(n);
		sizes.insert(it.key(), a);
	}
	for (auto it = passwordKeep.begin(); it != passwordKeep.end(); ++it)
		keep.insert(it.key(), *it);
	try
	{
		writeJson(config::file("ui_state.json"), QJsonDocument(QJsonObject {
			{ QStringLiteral("LocalValidationNoticeCount"), noticeCount }, { QStringLiteral("LocalValidationNoticeDismissed"), noticeDismissed },
			{ QStringLiteral("LanguageFiles"), files }, { QStringLiteral("WindowSizes"), sizes }, { QStringLiteral("PasswordKeep"), keep },
			{ QStringLiteral("LastUpdateCheckUtc"), lastUpdateCheck.toUTC().toString(Qt::ISODate) }, { QStringLiteral("UpdateNotifiedVersion"), updateNotifiedVersion } }));
	}
	catch (const EpmException&) {} // only preferences
}

namespace planningPending
{
namespace
{
QString key(const QString& planType, const QString& cube, const QString& rule) { return QStringLiteral("%1/%2/%3").arg(planType, cube, rule); }
CiMap<CiSet> loadAll()
{
	CiMap<CiSet> out;
	const QJsonObject o = readJson(config::file("planning_pending.json")).object();
	for (auto it = o.begin(); it != o.end(); ++it)
		for (const QJsonValue& v : it->toArray())
			out[it.key()].add(v.toString());
	return out;
}
} // namespace

bool isPending(const QString& connection, const QString& planType, const QString& cube, const QString& rule)
{
	const CiMap<CiSet> all = loadAll();
	const CiSet* rules = all.find(connection);
	return rules && rules->contains(key(planType, cube, rule));
}

void set(const QString& connection, const QString& planType, const QString& cube, const QString& rule, bool pending)
{
	if (connection.isNull())
		return;
	try
	{
		CiMap<CiSet> all = loadAll();
		CiSet& rules = all[connection];
		if (pending ? !rules.add(key(planType, cube, rule)) : !rules.remove(key(planType, cube, rule)))
			return;
		QJsonObject o;
		for (const auto& [c, set] : all)
			if (!set.isEmpty())
				o.insert(c, QJsonArray::fromStringList(set.items()));
		writeJson(config::file("planning_pending.json"), QJsonDocument(o));
	}
	catch (const EpmException&) {} // only a reminder
}

int count()
{
	qsizetype n = 0;
	for (const auto& [c, set] : loadAll())
		n += set.size();
	return int(n);
}
void clear() { QFile::remove(config::file("planning_pending.json")); }
} // namespace planningPending

namespace promptValues
{
static CiMap<CiMap<QString>> loadAll()
{
	CiMap<CiMap<QString>> out;
	const QJsonObject o = readJson(config::file("prompt_values.json")).object();
	for (auto it = o.begin(); it != o.end(); ++it)
	{
		const QJsonObject values = it->toObject();
		for (auto v = values.begin(); v != values.end(); ++v)
			out[it.key()][v.key()] = v->toString();
	}
	return out;
}

CiMap<QString> load(const QString& key) { return loadAll().value(key); }

void save(const QString& key, const CiMap<QString>& values)
{
	if (key.isNull() || values.isEmpty())
		return;
	try
	{
		CiMap<CiMap<QString>> all = loadAll();
		for (const auto& [n, v] : values)
			all[key][n] = v;
		QJsonObject o;
		for (const auto& [c, stored] : all)
		{
			QJsonObject one;
			for (const auto& [n, v] : stored)
				one.insert(n, v);
			o.insert(c, one);
		}
		writeJson(config::file("prompt_values.json"), QJsonDocument(o));
	}
	catch (const EpmException&) {} // convenience only
}

int count()
{
	qsizetype n = 0;
	for (const auto& [c, values] : loadAll())
		n += values.size();
	return int(n);
}
void clear() { QFile::remove(config::file("prompt_values.json")); }
} // namespace promptValues

namespace variablesView
{
QList<SortKey> defaultSort() { return { { QStringLiteral("Type"), true }, { QStringLiteral("UsedBy"), false } }; }

QList<SortKey> loadSort(const QString& key)
{
	QList<SortKey> out;
	for (const QJsonValue& v : readJson(config::file("variables_view.json")).object().value(key).toArray())
		out.append({ v.toObject().value(QLatin1String("Column")).toString(), v.toObject().value(QLatin1String("Ascending")).toBool() });
	return out.isEmpty() ? defaultSort() : out;
}

void saveSort(const QString& key, const QList<SortKey>& sort)
{
	try
	{
		QJsonObject o = readJson(config::file("variables_view.json")).object();
		QJsonArray a;
		for (const SortKey& k : sort)
			a.append(QJsonObject { { QStringLiteral("Column"), k.column }, { QStringLiteral("Ascending"), k.ascending } });
		o.insert(key, a);
		writeJson(config::file("variables_view.json"), QJsonDocument(o));
	}
	catch (const EpmException&) {}
}

int count() { return int(readJson(config::file("variables_view.json")).object().size()); }
void clear() { QFile::remove(config::file("variables_view.json")); }
} // namespace variablesView

QStringList SyntaxHelper::knownTypes()
{
	return { QStringLiteral("member"), QStringLiteral("members"), QStringLiteral("str"), QStringLiteral("str_as_num"), QStringLiteral("integer"),
		QStringLiteral("percent"), QStringLiteral("date_as_num") };
}

QString SyntaxHelper::templateFor(const QString& type) const
{
	const QString* t = typeTemplates.find(type);
	return t && !blank(*t) ? *t : text;
}

QList<SyntaxHelper> SyntaxHelper::defaults()
{
	SyntaxHelper standard, toString;
	standard.name = QStringLiteral("Standard");
	standard.text = QStringLiteral("rtps.{name}");
	toString.name = QStringLiteral("To String");
	toString.text = QStringLiteral("rtps.{name}.toString()");
	toString.typeTemplates[QStringLiteral("member")] = QStringLiteral("rtps.{name}.member.toString()");
	return { standard, toString };
}

QList<SyntaxHelper> SyntaxHelper::load()
{
	QList<SyntaxHelper> out;
	for (const QJsonValue& v : readJson(config::file("syntax_helpers.json")).array())
	{
		const QJsonObject o = v.toObject();
		SyntaxHelper h;
		h.name = o.value(QLatin1String("Name")).toString();
		h.text = o.value(QLatin1String("Template")).toString();
		const QJsonObject types = o.value(QLatin1String("TypeTemplates")).toObject();
		for (auto it = types.begin(); it != types.end(); ++it)
			h.typeTemplates[it.key()] = it->toString();
		// the only one of the first versions
		const QString member = o.value(QLatin1String("MemberTemplate")).toString();
		if (!blank(member) && !h.typeTemplates.contains(QStringLiteral("member")))
			h.typeTemplates[QStringLiteral("member")] = member;
		out.append(h);
	}
	return out.isEmpty() ? defaults() : out;
}

void SyntaxHelper::save(const QList<SyntaxHelper>& helpers)
{
	QJsonArray a;
	for (const SyntaxHelper& h : helpers)
	{
		QJsonObject types;
		for (const auto& [n, t] : h.typeTemplates)
			types.insert(n, t);
		a.append(QJsonObject { { QStringLiteral("Name"), h.name }, { QStringLiteral("Template"), h.text }, { QStringLiteral("TypeTemplates"), types } });
	}
	writeJson(config::file("syntax_helpers.json"), QJsonDocument(a));
}

// ---- the rules of the validation

namespace
{

template <size_t N> Kvs pairs(const char* const (&table)[N][2])
{
	Kvs out;
	for (const auto& row : table)
		out.append({ qs(row[0]), qs(row[1]) });
	return out;
}

template <size_t N> CiMap<QString> map(const char* const (&table)[N][2])
{
	CiMap<QString> out;
	for (const auto& row : table)
		out[qs(row[0])] = qs(row[1]);
	return out;
}

QStringList strings(const QJsonValue& v)
{
	QStringList out;
	for (const QJsonValue& s : v.toArray())
		out.append(s.toString());
	return out;
}

QString severity(const CiMap<QString>& rules, const QString& rule)
{
	const QString* s = rules.find(rule);
	return !s ? QStringLiteral("warning") : s->isEmpty() ? QStringLiteral("off") : s->trimmed().toLower();
}

CiMap<QString> readRules(const QJsonObject& o, const CiMap<QString>& defaults)
{
	CiMap<QString> out;
	for (auto it = o.begin(); it != o.end(); ++it)
		out[it.key()] = it->toString();
	for (const auto& [k, v] : defaults) // rules that came with a later version
		if (!out.contains(k))
			out[k] = v;
	return out;
}

QJsonObject rulesJson(const CiMap<QString>& rules)
{
	QJsonObject o;
	for (const auto& [k, v] : rules)
		o.insert(k, v);
	return o;
}

} // namespace

QString CalcCatalog::severityOf(const QString& rule) const { return severity(rules, rule); }
const Kvs& CalcCatalog::ruleDescriptions()
{
	static const Kvs k = pairs(calcRuleTexts);
	return k;
}
QString CalcCatalog::path() { return config::file("calcscript_catalog.json"); }

CalcCatalog CalcCatalog::defaults()
{
	CalcCatalog c;
	c.rules = map(calcRuleDefaults);
	c.functions = builtinCalcFunctions();
	c.constants = { QStringLiteral("@_TRUE"), QStringLiteral("@_FALSE") };
	c.blocks = {
		{ QStringLiteral("FIX"), QStringLiteral("ENDFIX"), {}, false }, { QStringLiteral("FIXPARALLEL"), QStringLiteral("ENDFIXPARALLEL"), {}, false },
		{ QStringLiteral("EXCLUDE"), QStringLiteral("ENDEXCLUDE"), {}, false }, { QStringLiteral("LOOP"), QStringLiteral("ENDLOOP"), {}, false },
		{ QStringLiteral("IF"), QStringLiteral("ENDIF"), { QStringLiteral("ELSEIF"), QStringLiteral("ELSE") }, true },
	};
	c.commands = QStringLiteral("AGG,ARRAY,CALC ALL,CALC AVERAGE,CALC DIM,CALC FIRST,CALC LAST,CALC TWOPASS,CCONV,CLEARBLOCK,CLEARCCTRACK,CLEARDATA,DATACOPY,"
		"DATAEXPORT,DATAEXPORTCOND,DATAIMPORTBIN,DATAMERGE,POSTFIXPARALLEL,THREADVAR,USE_MDX_INSERT,VAR").split(QLatin1Char(','));
	c.setOptions = QStringLiteral("AGGMISSG,CACHE,CALCDIAGNOSTICS,CALCPARALLEL,CALCTASKDIMS,CCTRACKCALC,CLEARUPDATESTATUS,COPYMISSINGBLOCK,CREATEBLOCKONEQ,"
		"CREATENONMISSINGBLK,DATAEXPORTOPTIONS,DATAIMPORTIGNORETIMESTAMP,EMPTYMEMBERSETS,FRMLBOTTOMUP,FRMLRTDYNAMIC,HYBRIDBSOINCALCSCRIPT,MSG,NOTICE,REMOTECALC,"
		"RUNTIMESUBVARS,SCAPERSPECTIVE,TRACE,TRACEID,UPDATECALC,UPTOLOCAL,LOCKBLOCK,CALCHASHTBL").split(QLatin1Char(','));
	return c;
}

CalcCatalog CalcCatalog::load()
{
	const CalcCatalog def = defaults();
	if (!isFile(path()))
	{
		try { def.save(); } catch (const EpmException&) {}
		return def;
	}
	const QJsonObject o = readJson(path()).object();
	if (o.isEmpty())
		return def;
	CalcCatalog c; // the user's entries win, new ones of the defaults are added
	c.rules = readRules(o.value(QLatin1String("Rules")).toObject(), def.rules);
	CiSet known;
	for (const QJsonValue& v : o.value(QLatin1String("Functions")).toArray())
	{
		const QJsonObject f = v.toObject();
		c.functions.append({ f.value(QLatin1String("Name")).toString(), f.value(QLatin1String("MinArgs")).toInt(), f.value(QLatin1String("MaxArgs")).toInt(),
			f.value(QLatin1String("Syntax")).toString(), f.value(QLatin1String("Source")).toString() });
		known.add(c.functions.last().name);
	}
	for (const CalcFunction& f : def.functions)
		if (!known.contains(f.name))
			c.functions.append(f);
	CiSet opens;
	for (const QJsonValue& v : o.value(QLatin1String("Blocks")).toArray())
	{
		const QJsonObject b = v.toObject();
		c.blocks.append({ b.value(QLatin1String("Open")).toString(), b.value(QLatin1String("Close")).toString(), strings(b.value(QLatin1String("Middle"))),
			b.value(QLatin1String("RequiresMemberBlock")).toBool() });
		opens.add(c.blocks.last().open);
	}
	for (const CalcBlock& b : def.blocks)
		if (!opens.contains(b.open))
			c.blocks.append(b);
	c.commands = distinctCi(strings(o.value(QLatin1String("Commands"))) + def.commands);
	c.setOptions = distinctCi(strings(o.value(QLatin1String("SetOptions"))) + def.setOptions);
	c.constants = distinctCi(strings(o.value(QLatin1String("Constants"))) + def.constants);
	return c;
}

void CalcCatalog::save() const
{
	QJsonArray f, b;
	for (const CalcFunction& x : functions)
		f.append(QJsonObject { { QStringLiteral("Name"), x.name }, { QStringLiteral("MinArgs"), x.minArgs }, { QStringLiteral("MaxArgs"), x.maxArgs },
			{ QStringLiteral("Syntax"), x.syntax }, { QStringLiteral("Source"), x.source } });
	for (const CalcBlock& x : blocks)
		b.append(QJsonObject { { QStringLiteral("Open"), x.open }, { QStringLiteral("Close"), x.close }, { QStringLiteral("Middle"), QJsonArray::fromStringList(x.middle) },
			{ QStringLiteral("RequiresMemberBlock"), x.requiresMemberBlock } });
	writeJson(path(), QJsonDocument(QJsonObject { { QStringLiteral("Rules"), rulesJson(rules) }, { QStringLiteral("Functions"), f },
		{ QStringLiteral("Constants"), QJsonArray::fromStringList(constants) }, { QStringLiteral("Blocks"), b },
		{ QStringLiteral("Commands"), QJsonArray::fromStringList(commands) }, { QStringLiteral("SetOptions"), QJsonArray::fromStringList(setOptions) } }));
}

QString GroovyRules::severityOf(const QString& rule) const { return severity(rules, rule); }
const Kvs& GroovyRules::ruleDescriptions()
{
	static const Kvs k = pairs(groovyRuleTexts);
	return k;
}
QString GroovyRules::path() { return config::file("groovy_validation.json"); }

static constexpr int restrictedVersion = 2;

GroovyRules GroovyRules::defaults()
{
	GroovyRules g;
	g.rules = map(groovyRuleDefaults);
	g.knownApiMembers = { QStringLiteral("DataGridDefinitionBuilder.addPov") }; // used by working rules, missing from the reference
	g.restrictedDefaultsVersion = restrictedVersion;
	g.knownGlobals = QStringLiteral("operation,rtps,rule,it,this,super,binding,args,out,owner,delegate,metaClass,java,javax,groovy,oracle").split(QLatin1Char(','));
	g.knownFunctions = QStringLiteral("println,print,printf,sprintf,sleep,evaluate,throwVetoException,messageBundle,messageBundleLoader,cscParams,executeJob,"
		"currentTimeMillis,csvWriter,csvIterator,json,getEpmAutomate").split(QLatin1Char(','));
	for (const auto& [pattern, message] : pairs(groovyRestricted))
		g.restricted.append({ pattern, message, QStringLiteral("warning") });
	return g;
}

GroovyRules GroovyRules::load()
{
	const GroovyRules def = defaults();
	if (!isFile(path()))
	{
		try { def.save(); } catch (const EpmException&) {}
		return def;
	}
	const QJsonObject o = readJson(path()).object();
	if (o.isEmpty())
		return def;
	GroovyRules g;
	g.rules = readRules(o.value(QLatin1String("Rules")).toObject(), def.rules);
	const auto list = [&](const char* name, const QStringList& d) {
		const QJsonValue v = o.value(QLatin1String(name));
		return v.isArray() ? strings(v) : d;
	};
	g.knownGlobals = list("KnownGlobals", def.knownGlobals);
	g.knownFunctions = list("KnownFunctions", def.knownFunctions);
	g.knownApiMembers = list("KnownApiMembers", def.knownApiMembers);
	if (o.value(QLatin1String("Restricted")).isArray())
		for (const QJsonValue& v : o.value(QLatin1String("Restricted")).toArray())
			g.restricted.append({ v.toObject().value(QLatin1String("Pattern")).toString(), v.toObject().value(QLatin1String("Message")).toString(),
				v.toObject().value(QLatin1String("Severity")).toString(QStringLiteral("warning")) });
	else
		g.restricted = def.restricted;
	g.restrictedDefaultsVersion = o.value(QLatin1String("RestrictedDefaultsVersion")).toInt();
	if (g.restrictedDefaultsVersion < restrictedVersion)
	{
		// patterns added since the file was written; ones removed on purpose later stay removed
		const qsizetype from = 8; // the first 8 are of version 1
		for (const RestrictedPattern& r : def.restricted.mid(from))
			if (std::none_of(g.restricted.cbegin(), g.restricted.cend(), [&](const RestrictedPattern& h) { return h.pattern == r.pattern; }))
				g.restricted.append(r);
		g.restrictedDefaultsVersion = restrictedVersion;
		try { g.save(); } catch (const EpmException&) {}
	}
	return g;
}

void GroovyRules::save() const
{
	QJsonArray r;
	for (const RestrictedPattern& p : restricted)
		r.append(QJsonObject { { QStringLiteral("Pattern"), p.pattern }, { QStringLiteral("Message"), p.message }, { QStringLiteral("Severity"), p.severity } });
	writeJson(path(), QJsonDocument(QJsonObject { { QStringLiteral("Rules"), rulesJson(rules) }, { QStringLiteral("KnownGlobals"), QJsonArray::fromStringList(knownGlobals) },
		{ QStringLiteral("KnownFunctions"), QJsonArray::fromStringList(knownFunctions) }, { QStringLiteral("Restricted"), r },
		{ QStringLiteral("KnownApiMembers"), QJsonArray::fromStringList(knownApiMembers) }, { QStringLiteral("RestrictedDefaultsVersion"), restrictedDefaultsVersion } }));
}

// ---- the user defined language

namespace calcLanguage
{

namespace
{

constexpr int styleVersion = 2;

QString hashOf(const QString& content)
{
	return QString::fromLatin1(QCryptographicHash::hash(QString(content).replace(QLatin1String("\r\n"), QLatin1String("\n")).toUtf8(), QCryptographicHash::Sha256).toBase64());
}

bool oursAndOutdated(const QString& path, const UiState& ui)
{
	const QString content = readText(path);
	const auto it = ui.languageFiles.constFind(path);
	if (it != ui.languageFiles.cend())
		return it->version < styleVersion && it->hash == hashOf(content);
	return content.contains(QLatin1String("generated by NppEPMPlugin")) || content.contains(QLatin1String("generated by CalcStudio"));
}

void writeOurs(const QString& path, const QString& content, UiState& ui)
{
	writeText(path, content);
	ui.languageFiles.insert(path, { hashOf(content), styleVersion });
}

struct Palette
{
	const char *comment, *number, *function, *setOption, *command, *logical, *argument, *op, *block, *member, *constant, *subVar, *tmpl, *prompt;
};
constexpr Palette lightPalette { "3A8A3A", "6B3A94", "C9802E", "C0403F", "3550C0", "3268C2", "B04AA6", "B04AA6", "3550C0", "5E4F96", "84365F", "9C7A2E", "92573B", "2A6E6E" };
constexpr Palette darkPalette { "7D9C6C", "B9A8DC", "E0B076", "E08A86", "7AA2CC", "78B8DA", "D691BF", "D691BF", "86B2DE", "E2DCF0", "C48EAB", "D6BD8E", "CBB892", "7FC2C2" };

} // namespace

Files files(const QString& settingsDir)
{
	const QString d = join(settingsDir, QStringLiteral("userDefineLangs"));
	Files f { join(d, QStringLiteral("Calc Script - Essbase.udl.xml")), join(d, QStringLiteral("Calc Script - Essbase_DM.udl.xml")), false, false };
	f.lightExists = isFile(f.light);
	f.darkExists = isFile(f.dark);
	return f;
}

Installed ensureInstalled(const QString& settingsDir, const Log& log)
{
	Installed result;
	if (blank(settingsDir))
		return result;
	const Files f = files(settingsDir);
	UiState ui = UiState::load();
	const bool lightOld = f.lightExists && oursAndOutdated(f.light, ui), darkOld = f.darkExists && oursAndOutdated(f.dark, ui);
	if (f.lightExists && f.darkExists && !lightOld && !darkOld)
		return result;
	const CalcCatalog catalog = CalcCatalog::load();
	makeDir(dirOf(f.light));
	const auto one = [&](const QString& path, bool exists, bool dark, bool outdated) {
		if (exists && !outdated)
			return;
		writeOurs(path, build(catalog, dark), ui);
		say(log, QStringLiteral("%1 user language '%2': %3").arg(outdated ? QStringLiteral("Updated") : QStringLiteral("Installed"), dark ? darkName : name, path));
		(outdated ? result.updated : result.installed) = true;
	};
	one(f.light, f.lightExists, false, lightOld);
	one(f.dark, f.darkExists, true, darkOld);
	ui.save();
	if (result.installed)
		result.othersForCsc = othersForCsc(settingsDir);
	return result;
}

void reinstall(const QString& settingsDir, const Log& log)
{
	const Files f = files(settingsDir);
	const CalcCatalog catalog = CalcCatalog::load();
	makeDir(dirOf(f.light));
	UiState ui = UiState::load();
	writeOurs(f.light, build(catalog, false), ui);
	writeOurs(f.dark, build(catalog, true), ui);
	ui.save();
	say(log, QStringLiteral("Reinstalled user language '%1' (light + dark) in %2").arg(name, dirOf(f.light)));
}

void remove(const QString& settingsDir, const Log& log)
{
	const Files f = files(settingsDir);
	QFile::remove(f.light);
	QFile::remove(f.dark);
	say(log, QStringLiteral("Removed user language '%1' from %2").arg(name, dirOf(f.light)));
}

QStringList othersForCsc(const QString& settingsDir)
{
	QStringList names;
	if (blank(settingsDir))
		return names;
	QStringList candidates = { join(settingsDir, QStringLiteral("userDefineLang.xml")) };
	candidates += filesUnder(join(settingsDir, QStringLiteral("userDefineLangs")), false, QStringLiteral("*.xml"));
	for (const QString& path : candidates)
	{
		if (!isFile(path))
			continue;
		try
		{
			for (const El& lang : descendants(loadXml(path), "UserLang"))
			{
				const QString n = attr(lang, "name");
				if (n != name && n != darkName && containsCi(attr(lang, "ext").split(QLatin1Char(' ')), QStringLiteral("csc")) && !names.contains(n))
					names.append(n);
			}
		}
		catch (const EpmException&) {}
	}
	return names;
}

QString build(const CalcCatalog& c, bool dark)
{
	CiSet used;
	const auto group = [&](const QStringList& words) {
		QStringList out;
		for (const QString& w : words)
			if (!blank(w) && used.add(w.trimmed().toUpper()))
				out.append(w.trimmed().toUpper());
		// the longest first: the lexer takes the first entry that matches, ELSE before ELSEIF would fold twice
		std::sort(out.begin(), out.end(), [](const QString& a, const QString& b) { return a.size() != b.size() ? a.size() > b.size() : a < b; });
		return out.join(QLatin1Char(' '));
	};
	QStringList open1, middle1, close1, open2, close2, functionNames;
	for (const CalcBlock& b : c.blocks)
	{
		(b.middle.isEmpty() ? open2 : open1).append(b.open);
		(b.middle.isEmpty() ? close2 : close1).append(b.close);
		middle1 += b.middle;
	}
	for (const CalcFunction& f : c.functions)
		functionNames.append(f.name);
	const QString fold1Open = group(open1), fold1Middle = group(middle1), fold1Close = group(close1), fold2Open = group(open2), fold2Close = group(close2);
	const QString logical = group({ QStringLiteral("AND"), QStringLiteral("OR"), QStringLiteral("NOT") });
	const QString constants = group(QStringLiteral("#MISSING,#MI,TRUE,FALSE").split(QLatin1Char(',')) + c.constants);
	const QString arguments = group(QStringLiteral("SKIPNONE,SKIPMISSING,SKIPZERO,SKIPBOTH,CELL,BLOCK,TOPDOWN,BOTTOMUP,GEN,LEV").split(QLatin1Char(',')));
	const QString functions = group(functionNames);
	const QString commands = group(c.commands.join(QLatin1Char(' ')).split(QLatin1Char(' ')) + QStringList { QStringLiteral("SET"), QStringLiteral("TO") });
	const QString setOptions = group(c.setOptions + QStringLiteral("ON,OFF,HIGH,LOW,DEFAULT,LEVEL0,INPUT,DATAEXPORTLEVEL,DATAEXPORTDYNAMICCALC,DATAEXPORTNONEXISTINGBLOCKS,"
		"DATAEXPORTDECIMAL,DATAEXPORTPRECISION,DATAEXPORTCOLFORMAT,DATAEXPORTCOLHEADER,DATAEXPORTDIMHEADER,DATAEXPORTRELATIONALFILE,DATAEXPORTOVERWRITEFILE,"
		"DATAEXPORTDRYRUN").split(QLatin1Char(',')));
	const QString templates = group(QStringLiteral("TEMPLATE,NAME,APPLICATION,PLANTYPE,DTPS").split(QLatin1Char(',')));

	const auto at = [](const char* n, const QString& v) { return std::pair<QString, QString>(QString::fromLatin1(n), v); };
	const auto el = [](const char* n, const QList<std::pair<QString, QString>>& a, const QString& v = {}) { return newElement(QString::fromLatin1(n), a, v); };
	const El root = el("NotepadPlus", {}), lang = el("UserLang", { at("name", dark ? darkName : name), at("ext", QStringLiteral("csc")) });
	if (dark)
		setAttr(lang, "darkModeTheme", QStringLiteral("yes"));
	setAttr(lang, "udlVersion", QStringLiteral("2.1"));
	add(root, lang);
	const El settings = el("Settings", {});
	add(lang, settings);
	add(settings, el("Global", { at("caseIgnored", QStringLiteral("yes")), at("allowFoldOfComments", QStringLiteral("no")), at("foldCompact", QStringLiteral("no")),
		at("forcePureLC", QStringLiteral("0")), at("decimalSeparator", QStringLiteral("0")) }));
	const El prefix = el("Prefix", {});
	for (int i = 1; i <= 8; ++i)
		prefix->attributes.append({ QStringLiteral("Keywords%1").arg(i), i == 7 ? QStringLiteral("yes") : QStringLiteral("no") }); // 7: &SubVar
	add(settings, prefix);
	const El lists = el("KeywordLists", {});
	add(lang, lists);
	// no "comments": the lexer moves every later fold point down a line after each comment it styles;
	// /* */ is delimiter 3 in the comment colour instead
	const Kvs keywords {
		{ QStringLiteral("Comments"), {} }, { QStringLiteral("Numbers, prefix1"), {} }, { QStringLiteral("Numbers, prefix2"), {} },
		{ QStringLiteral("Numbers, extras1"), {} }, { QStringLiteral("Numbers, extras2"), {} }, { QStringLiteral("Numbers, suffix1"), {} },
		{ QStringLiteral("Numbers, suffix2"), {} }, { QStringLiteral("Numbers, range"), {} },
		{ QStringLiteral("Operators1"), QStringLiteral("( ) [ ] , ; : -> + - * / % = < > !") }, { QStringLiteral("Operators2"), {} },
		{ QStringLiteral("Folders in code1, open"), fold1Open }, { QStringLiteral("Folders in code1, middle"), fold1Middle }, { QStringLiteral("Folders in code1, close"), fold1Close },
		{ QStringLiteral("Folders in code2, open"), fold2Open }, { QStringLiteral("Folders in code2, middle"), {} }, { QStringLiteral("Folders in code2, close"), fold2Close },
		{ QStringLiteral("Folders in comment, open"), {} }, { QStringLiteral("Folders in comment, middle"), {} }, { QStringLiteral("Folders in comment, close"), {} },
		{ QStringLiteral("Keywords1"), functions }, { QStringLiteral("Keywords2"), setOptions }, { QStringLiteral("Keywords3"), commands },
		{ QStringLiteral("Keywords4"), logical }, { QStringLiteral("Keywords5"), arguments }, { QStringLiteral("Keywords6"), constants },
		{ QStringLiteral("Keywords7"), QStringLiteral("&") }, { QStringLiteral("Keywords8"), templates },
		{ QStringLiteral("Delimiters"), QStringLiteral("00\" 01 02((EOL \")) 03{ 04 05((EOL })) 06/* 07 08*/ 09 10 11 12 13 14 15 16 17 18 19 20 21 22 23") },
	};
	for (const auto& [n, v] : keywords)
		add(lists, el("Keywords", { at("name", n) }, v));
	const Palette& p = dark ? darkPalette : lightPalette;
	const El styles = el("Styles", {});
	add(lang, styles);
	const auto style = [&](const char* n, const char* fg, int fontStyle) {
		add(styles, el("WordsStyle", { at("name", QString::fromLatin1(n)), at("fgColor", fg ? QString::fromLatin1(fg) : dark ? QStringLiteral("DCDCCC") : QStringLiteral("000000")),
			at("bgColor", dark ? QStringLiteral("3F3F3F") : QStringLiteral("FFFFFF")), at("colorStyle", fg ? QStringLiteral("1") : QStringLiteral("0")), // 1 = only the text colour
			at("fontName", {}), at("fontStyle", QString::number(fontStyle)), at("nesting", QStringLiteral("0")) }));
	};
	style("DEFAULT", nullptr, 0);
	style("COMMENTS", p.comment, 0);
	style("LINE COMMENTS", p.comment, 0);
	style("NUMBERS", p.number, 0);
	style("KEYWORDS1", p.function, 0);
	style("KEYWORDS2", p.setOption, 0);
	style("KEYWORDS3", p.command, 0);
	style("KEYWORDS4", p.logical, 1);
	style("KEYWORDS5", p.argument, 0);
	style("KEYWORDS6", p.constant, 1);
	style("KEYWORDS7", p.subVar, 0);
	style("KEYWORDS8", p.tmpl, 2);
	style("OPERATORS", p.op, 1);
	style("FOLDER IN CODE1", p.block, 1);
	style("FOLDER IN CODE2", p.block, 1);
	style("FOLDER IN COMMENT", p.comment, 0);
	style("DELIMITERS1", p.member, 0);
	style("DELIMITERS2", p.prompt, 1);
	style("DELIMITERS3", p.comment, 0);
	for (const char* n : { "DELIMITERS4", "DELIMITERS5", "DELIMITERS6", "DELIMITERS7", "DELIMITERS8" })
		style(n, nullptr, 0);
	return QStringLiteral("<!-- %1%2 — generated by CalcStudio for Oracle EPM from calcscript_catalog.json. Delete this file and restart NotePadLX to regenerate it. -->\n")
			   .arg(name, dark ? QStringLiteral(" (dark mode)") : QString())
		+ toXmlIndented(root) + QLatin1Char('\n');
}

} // namespace calcLanguage

} // namespace calc
