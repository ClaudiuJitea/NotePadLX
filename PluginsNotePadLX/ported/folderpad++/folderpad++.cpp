// folderpad++ 1.3.4 - organize the open documents by folder, in a docked panel
// GPL-3.0-or-later (see LICENSE)
//
// Upstream: src/plugin.cpp and src/model.h, rewritten with Qt widgets. A panel on the left with one tab per added
// folder, plus "Other" (open files outside the folders) and "Unsaved" (new documents never saved); each tab lists its
// open documents (relative to the folder) with the number in the tab title. Folders are never scanned: only the open
// documents are grouped, a file goes to its deepest folder, a document open in both views is listed once.
//  - a click (or Enter / Space) on a row activates the document, a right click on a row closes it;
//  - switching tabs activates the document of that tab used last in this session (else the first one);
//  - a right click on a folder tab (or Shift+F10) opens a file picker in that folder, a double click opens the folder
//    in the file manager;
//  - Add folder... / Remove tab (removing never closes a document); Settings: Follow Notepad++ / English / 简体中文;
//  - folderpad++.ini keeps the language, the panel visibility and the folder list, with upstream's keys.
//
// NPLX: paths are compared case-sensitively and normalized lexically with QDir::cleanPath (upstream: Windows' case
//       insensitive comparison, drive letters and UNC prefixes).
// NPLX: folderpad++.ini is written as UTF-8 by the plugin kit (upstream: UTF-16 with a BOM through a temporary file),
//       with the same [Settings] Language/Visible/Count and [Folders] 0..n-1 keys.
// NPLX: the tab bar scrolls when the tabs do not fit (upstream: a multi-line Win32 tab control); the folder opens in
//       the desktop's file manager (QDesktopServices) instead of Explorer; the pickers are Qt's file dialogs.

#include "NplxPluginKit.h"
#include "PluginDockingQt.h"

#include <QContextMenuEvent>
#include <QDesktopServices>
#include <QDir>
#include <QDockWidget>
#include <QEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QListWidget>
#include <QMouseEvent>
#include <QPointer>
#include <QPushButton>
#include <QTabBar>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>

#include <algorithm>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "menuCmdID.h"

using nplx::host;

namespace
{
	constexpr const char* kVersion = "1.3.4";
	constexpr int kOtherGroup = -1;
	constexpr int kUnsavedGroup = -2;

	// ---------------------------------------------------------------------------------------------------------------
	// upstream model.h

	bool absolutePath(const QString& p) { return p.startsWith(QLatin1Char('/')); }

	// lexical normalization only: never resolve links or touch the disk
	QString normalize(const QString& p)
	{
		if (!absolutePath(p))
			return {};
		QString full = QDir::cleanPath(p);
		while (full.size() > 1 && full.endsWith(QLatin1Char('/')))
			full.chop(1);
		return full;
	}

	int owner(const QString& file, const std::vector<QString>& folders)
	{
		const QString path = normalize(file);
		int best = kOtherGroup;
		qsizetype length = 0;
		for (size_t i = 0; i < folders.size(); ++i)
		{
			const QString& root = folders[i];
			if (root.isEmpty() || path.size() <= root.size() || root.size() <= length)
				continue;
			if (path.startsWith(root) && (root.endsWith(QLatin1Char('/')) || path[root.size()] == QLatin1Char('/')))
			{
				best = static_cast<int>(i);
				length = root.size();
			}
		}
		return best;
	}

	// the host gives a bare name for a document that has never been saved
	int documentGroup(const QString& path, const std::vector<QString>& folders) { return absolutePath(path) ? owner(path, folders) : kUnsavedGroup; }

	QString leaf(const QString& p)
	{
		const qsizetype pos = p.lastIndexOf(QLatin1Char('/'));
		return pos < 0 || pos + 1 == p.size() ? p : p.mid(pos + 1);
	}

	// ---------------------------------------------------------------------------------------------------------------
	// State

	FuncItem g_funcs[4];
	std::vector<QString> g_folders;
	struct Document
	{
		UINT_PTR id;
		QString path;
		int group;
	};
	std::vector<Document> g_documents;
	std::vector<UINT_PTR> g_rows;
	std::unordered_map<UINT_PTR, size_t> g_activationOrder;
	size_t g_activationSequence = 0;
	enum class TabSelection
	{
		Keep,
		FollowActive,
		RestoreDocument
	};
	int g_language = 0; // 0: host, 1: English, 2: Chinese
	bool g_chinese = false, g_visible = true, g_ready = false, g_rebuilding = false, g_followPending = false;
	bool g_reloadDocumentsPending = false, g_closingDocument = false;

