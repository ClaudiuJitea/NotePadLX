// VirtualFolders 1.0.4 (Fatih Coşkun), ported to NotePadLX (Linux). GNU GPL v3 or later (see LICENSE.txt).
//
// A rewrite on the kit and Qt of upstream's Win32 code (src/*.cpp): the same menu (Show Virtual Folder Panel,
// Settings..., Override ShortCuts, Increase/Decrease Plugin Font Size: N px, Help/About...), the same docked tree of
// the open documents in virtual folders (a document open in both views is there twice, the second with the
// two-view mark), the same context menus (file: Close, Wrap in folder, Save, Save As..., Open Into, Rename, Move to
// Recycle Bin, Reload, Print, Read-Only, Copy to Clipboard, Move Document; folder: Unwrap, Rename; elsewhere: Font
// Size), drag and drop (above, below, into a folder), the same icons, the same localization files, and the same
// files: <plugins config>/VirtualFolders.json (the settings) and VFolders-storage.json (the tree: folderList,
// fileList, the depth-first "order" of every item, isExpanded, the files' name, path, view, backupFilePath, ...),
// written through a temporary file with a .bak copy of the previous one.
//
// NPLX: the tree is a QTreeWidget, and the items' orders are those of the tree as it is (renumbered when written);
//       upstream keeps the orders itself and shows its "CORRUPT TREE" report dialog (GitHub issue or e-mail) when
//       its bookkeeping goes wrong. A storage file with broken orders is read in the order of its items.
// NPLX: the storage file is <plugins config>/VirtualFolders/VFolders-storage.json (upstream: plugins/VirtualFolders,
//       next to Config, where NotePadLX installs plugins: Plugins Admin would remove it with the plugin).
// NPLX: the open documents are read from the editor (upstream reads session.xml when the panel is created).
// NPLX: Override ShortCuts takes the keys of View > Tab > Next/Previous Tab (Ctrl+PgDown/PgUp) to walk the tree's
//       files; upstream subclasses the main window and also takes the two menu items.
// NPLX: the panel opens at start-up when it was open at exit (upstream asks the docking manager to show its tab).
// NPLX: the default font is the application's (upstream: "Segoe UI"); a missing family falls back to it.

#include "NplxPluginKit.h"
#include "PluginDockingQt.h"

#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDateTime>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QDropEvent>
#include <QFile>
#include <QFileInfo>
#include <QFontDatabase>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMainWindow>
#include <QMenu>
#include <QMessageBox>
#include <QPainter>
#include <QPointer>
#include <QPushButton>
#include <QSaveFile>
#include <QSpinBox>
#include <QTreeWidget>
#include <QVBoxLayout>
#include <QXmlStreamReader>

#include <dlfcn.h>

#include <functional>
#include <map>
#include <string>
#include <vector>

namespace
{
	using nplx::host;

	const char* PLUGIN_NAME = "VirtualFolders";
	const char* VERSION = "1.0.4.0";

	QWidget* mainWindow() { return static_cast<QWidget*>(host().data()._nppHandle); }

	QString pluginDir()
	{
		Dl_info info {};
		if (!dladdr(reinterpret_cast<void*>(&pluginDir), &info) || !info.dli_fname)
			return QString();
		return QFileInfo(QString::fromLocal8Bit(info.dli_fname)).absolutePath();
	}

	QString configDir() { return QString::fromStdString(host().pluginsConfigDir()); }

	int messageBox(QWidget* parent, const QString& title, const QString& text, QMessageBox::Icon icon,
		QMessageBox::StandardButtons buttons = QMessageBox::Ok, QMessageBox::StandardButton def = QMessageBox::NoButton)
	{
		QMessageBox box(icon, title, text, buttons, parent ? parent : mainWindow());
		box.setObjectName(QStringLiteral("VirtualFoldersMessage"));
		if (def != QMessageBox::NoButton)
			box.setDefaultButton(def);
		return box.exec();
	}

	// ---- localization (Translator.cpp): <plugin>/localization/<the native language file>, else english.xml ----

	std::map<QString, QString> texts;

	void loadTranslation(const QString& path)
	{
		QFile f(path);
		if (!f.open(QIODevice::ReadOnly))
			return;
		QXmlStreamReader xml(&f);
		bool inSection = false;
		while (!xml.atEnd())
		{
			xml.readNext();
			if (xml.isStartElement() && (xml.name() == QLatin1String("Menu") || xml.name() == QLatin1String("Labels")))
				inSection = true;
			else if (xml.isEndElement() && (xml.name() == QLatin1String("Menu") || xml.name() == QLatin1String("Labels")))
				inSection = false;
			else if (inSection && xml.isStartElement() && xml.name() == QLatin1String("Item"))
				texts[xml.attributes().value(QLatin1String("id")).toString()] = xml.attributes().value(QLatin1String("text")).toString();
		}
	}

	void loadLocalization()
	{
		texts.clear();
		const QString dir = pluginDir() + QStringLiteral("/localization/");
		loadTranslation(dir + QStringLiteral("english.xml"));
		std::vector<char> buffer(static_cast<size_t>(host().npp(NPPM_GETNATIVELANGFILENAME, 0, 0)) + 1);
		host().npp(NPPM_GETNATIVELANGFILENAME, buffer.size(), reinterpret_cast<LPARAM>(buffer.data()));
		QString name = QFileInfo(QString::fromUtf8(buffer.data())).fileName().toLower();
		if (!name.isEmpty() && name != QLatin1String("english.xml") && QFileInfo::exists(dir + name))
			loadTranslation(dir + name);
	}

	QString text(const char* id)
	{
		const auto it = texts.find(QString::fromLatin1(id));
		return it == texts.end() ? QString::fromLatin1(id) : it->second;
	}

	// ---- settings (Configuration.cpp): VirtualFolders.json ----

	struct Config
	{
		int fontSize = 10;
		QString fontFamily;
		bool virtualFoldersTabSelected = false;
		bool overrideShortcuts = false;
		QJsonObject configuration;
		QString filePath;
		bool found = false;
		bool ignored = false;
		QDateTime lastWriteTime;
	} cfg;

	void loadConfiguration()
	{
		QDir().mkpath(configDir());
		cfg.filePath = configDir() + QStringLiteral("/VirtualFolders.json");
		QFile file(cfg.filePath);
		if (!file.open(QIODevice::ReadOnly))
			return;
		cfg.found = true;
		cfg.lastWriteTime = QFileInfo(cfg.filePath).lastModified();
		QJsonParseError error {};
		const QJsonDocument doc = QJsonDocument::fromJson(file.readAll(), &error);
		const QString title = QStringLiteral("VirtualFolders");
		if (error.error != QJsonParseError::NoError || !doc.isObject())
		{
			messageBox(nullptr, title, QStringLiteral("A configuration file was found, but it does not contain valid JSON and will be ignored."), QMessageBox::Warning);
			cfg.ignored = true;
			return;
		}
		const QJsonObject saved = doc.object();
		if (saved.value(QStringLiteral("*ConfigurationFor*")).toString() != QLatin1String("VirtualFolders"))
		{
			messageBox(nullptr, title, QStringLiteral("A configuration file was found, but it does not appear to be for this plugin and will be ignored."), QMessageBox::Warning);
			cfg.ignored = true;
			return;
		}
		if (saved.contains(QStringLiteral("*ConfigurationCompatibleVersion*")))
		{
			const QJsonValue ccv = saved.value(QStringLiteral("*ConfigurationCompatibleVersion*"));
			if (!ccv.isDouble() || ccv.toInt() > 1)
			{
				messageBox(nullptr, title, QStringLiteral("A configuration file was found, but it is for a newer version of this plugin and will be ignored."), QMessageBox::Warning);
				cfg.ignored = true;
				return;
			}
		}
		cfg.overrideShortcuts = saved.value(QStringLiteral("overrideShortcuts")).toBool(false);
		cfg.fontSize = saved.value(QStringLiteral("fontSize")).toInt(10);
		cfg.fontFamily = saved.value(QStringLiteral("fontFamily")).toString();
		cfg.virtualFoldersTabSelected = saved.value(QStringLiteral("VirtualFoldersTabSelected")).toBool(false);
		cfg.configuration = saved;
	}

