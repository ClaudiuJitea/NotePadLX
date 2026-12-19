// This file is part of NotePadLX, a Linux port of Notepad++.
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, either version 3 of the License, or
// at your option any later version.

// NPLX: Plugins › Plugins Admin… (upstream PluginsAdminDlg, Available / Updates / Installed). The list comes from
// PluginCatalog (a JSON list of Linux plugins on GitHub, see PluginCatalog.h); plugins are installed in the user's
// plugin root and load at the next start, as upstream.

#pragma once

#include <QDialog>
#include <QStringList>

#include <functional>

#include "PluginCatalog.h"

class QCheckBox;
class QLabel;
class QLineEdit;
class QNetworkAccessManager;
class QPushButton;
class QTabWidget;
class QTextBrowser;
class QTreeWidget;
class QTreeWidgetItem;

class PluginsAdminDlg : public QDialog
{
	Q_OBJECT

public:
	enum Tab { AvailableTab = 0, UpdatesTab = 1, InstalledTab = 2 };

	// pluginRoot: where plugins are installed; configDir: where the list URL setting is kept
	PluginsAdminDlg(const QString& pluginRoot, const QString& configDir, QWidget* parent = nullptr);

	void doDialog(Tab tab = AvailableTab);

	// downloads the list ('done' with an empty error on success); also run by doDialog
	void refreshCatalog(std::function<void(const QString& error)> done = {});

	// downloads, checks and installs the plugins of the catalog named by folder name
	void installPlugins(const QStringList& folderNames, std::function<void(const QStringList& installed, const QString& error)> done = {});
	bool removePlugins(const QStringList& folderNames, QString* error = nullptr);

	QString catalogUrl() const { return _catalogUrl; }
	void setCatalogUrl(const QString& url, bool save = true);

	// tests
	QTreeWidget* list(Tab tab) const;
	const nplx::plugins::Catalog& catalog() const { return _catalog; }
	QString statusText() const;
	void setFilter(const QString& text);
	void setInteractive(bool on) { _interactive = on; } // false: no message boxes

signals:
	void pluginsChanged(); // installed, updated or removed: a restart loads the change

private:
	void buildUi();
	void populate();
	void updateButtons();
	void showDescription(QTreeWidgetItem* item);
	QStringList checkedFolders(Tab tab) const;
	void setBusy(bool busy, const QString& status = QString());
	void showSettings();
	void onInstall(Tab tab);
	void onRemove();
	void message(const QString& title, const QString& text, bool error = false);
	void loadSettings();
	QString settingsFile() const;

	QString _pluginRoot;
	QString _configDir;
	QString _catalogUrl;
	nplx::plugins::Catalog _catalog;
	QList<nplx::plugins::InstalledPlugin> _installed;
	bool _catalogLoaded = false;
	bool _busy = false;
	bool _interactive = true;

	QNetworkAccessManager* _network = nullptr;
	QTabWidget* _tabs = nullptr;
	QTreeWidget* _lists[3] = {};
	QLineEdit* _search = nullptr;
	QCheckBox* _showUnsupported = nullptr;
	QTextBrowser* _description = nullptr;
	QLabel* _status = nullptr;
	QPushButton* _installBtn = nullptr;
	QPushButton* _updateBtn = nullptr;
	QPushButton* _reinstallBtn = nullptr;
	QPushButton* _removeBtn = nullptr;
	QPushButton* _refreshBtn = nullptr;
};