	QString tx(const char* en, const char* zh) { return QString::fromUtf8(g_chinese ? zh : en); }
	QWidget* mainWindow() { return static_cast<QWidget*>(host().data()._nppHandle); }

	class Panel;
	QPointer<Panel> g_panel;

	void error(const char* en, const char* zh) { nplx::messageBox("folderpad++", tx(en, zh).toStdString(), true); }

	void detectLanguage()
	{
		const int length = static_cast<int>(host().npp(NPPM_GETNATIVELANGFILENAME, 0, 0));
		std::string name(static_cast<size_t>(std::max(0, length)) + 1, '\0');
		if (length > 0)
			host().npp(NPPM_GETNATIVELANGFILENAME, name.size(), reinterpret_cast<LPARAM>(name.data()));
		const QString file = QString::fromUtf8(name.c_str());
		g_chinese = g_language == 2 || (g_language == 0 && file.contains(QLatin1String("chinese"), Qt::CaseInsensitive));
	}

	bool save()
	{
		nplx::Settings ini("folderpad++");
		ini.setInt("Settings", "Language", g_language);
		ini.setInt("Settings", "Visible", g_visible ? 1 : 0);
		ini.setInt("Settings", "Count", static_cast<int>(g_folders.size()));
		for (size_t i = 0; i < g_folders.size(); ++i)
			ini.set("Folders", std::to_string(i), g_folders[i].toStdString());
		if (!ini.save())
		{
			error("Cannot save folderpad++ settings.", "无法保存 folderpad++ 设置。");
			return false;
		}
		return true;
	}

	void load()
	{
		QDir().mkpath(QString::fromStdString(host().pluginsConfigDir()));
		nplx::Settings ini("folderpad++");
		ini.load();
		g_language = ini.getInt("Settings", "Language", 0);
		if (g_language < 0 || g_language > 2)
			g_language = 0;
		g_visible = ini.getInt("Settings", "Visible", 1) != 0;
		const int count = std::min(4096, ini.getInt("Settings", "Count", 0));
		g_folders.clear();
		for (int i = 0; i < count; ++i)
		{
			const QString p = normalize(QString::fromStdString(ini.get("Folders", std::to_string(i), "")));
			if (!p.isEmpty() && std::find(g_folders.begin(), g_folders.end(), p) == g_folders.end())
				g_folders.push_back(p);
		}
	}

	int groupForTab(int index)
	{
		const int folderCount = static_cast<int>(g_folders.size());
		if (index >= 0 && index < folderCount)
			return index;
		return index == folderCount + 1 ? kUnsavedGroup : kOtherGroup;
	}

	int tabForGroup(int group)
	{
		const int folderCount = static_cast<int>(g_folders.size());
		if (group >= 0 && group < folderCount)
			return group;
		return folderCount + (group == kUnsavedGroup ? 1 : 0);
	}

	QString pathOf(UINT_PTR id) { return QString::fromStdString(host().pathOfBuffer(id)); }

	std::vector<UINT_PTR> openBufferIds()
	{
		std::vector<UINT_PTR> ids;
		std::unordered_set<UINT_PTR> seen;
		const NppData& d = host().data();
		for (int view = 0; view < 2; ++view)
		{
			// the hidden second view still owns a placeholder "new 1" buffer
			auto* sci = static_cast<QWidget*>(view == 0 ? d._scintillaMainHandle : d._scintillaSecondHandle);
			if (!sci || !sci->isVisibleTo(mainWindow()))
				continue;
			const int count = static_cast<int>(host().npp(NPPM_GETNBOPENFILES, 0, view + 1));
			for (int i = 0; i < count; ++i)
			{
				const auto id = static_cast<UINT_PTR>(host().npp(NPPM_GETBUFFERIDFROMPOS, static_cast<WPARAM>(i), view));
				if (id && seen.insert(id).second)
					ids.push_back(id);
			}
		}
		return ids;
	}

	void rememberActivation(UINT_PTR id)
	{
		if (id)
			g_activationOrder[id] = ++g_activationSequence;
	}

	void queueRefresh(bool follow, bool reloadDocuments = true);

