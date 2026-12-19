// This file is part of NotePadLX, a Linux port of Notepad++.
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, either version 3 of the License, or
// at your option any later version.

// NPLX: the Plugins Admin data model. Upstream Plugins Admin reads nppPluginList.dll (a signed JSON list of
// Windows DLLs); NotePadLX reads a plain JSON list of Linux plugins (PluginsNotePadLX/pluginlist.json in the
// NotePadLX repository), whose files are downloaded one by one and checked against their SHA-256.
//
// pluginlist.json:
//   { "version": 1,
//     "plugins": [ { "folder-name": "JSONViewer", "display-name": "JSON Viewer", "version": "2.1.1",
//                    "author": "...", "category": "Formatting", "stability": "Good", "description": "...",
//                    "homepage": "...", "upstream": "...",
//                    "files": [ { "path": "JSONViewer.so", "url": "https://...", "sha256": "..." } ] } ],
//     "unsupported": [ { "display-name": "ActiveX Plugin", "reason": "Windows ActiveX/COM" } ] }
//
// An installed plugin is <root>/<folder-name>/<folder-name>.so; the Plugins Admin writes plugin.json next to it
// (folder-name, display-name, version), the version shown in the Installed tab.

#pragma once

#include <QByteArray>
#include <QList>
#include <QMap>
#include <QString>

namespace nplx::plugins
{

struct PluginFile
{
	QString path;   // relative to the plugin folder, no "..": "JSONViewer.so", "icons/json.svg"
	QString url;
	QString sha256; // lower-case hex
};

struct CatalogEntry
{
	QString folderName;
	QString displayName;
	QString version;
	QString author;
	QString category;
	QString stability;
	QString description;
	QString homepage;
	QString upstream;
	QList<PluginFile> files;
};

struct UnsupportedEntry
{
	QString displayName;
	QString reason;
};

struct Catalog
{
	QList<CatalogEntry> plugins;
	QList<UnsupportedEntry> unsupported;
	const CatalogEntry* find(const QString& folderName) const;
};

struct InstalledPlugin
{
	QString folderName;
	QString displayName; // plugin.json, or the folder name
	QString version;     // plugin.json, or empty (installed by hand)
	QString dir;
};

// a plugin folder or file name: letters, digits, '.', '_', '-', '+', '@', ' ', not "." / ".."
bool isSafeName(const QString& name);
// a relative file path made of safe names
bool isSafeRelativePath(const QString& path);

bool parseCatalog(const QByteArray& json, Catalog& catalog, QString* error);

// "v1.10" > "1.9", a leading 'v' ignored; an empty or unparsable candidate is never newer
bool isNewerVersion(const QString& candidate, const QString& current);

// the <Name>/<Name>.so folders of a plugin root
QList<InstalledPlugin> scanInstalled(const QString& root);

// checks every file of 'entry' against its SHA-256 (all or nothing), writes each one next to its destination and
// renames it in place (a loaded .so keeps its mapping), then writes plugin.json
bool installPlugin(const QString& root, const CatalogEntry& entry, const QMap<QString, QByteArray>& fileData, QString* error);

// deletes <root>/<folderName>; a loaded .so stays mapped until NotePadLX exits
bool removePlugin(const QString& root, const QString& folderName, QString* error);

// the built-in list URL: NPLX_PLUGIN_LIST_URL, else pluginlist.json on the main branch of the NotePadLX repository
QString defaultCatalogUrl();

} // namespace nplx::plugins
