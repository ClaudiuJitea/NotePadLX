// This file is part of NotePadLX, a Linux port of Notepad++.
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, either version 3 of the License, or
// at your option any later version.

#include "PluginsAdminDlg.h"

#include <QCheckBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPushButton>
#include <QSaveFile>
#include <QTabWidget>
#include <QTextBrowser>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <memory>

using namespace nplx::plugins;

namespace
{
	constexpr int FolderRole = Qt::UserRole;
	constexpr int KindRole = Qt::UserRole + 1;
	enum Kind { KindCatalog = 0, KindUnsupported = 1, KindLocal = 2 };

	QNetworkRequest makeRequest(const QString& url)
	{
		QNetworkRequest request{ QUrl(url) };
		request.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("NotePadLX/" NPLX_VERSION));
		request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
		request.setTransferTimeout(60000);
		return request;
	}
}

PluginsAdminDlg::PluginsAdminDlg(const QString& pluginRoot, const QString& configDir, QWidget* parent)
	: QDialog(parent), _pluginRoot(pluginRoot), _configDir(configDir),
	  _network(new QNetworkAccessManager(this))
{
	loadSettings();
	buildUi();
}

void PluginsAdminDlg::buildUi()
{
	setWindowTitle(tr("Plugins Admin"));
	resize(760, 560);

	auto* top = new QHBoxLayout;
	top->addWidget(new QLabel(tr("Search:")));
	_search = new QLineEdit;
	_search->setClearButtonEnabled(true);
	_search->setPlaceholderText(tr("Plugin name, author or description"));
	top->addWidget(_search, 1);
	_showUnsupported = new QCheckBox(tr("Show plugins not available for Linux"));
	top->addWidget(_showUnsupported);

	_tabs = new QTabWidget;
	const QStringList titles = { tr("Available"), tr("Updates"), tr("Installed") };
	for (int t = 0; t < 3; ++t)
	{
		auto* list = new QTreeWidget;
		list->setRootIsDecorated(false);
		list->setUniformRowHeights(true);
		list->setAlternatingRowColors(true);
		list->setSortingEnabled(true);
		list->setSelectionMode(QAbstractItemView::SingleSelection);
		if (t == UpdatesTab)
			list->setHeaderLabels({ tr("Plugin"), tr("Category"), tr("Installed Version"), tr("New Version") });
		else if (t == InstalledTab)
			list->setHeaderLabels({ tr("Plugin"), tr("Category"), tr("Installed Version"), tr("Stability") });
		else
			list->setHeaderLabels({ tr("Plugin"), tr("Category"), tr("Version"), tr("Stability") });
		list->header()->setSectionResizeMode(0, QHeaderView::Stretch);
		list->header()->setStretchLastSection(false);
		list->sortByColumn(0, Qt::AscendingOrder);
		connect(list, &QTreeWidget::currentItemChanged, this, [this](QTreeWidgetItem* cur) { showDescription(cur); });
		connect(list, &QTreeWidget::itemChanged, this, [this]() { updateButtons(); });
		_lists[t] = list;
		_tabs->addTab(list, titles[t]);
	}
	connect(_tabs, &QTabWidget::currentChanged, this, [this](int t) {
		showDescription(_lists[t]->currentItem());
		updateButtons();
	});

	_description = new QTextBrowser;
	_description->setOpenExternalLinks(true);
	_description->setMaximumHeight(130);

	_installBtn = new QPushButton(tr("Install"));
	_updateBtn = new QPushButton(tr("Update"));
	_reinstallBtn = new QPushButton(tr("Reinstall"));
	_removeBtn = new QPushButton(tr("Remove"));
	_refreshBtn = new QPushButton(tr("Refresh"));
	connect(_installBtn, &QPushButton::clicked, this, [this]() { onInstall(AvailableTab); });
	connect(_updateBtn, &QPushButton::clicked, this, [this]() { onInstall(UpdatesTab); });
	connect(_reinstallBtn, &QPushButton::clicked, this, [this]() { onInstall(InstalledTab); });
	connect(_removeBtn, &QPushButton::clicked, this, [this]() { onRemove(); });
	connect(_refreshBtn, &QPushButton::clicked, this, [this]() { refreshCatalog(); });

	auto* actions = new QHBoxLayout;
	actions->addWidget(_refreshBtn);
	actions->addStretch(1);
	actions->addWidget(_installBtn);
	actions->addWidget(_updateBtn);
	actions->addWidget(_reinstallBtn);
	actions->addWidget(_removeBtn);

	auto* settingsBtn = new QPushButton(tr("Settings..."));
	connect(settingsBtn, &QPushButton::clicked, this, [this]() { showSettings(); });
	auto* closeBtn = new QPushButton(tr("Close"));
	connect(closeBtn, &QPushButton::clicked, this, &QDialog::accept);
	_status = new QLabel;
	_status->setTextInteractionFlags(Qt::TextSelectableByMouse);
	auto* bottom = new QHBoxLayout;
	bottom->addWidget(settingsBtn);
	bottom->addWidget(_status, 1);
	bottom->addWidget(closeBtn);

	auto* layout = new QVBoxLayout(this);
	layout->addLayout(top);
	layout->addWidget(_tabs, 1);
	layout->addWidget(_description);
	layout->addLayout(actions);
	layout->addLayout(bottom);

	connect(_search, &QLineEdit::textChanged, this, [this]() { populate(); });
	connect(_showUnsupported, &QCheckBox::toggled, this, [this]() { populate(); });

	populate();
}