	bool activateDocument(UINT_PTR id)
	{
		const LRESULT view = host().npp(NPPM_GETCURRENTVIEW);
		const auto position = static_cast<int>(host().npp(NPPM_GETPOSFROMBUFFERID, id, view));
		if (position < 0)
		{
			queueRefresh(true);
			return false;
		}
		// the view is in the high two bits of the position
		host().npp(NPPM_ACTIVATEDOC, static_cast<WPARAM>(position >> 30), position & 0x3fffffff);
		return static_cast<UINT_PTR>(host().npp(NPPM_GETCURRENTBUFFERID)) == id;
	}

	void openFiles(const QString& folder);
	void addFolder();
	void showPanel();

	// ---------------------------------------------------------------------------------------------------------------
	// The panel (upstream dialogProc and its controls)

	class Panel : public QWidget
	{
	public:
		Panel()
		{
			setObjectName(QStringLiteral("folderpadPanel"));
			auto* layout = new QVBoxLayout(this);
			layout->setContentsMargins(6, 6, 6, 6);
			auto* buttons = new QHBoxLayout;
			m_add = new QPushButton;
			m_add->setObjectName(QStringLiteral("folderpadAdd"));
			m_remove = new QPushButton;
			m_remove->setObjectName(QStringLiteral("folderpadRemove"));
			buttons->addWidget(m_add);
			buttons->addWidget(m_remove);
			layout->addLayout(buttons);
			m_tabs = new QTabBar;
			m_tabs->setObjectName(QStringLiteral("folderpadTabs"));
			m_tabs->setExpanding(false);
			m_tabs->setUsesScrollButtons(true);
			m_tabs->setElideMode(Qt::ElideNone);
			m_tabs->setContextMenuPolicy(Qt::DefaultContextMenu);
			m_tabs->installEventFilter(this);
			layout->addWidget(m_tabs);
			m_path = new QLabel;
			m_path->setObjectName(QStringLiteral("folderpadPath"));
			m_path->setMinimumWidth(1);
			layout->addWidget(m_path);
			m_files = new QListWidget;
			m_files->setObjectName(QStringLiteral("folderpadFiles"));
			m_files->setSelectionMode(QAbstractItemView::SingleSelection);
			m_files->setContextMenuPolicy(Qt::PreventContextMenu);
			m_files->viewport()->installEventFilter(this);
			m_files->installEventFilter(this);
			layout->addWidget(m_files, 1);
			m_empty = new QLabel(m_files->viewport());
			m_empty->setObjectName(QStringLiteral("folderpadEmpty"));
			m_empty->setAlignment(Qt::AlignHCenter | Qt::AlignTop);
			m_empty->setWordWrap(true);
			m_empty->setAttribute(Qt::WA_TransparentForMouseEvents);

			m_timer.setSingleShot(true);
			m_timer.setInterval(30);
			connect(&m_timer, &QTimer::timeout, this, [this] {
				const bool follow = g_followPending, reloadDocuments = g_reloadDocumentsPending;
				g_followPending = g_reloadDocumentsPending = false;
				refresh(follow ? TabSelection::FollowActive : TabSelection::Keep, reloadDocuments);
			});
			connect(m_add, &QPushButton::clicked, this, [] { addFolder(); });
			connect(m_remove, &QPushButton::clicked, this, [this] {
				const int group = selectedGroup();
				if (group >= 0)
				{
					g_folders.erase(g_folders.begin() + group);
					save();
					refresh(TabSelection::FollowActive);
				}
			});
			connect(m_tabs, &QTabBar::currentChanged, this, [this](int) {
				if (m_settingTabs)
					return;
				// the user's selection takes precedence over a pending follow, but still needs fresh documents
				m_timer.stop();
				const bool reloadDocuments = g_reloadDocumentsPending;
				g_followPending = g_reloadDocumentsPending = false;
				refresh(TabSelection::RestoreDocument, reloadDocuments);
			});
			connect(m_files, &QListWidget::itemClicked, this, [this] { activateRow(); });
			connect(m_files, &QListWidget::itemActivated, this, [this] { activateRow(); });
		}

		void queueRefresh() { m_timer.start(); }
		void stopTimer() { m_timer.stop(); }

		int selectedGroup() const { return groupForTab(m_tabs->currentIndex()); }

