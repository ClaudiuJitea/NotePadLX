// NotePadLX rewrite of Virtual Tab Groups 1.0.0 by James Shaver (C#, MIT), https://github.com/JamesShaver/VirtualTabGroups
//
// A docked panel where open documents are organised into virtual folders that persist across sessions: nested
// folders, multi-select drag and drop (into a folder, or above/below a node; a folder can't go into itself), aliases
// for files of the same name in one folder ("User(1).php", re-resolved when moved), Add Active File, Add All Open
// Files, New Folder (renamed in place), Rename (the label only), Remove (asks for a non-empty folder; never deletes a
// file), open/switch by double-click or Enter (unsaved buffers by name, a message if gone), Copy full path, Reveal in
// file manager, Expand/Collapse All, the empty hint "Right-click here to add open files", tooltips with the path.
// Closing a tab removes its entries (not while NotePadLX shuts down); unsaved buffers that no longer exist are purged at
// start-up. The tree is saved (debounced) to <plugins config>/VirtualTabGroups/state.json with upstream's schema
// (schemaVersion 1, lastSelectedId, root), a corrupt file is backed up as state.json.corrupt-<time>-<random>, a newer
// schema makes the session read-only. Keys: Ctrl+Shift+T toggles the panel; in the panel Enter, F2, Delete, Ctrl+N,
// Ctrl+Shift+A, Ctrl+Shift+Alt+A.
//
// NPLX: "Reveal in Explorer" opens the folder in the desktop's file manager; the panel's visibility is remembered in
// <plugins config>/VirtualTabGroups/settings.ini (upstream relies on Notepad++'s docking layout); file paths compare
// case-sensitively; no plugin.log crash log; the panel follows the Qt palette (NotePadLX's theme) instead of drawing
// dark mode itself.

#include <QApplication>
#include <QClipboard>
#include <QDateTime>
#include <QDesktopServices>
#include <QDir>
#include <QDropEvent>
#include <QFile>
#include <QFileInfo>
#include <QHeaderView>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QMenu>
#include <QMessageBox>
#include <QPainter>
#include <QPointer>
#include <QRandomGenerator>
#include <QRegularExpression>
#include <QSaveFile>
#include <QTimer>
#include <QTreeWidget>
#include <QUrl>
#include <QUuid>
#include <QVBoxLayout>

#include <dlfcn.h>

#include <string>

#include "NplxPluginKit.h"
#include "NplxIcons.h"
#include "PluginDockingQt.h"

using nplx::host;

