// NppFTP for NotePadLX: profiles, cache maps and settings, in the original's NppFTP.xml format. GPL v3 or later.

#pragma once

#include <QByteArray>
#include <QList>
#include <QSslCertificate>
#include <QString>
#include <QStringList>

#include <functional>
#include <memory>

namespace nppftp
{
enum SecurityMode { ModeFtp = 0, ModeFtpes = 1, ModeFtps = 2, ModeSftp = 3 };
enum ConnectionMode { ModePassive = 0, ModeActive = 1 };
enum TransferMode { ModeBinary = 0, ModeAscii = 1 };
enum AuthenticationMethod { MethodPassword = 1, MethodKey = 2, MethodInteractive = 4, MethodAll = 7 };

// Paths on the server are the bytes the server uses; this is how they are shown
QString display(const QByteArray& remote);
QByteArray joinRemote(const QByteArray& dir, const QByteArray& name);
QByteArray remoteName(const QByteArray& path);
QByteArray remoteParent(const QByteArray& path);
bool safeRemoteName(const QByteArray& name); // one path component: no '/', "..", line ends or NUL

struct PathMap
{
	QString local;       // with placeholders, as the user wrote it
	QByteArray external;
};

struct Environment // what the placeholders stand for
{
	QString configDir, host, user;
	int port = 21;
};

QString expandLocal(const QString& path, const Environment& env); // %CONFIGDIR% %USERNAME% %HOSTNAME% %PORT%, '\' -> '/'
// "" when no map holds the path. The local path never leaves the map's folder.
QString localFromExternal(const QList<PathMap>& maps, const QByteArray& external, const Environment& env);
QByteArray externalFromLocal(const QList<PathMap>& maps, const QString& local, const Environment& env);

struct Profile
{
	QString name = QStringLiteral("Default profile");
	QString parent; // the folder in the tree, "a/b"
	QString host, user, password;
	bool askPassword = false;
	int port = 21;
	int timeout = 30; // s
	int noop = 0;     // s, 0: no keep-alive
	int security = ModeFtp;
	int transfer = ModeBinary;
	int connection = ModePassive;
	int portMin = 10000, portMax = 32000;
	QString listParams, initialDir, keyFile, passphrase;
	bool askPassphrase = false, useAgent = false;
	int methods = MethodPassword;
	QList<PathMap> cache;
	QStringList asciiTypes, binaryTypes; // ".ext"

	void clamp();
	bool ascii(const QString& fileName) const; // the transfer mode of a file
	bool addType(QStringList& types, const QString& type) const;
	Environment environment(const QString& configDir) const { return { configDir, host, user, port }; }
};
using ProfilePtr = std::shared_ptr<Profile>;

struct Settings
{
	QString dir; // <plugins config>/NppFTP
	QString globalCache = defaultCache();
	QByteArray key; // the master password, or the default key
	bool outputShown = false, debugMode = false, clearCache = false, clearCachePermanent = false;
	double splitRatio = 0.6;
	QList<ProfilePtr> profiles;
	QList<QSslCertificate> certificates;

	static QString defaultCache() { return QStringLiteral("%CONFIGDIR%\\Cache\\%USERNAME%@%HOSTNAME%"); }
	QList<PathMap> globalMaps() const { return { { globalCache, "/" } }; }
	void sort();
	// askMaster(again): the master password, a null string on cancel
	void load(const QString& configDir, const std::function<QString(bool again)>& askMaster, const std::function<void()>& masterFailed);
	bool save() const;
};
}