		void translate()
		{
			detectLanguage();
			m_add->setText(tx("Add folder...", "添加文件夹…"));
			m_remove->setText(tx("Remove tab", "移除标签"));
			refresh(TabSelection::Keep);
		}

		void selectActiveRow(UINT_PTR active)
		{
			const auto match = std::find(g_rows.begin(), g_rows.end(), active);
			if (match != g_rows.end())
			{
				const int row = static_cast<int>(match - g_rows.begin());
				if (m_files->currentRow() != row || !m_files->item(row)->isSelected())
					m_files->setCurrentRow(row);
				return;
			}
			m_files->clearSelection();
			m_files->setCurrentRow(-1);
		}

		void renderRows(UINT_PTR active)
		{
			g_rebuilding = true;
			m_files->clear();
			g_rows.clear();
			const int group = selectedGroup();
			for (const Document& d : g_documents)
			{
				if (d.group != group)
					continue;
				QString label = d.path;
				if (group >= 0)
				{
					const QString normalized = normalize(d.path);
					qsizetype start = g_folders[static_cast<size_t>(group)].size();
					if (start < normalized.size() && normalized[start] == QLatin1Char('/'))
						++start;
					label = normalized.mid(start);
				}
				auto* item = new QListWidgetItem(label);
				item->setToolTip(d.path);
				m_files->addItem(item);
				g_rows.push_back(d.id);
			}
			selectActiveRow(active);
			QString description;
			if (group >= 0)
				description = g_folders[static_cast<size_t>(group)];
			else if (group == kUnsavedGroup)
				description = tx("New documents that have never been saved", "尚未首次保存的新建文档");
			else
				description = tx("Open files outside added folders", "未归属已添加文件夹的文件");
			m_path->setText(m_path->fontMetrics().elidedText(description, Qt::ElideMiddle, std::max(30, m_path->width())));
			m_path->setToolTip(description);
			m_empty->setText(tx("No open documents in this tab.", "此标签中没有已打开的文档。"));
			m_remove->setEnabled(group >= 0);
			m_empty->setGeometry(10, 10, std::max(1, m_files->viewport()->width() - 20), m_empty->sizeHint().height() * 3);
			m_empty->setVisible(g_rows.empty());
			g_rebuilding = false;
		}

		void renderRows() { renderRows(static_cast<UINT_PTR>(host().npp(NPPM_GETCURRENTBUFFERID))); }

		UINT_PTR restoreTabDocument(int group, UINT_PTR active)
		{
			UINT_PTR target = 0;
			size_t latest = 0;
			for (const Document& document : g_documents)
			{
				if (document.group != group)
					continue;
				if (document.id == active)
					return active;
				const auto entry = g_activationOrder.find(document.id);
				const size_t order = entry != g_activationOrder.end() ? entry->second : 0;
				if (!target || order > latest)
				{
					target = document.id;
					latest = order;
				}
			}
			return target && activateDocument(target) ? target : active;
		}

		void setCurrentTab(int index)
		{
			m_settingTabs = true;
			m_tabs->setCurrentIndex(index);
			m_settingTabs = false;
		}

		void refresh(TabSelection selection, bool reloadDocuments = true)
		{
			int selected = selectedGroup();
			const std::vector<UINT_PTR> ids = openBufferIds();
			// view changes can arrive as activation alone: check the buffer order before reusing the document list
			const bool rebuild = reloadDocuments || m_tabs->count() == 0
				|| !std::equal(ids.begin(), ids.end(), g_documents.begin(), g_documents.end(), [](UINT_PTR id, const Document& d) { return id == d.id; });
			if (rebuild)
			{
				g_documents.clear();
				for (UINT_PTR id : ids)
				{
					const QString p = pathOf(id);
					if (p.isEmpty())
						continue;
					g_documents.push_back({id, p, documentGroup(p, g_folders)});
				}
			}
			auto active = static_cast<UINT_PTR>(host().npp(NPPM_GETCURRENTBUFFERID));
			if (selection == TabSelection::FollowActive)
			{
				for (const Document& d : g_documents)
					if (d.id == active)
						selected = d.group;
			}
			else if (selection == TabSelection::RestoreDocument)
				active = restoreTabDocument(selected, active);
			const int index = tabForGroup(selected);
			if (!rebuild)
			{
				if (selection != TabSelection::RestoreDocument && index == m_tabs->currentIndex())
					selectActiveRow(active);
				else
				{
					setCurrentTab(index);
					renderRows(active);
				}
				return;
			}
			m_settingTabs = true;
			while (m_tabs->count())
				m_tabs->removeTab(0);
			for (int i = 0; i <= tabForGroup(kUnsavedGroup); ++i)
			{
				const int group = groupForTab(i);
				const auto count = std::count_if(g_documents.begin(), g_documents.end(), [group](const Document& d) { return d.group == group; });
				QString label;
				if (group >= 0)
					label = leaf(g_folders[static_cast<size_t>(group)]);
				else if (group == kUnsavedGroup)
					label = tx("Unsaved", "未保存");
				else
					label = tx("Other", "其它");
				label += QStringLiteral(" (%1)").arg(count);
				m_tabs->addTab(label);
				if (group >= 0)
					m_tabs->setTabToolTip(i, g_folders[static_cast<size_t>(group)]);
			}
			m_tabs->setCurrentIndex(index);
			m_settingTabs = false;
			renderRows(active);
		}