void PluginsAdminDlg::doDialog(Tab tab)
{
	_tabs->setCurrentIndex(tab);
	if (!_catalogLoaded && !_busy)
		refreshCatalog();
	else
		populate();
	show();
	raise();
	activateWindow();
}

QTreeWidget* PluginsAdminDlg::list(Tab tab) const
{
	return _lists[tab];
}

QString PluginsAdminDlg::statusText() const
{
	return _status->text();
}

void PluginsAdminDlg::setFilter(const QString& text)
{
	_search->setText(text);
}

QString PluginsAdminDlg::settingsFile() const
{
	return _configDir.isEmpty() ? QString() : QDir(_configDir).filePath(QStringLiteral("PluginsAdmin.json"));
}

void PluginsAdminDlg::loadSettings()
{
	_catalogUrl = defaultCatalogUrl();
	if (qEnvironmentVariableIsSet("NPLX_PLUGIN_LIST_URL"))
		return; // the environment wins (tests, development)
	QFile f(settingsFile());
	if (!settingsFile().isEmpty() && f.open(QIODevice::ReadOnly))
	{
		const QString url = QJsonDocument::fromJson(f.readAll()).object().value(QLatin1String("list-url")).toString().trimmed();
		if (!url.isEmpty())
			_catalogUrl = url;
	}
}

void PluginsAdminDlg::setCatalogUrl(const QString& url, bool save)
{
	_catalogUrl = url.trimmed().isEmpty() ? defaultCatalogUrl() : url.trimmed();
	_catalogLoaded = false;
	if (!save || settingsFile().isEmpty())
		return;
	QDir().mkpath(_configDir);
	QJsonObject o;
	if (_catalogUrl != defaultCatalogUrl())
		o.insert(QStringLiteral("list-url"), _catalogUrl);
	QSaveFile f(settingsFile());
	if (f.open(QIODevice::WriteOnly))
	{
		f.write(QJsonDocument(o).toJson());
		f.commit();
	}
}

void PluginsAdminDlg::showSettings()
{
	QDialog dlg(this);
	dlg.setWindowTitle(tr("Plugins Admin Settings"));
	auto* edit = new QLineEdit(_catalogUrl);
	edit->setMinimumWidth(520);
	auto* form = new QFormLayout;
	form->addRow(tr("Plugin list URL:"), edit);
	auto* note = new QLabel(tr("Leave it empty for the NotePadLX plugin list. Plugins are installed in %1.")
		.arg(QDir::toNativeSeparators(_pluginRoot)));
	note->setWordWrap(true);
	auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel | QDialogButtonBox::RestoreDefaults);
	connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
	connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
	connect(buttons->button(QDialogButtonBox::RestoreDefaults), &QPushButton::clicked, edit, [edit]() { edit->clear(); });
	auto* layout = new QVBoxLayout(&dlg);
	layout->addLayout(form);
	layout->addWidget(note);
	layout->addWidget(buttons);
	if (dlg.exec() == QDialog::Accepted && edit->text().trimmed() != _catalogUrl)
	{
		setCatalogUrl(edit->text());
		refreshCatalog();
	}
}