namespace
{
constexpr const char* kName = "Virtual Tab Groups";
constexpr int kSchema = 1;

enum Role
{
	kType = Qt::UserRole, // 0 folder, 1 file
	kId,
	kPath,
	kLabel
};

std::string pluginDir()
{
	Dl_info info{};
	dladdr(reinterpret_cast<void*>(&pluginDir), &info);
	const std::string p = info.dli_fname ? info.dli_fname : "";
	return p.substr(0, p.find_last_of('/'));
}

QString configDir() { return QString::fromStdString(host().pluginsConfigDir()) + QStringLiteral("/VirtualTabGroups"); }
QString statePath() { return configDir() + QStringLiteral("/state.json"); }

bool isFile(const QTreeWidgetItem* i) { return i && i->data(0, kType).toInt() == 1; }
QString idOf(const QTreeWidgetItem* i) { return i->data(0, kId).toString(); }
QString newId() { return QUuid::createUuid().toString(QUuid::WithoutBraces); }
bool isUnsaved(const QString& path) { return !path.startsWith(QLatin1Char('/')); }

// ----------------------------------------------------------------------------------------- open documents

QStringList openFiles()
{
	QStringList out;
	for (int view : { MAIN_VIEW, SUB_VIEW })
	{
		const int n = static_cast<int>(host().npp(NPPM_GETNBOPENFILES, 0, view == MAIN_VIEW ? PRIMARY_VIEW : SECOND_VIEW));
		for (int i = 0; i < n; ++i)
		{
			const LRESULT id = host().npp(NPPM_GETBUFFERIDFROMPOS, static_cast<WPARAM>(i), view);
			if (!id)
				continue;
			const QString p = QString::fromStdString(host().pathOfBuffer(static_cast<UINT_PTR>(id)));
			if (!p.isEmpty() && !out.contains(p))
				out << p;
		}
	}
	return out;
}

// ------------------------------------------------------------------------------------------------ the tree

FuncItem g_funcs[2];

class Tree;
class Panel;
QPointer<Panel> g_panel;
bool g_visible = false;
bool g_shuttingDown = false;

// AliasResolver.Resolve: the name a file gets in a folder, "stem(n).ext" when the name is taken
QString resolveAlias(QTreeWidgetItem* folder, const QString& path, const QTreeWidgetItem* except = nullptr)
{
	const QFileInfo fi(path);
	const QString base = fi.fileName();
	const int dot = base.lastIndexOf(QLatin1Char('.'));
	const QString stem = dot > 0 ? base.left(dot) : base, ext = dot > 0 ? base.mid(dot) : QString();
	const QRegularExpression pattern(QStringLiteral("^") + QRegularExpression::escape(stem) + QStringLiteral("(?:\\((\\d+)\\))?")
		+ QRegularExpression::escape(ext) + QStringLiteral("$"));
	QSet<int> taken;
	bool baseTaken = false;
	for (int i = 0; i < folder->childCount(); ++i)
	{
		const QTreeWidgetItem* c = folder->child(i);
		if (!isFile(c) || c == except)
			continue;
		const auto m = pattern.match(c->data(0, kLabel).toString());
		if (!m.hasMatch())
			continue;
		if (m.capturedLength(1))
			taken.insert(m.captured(1).toInt());
		else
			baseTaken = true;
	}
	if (!baseTaken)
		return base;
	for (int n = 1;; ++n)
		if (!taken.contains(n))
			return stem + QLatin1Char('(') + QString::number(n) + QLatin1Char(')') + ext;
}

class Tree : public QTreeWidget
{
public:
	std::function<void()> changed;
	std::function<void(const QString&)> openFile;
	std::function<void(int)> key; // 0 new folder, 1 add active, 2 add all

	Tree()
	{
		setObjectName(QStringLiteral("tree"));
		setHeaderHidden(true);
		setSelectionMode(QAbstractItemView::ExtendedSelection);
		setDragDropMode(QAbstractItemView::InternalMove);
		setDefaultDropAction(Qt::MoveAction);
		setEditTriggers(QAbstractItemView::EditKeyPressed); // F2
		setAutoExpandDelay(500);
		setContextMenuPolicy(Qt::CustomContextMenu);
		invisibleRootItem()->setFlags(invisibleRootItem()->flags() | Qt::ItemIsDropEnabled);
	}

protected:
	// the panel's keys win over NotePadLX's shortcuts while the tree has the focus
	bool event(QEvent* e) override
	{
		if (e->type() == QEvent::ShortcutOverride)
		{
			auto* k = static_cast<QKeyEvent*>(e);
			const auto mods = k->modifiers() & (Qt::ControlModifier | Qt::ShiftModifier | Qt::AltModifier);
			if ((k->key() == Qt::Key_N && mods == Qt::ControlModifier) || (k->key() == Qt::Key_A && (mods & Qt::ControlModifier) && (mods & Qt::ShiftModifier))
				|| ((k->key() == Qt::Key_Delete || k->key() == Qt::Key_F2 || k->key() == Qt::Key_Return || k->key() == Qt::Key_Enter) && !mods))
			{
				e->accept();
				return true;
			}
		}
		return QTreeWidget::event(e);
	}

	void dropEvent(QDropEvent* e) override
	{
		// no folder into itself or a descendant
		QTreeWidgetItem* target = itemAt(e->position().toPoint());
		for (QTreeWidgetItem* s : selectedItems())
			for (QTreeWidgetItem* t = target; t; t = t->parent())
				if (t == s && !isFile(s))
				{
					e->ignore();
					return;
				}
		QHash<QTreeWidgetItem*, QTreeWidgetItem*> before;
		for (QTreeWidgetItem* s : selectedItems())
			before.insert(s, s->parent() ? s->parent() : invisibleRootItem());
		QTreeWidget::dropEvent(e);
		for (auto it = before.cbegin(); it != before.cend(); ++it)
		{
			QTreeWidgetItem* now = it.key()->parent() ? it.key()->parent() : invisibleRootItem();
			if (isFile(it.key()) && now != it.value())
			{
				const QString alias = resolveAlias(now, it.key()->data(0, kPath).toString(), it.key());
				it.key()->setData(0, kLabel, alias);
				it.key()->setText(0, alias);
			}
		}
		if (changed)
			changed();
	}