		void activateRow()
		{
			if (g_rebuilding)
				return;
			const int row = m_files->currentRow();
			if (row < 0 || row >= static_cast<int>(g_rows.size()))
				return;
			activateDocument(g_rows[static_cast<size_t>(row)]);
		}

		void selectTab(int index)
		{
			setCurrentTab(index);
			renderRows();
		}

	protected:
		bool eventFilter(QObject* o, QEvent* e) override
		{
			if (o == m_tabs)
			{
				if (e->type() == QEvent::MouseButtonDblClick)
				{
					const int index = m_tabs->tabAt(static_cast<QMouseEvent*>(e)->position().toPoint());
					if (index >= 0 && index < static_cast<int>(g_folders.size()))
					{
						// copy the hit folder: the selected tab may differ
						const QString folder = g_folders[static_cast<size_t>(index)];
						if (!QDesktopServices::openUrl(QUrl::fromLocalFile(folder)))
							error("Cannot open this folder in File Explorer. Check that the folder is accessible.", "无法在资源管理器中打开此文件夹，请检查目录是否可访问。");
					}
					return true;
				}
				if (e->type() == QEvent::ContextMenu)
				{
					auto* ce = static_cast<QContextMenuEvent*>(e);
					const int index = ce->reason() == QContextMenuEvent::Keyboard ? m_tabs->currentIndex() : m_tabs->tabAt(ce->pos());
					if (index >= 0 && index <= static_cast<int>(g_folders.size()))
					{
						const QString folder = index < static_cast<int>(g_folders.size()) ? g_folders[static_cast<size_t>(index)] : QString();
						selectTab(index);
						openFiles(folder);
					}
					return true;
				}
			}
			else if (o == m_files->viewport() && e->type() == QEvent::MouseButtonRelease && static_cast<QMouseEvent*>(e)->button() == Qt::RightButton)
			{
				// a right click on a row closes its document, after the mouse handling (a save prompt may follow)
				const QModelIndex index = m_files->indexAt(static_cast<QMouseEvent*>(e)->position().toPoint());
				if (index.isValid() && index.row() < static_cast<int>(g_rows.size()))
				{
					const UINT_PTR id = g_rows[static_cast<size_t>(index.row())];
					QTimer::singleShot(0, this, [id] {
						if (g_closingDocument)
							return;
						g_closingDocument = true;
						if (activateDocument(id))
							host().npp(NPPM_MENUCOMMAND, 0, IDM_FILE_CLOSE);
						g_closingDocument = false;
					});
				}
				return true;
			}
			else if (o == m_files->viewport() && (e->type() == QEvent::MouseButtonPress || e->type() == QEvent::MouseButtonDblClick)
				&& static_cast<QMouseEvent*>(e)->button() == Qt::RightButton)
				return true;
			else if (o == m_files && e->type() == QEvent::KeyPress)
			{
				const int key = static_cast<QKeyEvent*>(e)->key();
				if (key == Qt::Key_Space)
				{
					activateRow();
					return true;
				}
			}
			return QWidget::eventFilter(o, e);
		}

		void resizeEvent(QResizeEvent* e) override
		{
			QWidget::resizeEvent(e);
			if (!m_path->toolTip().isEmpty())
				m_path->setText(m_path->fontMetrics().elidedText(m_path->toolTip(), Qt::ElideMiddle, std::max(30, m_path->width())));
			m_empty->setGeometry(10, 10, std::max(1, m_files->viewport()->width() - 20), m_empty->sizeHint().height() * 3);
		}

