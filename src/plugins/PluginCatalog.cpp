// This file is part of NotePadLX, a Linux port of Notepad++.
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, either version 3 of the License, or
// at your option any later version.

#include "PluginCatalog.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSaveFile>
#include <QVersionNumber>

namespace nplx::plugins
{

const CatalogEntry* Catalog::find(const QString& folderName) const
{
	for (const CatalogEntry& e : plugins)
	{
		if (e.folderName == folderName)
			return &e;
	}
	return nullptr;
}

bool isSafeName(const QString& name)
{
	static const QRegularExpression re(QStringLiteral("^[A-Za-z0-9._+@ -]+$"));
	return !name.isEmpty() && name != QLatin1String(".") && name != QLatin1String("..") && re.match(name).hasMatch();
}

bool isSafeRelativePath(const QString& path)
{
	if (path.isEmpty() || path.startsWith(QLatin1Char('/')))
		return false;
	const QStringList parts = path.split(QLatin1Char('/'));
	for (const QString& p : parts)
	{
		if (!isSafeName(p))
			return false;
	}
	return true;
}

static QString str(const QJsonObject& o, const char* key)
{
	return o.value(QLatin1String(key)).toString().trimmed();
}

bool parseCatalog(const QByteArray& json, Catalog& catalog, QString* error)
{
	auto fail = [error](const QString& e) {
		if (error)
			*error = e;
		return false;
	};

	QJsonParseError pe{};
	const QJsonDocument doc = QJsonDocument::fromJson(json, &pe);
	if (pe.error != QJsonParseError::NoError)
		return fail(QStringLiteral("invalid JSON: %1").arg(pe.errorString()));
	if (!doc.isObject())
		return fail(QStringLiteral("the plugin list is not a JSON object"));

	const QJsonObject root = doc.object();
	if (root.value(QLatin1String("version")).toInt() != 1)
		return fail(QStringLiteral("unsupported plugin list version"));

	Catalog result;
	for (const QJsonValue& v : root.value(QLatin1String("plugins")).toArray())
	{
		const QJsonObject o = v.toObject();
		CatalogEntry e;
		e.folderName = str(o, "folder-name");
		e.displayName = str(o, "display-name");
		e.version = str(o, "version");
		e.author = str(o, "author");
		e.category = str(o, "category");
		e.stability = str(o, "stability");
		e.description = o.value(QLatin1String("description")).toString();
		e.homepage = str(o, "homepage");
		e.upstream = str(o, "upstream");
		if (e.displayName.isEmpty())
			e.displayName = e.folderName;
		if (e.category.isEmpty())
			e.category = QStringLiteral("Others");
		if (e.stability.isEmpty())
			e.stability = QStringLiteral("Good");

		// an entry that cannot be installed safely is skipped, the rest of the list stays usable
		if (!isSafeName(e.folderName) || e.version.isEmpty() || result.find(e.folderName))
			continue;

		bool ok = true;
		bool hasModule = false;
		for (const QJsonValue& fv : o.value(QLatin1String("files")).toArray())
		{
			const QJsonObject fo = fv.toObject();
			PluginFile f{ str(fo, "path"), str(fo, "url"), str(fo, "sha256").toLower() };
			static const QRegularExpression hex(QStringLiteral("^[0-9a-f]{64}$"));
			if (!isSafeRelativePath(f.path) || f.url.isEmpty() || !hex.match(f.sha256).hasMatch())
			{
				ok = false;
				break;
			}
			if (f.path == e.folderName + QLatin1String(".so"))
				hasModule = true;
			e.files.push_back(f);
		}
		if (ok && hasModule)
			result.plugins.push_back(e);
	}

	for (const QJsonValue& v : root.value(QLatin1String("unsupported")).toArray())
	{
		const QJsonObject o = v.toObject();
		result.unsupported.push_back({ str(o, "display-name"), str(o, "reason") });
	}

	catalog = std::move(result);
	return true;
}

static QVersionNumber parseVersion(QString v)
{
	v = v.trimmed();
	if (v.startsWith(QLatin1Char('v')) || v.startsWith(QLatin1Char('V')))
		v.remove(0, 1);
	return QVersionNumber::fromString(v);
}

bool isNewerVersion(const QString& candidate, const QString& current)
{
	const QVersionNumber c = parseVersion(candidate);
	if (c.isNull())
		return false;
	const QVersionNumber cur = parseVersion(current);
	return cur.isNull() || QVersionNumber::compare(c, cur) > 0;
}

QList<InstalledPlugin> scanInstalled(const QString& root)
{
	QList<InstalledPlugin> result;
	const QDir dir(root);
	for (const QString& name : dir.entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name | QDir::IgnoreCase))
	{
		const QString pluginDir = dir.filePath(name);
		if (!QFileInfo::exists(pluginDir + QLatin1Char('/') + name + QLatin1String(".so")))
			continue;
		InstalledPlugin p{ name, name, QString(), pluginDir };
		QFile manifest(pluginDir + QLatin1String("/plugin.json"));
		if (manifest.open(QIODevice::ReadOnly))
		{
			const QJsonObject o = QJsonDocument::fromJson(manifest.readAll()).object();
			if (!str(o, "display-name").isEmpty())
				p.displayName = str(o, "display-name");
			p.version = str(o, "version");
		}
		result.push_back(p);
	}
	return result;
}