	void keyPressEvent(QKeyEvent* e) override
	{
		QTreeWidgetItem* cur = currentItem();
		const auto mods = e->modifiers() & (Qt::ControlModifier | Qt::ShiftModifier | Qt::AltModifier);
		if ((e->key() == Qt::Key_Return || e->key() == Qt::Key_Enter) && isFile(cur) && state() != EditingState)
		{
			openFile(cur->data(0, kPath).toString());
			return;
		}
		if (e->key() == Qt::Key_N && mods == Qt::ControlModifier)
			return key(0);
		if (e->key() == Qt::Key_A && mods == (Qt::ControlModifier | Qt::ShiftModifier))
			return key(1);
		if (e->key() == Qt::Key_A && mods == (Qt::ControlModifier | Qt::ShiftModifier | Qt::AltModifier))
			return key(2);
		if (e->key() == Qt::Key_Delete && cur && state() != EditingState)
			return key(3);
		QTreeWidget::keyPressEvent(e);
	}

	void paintEvent(QPaintEvent* e) override
	{
		QTreeWidget::paintEvent(e);
		if (topLevelItemCount() == 0)
		{
			QPainter p(viewport());
			p.setPen(palette().color(QPalette::PlaceholderText));
			p.drawText(viewport()->rect(), Qt::AlignCenter | Qt::TextWordWrap, QStringLiteral("Right-click here to add open files"));
		}
	}
};

class Panel : public QWidget
{
public:
	Tree* tree;
	QString rootId = newId();
	bool readOnly = false;
	bool loading = false;
	QTimer saveTimer;
	QString saveError; // the last failure shown (once)

	Panel()
	{
		setObjectName(QStringLiteral("VirtualTabGroups"));
		auto* layout = new QVBoxLayout(this);
		layout->setContentsMargins(0, 0, 0, 0);
		tree = new Tree;
		layout->addWidget(tree);
		saveTimer.setSingleShot(true);
		saveTimer.setInterval(500);
		QObject::connect(&saveTimer, &QTimer::timeout, this, [this] { save(); });
		tree->changed = [this] { markDirty(); };
		tree->openFile = [](const QString& p) { open(p); };
		tree->key = [this](int k) {
			QTreeWidgetItem* folder = targetFolder(tree->currentItem());
			switch (k)
			{
				case 0: newFolder(folder); break;
				case 1: addActive(folder); break;
				case 2: addAllOpen(folder); break;
				default: remove(tree->currentItem()); break;
			}
		};
		QObject::connect(tree, &QTreeWidget::itemDoubleClicked, this, [](QTreeWidgetItem* i) {
			if (isFile(i))
				open(i->data(0, kPath).toString());
		});
		QObject::connect(tree, &QTreeWidget::itemChanged, this, [this](QTreeWidgetItem* i) {
			if (loading)
				return;
			const QString text = i->text(0).trimmed();
			if (text.isEmpty())
			{
				const QSignalBlocker b(tree);
				i->setText(0, i->data(0, kLabel).toString());
				return;
			}
			if (text != i->data(0, kLabel).toString())
			{
				i->setData(0, kLabel, text);
				markDirty();
			}
		});
		QObject::connect(tree, &QTreeWidget::itemExpanded, this, [this] { if (!loading) markDirty(); });
		QObject::connect(tree, &QTreeWidget::itemCollapsed, this, [this] { if (!loading) markDirty(); });
		QObject::connect(tree, &QTreeWidget::currentItemChanged, this, [this] { if (!loading) markDirty(); });
		QObject::connect(tree, &QWidget::customContextMenuRequested, this, [this](const QPoint& p) { contextMenu(p); });
		load();
	}

	QTreeWidgetItem* targetFolder(QTreeWidgetItem* i) const { return i && !isFile(i) ? i : tree->invisibleRootItem(); }