	void saveConfiguration()
	{
		const QString title = QStringLiteral("VirtualFolders");
		if (cfg.found)
		{
			if (cfg.ignored)
			{
				if (messageBox(nullptr, title,
						QStringLiteral("A configuration file found at startup was ignored because this plugin could not use it.\n\n"
									   "Do you want to save the current configuration settings? (If Yes, the old file will be overwritten.)"),
						QMessageBox::Warning, QMessageBox::Yes | QMessageBox::No) == QMessageBox::No)
					return;
			}
			else if (cfg.lastWriteTime != QFileInfo(cfg.filePath).lastModified())
			{
				if (messageBox(nullptr, title,
						QStringLiteral("It looks like the configuration file for this plugin was edited during this session.\n\n"
									   "Do you want to save the current configuration settings? (If Yes, the edited file will be overwritten.)"),
						QMessageBox::Warning, QMessageBox::Yes | QMessageBox::No, QMessageBox::No) == QMessageBox::No)
					return;
			}
		}
		QJsonObject& c = cfg.configuration;
		c[QStringLiteral("*ConfigurationFor*")] = QStringLiteral("VirtualFolders");
		c[QStringLiteral("*ConfigurationVersion*")] = 1;
		c[QStringLiteral("*ConfigurationCompatibleVersion*")] = 1;
		c[QStringLiteral("overrideShortcuts")] = cfg.overrideShortcuts;
		c[QStringLiteral("fontSize")] = cfg.fontSize;
		if (!cfg.fontFamily.isEmpty())
			c[QStringLiteral("fontFamily")] = cfg.fontFamily;
		c[QStringLiteral("VirtualFoldersTabSelected")] = cfg.virtualFoldersTabSelected;
		QSaveFile file(cfg.filePath);
		if (!file.open(QIODevice::WriteOnly))
			return;
		file.write(QJsonDocument(c).toJson(QJsonDocument::Indented));
		file.commit();
	}

	// ---- the menu ----

	enum MenuIndex { menuItem_ToggleVirtualPanel, menuItem_Settings, menuItem_ShortcutOverrider, menuItem_IncreaseFont, menuItem_DecreaseFont, menuItem_About, nbFunc };
	FuncItem funcItems[nbFunc];

	QAction* pluginAction(int index)
	{
		auto* plugins = reinterpret_cast<QMenu*>(host().npp(NPPM_GETMENUHANDLE, NPPPLUGINMENU));
		if (!plugins)
			return nullptr;
		for (QAction* a : plugins->actions())
			if (QMenu* m = a->menu())
				for (QAction* b : m->actions())
					if (b->data().toInt() == funcItems[index]._cmdID)
						return b;
		return nullptr;
	}

	QString fontIncreaseLabel() { return text("IDM_FONT_INCREASE") + QString::number(cfg.fontSize) + QStringLiteral(" px"); }
	QString fontDecreaseLabel() { return text("IDM_FONT_DECREASE") + QString::number(cfg.fontSize) + QStringLiteral(" px"); }

	// loadMenus: the menu in the current language and font size
	void updateMenuTexts()
	{
		const std::pair<int, QString> labels[] = { { menuItem_ToggleVirtualPanel, text("IDM_SHOW_VIRTUAL_PANEL") }, { menuItem_Settings, text("IDM_SETTINGS") },
			{ menuItem_ShortcutOverrider, text("IDM_SHORTCUT_OVERRIDE") }, { menuItem_IncreaseFont, fontIncreaseLabel() }, { menuItem_DecreaseFont, fontDecreaseLabel() },
			{ menuItem_About, text("IDM_ABOUT") } };
		for (const auto& [index, label] : labels)
			if (QAction* a = pluginAction(index))
				a->setText(label);
	}

	// ---- the tree (TreeViewManager.cpp, VirtualPanel.cpp, model/VData.cpp) ----

	enum Role
	{
		RoleFolder = Qt::UserRole + 1,
		RolePath,
		RoleBackup,
		RoleView,
		RoleSession,
		RoleBuffer,
		RoleEdited,
		RoleReadOnly,
	};

	bool isFolder(const QTreeWidgetItem* item) { return item && item->data(0, RoleFolder).toBool(); }
	UINT_PTR bufferOf(const QTreeWidgetItem* item) { return static_cast<UINT_PTR>(item->data(0, RoleBuffer).toULongLong()); }
	int viewOf(const QTreeWidgetItem* item) { return item->data(0, RoleView).toInt(); }

	class Panel;
	QPointer<Panel> panel;
	QString jsonFilePath;
	bool ignoreSelectionChange = false;
	int currentView = MAIN_VIEW;

	void writeJsonFile();
	void treeItemSelected(QTreeWidgetItem* item);

	class Tree : public QTreeWidget
	{
	public:
		using QTreeWidget::QTreeWidget;
		std::function<void()> dropped;

	protected:
		void dropEvent(QDropEvent* e) override
		{
			QTreeWidgetItem* dragged = currentItem();
			QTreeWidgetItem* target = itemAt(e->position().toPoint());
			if (dragged && isFolder(dragged) && target && dropIndicatorPosition() == QAbstractItemView::OnItem)
				for (QTreeWidgetItem* p = target; p; p = p->parent())
					if (p == dragged)
					{
						e->ignore();
						messageBox(this, QStringLiteral("Virtual Folders"), QStringLiteral("A folder cannot be moved into itself or one of its subfolders."), QMessageBox::Warning);
						return;
					}
			ignoreSelectionChange = true;
			QTreeWidget::dropEvent(e);
			ignoreSelectionChange = false;
			if (target && isFolder(target) && dragged && dragged->parent() == target)
				target->setExpanded(true);
			if (dropped)
				dropped();
		}
	};

	struct Icons
	{
		QIcon folder, fileLight, fileDark, fileEdited, readOnlyLight, readOnlyDark;
		QPixmap twoView;
	} icons;

	QIcon loadIcon(const QString& name) { return QIcon(pluginDir() + QStringLiteral("/resources/") + name); }

	bool isDarkMode() { return host().npp(NPPM_ISDARKMODEENABLED, 0, 0) != 0; }

	// changeTreeItemIcon: read-only, else edited, else the file of the theme; the two-view mark before it for view 2
	void updateIcon(QTreeWidgetItem* item)
	{
		if (isFolder(item))
		{
			item->setIcon(0, icons.folder);
			return;
		}
		const bool dark = isDarkMode();
		QIcon icon;
		if (item->data(0, RoleReadOnly).toBool())
			icon = dark ? icons.readOnlyDark : icons.readOnlyLight;
		else if (item->data(0, RoleEdited).toBool())
			icon = icons.fileEdited;
		else
			icon = dark ? icons.fileDark : icons.fileLight;
		if (viewOf(item) == SUB_VIEW)
		{
			QPixmap both(34, 16);
			both.fill(Qt::transparent);
			QPainter p(&both);
			p.drawPixmap(0, 0, icons.twoView.scaled(16, 16, Qt::KeepAspectRatio, Qt::SmoothTransformation));
			p.drawPixmap(18, 0, icon.pixmap(16, 16));
			p.end();
			icon = QIcon(both);
		}
		item->setIcon(0, icon);
	}