void PluginsAdminDlg::setBusy(bool busy, const QString& status)
{
	_busy = busy;
	if (!status.isNull())
		_status->setText(status);
	updateButtons();
}

void PluginsAdminDlg::message(const QString& title, const QString& text, bool error)
{
	_status->setText(text.section(QLatin1Char('\n'), 0, 0));
	if (!_interactive || !isVisible())
		return;
	if (error)
		QMessageBox::warning(this, title, text);
	else
		QMessageBox::information(this, title, text);
}

void PluginsAdminDlg::refreshCatalog(std::function<void(const QString&)> done)
{
	setBusy(true, tr("Downloading the plugin list..."));
	QNetworkReply* reply = _network->get(makeRequest(_catalogUrl));
	connect(reply, &QNetworkReply::finished, this, [this, reply, done]() {
		reply->deleteLater();
		QString error;
		if (reply->error() != QNetworkReply::NoError)
			error = reply->errorString();
		else
		{
			Catalog c;
			if (parseCatalog(reply->readAll(), c, &error))
			{
				_catalog = std::move(c);
				_catalogLoaded = true;
			}
		}
		setBusy(false, error.isEmpty()
			? tr("%n plugin(s) available for Linux", nullptr, static_cast<int>(_catalog.plugins.size()))
			: tr("Cannot read the plugin list: %1").arg(error));
		populate();
		if (done)
			done(error);
	});
}

void PluginsAdminDlg::populate()
{
	_installed = scanInstalled(_pluginRoot);
	const QString filter = _search->text().trimmed();
	auto matches = [&filter](const QString& a, const QString& b, const QString& c) {
		return filter.isEmpty() || a.contains(filter, Qt::CaseInsensitive) || b.contains(filter, Qt::CaseInsensitive)
			|| c.contains(filter, Qt::CaseInsensitive);
	};
	auto installedOf = [this](const QString& folder) -> const InstalledPlugin* {
		for (const InstalledPlugin& p : _installed)
		{
			if (p.folderName == folder)
				return &p;
		}
		return nullptr;
	};

	QString selected[3];
	for (int t = 0; t < 3; ++t)
	{
		if (QTreeWidgetItem* cur = _lists[t]->currentItem())
			selected[t] = cur->data(0, FolderRole).toString();
		_lists[t]->blockSignals(true);
		_lists[t]->setSortingEnabled(false);
		_lists[t]->clear();
	}

	auto addItem = [](QTreeWidget* list, const QStringList& cols, const QString& folder, int kind, bool checkable) {
		auto* item = new QTreeWidgetItem(list, cols);
		item->setData(0, FolderRole, folder);
		item->setData(0, KindRole, kind);
		if (checkable)
		{
			item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
			item->setCheckState(0, Qt::Unchecked);
		}
		else
			item->setFlags(item->flags() & ~Qt::ItemIsEnabled);
		return item;
	};

	for (const CatalogEntry& e : _catalog.plugins)
	{
		if (!matches(e.displayName, e.author, e.description))
			continue;
		const InstalledPlugin* inst = installedOf(e.folderName);
		if (!inst)
			addItem(_lists[AvailableTab], { e.displayName, e.category, e.version, e.stability }, e.folderName, KindCatalog, true);
		else if (isNewerVersion(e.version, inst->version))
			addItem(_lists[UpdatesTab], { e.displayName, e.category, inst->version.isEmpty() ? tr("unknown") : inst->version, e.version },
				e.folderName, KindCatalog, true);
	}
	if (_showUnsupported->isChecked())
	{
		for (const UnsupportedEntry& u : _catalog.unsupported)
		{
			if (matches(u.displayName, QString(), u.reason))
				addItem(_lists[AvailableTab], { u.displayName, tr("Not for Linux"), QString(), QString() }, u.displayName, KindUnsupported, false);
		}
	}
	for (const InstalledPlugin& p : _installed)
	{
		const CatalogEntry* e = _catalog.find(p.folderName);
		const QString name = e ? e->displayName : p.displayName;
		if (!matches(name, e ? e->author : QString(), e ? e->description : QString()))
			continue;
		addItem(_lists[InstalledTab], { name, e ? e->category : tr("Local"), p.version.isEmpty() ? tr("unknown") : p.version,
			e ? e->stability : QString() }, p.folderName, e ? KindCatalog : KindLocal, true);
	}

	for (int t = 0; t < 3; ++t)
	{
		QTreeWidget* list = _lists[t];
		list->setSortingEnabled(true);
		for (int i = 0; i < list->topLevelItemCount(); ++i)
		{
			if (list->topLevelItem(i)->data(0, FolderRole).toString() == selected[t])
				list->setCurrentItem(list->topLevelItem(i));
		}
		list->blockSignals(false);
		for (int c = 1; c < list->columnCount(); ++c)
			list->resizeColumnToContents(c);
	}

	const int updates = _lists[UpdatesTab]->topLevelItemCount();
	_tabs->setTabText(UpdatesTab, updates ? tr("Updates (%1)").arg(updates) : tr("Updates"));
	showDescription(_lists[_tabs->currentIndex()]->currentItem());
	updateButtons();
}