	QTreeWidgetItem* makeItem(bool file, const QString& id, const QString& name, const QString& path = QString())
	{
		auto* i = new QTreeWidgetItem;
		i->setData(0, kType, file ? 1 : 0);
		i->setData(0, kId, id);
		i->setData(0, kLabel, name);
		i->setText(0, name);
		Qt::ItemFlags f = Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsDragEnabled | Qt::ItemIsEditable;
		if (file)
		{
			i->setData(0, kPath, path);
			i->setToolTip(0, path);
			i->setIcon(0, style()->standardIcon(QStyle::SP_FileIcon));
		}
		else
		{
			f |= Qt::ItemIsDropEnabled;
			i->setIcon(0, style()->standardIcon(QStyle::SP_DirIcon));
		}
		i->setFlags(f);
		return i;
	}

	// ---------------------------------------------------------------------------------------- the state file

	QJsonObject toJson(QTreeWidgetItem* i, bool root = false) const
	{
		QJsonObject o;
		if (!root && isFile(i))
		{
			o[QStringLiteral("type")] = QStringLiteral("file");
			o[QStringLiteral("id")] = idOf(i);
			o[QStringLiteral("name")] = i->data(0, kLabel).toString();
			o[QStringLiteral("path")] = i->data(0, kPath).toString();
			return o;
		}
		o[QStringLiteral("type")] = QStringLiteral("folder");
		o[QStringLiteral("id")] = root ? rootId : idOf(i);
		o[QStringLiteral("name")] = root ? QString() : i->data(0, kLabel).toString();
		o[QStringLiteral("expanded")] = root ? false : i->isExpanded();
		QJsonArray children;
		for (int c = 0; c < i->childCount(); ++c)
			children.append(toJson(i->child(c)));
		o[QStringLiteral("children")] = children;
		return o;
	}

	// throws on a malformed node
	void fromJson(const QJsonObject& o, QTreeWidgetItem* parent, QList<QTreeWidgetItem*>* expanded)
	{
		const QString type = o.value(QStringLiteral("type")).toString();
		const QString id = o.value(QStringLiteral("id")).toString();
		if (QUuid::fromString(id).isNull())
			throw 1;
		if (type == QLatin1String("file"))
			parent->addChild(makeItem(true, id, o.value(QStringLiteral("name")).toString(), o.value(QStringLiteral("path")).toString()));
		else if (type == QLatin1String("folder"))
		{
			QTreeWidgetItem* f = makeItem(false, id, o.value(QStringLiteral("name")).toString());
			parent->addChild(f);
			if (o.value(QStringLiteral("expanded")).toBool())
				*expanded << f;
			for (const QJsonValue c : o.value(QStringLiteral("children")).toArray())
				fromJson(c.toObject(), f, expanded);
		}
		else
			throw 1;
	}

	QString backupCorrupt()
	{
		QString token;
		for (int i = 0; i < 11; ++i)
			token += QLatin1Char("abcdefghijklmnopqrstuvwxyz0123456789"[QRandomGenerator::global()->bounded(36)]);
		const QString backup = statePath() + QStringLiteral(".corrupt-") + QDateTime::currentDateTimeUtc().toString(QStringLiteral("yyyyMMdd-HHmmss")) + QStringLiteral("Z-") + token;
		if (!QFile::rename(statePath(), backup))
			return QString();
		return backup;
	}