bool installPlugin(const QString& root, const CatalogEntry& entry, const QMap<QString, QByteArray>& fileData, QString* error)
{
	auto fail = [error](const QString& e) {
		if (error)
			*error = e;
		return false;
	};

	if (!isSafeName(entry.folderName))
		return fail(QStringLiteral("invalid plugin name"));

	// verify everything before touching the disk
	for (const PluginFile& f : entry.files)
	{
		if (!isSafeRelativePath(f.path))
			return fail(QStringLiteral("invalid file path: %1").arg(f.path));
		const auto it = fileData.constFind(f.path);
		if (it == fileData.constEnd())
			return fail(QStringLiteral("%1 was not downloaded").arg(f.path));
		const QByteArray sum = QCryptographicHash::hash(*it, QCryptographicHash::Sha256).toHex();
		if (QString::fromLatin1(sum) != f.sha256)
			return fail(QStringLiteral("%1: checksum mismatch").arg(f.path));
	}

	const QString pluginDir = QDir(root).filePath(entry.folderName);
	for (const PluginFile& f : entry.files)
	{
		const QString dest = pluginDir + QLatin1Char('/') + f.path;
		if (!QDir().mkpath(QFileInfo(dest).absolutePath()))
			return fail(QStringLiteral("cannot create %1").arg(QFileInfo(dest).absolutePath()));
		// QSaveFile writes a temporary file and renames it: a .so mapped by NotePadLX is replaced, not overwritten
		QSaveFile out(dest);
		if (!out.open(QIODevice::WriteOnly) || out.write(fileData.value(f.path)) < 0 || !out.commit())
			return fail(QStringLiteral("cannot write %1: %2").arg(dest, out.errorString()));
		if (f.path.endsWith(QLatin1String(".so")))
			QFile::setPermissions(dest, QFile::permissions(dest) | QFile::ExeOwner | QFile::ExeGroup | QFile::ExeOther);
	}

	QJsonObject manifest;
	manifest.insert(QStringLiteral("folder-name"), entry.folderName);
	manifest.insert(QStringLiteral("display-name"), entry.displayName);
	manifest.insert(QStringLiteral("version"), entry.version);
	QSaveFile m(pluginDir + QLatin1String("/plugin.json"));
	if (!m.open(QIODevice::WriteOnly) || m.write(QJsonDocument(manifest).toJson()) < 0 || !m.commit())
		return fail(QStringLiteral("cannot write plugin.json"));
	return true;
}

bool removePlugin(const QString& root, const QString& folderName, QString* error)
{
	if (!isSafeName(folderName))
	{
		if (error)
			*error = QStringLiteral("invalid plugin name");
		return false;
	}
	QDir dir(QDir(root).filePath(folderName));
	if (!dir.exists())
		return true;
	if (!dir.removeRecursively())
	{
		if (error)
			*error = QStringLiteral("cannot delete %1").arg(dir.path());
		return false;
	}
	return true;
}

QString defaultCatalogUrl()
{
	return qEnvironmentVariable("NPLX_PLUGIN_LIST_URL",
		QStringLiteral("https://raw.githubusercontent.com/ClaudiuJitea/NotePadLX/main/PluginsNotePadLX/pluginlist.json"));
}

} // namespace nplx::plugins