		void hideEvent(QHideEvent* e) override
		{
			QWidget::hideEvent(e);
			// upstream DMN_CLOSE: closing the dock hides it (and the host unchecks the menu item); a dock that is only
			// an unselected tab stays shown
			QTimer::singleShot(0, this, [this] {
				QWidget* w = parentWidget();
				while (w && !qobject_cast<QDockWidget*>(w))
					w = w->parentWidget();
				if (g_ready && g_visible && w && w->isHidden())
				{
					g_visible = false;
					save();
				}
			});
		}

	private:
		QPushButton* m_add;
		QPushButton* m_remove;
		QTabBar* m_tabs;
		QLabel* m_path;
		QListWidget* m_files;
		QLabel* m_empty;
		QTimer m_timer;
		bool m_settingTabs = false;
	};

	void queueRefresh(bool follow, bool reloadDocuments)
	{
		if (!g_panel)
			return;
		g_followPending |= follow;
		g_reloadDocumentsPending |= reloadDocuments;
		g_panel->queueRefresh();
	}

	void openFiles(const QString& folder)
	{
		const QStringList selected = QFileDialog::getOpenFileNames(mainWindow(), tx("Open files", "打开文件"), folder, tx("All files", "所有文件") + QStringLiteral(" (*)"));
		bool failed = false;
		for (const QString& path : selected)
			if (!host().npp(NPPM_DOOPEN_UTF8, 0, reinterpret_cast<LPARAM>(path.toUtf8().constData())))
				failed = true;
		if (failed)
			error("Some selected files could not be opened.", "部分所选文件无法打开。");
	}

	// the folder picker; a test can answer it through the environment
	QString pickFolder(const QString& start)
	{
		const QByteArray answer = qgetenv("NPLX_FOLDERPAD_PICK");
		if (!answer.isNull())
			return QString::fromUtf8(answer);
		return QFileDialog::getExistingDirectory(mainWindow(), tx("Add folder (open documents only)", "添加文件夹（仅显示已打开文档）"), start);
	}

	void ensurePanel();

	void addFolder()
	{
		showPanel();
		// read the active buffer directly: the panel's selected tab may differ
		QString directory;
		const QString path = pathOf(static_cast<UINT_PTR>(host().npp(NPPM_GETCURRENTBUFFERID)));
		// unsaved buffers have names such as "new 1", without a directory
		if (absolutePath(path))
			directory = QFileInfo(path).absolutePath();
		const QString raw = pickFolder(directory);
		if (raw.isEmpty() || !g_panel)
			return;
		const QString p = normalize(raw);
		if (p.isEmpty())
			return;
		const auto it = std::find(g_folders.begin(), g_folders.end(), p);
		const int index = static_cast<int>(it - g_folders.begin());
		if (it == g_folders.end())
		{
			g_folders.push_back(p);
			save();
		}
		g_panel->refresh(TabSelection::Keep);
		g_panel->selectTab(index);
	}

	void ensurePanel()
	{
		if (g_panel)
			return;
		g_panel = new Panel;
		g_panel->translate();
		static DockedWidgetData dock;
		dock.hClient = g_panel;
		dock.pszName = "folderpad++";
		dock.dlgID = 0;
		dock.uMask = DWS_DF_CONT_LEFT;
		dock.pszModuleName = "folderpad++.so";
		host().npp(NPPM_DMMREGASDCKDLG, 0, reinterpret_cast<LPARAM>(&dock));
	}

	void showPanel()
	{
		ensurePanel();
		if (!g_panel)
			return;
		g_visible = true;
		host().npp(NPPM_DMMSHOW, 0, reinterpret_cast<LPARAM>(static_cast<QWidget*>(g_panel)));
		host().setMenuCheck(g_funcs[0], true);
		g_panel->refresh(TabSelection::FollowActive);
		if (g_ready)
			save();
	}

	void togglePanel()
	{
		if (!g_panel || !g_panel->isVisible())
			showPanel();
		else
		{
			g_visible = false;
			host().npp(NPPM_DMMHIDE, 0, reinterpret_cast<LPARAM>(static_cast<QWidget*>(g_panel)));
			host().setMenuCheck(g_funcs[0], false);
			save();
		}
	}

