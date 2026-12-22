// GitHub Repo Viewer 1.1 (https://github.com/ufoptg/GitHubRepoViewer), ported to NotePadLX (Linux).
// By TrueSaiyan. GNU AGPL v3 (see LICENSE).
// A docked panel listing every GitHub repository the token can access: expand a repository to browse it, open a
// file in a tab, and saving it pushes the change back (GitHub Contents API). Rewrite of upstream's main.cpp on the
// kit and Qt (QTreeWidget, QNetworkAccessManager); same menu, messages, GitHub REST calls and GitHubRepoViewer.ini
// (token=, filter=, expanded= lines) and the same cache folder (<plugins config>/GitHubRepoViewerCache/owner/repo/branch/path).
// NPLX: the token is kept in the desktop keyring (libsecret; token=keyring: in the ini) when there is one; without a
// keyring it is kept in the ini as upstream does.
// NPLX: open files are matched by their exact path (upstream: lower case, Windows paths).
// NPLX: the commit message says "via NotePadLX GitHub Repo Viewer" (upstream: "via Notepad++ GitHub Repo Viewer").
// NPLX: repository/folder/file icons are the Qt style's (upstream: Windows shell stock icons).
// NPLX: $NPLX_GITHUBREPOVIEWER_API replaces https://api.github.com (tests).

#include "NplxPluginKit.h"
#include "PluginDockingQt.h"

#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPointer>
#include <QPushButton>
#include <QStyle>
#include <QTreeWidget>
#include <QUrl>
#include <QVBoxLayout>

#include <dlfcn.h>

#include <algorithm>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

namespace
{
	using nplx::host;

	const QString PLUGIN_NAME = QStringLiteral("GitHub Repo Viewer");
	enum { CMD_TOGGLE = 0, CMD_LOAD = 1, CMD_SETTINGS = 2, CMD_ABOUT = 3, NB_FUNC = 4 };
	FuncItem g_funcItems[NB_FUNC];

	constexpr const char* kKeyringMarker = "keyring:";

	struct Config
	{
		QString token;
	};
	Config g_cfg;
	QString g_configFile;
	QString g_cacheDir;
	QString g_lastFilter;
	std::set<QString> g_expandedRepos;
	bool g_configLoaded = false;

	// a tree node: a repository root (isRepo) or a folder/file inside it
	struct NodeData
	{
		QString owner, repo, branch, path, name;
		bool isDir = false;
		bool isRepo = false;
		bool loaded = false;
	};
	struct RepoInfo
	{
		QString fullName, owner, repo, defaultBranch;
	};
	std::vector<RepoInfo> g_allRepos;
	struct FileMapping
	{
		QString owner, repo, branch, path, sha;
	};
	std::map<QString, FileMapping> g_openFiles;
	std::vector<std::unique_ptr<NodeData>> g_nodes;

	// ---- keyring (libsecret at run time, as NppGist) ----

	struct Keyring
	{
		struct Schema
		{
			const char* name;
			int flags;
			struct
			{
				const char* name;
				int type;
			} attributes[32];
			int r[8];
		};
		using Store = int (*)(const Schema*, const char*, const char*, const char*, void*, void**, ...);
		using Lookup = char* (*)(const Schema*, void*, void**, ...);
		using Clear = int (*)(const Schema*, void*, void**, ...);
		using Free = void (*)(char*);
		Store store = nullptr;
		Lookup lookup = nullptr;
		Clear clear = nullptr;
		Free free = nullptr;
		Schema schema { "org.notepadlx.GitHubRepoViewer", 0, { { "key", 0 }, { nullptr, 0 } }, {} };

		Keyring()
		{
			if (qEnvironmentVariableIsSet("NPLX_NO_KEYRING"))
				return;
			void* h = dlopen("libsecret-1.so.0", RTLD_NOW | RTLD_LOCAL);
			if (!h)
				return;
			store = reinterpret_cast<Store>(dlsym(h, "secret_password_store_sync"));
			lookup = reinterpret_cast<Lookup>(dlsym(h, "secret_password_lookup_sync"));
			clear = reinterpret_cast<Clear>(dlsym(h, "secret_password_clear_sync"));
			free = reinterpret_cast<Free>(dlsym(h, "secret_password_free"));
		}
		bool ok() const { return store && lookup && clear && free; }
		bool save(const QString& value)
		{
			if (!ok())
				return false;
			void* error = nullptr;
			if (value.isEmpty())
			{
				clear(&schema, nullptr, &error, "key", "token", nullptr);
				return true;
			}
			return store(&schema, nullptr, "GitHub Repo Viewer: GitHub token", value.toUtf8().constData(), nullptr, &error, "key", "token", nullptr) && !error;
		}
		QString load()
		{
			if (!ok())
				return QString();
			void* error = nullptr;
			char* p = lookup(&schema, nullptr, &error, "key", "token", nullptr);
			const QString r = p ? QString::fromUtf8(p) : QString();
			if (p)
				free(p);
			return r;
		}
	};
	Keyring& keyring()
	{
		static Keyring k;
		return k;
	}