	void load()
	{
		loading = true;
		tree->clear();
		QFile f(statePath());
		if (f.open(QIODevice::ReadOnly) && f.size() > 0)
		{
			const QJsonDocument doc = QJsonDocument::fromJson(f.readAll());
			f.close();
			const QJsonObject env = doc.object();
			const int schema = env.contains(QStringLiteral("schemaVersion")) ? env.value(QStringLiteral("schemaVersion")).toInt() : kSchema;
			bool corrupt = !doc.isObject();
			if (!corrupt && schema > kSchema)
			{
				readOnly = true;
				QTimer::singleShot(0, [schema] {
					nplx::messageBox(kName, QStringLiteral("The state file was written by a newer version of Virtual Tab Groups (schema %1; this version understands %2).\n\n"
														  "The panel is read-only for this session so the newer data is not overwritten.")
												.arg(schema)
												.arg(kSchema)
												.toStdString());
				});
			}
			else if (!corrupt)
			{
				const QJsonObject root = env.value(QStringLiteral("root")).toObject();
				QList<QTreeWidgetItem*> expanded;
				try
				{
					if (root.value(QStringLiteral("type")).toString() != QLatin1String("folder"))
						throw 1;
					rootId = root.value(QStringLiteral("id")).toString();
					if (QUuid::fromString(rootId).isNull())
						throw 1;
					for (const QJsonValue c : root.value(QStringLiteral("children")).toArray())
						fromJson(c.toObject(), tree->invisibleRootItem(), &expanded);
				}
				catch (int)
				{
					tree->clear();
					rootId = newId();
					corrupt = true;
				}
				for (QTreeWidgetItem* e : expanded)
					e->setExpanded(true);
				const QString last = env.value(QStringLiteral("lastSelectedId")).toString();
				if (!corrupt && !last.isEmpty())
					if (QTreeWidgetItem* s = find(tree->invisibleRootItem(), last))
						tree->setCurrentItem(s);
			}
			if (corrupt)
			{
				const QString backup = backupCorrupt();
				if (!backup.isEmpty())
					QTimer::singleShot(0, [backup] {
						nplx::messageBox(kName, ("The Virtual Tab Groups state file could not be read and was backed up to:\n\n" + backup
													+ "\n\nThe panel starts with an empty tree.")
													.toStdString(),
							true);
					});
			}
		}
		loading = false;
	}

	QTreeWidgetItem* find(QTreeWidgetItem* in, const QString& id) const
	{
		for (int c = 0; c < in->childCount(); ++c)
		{
			QTreeWidgetItem* i = in->child(c);
			if (idOf(i) == id)
				return i;
			if (QTreeWidgetItem* f = find(i, id))
				return f;
		}
		return nullptr;
	}

	void markDirty()
	{
		if (!readOnly)
			saveTimer.start();
	}

	void save()
	{
		saveTimer.stop();
		if (readOnly)
			return;
		QJsonObject env;
		env[QStringLiteral("schemaVersion")] = kSchema;
		env[QStringLiteral("lastSelectedId")] = tree->currentItem() ? QJsonValue(idOf(tree->currentItem())) : QJsonValue(QJsonValue::Null);
		env[QStringLiteral("root")] = toJson(tree->invisibleRootItem(), true);
		QDir().mkpath(configDir());
		QSaveFile f(statePath());
		const bool ok = f.open(QIODevice::WriteOnly) && f.write(QJsonDocument(env).toJson(QJsonDocument::Indented)) >= 0 && f.commit();
		if (ok)
			saveError.clear();
		else if (saveError.isEmpty())
		{
			saveError = f.errorString();
			nplx::messageBox(kName, ("Could not save the Virtual Tab Groups state to " + statePath() + ":\n" + saveError).toStdString(), true);
		}
	}

	// -------------------------------------------------------------------------------------------- actions

	bool addFile(QTreeWidgetItem* folder, const QString& path)
	{
		for (int c = 0; c < folder->childCount(); ++c)
			if (isFile(folder->child(c)) && folder->child(c)->data(0, kPath).toString() == path)
				return false;
		folder->addChild(makeItem(true, newId(), resolveAlias(folder, path), path));
		if (folder != tree->invisibleRootItem())
			folder->setExpanded(true);
		return true;
	}

	void addActive(QTreeWidgetItem* folder)
	{
		const QString path = QString::fromStdString(host().currentPath());
		if (!path.isEmpty() && addFile(folder, path))
			markDirty();
	}

	void addAllOpen(QTreeWidgetItem* folder)
	{
		bool any = false;
		for (const QString& p : openFiles())
			any = addFile(folder, p) || any;
		if (any)
			markDirty();
	}

	void newFolder(QTreeWidgetItem* folder)
	{
		QTreeWidgetItem* f = makeItem(false, newId(), QStringLiteral("New Folder"));
		folder->addChild(f);
		if (folder != tree->invisibleRootItem())
			folder->setExpanded(true);
		tree->setCurrentItem(f);
		tree->editItem(f);
		markDirty();
	}

	static int countDescendants(QTreeWidgetItem* f)
	{
		int n = 0;
		for (int c = 0; c < f->childCount(); ++c)
			n += 1 + countDescendants(f->child(c));
		return n;
	}