	void about()
	{
		nplx::showAbout(NPLX_PORT_INFO, tx("Organize open documents by folder.\nFolders are never scanned.\nGPL-3.0-or-later", "按文件夹组织已打开文档，不扫描文件夹。\n移除标签不会关闭或删除文件。\nGPL-3.0-or-later").toStdString());
	}

	void settings()
	{
		QDialog dlg(mainWindow());
		dlg.setObjectName(QStringLiteral("folderpadSettings"));
		dlg.setWindowTitle(tx("folderpad++ Settings", "folderpad++ 设置"));
		auto* layout = new QVBoxLayout(&dlg);
		auto* row = new QHBoxLayout;
		row->addWidget(new QLabel(tx("Language:", "语言：")));
		auto* combo = new QComboBox;
		combo->setObjectName(QStringLiteral("language"));
		combo->addItems({tx("Follow Notepad++", "跟随 Notepad++"), QStringLiteral("English"), QStringLiteral("简体中文")});
		combo->setCurrentIndex(g_language);
		row->addWidget(combo, 1);
		layout->addLayout(row);
		auto* buttons = new QDialogButtonBox;
		buttons->addButton(tx("OK", "确定"), QDialogButtonBox::AcceptRole)->setObjectName(QStringLiteral("ok"));
		buttons->addButton(tx("Cancel", "取消"), QDialogButtonBox::RejectRole);
		layout->addWidget(buttons);
		QObject::connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
		QObject::connect(buttons, &QDialogButtonBox::accepted, &dlg, [&] {
			const int choice = combo->currentIndex();
			if (choice < 0 || choice > 2)
				return;
			const int previous = g_language;
			g_language = choice;
			if (!save())
			{
				g_language = previous;
				return;
			}
			if (g_panel)
				g_panel->translate();
			else
				detectLanguage();
			dlg.accept();
		});
		dlg.exec();
	}

	struct Init
	{
		Init()
		{
			const char* names[] = {"Show / Hide panel | 显示 / 隐藏面板", "Add folder... | 添加文件夹…", "About | 关于", "Settings... | 设置…"};
			PFUNCPLUGINCMD funcs[] = {togglePanel, addFolder, about, settings};
			for (int i = 0; i < 4; ++i)
			{
				nplx::setItemName(g_funcs[i], names[i]);
				g_funcs[i]._pFunc = funcs[i];
			}
		}
	} g_init;

	void notify(SCNotification* n)
	{
		if (n->nmhdr.hwndFrom != host().data()._nppHandle)
			return;
		switch (n->nmhdr.code)
		{
			case NPPN_READY:
				load();
				detectLanguage();
				g_ready = true;
				rememberActivation(static_cast<UINT_PTR>(host().npp(NPPM_GETCURRENTBUFFERID)));
				ensurePanel();
				if (g_visible)
					showPanel();
				else if (g_panel)
					host().npp(NPPM_DMMHIDE, 0, reinterpret_cast<LPARAM>(static_cast<QWidget*>(g_panel)));
				break;
			case NPPN_SHUTDOWN:
				g_ready = false;
				if (g_panel)
					g_panel->stopTimer();
				g_panel = nullptr; // NotePadLX owns the docked widget
				break;
			case NPPN_NATIVELANGCHANGED:
				if (g_panel && g_language == 0)
					g_panel->translate();
				break;
			case NPPN_BUFFERACTIVATED:
				rememberActivation(static_cast<UINT_PTR>(n->nmhdr.idFrom));
				queueRefresh(true, false);
				break;
			case NPPN_FILESAVED:
			case NPPN_FILERENAMED:
				queueRefresh(true);
				break;
			case NPPN_FILECLOSED:
				// keep the history while another view still holds this buffer
				if (static_cast<int>(host().npp(NPPM_GETPOSFROMBUFFERID, n->nmhdr.idFrom, 0)) < 0)
					g_activationOrder.erase(static_cast<UINT_PTR>(n->nmhdr.idFrom));
				queueRefresh(false);
				break;
			case NPPN_FILEOPENED:
			case NPPN_FILEDELETED:
			case NPPN_DOCORDERCHANGED:
				queueRefresh(false);
				break;
			default:
				break;
		}
	}

	LRESULT message(UINT, WPARAM, LPARAM) { return TRUE; }
}

NPLX_PLUGIN_ENTRY_POINTS("folderpad++", g_funcs, 4, notify, message)