	QTreeWidgetItem* newFileItem(const QString& name, const QString& path, int view)
	{
		auto* item = new QTreeWidgetItem(QStringList { name });
		item->setData(0, RoleFolder, false);
		item->setData(0, RolePath, path);
		item->setData(0, RoleBackup, QString());
		item->setData(0, RoleView, view);
		item->setData(0, RoleSession, 0);
		item->setData(0, RoleBuffer, 0);
		item->setData(0, RoleEdited, false);
		item->setData(0, RoleReadOnly, false);
		item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsDragEnabled);
		return item;
	}

	QTreeWidgetItem* newFolderItem(const QString& name)
	{
		auto* item = new QTreeWidgetItem(QStringList { name });
		item->setData(0, RoleFolder, true);
		item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsDragEnabled | Qt::ItemIsDropEnabled);
		item->setIcon(0, icons.folder);
		return item;
	}

	// every item, depth first (the upstream "order")
	void collect(QTreeWidgetItem* parent, std::vector<QTreeWidgetItem*>& out)
	{
		for (int i = 0; i < parent->childCount(); i++)
		{
			out.push_back(parent->child(i));
			collect(parent->child(i), out);
		}
	}

	std::string nameOf(const std::string& path)
	{
		const size_t slash = path.find_last_of('/');
		return slash == std::string::npos ? path : path.substr(slash + 1);
	}

	// NPPM_GETPOSFROMBUFFERID with a priority view: the view it is in, or -1
	bool inView(UINT_PTR id, int view)
	{
		const LRESULT pos = host().npp(NPPM_GETPOSFROMBUFFERID, id, view);
		return pos != -1 && ((pos >> 30) & 0x3) == view;
	}

	class Panel : public QWidget
	{
	public:
		Tree* tree;

		Panel() : QWidget(nullptr)
		{
			setObjectName(QStringLiteral("VirtualFoldersPanel"));
			auto* layout = new QVBoxLayout(this);
			layout->setContentsMargins(0, 0, 0, 0);
			tree = new Tree;
			tree->setObjectName(QStringLiteral("virtualFoldersTree"));
			tree->setHeaderHidden(true);
			tree->setColumnCount(1);
			tree->setDragDropMode(QAbstractItemView::InternalMove);
			tree->setDefaultDropAction(Qt::MoveAction);
			tree->setSelectionMode(QAbstractItemView::SingleSelection);
			tree->setContextMenuPolicy(Qt::CustomContextMenu);
			tree->setIndentation(18);
			tree->setIconSize(QSize(34, 16));
			tree->setMouseTracking(true);
			tree->invisibleRootItem()->setFlags(Qt::ItemIsEnabled | Qt::ItemIsDropEnabled);
			layout->addWidget(tree);
			tree->dropped = [] { writeJsonFile(); };
			connect(tree, &QTreeWidget::currentItemChanged, this, [](QTreeWidgetItem* item, QTreeWidgetItem*) {
				if (!ignoreSelectionChange)
					treeItemSelected(item);
			});
			connect(tree, &QTreeWidget::itemExpanded, this, [] { writeJsonFile(); });
			connect(tree, &QTreeWidget::itemCollapsed, this, [] { writeJsonFile(); });
			connect(tree, &QWidget::customContextMenuRequested, this, [this](const QPoint& pos) { contextMenu(pos); });
			updateColors();
		}

		QTreeWidgetItem* root() const { return tree->invisibleRootItem(); }

		std::vector<QTreeWidgetItem*> allItems() const
		{
			std::vector<QTreeWidgetItem*> out;
			collect(root(), out);
			return out;
		}

		QTreeWidgetItem* findFile(UINT_PTR id, int view) const
		{
			for (QTreeWidgetItem* item : allItems())
				if (!isFolder(item) && bufferOf(item) == id && viewOf(item) == view)
					return item;
			return nullptr;
		}

		// the editor's background and text (upstream draws the tree in STYLE_DEFAULT's colours)
		void updateColors()
		{
			auto colour = [](LRESULT bgr) { return QColor(static_cast<int>(bgr & 0xff), static_cast<int>((bgr >> 8) & 0xff), static_cast<int>((bgr >> 16) & 0xff)).name(); };
			const QString bg = colour(host().sci(SCI_STYLEGETBACK, STYLE_DEFAULT));
			const QString fg = colour(host().sci(SCI_STYLEGETFORE, STYLE_DEFAULT));
			tree->setStyleSheet(QStringLiteral("QTreeWidget { background: %1; color: %2; }"
											   "QTreeWidget::item:hover { background: rgb(200, 220, 255); color: %2; }"
											   "QTreeWidget::item:selected { background: rgb(152, 178, 227); color: white; }")
					.arg(bg, fg));
			for (QTreeWidgetItem* item : allItems())
				updateIcon(item);
		}

		void setFontSize()
		{
			QFont f = QApplication::font();
			if (!cfg.fontFamily.isEmpty())
				f.setFamily(cfg.fontFamily);
			f.setPointSize(cfg.fontSize);
			tree->setFont(f);
		}

		void select(QTreeWidgetItem* item)
		{
			if (!item || tree->currentItem() == item)
				return;
			ignoreSelectionChange = true;
			tree->setCurrentItem(item);
			tree->scrollToItem(item);
			ignoreSelectionChange = false;
		}

		void contextMenu(const QPoint& pos);
	};

	// ---- the storage (VFolders-storage.json) ----

	QJsonObject fileToJson(QTreeWidgetItem* item, int order, bool active)
	{
		QJsonObject o;
		o[QStringLiteral("order")] = order;
		o[QStringLiteral("name")] = item->text(0);
		o[QStringLiteral("path")] = item->data(0, RolePath).toString();
		o[QStringLiteral("view")] = viewOf(item);
		o[QStringLiteral("session")] = item->data(0, RoleSession).toInt();
		o[QStringLiteral("backupFilePath")] = item->data(0, RoleBackup).toString();
		o[QStringLiteral("isActive")] = active;
		o[QStringLiteral("isEdited")] = item->data(0, RoleEdited).toBool();
		o[QStringLiteral("isReadOnly")] = item->data(0, RoleReadOnly).toBool();
		return o;
	}

	QJsonObject folderToJson(QTreeWidgetItem* folder, int folderOrder, int& next, UINT_PTR activeId, int activeView)
	{
		QJsonObject o;
		QJsonArray folders, files;
		for (int i = 0; i < folder->childCount(); i++)
		{
			QTreeWidgetItem* child = folder->child(i);
			const int order = next++;
			if (isFolder(child))
				folders.append(folderToJson(child, order, next, activeId, activeView));
			else
				files.append(fileToJson(child, order, bufferOf(child) == activeId && viewOf(child) == activeView));
		}
		o[QStringLiteral("order")] = folderOrder;
		o[QStringLiteral("name")] = folder->parent() || folderOrder >= 0 ? folder->text(0) : QString();
		o[QStringLiteral("path")] = QString();
		o[QStringLiteral("isExpanded")] = folderOrder >= 0 ? folder->isExpanded() : false;
		o[QStringLiteral("folderList")] = folders;
		o[QStringLiteral("fileList")] = files;
		return o;
	}

	QJsonObject treeToJson()
	{
		int next = 0;
		int view = MAIN_VIEW;
		host().npp(NPPM_GETCURRENTSCINTILLA, 0, reinterpret_cast<LPARAM>(&view));
		const auto active = static_cast<UINT_PTR>(host().npp(NPPM_GETCURRENTBUFFERID));
		return folderToJson(panel->root(), -1, next, active, view);
	}

	void writeJsonFile()
	{
		if (jsonFilePath.isEmpty() || !panel)
			return;
		const QByteArray serialized = QJsonDocument(treeToJson()).toJson(QJsonDocument::Indented);
		QDir().mkpath(QFileInfo(jsonFilePath).absolutePath());
		const QString backup = jsonFilePath + QStringLiteral(".bak");
		if (QFileInfo::exists(jsonFilePath))
		{
			QFile old(jsonFilePath);
			QSaveFile bak(backup);
			if (old.open(QIODevice::ReadOnly) && bak.open(QIODevice::WriteOnly))
			{
				bak.write(old.readAll());
				bak.commit();
			}
		}
		QSaveFile out(jsonFilePath);
		if (out.open(QIODevice::WriteOnly))
		{
			out.write(serialized);
			out.commit();
		}
	}

	// the items of a folder in the order of their "order" (folders and files together)
	void buildFolder(QTreeWidgetItem* parent, const QJsonObject& folder, std::vector<std::pair<QTreeWidgetItem*, bool>>& expand)
	{
		std::vector<std::pair<int, QJsonObject>> children;
		for (const QJsonValue& v : folder.value(QStringLiteral("folderList")).toArray())
			children.push_back({ v.toObject().value(QStringLiteral("order")).toInt(), v.toObject() });
		const size_t nbFolders = children.size();
		for (const QJsonValue& v : folder.value(QStringLiteral("fileList")).toArray())
			children.push_back({ v.toObject().value(QStringLiteral("order")).toInt(), v.toObject() });
		std::vector<size_t> index(children.size());
		for (size_t i = 0; i < index.size(); i++)
			index[i] = i;
		std::stable_sort(index.begin(), index.end(), [&](size_t a, size_t b) { return children[a].first < children[b].first; });
		for (size_t i : index)
		{
			const QJsonObject& o = children[i].second;
			if (i < nbFolders)
			{
				QTreeWidgetItem* item = newFolderItem(o.value(QStringLiteral("name")).toString());
				parent->addChild(item);
				expand.push_back({ item, o.value(QStringLiteral("isExpanded")).toBool() });
				buildFolder(item, o, expand);
			}
			else
			{
				QTreeWidgetItem* item = newFileItem(o.value(QStringLiteral("name")).toString(), o.value(QStringLiteral("path")).toString(), o.value(QStringLiteral("view")).toInt());
				item->setData(0, RoleSession, o.value(QStringLiteral("session")).toInt());
				item->setData(0, RoleBackup, o.value(QStringLiteral("backupFilePath")).toString());
				item->setData(0, RoleEdited, o.value(QStringLiteral("isEdited")).toBool());
				item->setData(0, RoleReadOnly, o.value(QStringLiteral("isReadOnly")).toBool());
				parent->addChild(item);
			}
		}
	}

	struct OpenFile
	{
		UINT_PTR id;
		int view;
		QString path, name;
		bool matched = false;
	};

	std::vector<OpenFile> listOpenFiles()
	{
		std::vector<OpenFile> files;
		for (int view : { MAIN_VIEW, SUB_VIEW })
		{
			const int n = static_cast<int>(host().npp(NPPM_GETNBOPENFILES, 0, view == MAIN_VIEW ? PRIMARY_VIEW : SECOND_VIEW));
			for (int i = 0; i < n; i++)
			{
				const auto id = static_cast<UINT_PTR>(host().npp(NPPM_GETBUFFERIDFROMPOS, i, view));
				if (!id)
					continue;
				const std::string path = host().pathOfBuffer(id);
				files.push_back({ id, view, QString::fromStdString(path), QString::fromStdString(nameOf(path)) });
			}
		}
		return files;
	}

	// syncVDataWithOpenFiles + syncVDataWithBufferIDs: the stored files that are open get their buffer, the others
	// go, the open ones not stored are added at the end
	void syncWithOpenFiles()
	{
		std::vector<OpenFile> open = listOpenFiles();
		std::vector<QTreeWidgetItem*> stale;
		for (QTreeWidgetItem* item : panel->allItems())
		{
			if (isFolder(item))
				continue;
			const QString path = item->data(0, RolePath).toString();
			const bool untitled = !item->data(0, RoleBackup).toString().isEmpty() || path == item->text(0);
			OpenFile* match = nullptr;
			for (OpenFile& f : open)
				if (!f.matched && f.view == viewOf(item) && (f.path == path || (untitled && !f.path.contains(QLatin1Char('/')) && f.name == item->text(0))))
				{
					match = &f;
					break;
				}
			if (!match)
			{
				stale.push_back(item);
				continue;
			}
			match->matched = true;
			item->setData(0, RoleBuffer, static_cast<qulonglong>(match->id));
			if (match->path.contains(QLatin1Char('/')))
				item->setData(0, RolePath, match->path);
		}
		for (QTreeWidgetItem* item : stale)
			delete item;
		for (const OpenFile& f : open)
			if (!f.matched)
			{
				QTreeWidgetItem* item = newFileItem(f.name, f.path, f.view);
				item->setData(0, RoleBuffer, static_cast<qulonglong>(f.id));
				panel->root()->addChild(item);
			}
		// folders left empty stay (upstream keeps them)
	}

	// updateVirtualPanel: the item of the active document, made when there is none
	void updateVirtualPanel(UINT_PTR id, int view)
	{
		if (!panel || !id)
			return;
		currentView = view;
		QTreeWidgetItem* item = panel->findFile(id, view);
		if (!item)
		{
			if (!inView(id, view))
				return;
			const std::string path = host().pathOfBuffer(id);
			const QString qpath = QString::fromStdString(path);
			// by path, or by name for a document without a file
			for (QTreeWidgetItem* it : panel->allItems())
				if (!isFolder(it) && viewOf(it) == view && bufferOf(it) == 0
					&& (it->data(0, RolePath).toString() == qpath || (!qpath.contains(QLatin1Char('/')) && it->text(0) == qpath)))
				{
					item = it;
					item->setData(0, RoleBuffer, static_cast<qulonglong>(id));
					break;
				}
			if (!item)
			{
				const int other = view == MAIN_VIEW ? SUB_VIEW : MAIN_VIEW;
				if (QTreeWidgetItem* twin = panel->findFile(id, other))
				{
					// cloned into the other view: the copy goes after it
					item = twin->clone();
					item->setData(0, RoleView, view);
					QTreeWidgetItem* parent = twin->parent() ? twin->parent() : panel->root();
					parent->insertChild(parent->indexOfChild(twin) + 1, item);
				}
				else
				{
					item = newFileItem(QString::fromStdString(nameOf(path)), qpath, view);
					item->setData(0, RoleBuffer, static_cast<qulonglong>(id));
					panel->root()->addChild(item);
				}
				updateIcon(item);
				writeJsonFile();
			}
		}
		panel->select(item);
	}

	// toggleViewOfVFile, onFileClosed: the items of a document follow the views it is in
	void syncBuffer(UINT_PTR id)
	{
		if (!panel)
			return;
		bool changed = false;
		for (int view : { MAIN_VIEW, SUB_VIEW })
		{
			QTreeWidgetItem* item = panel->findFile(id, view);
			if (!item || inView(id, view))
				continue;
			const int other = view == MAIN_VIEW ? SUB_VIEW : MAIN_VIEW;
			if (inView(id, other) && !panel->findFile(id, other))
			{
				item->setData(0, RoleView, other);
				updateIcon(item);
			}
			else
				delete item;
			changed = true;
		}
		if (changed)
			writeJsonFile();
	}

	void activate(QTreeWidgetItem* item)
	{
		const LRESULT pos = host().npp(NPPM_GETPOSFROMBUFFERID, bufferOf(item), viewOf(item));
		if (pos == -1)
			return;
		const int view = static_cast<int>((pos >> 30) & 0x3);
		item->setData(0, RoleView, view);
		host().npp(NPPM_ACTIVATEDOC, view, pos & 0x3FFFFFFF);
		currentView = view;
	}

	// treeItemSelected: a file goes to its document
	void treeItemSelected(QTreeWidgetItem* item)
	{
		if (!item || isFolder(item) || item->data(0, RolePath).toString().isEmpty())
			return;
		activate(item);
		if (auto* editor = static_cast<QWidget*>(currentView == MAIN_VIEW ? host().data()._scintillaMainHandle : host().data()._scintillaSecondHandle))
			editor->setFocus();
		// checkReadOnlyStatus
		if (item->data(0, RoleBackup).toString().isEmpty())
		{
			const bool ro = host().sciOn(currentView == MAIN_VIEW ? host().data()._scintillaMainHandle : host().data()._scintillaSecondHandle, SCI_GETREADONLY) != 0;
			item->setData(0, RoleReadOnly, ro);
			updateIcon(item);
		}
	}

	// activateSibling: the next or previous file of the tree, around the ends
	void activateSibling(bool above)
	{
		if (!panel)
			return;
		const auto id = static_cast<UINT_PTR>(host().npp(NPPM_GETCURRENTBUFFERID));
		std::vector<QTreeWidgetItem*> files;
		for (QTreeWidgetItem* item : panel->allItems())
			if (!isFolder(item))
				files.push_back(item);
		QTreeWidgetItem* current = panel->findFile(id, currentView);
		const auto it = std::find(files.begin(), files.end(), current);
		if (it == files.end())
			return;
		const auto n = static_cast<long>(files.size());
		const long i = ((it - files.begin()) + (above ? -1 : 1) + n) % n;
		QTreeWidgetItem* next = files[static_cast<size_t>(i)];
		panel->select(next);
		treeItemSelected(next);
	}

	void wrapFileInFolder(QTreeWidgetItem* file)
	{
		QTreeWidgetItem* parent = file->parent() ? file->parent() : panel->root();
		const int index = parent->indexOfChild(file);
		QTreeWidgetItem* folder = newFolderItem(text("NEW_FOLDER"));
		ignoreSelectionChange = true;
		parent->takeChild(index);
		parent->insertChild(index, folder);
		folder->addChild(file);
		folder->setExpanded(true);
		panel->tree->setCurrentItem(file);
		ignoreSelectionChange = false;
		writeJsonFile();
	}

	void unwrapFolder(QTreeWidgetItem* folder)
	{
		QTreeWidgetItem* parent = folder->parent() ? folder->parent() : panel->root();
		int index = parent->indexOfChild(folder);
		ignoreSelectionChange = true;
		const QList<QTreeWidgetItem*> children = folder->takeChildren();
		parent->takeChild(index);
		for (QTreeWidgetItem* child : children)
			parent->insertChild(index++, child);
		delete folder;
		ignoreSelectionChange = false;
		writeJsonFile();
	}

	void showRenameDialog(QTreeWidgetItem* folder)
	{
		QDialog dlg(mainWindow());
		dlg.setObjectName(QStringLiteral("VirtualFoldersRename"));
		dlg.setWindowTitle(QStringLiteral("Rename"));
		auto* form = new QFormLayout(&dlg);
		auto* oldName = new QLabel(folder->text(0));
		oldName->setObjectName(QStringLiteral("oldName"));
		auto* newName = new QLineEdit(folder->text(0));
		newName->setObjectName(QStringLiteral("newName"));
		newName->selectAll();
		form->addRow(QStringLiteral("Old Name :"), oldName);
		form->addRow(QStringLiteral("New Name :"), newName);
		auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
		buttons->button(QDialogButtonBox::Ok)->setObjectName(QStringLiteral("okButton"));
		form->addRow(buttons);
		QObject::connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
		QObject::connect(buttons, &QDialogButtonBox::accepted, &dlg, [&] {
			const QString name = newName->text().trimmed();
			if (name.isEmpty())
			{
				messageBox(&dlg, QStringLiteral("Rename Error"), QStringLiteral("Name cannot be empty."), QMessageBox::Critical);
				return;
			}
			folder->setText(0, name);
			writeJsonFile();
			dlg.accept();
		});
		dlg.exec();
	}

	// nppMenuCall: a Notepad++ command on the item's document (upstream: its selection made it the current one)
	void nppMenuCall(QTreeWidgetItem* item, int cmd)
	{
		activate(item);
		host().npp(NPPM_MENUCOMMAND, 0, cmd);
	}

	void Panel::contextMenu(const QPoint& pos)
	{
		QTreeWidgetItem* item = tree->itemAt(pos);
		QMenu menu(this);
		menu.setObjectName(QStringLiteral("virtualFoldersMenu"));
		if (!item)
		{
			QMenu* font = menu.addMenu(QStringLiteral("Font Size"));
			font->addAction(fontIncreaseLabel(), [] {
				cfg.fontSize++;
				panel->setFontSize();
				updateMenuTexts();
			});
			font->addAction(fontDecreaseLabel(), [] {
				if (cfg.fontSize > 6)
					cfg.fontSize--;
				panel->setFontSize();
				updateMenuTexts();
			});
			menu.exec(tree->viewport()->mapToGlobal(pos));
			return;
		}
		select(item);
		if (isFolder(item))
		{
			menu.addAction(text("MENU_ID_FOLDER_UNWRAP"), [item] { unwrapFolder(item); });
			menu.addAction(text("MENU_ID_FOLDER_RENAME"), [item] { showRenameDialog(item); });
			menu.exec(tree->viewport()->mapToGlobal(pos));
			return;
		}
		treeItemSelected(item);
		const bool onDisk = item->data(0, RoleBackup).toString().isEmpty() && item->data(0, RolePath).toString().contains(QLatin1Char('/'));
		auto call = [item](int cmd) { return [item, cmd] { nppMenuCall(item, cmd); }; };
		menu.addAction(text("MENU_ID_FILE_CLOSE"), call(IDM_FILE_CLOSE));
		menu.addAction(text("MENU_ID_FILE_WRAP_IN_FOLDER"), [item] { wrapFileInFolder(item); });
		menu.addSeparator();
		menu.addAction(text("IDM_FILE_SAVE"), call(IDM_FILE_SAVE));
		menu.addAction(text("IDM_FILE_SAVEAS"), call(IDM_FILE_SAVEAS));
		QMenu* open = menu.addMenu(text("IDM_OPEN_CONTEXT_MENU"));
		open->addAction(text("IDM_FILE_OPEN_FOLDER"), call(IDM_FILE_OPEN_FOLDER))->setEnabled(onDisk);
		open->addAction(text("IDM_FILE_OPEN_CMD"), call(IDM_FILE_OPEN_CMD))->setEnabled(onDisk);
		open->addAction(text("IDM_FILE_CONTAININGFOLDERASWORKSPACE"), call(IDM_FILE_CONTAININGFOLDERASWORKSPACE))->setEnabled(false);
		open->addSeparator();
		open->addAction(text("IDM_FILE_OPEN_DEFAULT_VIEWER"), call(IDM_FILE_OPEN_DEFAULT_VIEWER))->setEnabled(onDisk);
		menu.addAction(text("IDM_FILE_RENAME"), call(IDM_FILE_RENAME));
		menu.addAction(text("IDM_FILE_DELETE"), call(IDM_FILE_DELETE))->setEnabled(onDisk);
		menu.addAction(text("IDM_FILE_RELOAD"), call(IDM_FILE_RELOAD))->setEnabled(onDisk);
		menu.addAction(text("IDM_FILE_PRINT"), call(IDM_FILE_PRINT))->setEnabled(onDisk);
		menu.addSeparator();
		QAction* ro = menu.addAction(text("IDM_EDIT_TOGGLEREADONLY"), [item] {
			nppMenuCall(item, IDM_EDIT_TOGGLEREADONLY);
			const UINT_PTR id = bufferOf(item);
			for (int view : { MAIN_VIEW, SUB_VIEW })
				if (QTreeWidgetItem* it = panel->findFile(id, view))
				{
					it->setData(0, RoleReadOnly, !it->data(0, RoleReadOnly).toBool());
					updateIcon(it);
				}
			writeJsonFile();
		});
		ro->setCheckable(true);
		ro->setChecked(item->data(0, RoleReadOnly).toBool());
		menu.addSeparator();
		QMenu* copy = menu.addMenu(text("IDM_CLIPBOARD"));
		copy->addAction(text("IDM_EDIT_FULLPATHTOCLIP"), call(IDM_EDIT_FULLPATHTOCLIP));
		copy->addAction(text("IDM_EDIT_FILENAMETOCLIP"), call(IDM_EDIT_FILENAMETOCLIP));
		copy->addAction(text("IDM_EDIT_CURRENTDIRTOCLIP"), call(IDM_EDIT_CURRENTDIRTOCLIP));
		QMenu* move = menu.addMenu(text("IDM_MOVE_MENU"));
		move->addAction(text("IDM_VIEW_GOTO_ANOTHER_VIEW"), call(IDM_VIEW_GOTO_ANOTHER_VIEW));
		move->addAction(text("IDM_VIEW_CLONE_TO_ANOTHER_VIEW"), call(IDM_VIEW_CLONE_TO_ANOTHER_VIEW));
		menu.exec(tree->viewport()->mapToGlobal(pos));
	}

	// ---- the panel (toggleVirtualPanelWithList) ----

	bool createPanel()
	{
		jsonFilePath = configDir() + QStringLiteral("/VirtualFolders/VFolders-storage.json");
		QDir().mkpath(QFileInfo(jsonFilePath).absolutePath());
		QJsonObject data;
		QFile file(jsonFilePath);
		if (file.exists())
		{
			QString error;
			if (!file.open(QIODevice::ReadOnly))
				error = QStringLiteral("The storage file could not be opened.");
			else
			{
				QJsonParseError pe {};
				const QJsonDocument doc = QJsonDocument::fromJson(file.readAll(), &pe);
				if (pe.error != QJsonParseError::NoError)
					error = QStringLiteral("JSON parse error at offset %1: %2").arg(pe.offset).arg(pe.errorString());
				else if (!doc.isObject())
					error = QStringLiteral("The storage file does not contain a JSON object.");
				else
					data = doc.object();
			}
			if (!error.isEmpty())
			{
				messageBox(nullptr, QStringLiteral("Virtual Folders - Storage Error"),
					QStringLiteral("Virtual Folders could not load its storage file and left it unchanged.\n\n") + error + QStringLiteral("\n\nStorage: ") + jsonFilePath
						+ QStringLiteral("\nBackup: ") + jsonFilePath + QStringLiteral(".bak"),
					QMessageBox::Critical);
				jsonFilePath.clear();
				return false;
			}
		}
		icons.folder = loadIcon(QStringLiteral("folderyellow.ico"));
		icons.fileLight = loadIcon(QStringLiteral("file_light.png"));
		icons.fileDark = loadIcon(QStringLiteral("file_dark.png"));
		icons.fileEdited = loadIcon(QStringLiteral("file_red.png"));
		icons.readOnlyLight = loadIcon(QStringLiteral("locked_light.png"));
		icons.readOnlyDark = loadIcon(QStringLiteral("locked_dark.png"));
		icons.twoView = QPixmap(pluginDir() + QStringLiteral("/resources/two_view.png"));

		panel = new Panel;
		panel->setFontSize();
		std::vector<std::pair<QTreeWidgetItem*, bool>> expand;
		ignoreSelectionChange = true;
		buildFolder(panel->root(), data, expand);
		syncWithOpenFiles();
		for (const auto& [item, expanded] : expand)
			item->setExpanded(expanded);
		for (QTreeWidgetItem* item : panel->allItems())
			updateIcon(item);
		ignoreSelectionChange = false;
		writeJsonFile();

		static std::string title;
		title = text("IDM_PLUGIN_TITLE").toStdString();
		static std::string iconPath;
		iconPath = (pluginDir() + QStringLiteral("/resources/folderyellow.ico")).toStdString();
		static DockedWidgetData dock;
		dock.hClient = panel.data();
		dock.pszName = title.c_str();
		dock.dlgID = menuItem_ToggleVirtualPanel;
		dock.uMask = DWS_DF_CONT_LEFT | DWS_ICONTAB;
		dock.pszIconTab = iconPath.c_str();
		dock.pszModuleName = "VirtualFolders.so";
		host().npp(NPPM_DMMREGASDCKDLG, 0, reinterpret_cast<LPARAM>(&dock));
		return true;
	}

	int currentScintillaView()
	{
		int view = MAIN_VIEW;
		host().npp(NPPM_GETCURRENTSCINTILLA, 0, reinterpret_cast<LPARAM>(&view));
		return view;
	}

	void toggleVirtualPanel()
	{
		if (!panel)
		{
			if (!createPanel())
				return;
			host().npp(NPPM_DMMSHOW, 0, reinterpret_cast<LPARAM>(panel.data()));
			updateVirtualPanel(static_cast<UINT_PTR>(host().npp(NPPM_GETCURRENTBUFFERID)), currentScintillaView());
			cfg.virtualFoldersTabSelected = true;
		}
		else if (panel->isVisible())
		{
			host().npp(NPPM_DMMHIDE, 0, reinterpret_cast<LPARAM>(panel.data()));
			cfg.virtualFoldersTabSelected = false;
		}
		else
		{
			updateVirtualPanel(static_cast<UINT_PTR>(host().npp(NPPM_GETCURRENTBUFFERID)), currentScintillaView());
			host().npp(NPPM_DMMSHOW, 0, reinterpret_cast<LPARAM>(panel.data()));
			cfg.virtualFoldersTabSelected = true;
		}
	}

	// ---- Override ShortCuts (PluginFramework.cpp SubclassProc): the keys of Next/Previous Tab ----

	std::vector<QAction*> tabActions(int cmd)
	{
		std::vector<QAction*> out;
		for (QAction* a : mainWindow()->findChildren<QAction*>())
			if (a->data().toInt() == cmd && !a->shortcuts().isEmpty())
				out.push_back(a);
		return out;
	}

	int tabCommandOf(const QKeyEvent* ke)
	{
		const QKeySequence seq(ke->keyCombination());
		for (int cmd : { IDM_VIEW_TAB_NEXT, IDM_VIEW_TAB_PREV })
			for (QAction* a : tabActions(cmd))
				for (const QKeySequence& s : a->shortcuts())
					if (s == seq)
						return cmd;
		return 0;
	}

	class ShortcutFilter : public QObject
	{
	public:
		bool eventFilter(QObject* obj, QEvent* e) override
		{
			if ((e->type() != QEvent::ShortcutOverride && e->type() != QEvent::KeyPress) || obj != QApplication::focusWidget() || !panel)
				return false;
			auto* ke = static_cast<QKeyEvent*>(e);
			const int cmd = tabCommandOf(ke);
			if (!cmd)
				return false;
			if (e->type() == QEvent::ShortcutOverride)
			{
				e->accept(); // the key comes as a key press, not as the menu's shortcut
				return true;
			}
			activateSibling(cmd == IDM_VIEW_TAB_PREV);
			return true;
		}
	};
	QPointer<ShortcutFilter> shortcutFilter;

	void toggleShortcutOverride()
	{
		cfg.overrideShortcuts = !cfg.overrideShortcuts;
		if (cfg.overrideShortcuts && !shortcutFilter)
		{
			shortcutFilter = new ShortcutFilter;
			qApp->installEventFilter(shortcutFilter);
		}
		else if (!cfg.overrideShortcuts && shortcutFilter)
			delete shortcutFilter;
		host().setMenuCheck(funcItems[menuItem_ShortcutOverrider], cfg.overrideShortcuts);
	}

	// ---- dialogs (Settings.cpp, About.cpp) ----

	QString shortcutText(int cmd, const QString& fallback)
	{
		const std::vector<QAction*> actions = tabActions(cmd);
		return actions.empty() ? fallback : actions.front()->shortcut().toString(QKeySequence::NativeText);
	}
	QString actionName(int cmd, const QString& fallback)
	{
		const std::vector<QAction*> actions = tabActions(cmd);
		return actions.empty() ? fallback : actions.front()->text().remove(QLatin1Char('&'));
	}

	void showSettingsDialog()
	{
		QDialog dlg(mainWindow());
		dlg.setObjectName(QStringLiteral("VirtualFoldersSettings"));
		dlg.setWindowTitle(QStringLiteral("Settings"));
		auto* layout = new QVBoxLayout(&dlg);
		auto* form = new QFormLayout;
		auto* size = new QSpinBox;
		size->setObjectName(QStringLiteral("fontSize"));
		size->setRange(5, 5000);
		size->setValue(cfg.fontSize);
		auto* family = new QComboBox;
		family->setObjectName(QStringLiteral("fontFamily"));
		family->addItems(QFontDatabase::families());
		const QString currentFamily = cfg.fontFamily.isEmpty() ? QApplication::font().family() : cfg.fontFamily;
		if (family->findText(currentFamily) < 0)
			family->insertItem(0, currentFamily);
		family->setCurrentText(currentFamily);
		form->addRow(QStringLiteral("Font Size:"), size);
		form->addRow(QStringLiteral("Font Family:"), family);
		layout->addLayout(form);
		auto* override = new QCheckBox(QStringLiteral("Override Shortcuts"));
		override->setObjectName(QStringLiteral("overrideShortcuts"));
		override->setChecked(cfg.overrideShortcuts);
		layout->addWidget(override);
		auto* list = new QTreeWidget;
		list->setObjectName(QStringLiteral("actionList"));
		list->setRootIsDecorated(false);
		list->setHeaderLabels({ QStringLiteral("Action"), QStringLiteral("Shortcut") });
		list->addTopLevelItem(new QTreeWidgetItem(QStringList { actionName(IDM_VIEW_TAB_PREV, QStringLiteral("Previous Tab")), shortcutText(IDM_VIEW_TAB_PREV, QStringLiteral("Ctrl+PageUp")) }));
		list->addTopLevelItem(new QTreeWidgetItem(QStringList { actionName(IDM_VIEW_TAB_NEXT, QStringLiteral("Next Tab")), shortcutText(IDM_VIEW_TAB_NEXT, QStringLiteral("Ctrl+PageDown")) }));
		list->header()->setSectionResizeMode(0, QHeaderView::Stretch);
		list->setMaximumHeight(100);
		layout->addWidget(list);
		auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel | QDialogButtonBox::Apply);
		buttons->button(QDialogButtonBox::Ok)->setObjectName(QStringLiteral("okButton"));
		buttons->button(QDialogButtonBox::Apply)->setObjectName(QStringLiteral("applyButton"));
		layout->addWidget(buttons);
		auto apply = [&] {
			cfg.fontSize = size->value();
			cfg.fontFamily = family->currentText();
			if (panel)
				panel->setFontSize();
			updateMenuTexts();
			if (override->isChecked() != cfg.overrideShortcuts)
				toggleShortcutOverride();
		};
		QObject::connect(buttons->button(QDialogButtonBox::Apply), &QPushButton::clicked, &dlg, apply);
		QObject::connect(buttons, &QDialogButtonBox::accepted, &dlg, [&] {
			apply();
			dlg.accept();
		});
		QObject::connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
		dlg.exec();
	}

	void showAboutDialog()
	{
		QDialog dlg(mainWindow());
		dlg.setObjectName(QStringLiteral("VirtualFoldersAbout"));
		dlg.setWindowTitle(QString::fromStdString(nplx::aboutTitle(NPLX_PORT_INFO)));
		auto* layout = new QVBoxLayout(&dlg);
		// NPLX: the NotePadLX About header (rule: <name>NotePadLX, our repo first, then the original's credit)
		const nplx::PortInfo port = NPLX_PORT_INFO;
		auto* header = new QLabel(QStringLiteral("<b>%1</b> %2<br>A NotePadLX port: <a href=\"%3\">%3</a><br>Based on %4 by %5<br><a href=\"%6\">%6</a>")
				.arg(QString::fromStdString(nplx::portedName(port.folder)), QString::fromUtf8(port.version), QString::fromStdString(nplx::portUrl(port.folder)),
					QString::fromUtf8(port.name), QString::fromUtf8(port.author), QString::fromUtf8(port.upstream)));
		header->setObjectName(QStringLiteral("aboutHeader"));
		header->setOpenExternalLinks(true);
		header->setAlignment(Qt::AlignHCenter);
		layout->addWidget(header);
		auto* description = new QLabel(text("IDC_ABOUT_DESCRIPTION"));
		description->setWordWrap(true);
		layout->addWidget(description);
		auto* version = new QLabel(text("ID_ABOUT_VERSION") + QString::fromLatin1(VERSION) + (sizeof(void*) == 8 ? QStringLiteral(" (x64).") : QStringLiteral(" (x86).")));
		version->setObjectName(QStringLiteral("aboutVersion"));
		layout->addWidget(version);
		auto* more = new QPushButton(QStringLiteral("&More about Virtual Folders"));
		more->setObjectName(QStringLiteral("moreButton"));
		more->setToolTip(QStringLiteral("Show change log, license and other information."));
		layout->addWidget(more);
		auto* ok = new QPushButton(QStringLiteral("OK"));
		ok->setObjectName(QStringLiteral("okButton"));
		ok->setDefault(true);
		layout->addWidget(ok, 0, Qt::AlignHCenter);
		QObject::connect(ok, &QPushButton::clicked, &dlg, &QDialog::accept);
		QObject::connect(more, &QPushButton::clicked, &dlg, [&dlg] {
			const QString dir = pluginDir();
			for (const char* name : { "CHANGELOG.md", "LICENSE.txt", "README.md" })
			{
				const QString path = dir + QLatin1Char('/') + QString::fromLatin1(name);
				if (!QFileInfo::exists(path))
					continue;
				const QByteArray utf8 = path.toUtf8();
				host().npp(NPPM_DOOPEN_UTF8, 0, reinterpret_cast<LPARAM>(utf8.constData()));
				if (!host().sci(SCI_GETREADONLY))
					host().npp(NPPM_MENUCOMMAND, 0, IDM_EDIT_TOGGLEREADONLY);
			}
			const QByteArray changes = (dir + QStringLiteral("/CHANGELOG.md")).toUtf8();
			host().npp(NPPM_SWITCHTOFILE_UTF8, 0, reinterpret_cast<LPARAM>(changes.constData()));
			dlg.accept();
		});
		dlg.exec();
	}

	// ---- commands and notifications (Plugin.cpp, ProcessNotifications.cpp) ----

	void increaseFontSize()
	{
		if (!panel)
			return;
		cfg.fontSize++;
		panel->setFontSize();
		updateMenuTexts();
	}
	void decreaseFontSize()
	{
		if (!panel)
			return;
		if (cfg.fontSize > 6)
			cfg.fontSize--;
		panel->setFontSize();
		updateMenuTexts();
	}

	bool ready = false;
	bool shuttingDown = false;

	void setEdited(UINT_PTR id, bool edited)
	{
		if (!panel)
			return;
		for (int view : { MAIN_VIEW, SUB_VIEW })
			if (QTreeWidgetItem* item = panel->findFile(id, view))
			{
				item->setData(0, RoleEdited, edited);
				updateIcon(item);
			}
	}

	void notify(SCNotification* n)
	{
		const auto id = static_cast<UINT_PTR>(n->nmhdr.idFrom);
		const auto from = n->nmhdr.hwndFrom;
		if (from != host().data()._nppHandle)
		{
			if (!ready || shuttingDown || !panel)
				return;
			if (n->nmhdr.code == SCN_SAVEPOINTLEFT || n->nmhdr.code == SCN_SAVEPOINTREACHED)
				setEdited(static_cast<UINT_PTR>(host().npp(NPPM_GETCURRENTBUFFERID)), n->nmhdr.code == SCN_SAVEPOINTLEFT);
			return;
		}
		switch (n->nmhdr.code)
		{
			case NPPN_READY:
				ready = true;
				loadLocalization();
				updateMenuTexts();
				if (cfg.overrideShortcuts)
				{
					cfg.overrideShortcuts = false;
					toggleShortcutOverride();
				}
				if (cfg.virtualFoldersTabSelected && !panel)
					toggleVirtualPanel();
				break;
			case NPPN_BEFORESHUTDOWN:
				shuttingDown = true;
				break;
			case NPPN_CANCELSHUTDOWN:
				shuttingDown = false;
				break;
			case NPPN_BUFFERACTIVATED:
				if (ready && !shuttingDown && panel)
				{
					const int view = inView(id, currentScintillaView()) ? currentScintillaView() : (inView(id, MAIN_VIEW) ? MAIN_VIEW : SUB_VIEW);
					syncBuffer(id);
					updateVirtualPanel(id, view);
				}
				break;
			case NPPN_FILECLOSED:
				if (ready && !shuttingDown && panel)
					syncBuffer(id);
				break;
			case NPPN_FILERENAMED:
				if (ready && panel)
				{
					const std::string path = host().pathOfBuffer(id);
					for (int view : { MAIN_VIEW, SUB_VIEW })
						if (QTreeWidgetItem* item = panel->findFile(id, view))
						{
							item->setText(0, QString::fromStdString(nameOf(path)));
							item->setData(0, RolePath, QString::fromStdString(path));
						}
					writeJsonFile();
				}
				break;
			case NPPN_FILESAVED:
				if (ready && panel)
				{
					const std::string path = host().pathOfBuffer(id);
					for (int view : { MAIN_VIEW, SUB_VIEW })
						if (QTreeWidgetItem* item = panel->findFile(id, view))
						{
							item->setText(0, QString::fromStdString(nameOf(path)));
							item->setData(0, RolePath, QString::fromStdString(path));
							item->setData(0, RoleReadOnly, false);
							item->setData(0, RoleEdited, false);
							item->setData(0, RoleBackup, QString());
							updateIcon(item);
						}
					writeJsonFile();
				}
				break;
			case NPPN_READONLYCHANGED:
				if (ready && panel)
				{
					const auto buffer = reinterpret_cast<UINT_PTR>(n->nmhdr.hwndFrom);
					for (int view : { MAIN_VIEW, SUB_VIEW })
						if (QTreeWidgetItem* item = panel->findFile(buffer, view))
						{
							item->setData(0, RoleReadOnly, (id & DOCSTATUS_READONLY) != 0);
							updateIcon(item);
						}
				}
				break;
			case NPPN_DARKMODECHANGED:
			case NPPN_WORDSTYLESUPDATED:
				if (panel)
					panel->updateColors();
				break;
			case NPPN_NATIVELANGCHANGED:
				loadLocalization();
				updateMenuTexts();
				break;
			case NPPN_SHUTDOWN:
				cfg.virtualFoldersTabSelected = panel && panel->isVisible();
				if (panel)
					writeJsonFile();
				saveConfiguration();
				delete shortcutFilter;
				break;
			default:
				break;
		}
	}

	LRESULT message(UINT, WPARAM, LPARAM) { return TRUE; }

	void cmdToggle() { toggleVirtualPanel(); }
	void cmdSettings() { showSettingsDialog(); }
	void cmdOverride() { toggleShortcutOverride(); }
	void cmdIncrease() { increaseFontSize(); }
	void cmdDecrease() { decreaseFontSize(); }
	void cmdAbout() { showAboutDialog(); }

	struct Init
	{
		Init()
		{
			const std::pair<const char*, PFUNCPLUGINCMD> items[nbFunc] = { { "Show Virtual Folder Panel", cmdToggle }, { "Settings...", cmdSettings },
				{ "Override ShortCuts", cmdOverride }, { "Increase Plugin Font Size: 9px", cmdIncrease }, { "Decrease Plugin Font Size: 9px", cmdDecrease },
				{ "Help/About...", cmdAbout } };
			for (int i = 0; i < nbFunc; i++)
			{
				nplx::setItemName(funcItems[i], items[i].first);
				funcItems[i]._pFunc = items[i].second;
			}
		}
	} init;

	FuncItem* funcs()
	{
		// getFuncsArray: the configuration, then the menu names in the language and font size
		static bool loaded = false;
		if (!loaded)
		{
			loaded = true;
			loadConfiguration();
			loadLocalization();
			const std::pair<int, QString> labels[] = { { menuItem_ToggleVirtualPanel, text("IDM_SHOW_VIRTUAL_PANEL") }, { menuItem_Settings, text("IDM_SETTINGS") },
				{ menuItem_ShortcutOverrider, text("IDM_SHORTCUT_OVERRIDE") }, { menuItem_IncreaseFont, fontIncreaseLabel() }, { menuItem_DecreaseFont, fontDecreaseLabel() },
				{ menuItem_About, text("IDM_ABOUT") } };
			for (const auto& [index, label] : labels)
				nplx::setItemName(funcItems[index], label.toStdString().c_str());
			funcItems[menuItem_ShortcutOverrider]._init2Check = cfg.overrideShortcuts;
		}
		return funcItems;
	}
}

NPLX_PLUGIN_ENTRY_POINTS(PLUGIN_NAME, funcs(), nbFunc, notify, message)