	void remove(QTreeWidgetItem* i)
	{
		if (!i)
			return;
		if (!isFile(i) && i->childCount() > 0
			&& QMessageBox::warning(this, QString::fromLatin1(kName),
				   QStringLiteral("Remove '%1' and %2 item(s)?\n\nFiles on disk will not be deleted.").arg(i->data(0, kLabel).toString()).arg(countDescendants(i)),
				   QMessageBox::Ok | QMessageBox::Cancel)
				!= QMessageBox::Ok)
			return;
		delete i;
		markDirty();
	}

	int removeAllByPath(QTreeWidgetItem* in, const QString& path)
	{
		int n = 0;
		for (int c = in->childCount() - 1; c >= 0; --c)
		{
			QTreeWidgetItem* i = in->child(c);
			if (isFile(i) && i->data(0, kPath).toString() == path)
			{
				delete i;
				++n;
			}
			else if (!isFile(i))
				n += removeAllByPath(i, path);
		}
		return n;
	}

	int purgeDeadUnsaved(QTreeWidgetItem* in, const QStringList& live)
	{
		int n = 0;
		for (int c = in->childCount() - 1; c >= 0; --c)
		{
			QTreeWidgetItem* i = in->child(c);
			if (isFile(i) && isUnsaved(i->data(0, kPath).toString()) && !live.contains(i->data(0, kPath).toString()))
			{
				delete i;
				++n;
			}
			else if (!isFile(i))
				n += purgeDeadUnsaved(i, live);
		}
		return n;
	}

	static void open(const QString& path)
	{
		if (path.isEmpty())
			return;
		const std::wstring w = nplx::widen(path.toStdString());
		if (isUnsaved(path))
		{
			if (!host().npp(NPPM_SWITCHTOFILE, 0, reinterpret_cast<LPARAM>(w.c_str())))
				nplx::messageBox(kName, "The unsaved document '" + path.toStdString() + "' is no longer open in NotePadLX.\n\n"
										"Its data was lost when it was closed without saving. You can remove this entry via the context menu.");
			return;
		}
		if (!host().npp(NPPM_SWITCHTOFILE, 0, reinterpret_cast<LPARAM>(w.c_str())))
			host().npp(NPPM_DOOPEN, 0, reinterpret_cast<LPARAM>(w.c_str()));
	}

	void setExpandedAll(QTreeWidgetItem* f, bool expand)
	{
		f->setExpanded(expand);
		for (int c = 0; c < f->childCount(); ++c)
			if (!isFile(f->child(c)))
				setExpandedAll(f->child(c), expand);
	}

	void contextMenu(const QPoint& pos)
	{
		QTreeWidgetItem* hit = tree->itemAt(pos);
		QMenu menu(this);
		menu.setObjectName(QStringLiteral("VirtualTabGroupsMenu"));
		if (isFile(hit))
		{
			const QString path = hit->data(0, kPath).toString();
			menu.addAction(QStringLiteral("Open"), this, [path] { open(path); });
			QAction* reveal = menu.addAction(QStringLiteral("Reveal in File Manager"), this,
				[path] { QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo(path).absolutePath())); });
			QAction* copy = menu.addAction(QStringLiteral("Copy full path"), this, [path] { QApplication::clipboard()->setText(path); });
			reveal->setEnabled(!isUnsaved(path));
			copy->setEnabled(!isUnsaved(path));
			menu.addSeparator();
			menu.addAction(QStringLiteral("Rename"), this, [this, hit] { tree->editItem(hit); });
			menu.addAction(QStringLiteral("Remove…"), this, [this, hit] { remove(hit); });
		}
		else
		{
			QTreeWidgetItem* folder = targetFolder(hit);
			menu.addAction(QStringLiteral("Add Active File"), this, [this, folder] { addActive(folder); });
			menu.addAction(QStringLiteral("Add All Open Files"), this, [this, folder] { addAllOpen(folder); });
			menu.addAction(QStringLiteral("New Folder"), this, [this, folder] { newFolder(folder); });
			if (hit)
			{
				menu.addSeparator();
				menu.addAction(QStringLiteral("Rename"), this, [this, hit] { tree->editItem(hit); });
				menu.addAction(QStringLiteral("Remove…"), this, [this, hit] { remove(hit); });
				menu.addSeparator();
				menu.addAction(QStringLiteral("Expand All"), this, [this, hit] { setExpandedAll(hit, true); });
				menu.addAction(QStringLiteral("Collapse All"), this, [this, hit] { setExpandedAll(hit, false); });
			}
		}
		menu.exec(tree->viewport()->mapToGlobal(pos));
	}
};