void PluginsAdminDlg::showDescription(QTreeWidgetItem* item)
{
	if (!item)
	{
		_description->clear();
		return;
	}
	const QString folder = item->data(0, FolderRole).toString();
	const int kind = item->data(0, KindRole).toInt();
	auto link = [](const QString& url) {
		return QStringLiteral("<a href=\"%1\">%1</a>").arg(url.toHtmlEscaped());
	};

	QString html;
	if (kind == KindUnsupported)
	{
		for (const UnsupportedEntry& u : _catalog.unsupported)
		{
			if (u.displayName == folder)
				html = tr("<b>%1</b> is not available for Linux: %2").arg(u.displayName.toHtmlEscaped(), u.reason.toHtmlEscaped());
		}
	}
	else if (const CatalogEntry* e = _catalog.find(folder))
	{
		html = e->description.toHtmlEscaped().replace(QLatin1Char('\n'), QLatin1String("<br>"));
		if (!e->author.isEmpty())
			html += QStringLiteral("<br>") + tr("Author: %1").arg(e->author.toHtmlEscaped());
		if (!e->homepage.isEmpty())
			html += QStringLiteral("<br>") + tr("Homepage: %1").arg(link(e->homepage));
		if (!e->upstream.isEmpty() && e->upstream != e->homepage)
			html += QStringLiteral("<br>") + tr("Ported from: %1").arg(link(e->upstream));
	}
	else
		html = tr("<b>%1</b> was installed by hand; it is not in the plugin list.").arg(folder.toHtmlEscaped());
	_description->setHtml(html);
}

QStringList PluginsAdminDlg::checkedFolders(Tab tab) const
{
	QStringList result;
	QTreeWidget* list = _lists[tab];
	for (int i = 0; i < list->topLevelItemCount(); ++i)
	{
		QTreeWidgetItem* item = list->topLevelItem(i);
		if (item->checkState(0) == Qt::Checked)
			result << item->data(0, FolderRole).toString();
	}
	return result;
}

void PluginsAdminDlg::updateButtons()
{
	const int tab = _tabs->currentIndex();
	const QStringList checked = checkedFolders(static_cast<Tab>(tab));
	bool allInCatalog = !checked.isEmpty();
	for (const QString& f : checked)
		allInCatalog = allInCatalog && _catalog.find(f);

	_installBtn->setVisible(tab == AvailableTab);
	_updateBtn->setVisible(tab == UpdatesTab);
	_reinstallBtn->setVisible(tab == InstalledTab);
	_removeBtn->setVisible(tab == InstalledTab);
	_installBtn->setEnabled(!_busy && !checked.isEmpty());
	_updateBtn->setEnabled(!_busy && !checked.isEmpty());
	_reinstallBtn->setEnabled(!_busy && allInCatalog);
	_removeBtn->setEnabled(!_busy && !checked.isEmpty());
	_refreshBtn->setEnabled(!_busy);
}