	QWidget* mainWindow() { return static_cast<QWidget*>(host().data()._nppHandle); }

	void showMessage(const QString& text, QMessageBox::Icon icon)
	{
		QMessageBox box(icon, PLUGIN_NAME, text, QMessageBox::Ok, mainWindow());
		box.setObjectName(QStringLiteral("GitHubRepoViewerMessage"));
		box.exec();
	}

	// ---- HTTP (api.github.com) ----

	struct HttpResult
	{
		int status = 0;
		QByteArray body;
		QString err;
	};

	QString apiBase()
	{
		const QString env = qEnvironmentVariable("NPLX_GITHUBREPOVIEWER_API");
		return env.isEmpty() ? QStringLiteral("https://api.github.com") : (env.endsWith(QLatin1Char('/')) ? env.chopped(1) : env);
	}

	HttpResult httpRequest(const QByteArray& method, const QString& path, const QByteArray& body)
	{
		static QNetworkAccessManager* nam = new QNetworkAccessManager(qApp);
		QNetworkRequest request(QUrl(apiBase() + path));
		request.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("NppGitHubViewer/1.1"));
		request.setRawHeader("Accept", "application/vnd.github+json");
		request.setRawHeader("X-GitHub-Api-Version", "2022-11-28");
		if (!g_cfg.token.isEmpty())
			request.setRawHeader("Authorization", "Bearer " + g_cfg.token.toUtf8());
		if (method == "PUT")
			request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
		QApplication::setOverrideCursor(Qt::WaitCursor);
		QNetworkReply* reply = nam->sendCustomRequest(request, method, body);
		QEventLoop loop;
		QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
		loop.exec(QEventLoop::ExcludeUserInputEvents);
		QApplication::restoreOverrideCursor();
		HttpResult r;
		r.status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
		r.body = reply->readAll();
		if (r.status == 0)
			r.err = QStringLiteral("Request failed (%1)").arg(reply->errorString());
		reply->deleteLater();
		return r;
	}

	QString contentsPathFor(const QString& owner, const QString& repo, const QString& branch, const QString& path, bool withRef)
	{
		QString p = QStringLiteral("/repos/") + owner + QLatin1Char('/') + repo + QStringLiteral("/contents/") + path;
		if (withRef && !branch.isEmpty())
			p += QStringLiteral("?ref=") + branch;
		return p;
	}

	QString bodyStart(const HttpResult& r, int length) { return r.err.isEmpty() ? QString::fromUtf8(r.body.left(length)) : r.err; }

	// ---- config (token, filter, expanded) ----

	void initPaths()
	{
		const QString dir = QString::fromStdString(host().pluginsConfigDir());
		g_configFile = dir + QStringLiteral("/GitHubRepoViewer.ini");
		g_cacheDir = dir + QStringLiteral("/GitHubRepoViewerCache");
	}

	void loadConfig()
	{
		if (g_configLoaded)
			return;
		g_configLoaded = true;
		initPaths();
		g_cfg = Config();
		QFile f(g_configFile);
		if (!f.open(QIODevice::ReadOnly))
			return;
		for (const QByteArray& raw : f.readAll().split('\n'))
		{
			const qsizetype eq = raw.indexOf('=');
			if (eq < 0)
				continue;
			const QString key = QString::fromUtf8(raw.left(eq)).trimmed();
			const QString val = QString::fromUtf8(raw.mid(eq + 1)).trimmed();
			if (key == QLatin1String("token"))
				g_cfg.token = val == QLatin1String(kKeyringMarker) ? keyring().load() : val;
			else if (key == QLatin1String("filter"))
				g_lastFilter = val;
			else if (key == QLatin1String("expanded") && !val.isEmpty())
				g_expandedRepos.insert(val);
		}
	}

	QLineEdit* filterEdit();

	void saveConfig()
	{
		if (QLineEdit* filter = filterEdit())
			g_lastFilter = filter->text();
		QString token = g_cfg.token;
		if (!token.isEmpty() && keyring().save(token))
			token = QLatin1String(kKeyringMarker);
		else if (token.isEmpty())
			keyring().save(QString());
		QByteArray txt = "token=" + token.toUtf8() + "\n";
		txt += "filter=" + g_lastFilter.toUtf8() + "\n";
		for (const QString& e : g_expandedRepos)
			txt += "expanded=" + e.toUtf8() + "\n";
		QDir().mkpath(QFileInfo(g_configFile).absolutePath());
		QFile f(g_configFile);
		if (f.open(QIODevice::WriteOnly | QIODevice::Truncate))
			f.write(txt);
	}

	// ---- panel ----

	enum { IMG_REPO, IMG_DIR, IMG_FILE };

	class Panel : public QWidget
	{
	public:
		Panel()
		{
			setObjectName(QStringLiteral("GitHubRepoViewerPanel"));
			auto* layout = new QVBoxLayout(this);
			layout->setContentsMargins(4, 4, 4, 0);
			auto* top = new QHBoxLayout;
			filter = new QLineEdit;
			filter->setObjectName(QStringLiteral("githubFilter"));
			filter->setPlaceholderText(QStringLiteral("Filter repositories\u2026"));
			auto* refresh = new QPushButton(QStringLiteral("Refresh"));
			refresh->setObjectName(QStringLiteral("githubRefresh"));
			top->addWidget(filter, 1);
			top->addWidget(refresh);
			layout->addLayout(top);
			tree = new QTreeWidget;
			tree->setObjectName(QStringLiteral("githubTree"));
			tree->setHeaderHidden(true);
			tree->setExpandsOnDoubleClick(true);
			tree->setContextMenuPolicy(Qt::CustomContextMenu);
			tree->header()->setSectionResizeMode(QHeaderView::ResizeToContents);
			tree->header()->setStretchLastSection(false);
			layout->addWidget(tree, 1);

			connect(refresh, &QPushButton::clicked, this, [] { reloadRepos(); });
			connect(filter, &QLineEdit::textChanged, this, [this] {
				if (!suppressFilter)
					rebuildTree();
			});
			connect(tree, &QTreeWidget::itemExpanded, this, [this](QTreeWidgetItem* item) {
				NodeData* nd = node(item);
				if (!nd)
					return;
				if (nd->isDir && !nd->loaded)
				{
					nd->loaded = true;
					loadDirInto(item, *nd);
				}
				if (nd->isRepo)
				{
					g_expandedRepos.insert(nd->owner + QLatin1Char('/') + nd->repo);
					saveConfig();
				}
			});
			connect(tree, &QTreeWidget::itemCollapsed, this, [](QTreeWidgetItem* item) {
				NodeData* nd = node(item);
				if (nd && nd->isRepo)
				{
					g_expandedRepos.erase(nd->owner + QLatin1Char('/') + nd->repo);
					saveConfig();
				}
			});
			connect(tree, &QTreeWidget::itemDoubleClicked, this, [](QTreeWidgetItem* item) {
				NodeData* nd = node(item);
				if (nd && !nd->isDir)
					openFile(*nd);
			});
			connect(tree, &QTreeWidget::customContextMenuRequested, this, [this](const QPoint& pos) {
				QTreeWidgetItem* item = tree->itemAt(pos);
				if (!item)
					return;
				tree->setCurrentItem(item);
				showContextMenu(node(item), tree->viewport()->mapToGlobal(pos));
			});
		}

		static NodeData* node(QTreeWidgetItem* item)
		{
			return item ? reinterpret_cast<NodeData*>(item->data(0, Qt::UserRole).value<quintptr>()) : nullptr;
		}

		QTreeWidgetItem* insertItem(QTreeWidgetItem* parent, const QString& text, NodeData* nd, int image)
		{
			auto* item = parent ? new QTreeWidgetItem(parent) : new QTreeWidgetItem(tree);
			item->setText(0, text);
			item->setData(0, Qt::UserRole, QVariant::fromValue(reinterpret_cast<quintptr>(nd)));
			if (nd)
			{
				item->setToolTip(0, nd->isRepo ? nd->owner + QLatin1Char('/') + nd->repo : (nd->path.isEmpty() ? nd->name : nd->path));
				if (nd->isDir)
					item->setChildIndicatorPolicy(QTreeWidgetItem::ShowIndicator);
			}
			if (image >= 0)
			{
				static const QStyle::StandardPixmap icons[] = { QStyle::SP_DriveNetIcon, QStyle::SP_DirIcon, QStyle::SP_FileIcon };
				item->setIcon(0, style()->standardIcon(icons[image]));
			}
			return item;
		}

		void clearTree()
		{
			tree->clear();
			g_nodes.clear();
		}

		void loadDirInto(QTreeWidgetItem* parent, const NodeData& dir)
		{
			const HttpResult r = httpRequest("GET", contentsPathFor(dir.owner, dir.repo, dir.branch, dir.path, true), {});
			if (r.status != 200)
			{
				showMessage(QStringLiteral("Could not load folder.\n\nStatus: %1\n%2").arg(r.status).arg(bodyStart(r, 300)), QMessageBox::Warning);
				return;
			}
			QJsonParseError error {};
			const QJsonDocument doc = QJsonDocument::fromJson(r.body, &error);
			if (error.error != QJsonParseError::NoError)
			{
				showMessage(QStringLiteral("Failed to parse GitHub response."), QMessageBox::Warning);
				return;
			}
			if (!doc.isArray())
				return;
			struct E
			{
				QString name, path, type;
			};
			std::vector<E> items;
			for (const QJsonValue& v : doc.array())
			{
				const QJsonObject o = v.toObject();
				items.push_back({ o.value(QLatin1String("name")).toString(), o.value(QLatin1String("path")).toString(), o.value(QLatin1String("type")).toString() });
			}
			std::sort(items.begin(), items.end(), [](const E& a, const E& b) {
				const bool ad = a.type == QLatin1String("dir"), bd = b.type == QLatin1String("dir");
				if (ad != bd)
					return ad;
				return a.name.toLower().toStdString() < b.name.toLower().toStdString();
			});
			for (const E& e : items)
			{
				auto nd = std::make_unique<NodeData>(NodeData { dir.owner, dir.repo, dir.branch, e.path, e.name, e.type == QLatin1String("dir"), false, false });
				insertItem(parent, e.name, nd.get(), nd->isDir ? IMG_DIR : IMG_FILE);
				g_nodes.push_back(std::move(nd));
			}
			if (items.empty())
				parent->setChildIndicatorPolicy(QTreeWidgetItem::DontShowIndicatorWhenChildless);
		}

		void rebuildTree()
		{
			clearTree();
			const QString filterText = filter->text().toLower().trimmed();
			int shown = 0;
			for (const RepoInfo& ri : g_allRepos)
			{
				if (!filterText.isEmpty() && !ri.fullName.toLower().contains(filterText))
					continue;
				auto nd = std::make_unique<NodeData>(NodeData { ri.owner, ri.repo, ri.defaultBranch, QString(), ri.fullName, true, true, false });
				insertItem(nullptr, ri.fullName, nd.get(), IMG_REPO);
				g_nodes.push_back(std::move(nd));
				++shown;
			}
			if (shown == 0)
			{
				insertItem(nullptr, g_allRepos.empty() ? QStringLiteral("(no repositories - click Refresh or check token)") : QStringLiteral("(no repositories match the filter)"),
					nullptr, -1);
				return;
			}
			// re-expand the repositories that were open last time
			if (!g_expandedRepos.empty())
				for (int i = 0; i < tree->topLevelItemCount(); i++)
				{
					QTreeWidgetItem* item = tree->topLevelItem(i);
					NodeData* nd = node(item);
					if (nd && nd->isRepo && g_expandedRepos.count(nd->owner + QLatin1Char('/') + nd->repo))
						item->setExpanded(true);
				}
		}

		void setFilterQuietly(const QString& text)
		{
			suppressFilter = true;
			filter->setText(text);
			suppressFilter = false;
		}

		static void reloadRepos();
		static void openFile(const NodeData& nd);
		static void showContextMenu(NodeData* nd, const QPoint& globalPos);

		QLineEdit* filter {};
		QTreeWidget* tree {};
		bool suppressFilter = false;
	};

	QPointer<Panel> g_panel;
	bool g_registered = false;
	bool g_visible = false;

	QLineEdit* filterEdit() { return g_panel ? g_panel->filter : nullptr; }

	// every repository the token can access
	void fetchRepos()
	{
		g_allRepos.clear();
		for (int page = 1; page <= 20; ++page)
		{
			const HttpResult r = httpRequest("GET",
				QStringLiteral("/user/repos?per_page=100&sort=full_name&affiliation=owner,collaborator,organization_member&page=%1").arg(page), {});
			if (r.status != 200)
			{
				if (page == 1)
					showMessage(QStringLiteral("Could not list repositories.\n\nStatus: %1\n%2\n\nCheck your token in Settings.").arg(r.status).arg(bodyStart(r, 300)),
						QMessageBox::Warning);
				break;
			}
			const QJsonDocument doc = QJsonDocument::fromJson(r.body);
			if (!doc.isArray() || doc.array().isEmpty())
				break;
			const QJsonArray arr = doc.array();
			for (const QJsonValue& v : arr)
			{
				const QJsonObject it = v.toObject();
				RepoInfo ri;
				ri.fullName = it.value(QLatin1String("full_name")).toString();
				ri.repo = it.value(QLatin1String("name")).toString();
				ri.defaultBranch = it.value(QLatin1String("default_branch")).toString();
				ri.owner = it.value(QLatin1String("owner")).toObject().value(QLatin1String("login")).toString();
				if (ri.fullName.isEmpty() && !ri.owner.isEmpty())
					ri.fullName = ri.owner + QLatin1Char('/') + ri.repo;
				if (!ri.owner.isEmpty() && !ri.repo.isEmpty())
					g_allRepos.push_back(ri);
			}
			if (arr.size() < 100)
				break;
		}
		std::sort(g_allRepos.begin(), g_allRepos.end(),
			[](const RepoInfo& a, const RepoInfo& b) { return a.fullName.toLower().toStdString() < b.fullName.toLower().toStdString(); });
	}

	void Panel::reloadRepos()
	{
		if (g_cfg.token.isEmpty())
		{
			showMessage(QStringLiteral("Please set your GitHub Personal Access Token first:\nPlugins -> GitHub Repo Viewer -> Settings."), QMessageBox::Information);
			return;
		}
		fetchRepos();
		if (g_panel)
			g_panel->rebuildTree();
	}

	void Panel::openFile(const NodeData& nd)
	{
		const HttpResult r = httpRequest("GET", contentsPathFor(nd.owner, nd.repo, nd.branch, nd.path, true), {});
		if (r.status != 200)
		{
			showMessage(QStringLiteral("Could not fetch file (status %1).").arg(r.status), QMessageBox::Warning);
			return;
		}
		QJsonParseError error {};
		const QJsonObject j = QJsonDocument::fromJson(r.body, &error).object();
		if (error.error != QJsonParseError::NoError)
		{
			showMessage(QStringLiteral("Failed to parse file response."), QMessageBox::Warning);
			return;
		}
		const QString enc = j.value(QLatin1String("encoding")).toString();
		const QString content = j.value(QLatin1String("content")).toString();
		const QString sha = j.value(QLatin1String("sha")).toString();
		if (enc != QLatin1String("base64") || content.isEmpty())
		{
			showMessage(QStringLiteral("This file cannot be opened (larger than 1 MB or binary).\nOnly text files up to 1 MB are supported."), QMessageBox::Information);
			return;
		}
		const QByteArray bytes = QByteArray::fromBase64(content.toLatin1());
		const QString branchDir = nd.branch.isEmpty() ? QStringLiteral("_default") : nd.branch;
		const QString local = QDir::cleanPath(g_cacheDir + QLatin1Char('/') + nd.owner + QLatin1Char('/') + nd.repo + QLatin1Char('/') + branchDir + QLatin1Char('/') + nd.path);
		QDir().mkpath(QFileInfo(local).absolutePath());
		QFile f(local);
		if (f.open(QIODevice::WriteOnly | QIODevice::Truncate))
		{
			f.write(bytes);
			f.close();
		}
		// a copy already open is reloaded from the new download
		g_openFiles[local] = FileMapping { nd.owner, nd.repo, nd.branch, nd.path, sha };
		host().npp(NPPM_DOOPEN_UTF8, 0, reinterpret_cast<LPARAM>(local.toUtf8().constData()));
	}

	void copyToClipboard(const QString& s) { QApplication::clipboard()->setText(s); }

	QString nodeRawUrl(const NodeData& nd)
	{
		const QString b = nd.branch.isEmpty() ? QStringLiteral("HEAD") : nd.branch;
		return QStringLiteral("https://raw.githubusercontent.com/") + nd.owner + QLatin1Char('/') + nd.repo + QLatin1Char('/') + b + QLatin1Char('/') + nd.path;
	}

	QString nodeWebUrl(const NodeData& nd)
	{
		if (nd.isRepo || nd.path.isEmpty())
			return QStringLiteral("https://github.com/") + nd.owner + QLatin1Char('/') + nd.repo;
		const QString b = nd.branch.isEmpty() ? QStringLiteral("HEAD") : nd.branch;
		return QStringLiteral("https://github.com/") + nd.owner + QLatin1Char('/') + nd.repo + QStringLiteral("/tree/") + b + QLatin1Char('/') + nd.path;
	}

	void Panel::showContextMenu(NodeData* nd, const QPoint& globalPos)
	{
		if (!nd)
			return;
		QMenu menu(g_panel);
		menu.setObjectName(QStringLiteral("githubContextMenu"));
		QAction* open = nd->isDir ? nullptr : menu.addAction(QStringLiteral("Open"));
		QAction* copyName = menu.addAction(nd->isRepo ? QStringLiteral("Copy repo name") : QStringLiteral("Copy path"));
		QAction* copyUrl = menu.addAction(nd->isDir ? QStringLiteral("Copy GitHub URL") : QStringLiteral("Copy raw URL"));
		QAction* chosen = menu.exec(globalPos);
		const NodeData copy = *nd; // the tree may be rebuilt meanwhile
		if (chosen && chosen == open)
			openFile(copy);
		else if (chosen == copyName)
			copyToClipboard(copy.isRepo ? copy.owner + QLatin1Char('/') + copy.repo : copy.path);
		else if (chosen == copyUrl)
			copyToClipboard(copy.isDir ? nodeWebUrl(copy) : nodeRawUrl(copy));
	}

	// ---- push on save ----

	void handleSaved(UINT_PTR bufferId)
	{
		if (g_openFiles.empty())
			return;
		const QString path = QString::fromStdString(host().pathOfBuffer(bufferId));
		auto it = g_openFiles.find(path);
		if (it == g_openFiles.end())
			return;
		FileMapping& fm = it->second;
		QFile f(path);
		QByteArray bytes;
		if (f.open(QIODevice::ReadOnly))
			bytes = f.readAll();
		QJsonObject body;
		body.insert(QStringLiteral("message"), QStringLiteral("Update ") + fm.path + QStringLiteral(" via NotePadLX GitHub Repo Viewer"));
		body.insert(QStringLiteral("content"), QString::fromLatin1(bytes.toBase64()));
		body.insert(QStringLiteral("sha"), fm.sha);
		if (!fm.branch.isEmpty())
			body.insert(QStringLiteral("branch"), fm.branch);
		const HttpResult r = httpRequest("PUT", contentsPathFor(fm.owner, fm.repo, fm.branch, fm.path, false), QJsonDocument(body).toJson(QJsonDocument::Compact));
		if (r.status == 200 || r.status == 201)
		{
			const QJsonObject j = QJsonDocument::fromJson(r.body).object();
			const QString sha = j.value(QLatin1String("content")).toObject().value(QLatin1String("sha")).toString();
			if (!sha.isEmpty())
				fm.sha = sha;
			showMessage(QStringLiteral("Pushed to %1:\n%2").arg(fm.owner + QLatin1Char('/') + fm.repo, fm.path), QMessageBox::Information);
		}
		else
			showMessage(QStringLiteral("Push failed (status %1).\n\n%2").arg(r.status).arg(bodyStart(r, 400)), QMessageBox::Critical);
	}

	// ---- dock ----

	void createPanel()
	{
		g_panel = new Panel;
	}

	void toggleDock()
	{
		loadConfig();
		if (!g_panel)
			createPanel();
		if (!g_registered)
		{
			static DockedWidgetData data;
			data.hClient = g_panel.data();
			data.pszName = "GitHub Repo Viewer";
			data.dlgID = CMD_TOGGLE;
			data.uMask = DWS_DF_CONT_LEFT;
			data.pszModuleName = "GitHubRepoViewer.so";
			host().npp(NPPM_DMMREGASDCKDLG, 0, reinterpret_cast<LPARAM>(&data));
			g_registered = true;
			g_visible = true;
			host().npp(NPPM_DMMSHOW, 0, reinterpret_cast<LPARAM>(g_panel.data()));
			if (!g_lastFilter.isEmpty())
				g_panel->setFilterQuietly(g_lastFilter);
			if (!g_cfg.token.isEmpty())
				Panel::reloadRepos();
		}
		else
		{
			// the dock may have been closed by its title bar
			g_visible = !g_panel->isVisible();
			host().npp(g_visible ? NPPM_DMMSHOW : NPPM_DMMHIDE, 0, reinterpret_cast<LPARAM>(g_panel.data()));
		}
		host().setMenuCheck(g_funcItems[CMD_TOGGLE], g_visible);
	}

	// ---- settings (token only) ----

	void cmdSettings()
	{
		loadConfig();
		QDialog dialog(mainWindow());
		dialog.setObjectName(QStringLiteral("GitHubRepoViewerSettings"));
		dialog.setWindowTitle(QStringLiteral("GitHub Repo Viewer - Settings"));
		auto* layout = new QVBoxLayout(&dialog);
		layout->addWidget(new QLabel(QStringLiteral("GitHub Personal Access Token:")));
		auto* token = new QLineEdit(g_cfg.token);
		token->setObjectName(QStringLiteral("githubToken"));
		token->setEchoMode(QLineEdit::Password);
		token->setMinimumWidth(420);
		layout->addWidget(token);
		layout->addSpacing(8);
		layout->addWidget(new QLabel(QStringLiteral("The panel lists every repository this token can access.")));
		layout->addWidget(new QLabel(QStringLiteral("Create a token at github.com/settings/tokens")));
		layout->addWidget(new QLabel(QStringLiteral("Classic: enable the 'repo' scope.")));
		layout->addWidget(new QLabel(QStringLiteral("Fine-grained: 'Contents' Read and Write on the repos you want.")));
		auto* buttons = new QDialogButtonBox;
		QPushButton* save = buttons->addButton(QStringLiteral("Save"), QDialogButtonBox::AcceptRole);
		save->setObjectName(QStringLiteral("saveButton"));
		save->setDefault(true);
		QPushButton* cancel = buttons->addButton(QStringLiteral("Cancel"), QDialogButtonBox::RejectRole);
		cancel->setObjectName(QStringLiteral("cancelButton"));
		QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
		QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
		layout->addWidget(buttons);
		if (dialog.exec() != QDialog::Accepted)
			return;
		g_cfg.token = token->text().trimmed();
		saveConfig();
		if (g_registered && g_visible)
			Panel::reloadRepos();
	}

	void cmdToggle() { toggleDock(); }

	void cmdLoad()
	{
		if (!g_panel || !g_panel->isVisible())
			toggleDock();
		Panel::reloadRepos();
	}

	void cmdAbout()
	{
		nplx::showAbout(NPLX_PORT_INFO, "Lists every repository your token can access in a docked tree.\nExpand a repo to browse its files, double-click a file to open it, and save (Ctrl+S) to push your changes back to GitHub.\nSet your Personal Access Token in Settings.");
	}

	struct Init
	{
		Init()
		{
			nplx::setItemName(g_funcItems[CMD_TOGGLE], "Show GitHub Panel");
			g_funcItems[CMD_TOGGLE]._pFunc = cmdToggle;
			nplx::setItemName(g_funcItems[CMD_LOAD], "Refresh Repositories");
			g_funcItems[CMD_LOAD]._pFunc = cmdLoad;
			nplx::setItemName(g_funcItems[CMD_SETTINGS], "Settings (Token)...");
			g_funcItems[CMD_SETTINGS]._pFunc = cmdSettings;
			nplx::setItemName(g_funcItems[CMD_ABOUT], "About");
			g_funcItems[CMD_ABOUT]._pFunc = cmdAbout;
		}
	} init;

	void notify(SCNotification* n)
	{
		switch (n->nmhdr.code)
		{
			case NPPN_READY:
				loadConfig();
				break;
			case NPPN_FILESAVED:
				handleSaved(static_cast<UINT_PTR>(n->nmhdr.idFrom));
				break;
			case NPPN_SHUTDOWN:
				if (g_configLoaded)
					saveConfig();
				break;
			default:
				break;
		}
	}

	LRESULT message(UINT, WPARAM, LPARAM) { return TRUE; }
}

NPLX_PLUGIN_ENTRY_POINTS("GitHub Repo Viewer", g_funcItems, NB_FUNC, notify, message)