nplx::Settings& settings()
{
	static nplx::Settings s("VirtualTabGroups/settings");
	return s;
}

void ensurePanel()
{
	if (g_panel)
		return;
	g_panel = new Panel;
	static DockedWidgetData dock;
	static const std::string tab = nplx::iconFile(QStringLiteral("tabs"));
	dock.hClient = g_panel;
	dock.pszName = kName;
	dock.dlgID = 0;
	dock.uMask = DWS_DF_CONT_LEFT | DWS_ICONTAB;
	dock.pszIconTab = tab.c_str();
	dock.pszModuleName = "VirtualTabGroups.so";
	host().npp(NPPM_DMMREGASDCKDLG, 0, reinterpret_cast<LPARAM>(&dock));
}

void setVisible(bool visible)
{
	ensurePanel();
	host().npp(visible ? NPPM_DMMSHOW : NPPM_DMMHIDE, 0, reinterpret_cast<LPARAM>(g_panel.data()));
	g_visible = visible;
	host().setMenuCheck(g_funcs[0], visible);
	settings().setBool("Panel", "Visible", visible);
	settings().save();
}

void showPanel()
{
	if (g_panel && g_visible && !g_panel->isVisible())
		g_visible = false;
	setVisible(!g_visible);
}

void about()
{
	nplx::showAbout(NPLX_PORT_INFO, "Organize open files into virtual folders that persist across sessions.\nBy James Shaver. MIT License.");
}

FuncItem* menuItems()
{
	static bool built = false;
	if (!built)
	{
		built = true;
		nplx::setItemName(g_funcs[0], "Show Virtual Tab Groups");
		g_funcs[0]._pFunc = showPanel;
		static ShortcutKey key{ true, false, true, 'T' };
		g_funcs[0]._pShKey = &key;
		nplx::setItemName(g_funcs[1], "About Virtual Tab Groups");
		g_funcs[1]._pFunc = about;
	}
	return g_funcs;
}

void onNotify(SCNotification* n)
{
	switch (n->nmhdr.code)
	{
		case NPPN_READY:
		{
			settings().load();
			ensurePanel();
			const int purged = g_panel->purgeDeadUnsaved(g_panel->tree->invisibleRootItem(), openFiles());
			if (purged)
				g_panel->markDirty();
			if (settings().getBool("Panel", "Visible", false))
				setVisible(true);
			break;
		}
		case NPPN_FILEBEFORECLOSE:
			if (g_panel && !g_shuttingDown)
			{
				const QString path = QString::fromStdString(host().pathOfBuffer(static_cast<UINT_PTR>(n->nmhdr.idFrom)));
				if (!path.isEmpty() && g_panel->removeAllByPath(g_panel->tree->invisibleRootItem(), path))
					g_panel->markDirty();
			}
			break;
		case NPPN_BEFORESHUTDOWN:
			g_shuttingDown = true;
			settings().setBool("Panel", "Visible", g_panel && g_panel->isVisible());
			settings().save();
			break;
		case NPPN_CANCELSHUTDOWN:
			g_shuttingDown = false;
			break;
		case NPPN_SHUTDOWN:
			if (g_panel)
				g_panel->save();
			g_panel = nullptr; // NotePadLX owns the docked widget
			g_visible = false;
			break;
		default:
			break;
	}
}

LRESULT onMessage(UINT, WPARAM, LPARAM) { return TRUE; }
} // namespace

NPLX_PLUGIN_ENTRY_POINTS(kName, menuItems(), 2, onNotify, onMessage)

// NPLX: for the tests: the panel; saves now
NPLX_PLUGIN_EXPORT void* nplxVirtualTabGroupsWidget() { return static_cast<QWidget*>(g_panel.data()); }
NPLX_PLUGIN_EXPORT void nplxVirtualTabGroupsFlush()
{
	if (g_panel)
		g_panel->save();
}
NPLX_PLUGIN_EXPORT void nplxVirtualTabGroupsReload()
{
	if (g_panel)
		g_panel->load();
}