void PluginsAdminDlg::onInstall(Tab tab)
{
	const QStringList folders = checkedFolders(tab);
	if (folders.isEmpty())
		return;
	installPlugins(folders, [this](const QStringList& installed, const QString& error) {
		if (!error.isEmpty())
			message(tr("Plugins Admin"), error, true);
		else if (!installed.isEmpty())
			message(tr("Plugins Admin"), tr("Installed: %1.\nRestart NotePadLX to load the plugins.").arg(installed.join(QStringLiteral(", "))));
	});
}

void PluginsAdminDlg::onRemove()
{
	const QStringList folders = checkedFolders(InstalledTab);
	if (folders.isEmpty())
		return;
	if (_interactive && QMessageBox::question(this, tr("Plugins Admin"),
			tr("Remove %1?").arg(folders.join(QStringLiteral(", ")))) != QMessageBox::Yes)
		return;
	QString error;
	if (removePlugins(folders, &error))
		message(tr("Plugins Admin"), tr("Removed: %1.\nRestart NotePadLX to unload the plugins.").arg(folders.join(QStringLiteral(", "))));
	else
		message(tr("Plugins Admin"), error, true);
}

bool PluginsAdminDlg::removePlugins(const QStringList& folderNames, QString* error)
{
	bool ok = true;
	for (const QString& f : folderNames)
	{
		QString e;
		if (!removePlugin(_pluginRoot, f, &e))
		{
			ok = false;
			if (error)
				*error = e;
		}
	}
	populate();
	if (ok)
		_status->setText(tr("Removed: %1. Restart NotePadLX to unload it.").arg(folderNames.join(QStringLiteral(", "))));
	emit pluginsChanged();
	return ok;
}

void PluginsAdminDlg::installPlugins(const QStringList& folderNames, std::function<void(const QStringList&, const QString&)> done)
{
	struct Job
	{
		QList<CatalogEntry> entries;
		int entry = 0;
		int file = 0;
		QMap<QString, QByteArray> data;
		QStringList installed;
		QStringList errors;
	};
	auto job = std::make_shared<Job>();
	for (const QString& f : folderNames)
	{
		if (const CatalogEntry* e = _catalog.find(f))
			job->entries.push_back(*e);
		else
			job->errors << tr("%1 is not in the plugin list").arg(f);
	}

	auto step = std::make_shared<std::function<void()>>();
	*step = [this, job, step, done]() {
		if (job->entry >= job->entries.size())
		{
			QString status;
			if (!job->errors.isEmpty())
				status = job->errors.first();
			else if (!job->installed.isEmpty())
				status = tr("Installed: %1. Restart NotePadLX to load it.").arg(job->installed.join(QStringLiteral(", ")));
			setBusy(false, status);
			populate();
			if (!job->installed.isEmpty())
				emit pluginsChanged();
			if (done)
				done(job->installed, job->errors.join(QLatin1Char('\n')));
			*step = nullptr; // break the cycle
			return;
		}
		const CatalogEntry& e = job->entries[job->entry];
		if (job->file >= e.files.size())
		{
			QString error;
			if (installPlugin(_pluginRoot, e, job->data, &error))
				job->installed << e.displayName;
			else
				job->errors << QStringLiteral("%1: %2").arg(e.displayName, error);
			job->data.clear();
			job->file = 0;
			++job->entry;
			(*step)();
			return;
		}
		const PluginFile& f = e.files[job->file];
		setBusy(true, tr("Downloading %1 (%2/%3)...").arg(e.displayName).arg(job->entry + 1).arg(job->entries.size()));
		QNetworkReply* reply = _network->get(makeRequest(f.url));
		connect(reply, &QNetworkReply::finished, this, [job, step, reply, path = f.path, name = e.displayName]() {
			reply->deleteLater();
			if (reply->error() != QNetworkReply::NoError)
			{
				job->errors << QStringLiteral("%1: %2").arg(name, reply->errorString());
				job->data.clear();
				job->file = 0;
				++job->entry;
			}
			else
			{
				job->data.insert(path, reply->readAll());
				++job->file;
			}
			(*step)();
		});
	};
	(*step)();
}
