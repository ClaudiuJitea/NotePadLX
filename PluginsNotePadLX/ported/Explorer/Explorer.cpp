// NotePadLX port of Explorer 1.9.9 by Jens Lorenz (64-bit version by oviradoi). GNU GPL v2.
//
// Two docked panels: Explorer (the folders as a tree, the files of the folder selected as a list, a filter) and
// Favorites (links to folders, files, web pages and sessions, in groups).
//
// NPLX: a rewrite in Qt of upstream's Win32 plugin (Explorer.cpp, ExplorerDialog, FileList, FavesDialog, NewDlg,
// OptionDialog, HelpDialog), its behaviour kept:
//   - the shell context menu of Windows: in its place a menu of the commands a file manager has (open, open in the
//     other view, new file and folder, rename, move to the trash, copy the path, find in files, open a terminal)
//   - the drives combo of Windows: the tree starts at "/" (the home folder a click away, User Folder)
//   - Explorer.ini keeps upstream's keys; Favorites.dat upstream's format (UTF-16 with a BOM)
//   - not taken over: the NppExec script (NppExecAppName, NppExecScriptPath are kept in the ini), the font size, drag
//     and drop

#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QDateTime>
#include <QDesktopServices>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFileIconProvider>
#include <QFileInfo>
#include <QFileSystemModel>
#include <QFileSystemWatcher>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QPointer>
#include <QProcess>
#include <QPushButton>
#include <QRegularExpression>
#include <QSplitter>
#include <QStandardPaths>
#include <QTimer>
#include <QToolBar>
#include <QTreeView>
#include <QTreeWidget>
#include <QUrl>
#include <QVBoxLayout>

#include <dlfcn.h>

#include <memory>
#include <string>
#include <vector>

#include "NplxPluginKit.h"
#include "PluginDockingQt.h"

using nplx::host;

namespace
{
const char* const kPluginName = "Explorer";
const char* const kVersion = "1.9.9";

QWidget* mainWindow() { return static_cast<QWidget*>(host().data()._nppHandle); }

QString pluginDir()
{
	Dl_info info;
	if (!::dladdr(reinterpret_cast<void*>(&pluginDir), &info) || !info.dli_fname)
		return QString();
	return QFileInfo(QString::fromUtf8(info.dli_fname)).absolutePath();
}

QIcon icon(const char* name) { return QIcon(pluginDir() + QStringLiteral("/icons/") + QLatin1String(name) + QStringLiteral(".png")); }

QString currentFile() { return QString::fromStdString(host().currentPath()); }

void openFile(const QString& path)
{
	host().npp(NPPM_DOOPEN, 0, reinterpret_cast<LPARAM>(path.toStdWString().c_str()));
}

void focusEditor()
{
	if (auto* view = static_cast<QWidget*>(host().currentView()))
		view->setFocus();
}

// ---- settings (upstream Explorer.ini, section Explorer)

enum SizeFmt { SFMT_BYTES, SFMT_KBYTE, SFMT_DYNAMIC, SFMT_DYNAMIC_EX };
enum DateFmt { DFMT_ENG, DFMT_GER };
const char* const kSizeFmt[] = { "Bytes", "kBytes", "Dynamic x b/k/M/G", "Dynamic x,x b/k/M/G" };
const char* const kDateFmt[] = { "Y/M/D HH:MM", "D.M.Y HH:MM" };

struct Props
{
	QString currentPath;
	int splitterPos = 120;
	bool ascending = true;
	int sortPos = 0;
	bool showHidden = false;
	bool viewBraces = true;
	bool viewLong = false;
	bool addExtToName = false;
	bool autoUpdate = true;
	bool useSystemIcons = true;
	int fmtSize = SFMT_KBYTE;
	int fmtDate = DFMT_ENG;
	QStringList filterHistory;
	QString lastFilter = QStringLiteral("*.*");
} g_props;

const char* const kSection = "Explorer";

bool g_propsLoaded = false;

void loadProps()
{
	g_propsLoaded = true;
	nplx::Settings ini("Explorer");
	auto s = [&](const char* key, const QString& def) { return QString::fromStdString(ini.get(kSection, key, def.toStdString())); };
	g_props.currentPath = s("LastPath", QDir::homePath());
	g_props.splitterPos = ini.getInt(kSection, "SplitterPos", 120);
	g_props.ascending = ini.getBool(kSection, "SortAsc", true);
	g_props.sortPos = std::clamp(ini.getInt(kSection, "SortPos", 0), 0, 3);
	g_props.showHidden = ini.getBool(kSection, "ShowHiddenData", false);
	g_props.viewBraces = ini.getBool(kSection, "ShowBraces", true);
	g_props.viewLong = ini.getBool(kSection, "ShowLongInfo", false);
	g_props.addExtToName = ini.getBool(kSection, "AddExtToName", false);
	g_props.autoUpdate = ini.getBool(kSection, "AutoUpdate", true);
	g_props.useSystemIcons = ini.getBool(kSection, "UseSystemIcons", true);
	g_props.fmtSize = std::clamp(ini.getInt(kSection, "SizeFormat", SFMT_KBYTE), 0, 3);
	g_props.fmtDate = std::clamp(ini.getInt(kSection, "DateFormat", DFMT_ENG), 0, 1);
	g_props.lastFilter = s("LastFilter", QStringLiteral("*.*"));
	g_props.filterHistory.clear();
	for (int i = 0; i < 20; ++i)
	{
		const QString f = s(("FilterHistory" + std::to_string(i)).c_str(), QString());
		if (!f.isEmpty())
			g_props.filterHistory << f;
	}
	if (!QFileInfo(g_props.currentPath).isDir())
		g_props.currentPath = QDir::homePath();
}

void ensureProps()
{
	if (!g_propsLoaded)
		loadProps();
}

void saveProps()
{
	if (!g_propsLoaded)
		return;
	nplx::Settings ini("Explorer");
	ini.set(kSection, "LastPath", g_props.currentPath.toStdString());
	ini.setInt(kSection, "SplitterPos", g_props.splitterPos);
	ini.setBool(kSection, "SortAsc", g_props.ascending);
	ini.setInt(kSection, "SortPos", g_props.sortPos);
	ini.setBool(kSection, "ShowHiddenData", g_props.showHidden);
	ini.setBool(kSection, "ShowBraces", g_props.viewBraces);
	ini.setBool(kSection, "ShowLongInfo", g_props.viewLong);
	ini.setBool(kSection, "AddExtToName", g_props.addExtToName);
	ini.setBool(kSection, "AutoUpdate", g_props.autoUpdate);
	ini.setBool(kSection, "UseSystemIcons", g_props.useSystemIcons);
	ini.setInt(kSection, "SizeFormat", g_props.fmtSize);
	ini.setInt(kSection, "DateFormat", g_props.fmtDate);
	ini.set(kSection, "LastFilter", g_props.lastFilter.toStdString());
	for (int i = 0; i < 20; ++i)
		ini.set(kSection, "FilterHistory" + std::to_string(i), i < g_props.filterHistory.size() ? g_props.filterHistory[i].toStdString() : std::string());
	ini.save();
}

QString formatSize(qint64 size)
{
	switch (g_props.fmtSize)
	{
		case SFMT_BYTES: return QLocale::c().toString(size);
		case SFMT_KBYTE: return QStringLiteral("%1 kB").arg((size + 1023) / 1024);
		default:
		{
			const char* units[] = { "b", "k", "M", "G", "T" };
			double v = static_cast<double>(size);
			int u = 0;
			while (v >= 1024 && u < 4)
			{
				v /= 1024;
				++u;
			}
			if (g_props.fmtSize == SFMT_DYNAMIC || u == 0)
				return QStringLiteral("%1 %2").arg(static_cast<qint64>(v + 0.5)).arg(QLatin1String(units[u]));
			return QStringLiteral("%1 %2").arg(QString::number(v, 'f', 1).replace(QLatin1Char('.'), QLatin1Char(','))).arg(QLatin1String(units[u]));
		}
	}
}

QString formatDate(const QDateTime& d)
{
	return d.toString(g_props.fmtDate == DFMT_ENG ? QStringLiteral("yyyy/MM/dd HH:mm") : QStringLiteral("dd.MM.yyyy HH:mm"));
}

// the filter (upstream FileList::SetFilter, GetFilterLists, DoFilter): "*.cpp;*.h[^*test*]": the spaces left out,
// the patterns between "[^" and "]" excluded
struct Filter
{
	std::vector<QRegularExpression> include, exclude;
	bool all = true;

	explicit Filter(QString text)
	{
		text.remove(QLatin1Char(' '));
		QString inc, exc;
		int pos = 0;
		while (true)
		{
			const int b = text.indexOf(QLatin1String("[^"), pos);
			const int e = b < 0 ? -1 : text.indexOf(QLatin1Char(']'), b);
			if (b < 0 || e < 0)
			{
				inc += text.mid(pos);
				break;
			}
			inc += text.mid(pos, b - pos);
			exc += QLatin1Char(';') + text.mid(b + 2, e - b - 2);
			pos = e + 1;
		}
		auto compile = [](const QString& list, std::vector<QRegularExpression>& out) {
			for (const QString& p : list.split(QLatin1Char(';'), Qt::SkipEmptyParts))
				out.emplace_back(QRegularExpression::wildcardToRegularExpression(p, QRegularExpression::NonPathWildcardConversion),
					QRegularExpression::CaseInsensitiveOption);
		};
		compile(exc, exclude);
		all = inc.isEmpty() || inc.compare(QLatin1String("*.*"), Qt::CaseInsensitive) == 0;
		if (!all)
			compile(inc, include);
	}

	bool matches(const QString& name) const
	{
		if (all && exclude.empty())
			return true;
		for (const auto& re : exclude)
			if (re.match(name).hasMatch())
				return false;
		if (all)
			return true;
		for (const auto& re : include)
			if (re.match(name).hasMatch())
				return true;
		return false;
	}
};

// ---- the link dialog (upstream NewDlg): a name and a link

bool editLink(const QString& title, QString& name, QString* link, int category = -1)
{
	QDialog dlg(mainWindow());
	dlg.setObjectName(QStringLiteral("ExplorerLinkDlg"));
	dlg.setWindowTitle(title);
	auto* form = new QFormLayout(&dlg);
	auto* nameEdit = new QLineEdit(name, &dlg);
	nameEdit->setObjectName(QStringLiteral("name"));
	nameEdit->setMinimumWidth(350);
	form->addRow(QStringLiteral("Name:"), nameEdit);
	QLineEdit* linkEdit = nullptr;
	if (link)
	{
		auto* row = new QHBoxLayout;
		linkEdit = new QLineEdit(*link, &dlg);
		linkEdit->setObjectName(QStringLiteral("link"));
		row->addWidget(linkEdit);
		if (category == 0 || category == 1 || category == 3)
		{
			auto* browse = new QPushButton(QStringLiteral("..."), &dlg);
			browse->setMaximumWidth(30);
			QObject::connect(browse, &QPushButton::clicked, &dlg, [&dlg, linkEdit, nameEdit, category] {
				const QString start = linkEdit->text().isEmpty() ? QDir::homePath() : linkEdit->text();
				const QString path = category == 0 ? QFileDialog::getExistingDirectory(&dlg, QStringLiteral("Select a folder"), start)
					: QFileDialog::getOpenFileName(&dlg, category == 1 ? QStringLiteral("Select a file") : QStringLiteral("Select a session"), start);
				if (path.isEmpty())
					return;
				linkEdit->setText(path);
				if (nameEdit->text().isEmpty())
					nameEdit->setText(QFileInfo(path).fileName());
			});
			row->addWidget(browse);
		}
		form->addRow(QStringLiteral("Link:"), row);
	}
	auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
	form->addRow(buttons);
	QObject::connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
	QObject::connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
	nameEdit->setFocus();
	nameEdit->selectAll();
	if (dlg.exec() != QDialog::Accepted || nameEdit->text().trimmed().isEmpty() || (link && linkEdit->text().trimmed().isEmpty()))
		return false;
	name = nameEdit->text().trimmed();
	if (link)
		*link = linkEdit->text().trimmed();
	return true;
}

void showExplorerAt(const QString& path);
void addFavorite(int category, const QString& link);

// ---- the Explorer panel

enum Column { COL_NAME, COL_EXT, COL_SIZE, COL_DATE };
const int kPathRole = Qt::UserRole;
const int kDirRole = Qt::UserRole + 1;
const int kParentRole = Qt::UserRole + 2;
const int kSortRole = Qt::UserRole + 3;

class FileItem : public QTreeWidgetItem
{
public:
	using QTreeWidgetItem::QTreeWidgetItem;
	bool operator<(const QTreeWidgetItem& other) const override
	{
		// "..", then the folders, then the files, in either order (upstream FileList::onSort)
		const bool asc = !treeWidget() || treeWidget()->header()->sortIndicatorOrder() == Qt::AscendingOrder;
		auto rank = [](const QTreeWidgetItem& i) { return i.data(0, kParentRole).toBool() ? 0 : (i.data(0, kDirRole).toBool() ? 1 : 2); };
		const int ra = rank(*this), rb = rank(other);
		if (ra != rb)
			return asc ? ra < rb : ra > rb;
		const int col = treeWidget() ? treeWidget()->sortColumn() : 0;
		const QVariant a = data(col, kSortRole), b = other.data(col, kSortRole);
		if (col == COL_SIZE || col == COL_DATE)
		{
			if (a.toLongLong() != b.toLongLong())
				return a.toLongLong() < b.toLongLong();
		}
		else
		{
			const int c = QString::compare(a.toString(), b.toString(), Qt::CaseInsensitive);
			if (c != 0)
				return c < 0;
		}
		return QString::compare(data(0, kPathRole).toString(), other.data(0, kPathRole).toString(), Qt::CaseInsensitive) < 0;
	}
};

class ExplorerPanel : public QWidget
{
public:
	ExplorerPanel()
	{
		setObjectName(QStringLiteral("ExplorerPanel"));
		auto* layout = new QVBoxLayout(this);
		layout->setContentsMargins(0, 0, 0, 0);
		layout->setSpacing(2);
		auto* tb = new QToolBar(this);
		tb->setObjectName(QStringLiteral("toolbar"));
		tb->setIconSize(QSize(16, 16));
		_prev = tb->addAction(icon("undo"), QStringLiteral("Previous Folder"), this, [this] { goHistory(-1); });
		_next = tb->addAction(icon("redo"), QStringLiteral("Next Folder"), this, [this] { goHistory(+1); });
		tb->addSeparator();
		tb->addAction(icon("newFile"), QStringLiteral("New File..."), this, [this] { newFile(_path); });
		tb->addAction(icon("newFolder"), QStringLiteral("New Folder..."), this, [this] { newFolder(_path); });
		tb->addSeparator();
		tb->addAction(icon("findFile"), QStringLiteral("Find in Files..."), this, [this] { findInFiles(_path); });
		tb->addAction(icon("folderUser"), QStringLiteral("User Folder"), this, [this] { setPath(QDir::homePath()); });
		tb->addAction(icon("folderGo"), QStringLiteral("Folder of Current File"), this, [this] { gotoCurrentFile(); });
		tb->addSeparator();
		tb->addAction(icon("Heart"), QStringLiteral("Favorites"), this, [] { toggleFavesFromExplorer(); });
		tb->addAction(icon("update"), QStringLiteral("Refresh"), this, [this] { refresh(); });
		for (QAction* a : tb->actions())
			a->setObjectName(a->text());
		layout->addWidget(tb);

		_splitter = new QSplitter(Qt::Vertical, this);
		_dirs = new QFileSystemModel(this);
		_dirs->setReadOnly(true);
		_tree = new QTreeView(_splitter);
		_tree->setObjectName(QStringLiteral("folders"));
		_tree->setModel(_dirs);
		_tree->setHeaderHidden(true);
		for (int c = 1; c < 4; ++c)
			_tree->hideColumn(c);
		_tree->setContextMenuPolicy(Qt::CustomContextMenu);
		connect(_tree, &QWidget::customContextMenuRequested, this, [this](const QPoint& pt) {
			const QModelIndex i = _tree->indexAt(pt);
			if (i.isValid())
				folderMenu(_dirs->filePath(i), _tree->viewport()->mapToGlobal(pt));
		});
		auto* bottom = new QWidget(_splitter);
		auto* bl = new QVBoxLayout(bottom);
		bl->setContentsMargins(0, 0, 0, 0);
		bl->setSpacing(2);
		_list = new QTreeWidget(bottom);
		_list->setObjectName(QStringLiteral("files"));
		_list->setRootIsDecorated(false);
		_list->setHeaderLabels({ QStringLiteral("Name"), QStringLiteral("Ext."), QStringLiteral("Size"), QStringLiteral("Date") });
		_list->setSelectionMode(QAbstractItemView::ExtendedSelection);
		_list->setSortingEnabled(true);
		_list->setUniformRowHeights(true);
		_list->setContextMenuPolicy(Qt::CustomContextMenu);
		_list->installEventFilter(this);
		_list->header()->setSortIndicator(g_props.sortPos, g_props.ascending ? Qt::AscendingOrder : Qt::DescendingOrder);
		connect(_list->header(), &QHeaderView::sortIndicatorChanged, this, [](int col, Qt::SortOrder order) {
			g_props.sortPos = col;
			g_props.ascending = order == Qt::AscendingOrder;
		});
		connect(_list, &QTreeWidget::itemActivated, this, [this](QTreeWidgetItem* item, int) { activate(item); });
		connect(_list, &QWidget::customContextMenuRequested, this, [this](const QPoint& pt) { listMenu(_list->viewport()->mapToGlobal(pt)); });
		bl->addWidget(_list);
		_filter = new QComboBox(bottom);
		_filter->setObjectName(QStringLiteral("filter"));
		_filter->setEditable(true);
		_filter->setInsertPolicy(QComboBox::NoInsert);
		_filter->addItems(g_props.filterHistory);
		_filter->setEditText(g_props.lastFilter);
		_filter->setToolTip(QStringLiteral("Filter: *.cpp;*.h  -  [^pattern] leaves out the names matching pattern"));
		connect(_filter->lineEdit(), &QLineEdit::returnPressed, this, [this] { applyFilter(_filter->currentText()); });
		connect(_filter, &QComboBox::activated, this, [this](int i) { applyFilter(_filter->itemText(i)); });
		bl->addWidget(_filter);
		_splitter->addWidget(_tree);
		_splitter->addWidget(bottom);
		_splitter->setSizes({ g_props.splitterPos, 300 });
		connect(_splitter, &QSplitter::splitterMoved, this, [this] { g_props.splitterPos = _splitter->sizes().value(0); });
		layout->addWidget(_splitter);

		_watcher = new QFileSystemWatcher(this);
		_refreshTimer = new QTimer(this);
		_refreshTimer->setSingleShot(true);
		_refreshTimer->setInterval(200);
		connect(_refreshTimer, &QTimer::timeout, this, [this] { refresh(); });
		connect(_watcher, &QFileSystemWatcher::directoryChanged, this, [this] {
			if (g_props.autoUpdate)
				_refreshTimer->start();
		});
		applyOptions();
		_dirs->setRootPath(QStringLiteral("/"));
		connect(_tree->selectionModel(), &QItemSelectionModel::currentChanged, this, [this](const QModelIndex& i) {
			if (!_selecting && i.isValid())
				setPath(_dirs->filePath(i));
		});
		setPath(g_props.currentPath, false);
	}

	static void toggleFavesFromExplorer();

	QString path() const { return _path; }

	void applyOptions()
	{
		QDir::Filters f = QDir::AllDirs | QDir::NoDotAndDotDot | QDir::Drives;
		if (g_props.showHidden)
			f |= QDir::Hidden;
		_dirs->setFilter(f);
		_dirs->setIconProvider(g_props.useSystemIcons ? &_iconProvider : &_plainIcons);
		_list->setColumnHidden(COL_EXT, g_props.addExtToName);
		_list->setColumnHidden(COL_SIZE, !g_props.viewLong);
		_list->setColumnHidden(COL_DATE, !g_props.viewLong);
		refresh();
	}

	// shows folder (upstream ExplorerDialog::NavigateTo / FileList::viewPath)
	void setPath(const QString& folder, bool addHistory = true)
	{
		QString path = QDir::cleanPath(QFileInfo(folder).absoluteFilePath());
		if (!QFileInfo(path).isDir())
			return;
		if (addHistory && path != _path)
		{
			if (!_path.isEmpty())
			{
				_history.resize(_historyPos + 1 <= _history.size() ? _historyPos + 1 : _history.size());
				if (_history.empty() || _history.back() != _path)
					_history.push_back(_path);
				_history.push_back(path);
				_historyPos = _history.size() - 1;
			}
		}
		if (_history.empty())
		{
			_history.push_back(path);
			_historyPos = 0;
		}
		const bool changed = path != _path;
		_path = path;
		g_props.currentPath = path;
		if (changed)
		{
			if (!_watcher->directories().isEmpty())
				_watcher->removePaths(_watcher->directories());
			_watcher->addPath(path);
		}
		refresh();
		// the tree follows
		_selecting = true;
		const QModelIndex index = _dirs->index(path);
		_tree->setCurrentIndex(index);
		_tree->scrollTo(index);
		_tree->expand(index);
		_selecting = false;
		_prev->setEnabled(_historyPos > 0);
		_next->setEnabled(_historyPos + 1 < _history.size());
	}

	void goHistory(int step)
	{
		const qsizetype pos = static_cast<qsizetype>(_historyPos) + step;
		if (pos < 0 || pos >= static_cast<qsizetype>(_history.size()))
			return;
		// folders gone are skipped
		_historyPos = static_cast<size_t>(pos);
		setPath(_history[_historyPos], false);
	}

	void refresh()
	{
		QStringList selected;
		for (QTreeWidgetItem* i : _list->selectedItems())
			selected << i->data(0, kPathRole).toString();
		const QString current = _list->currentItem() ? _list->currentItem()->data(0, kPathRole).toString() : QString();
		_list->setSortingEnabled(false);
		_list->clear();
		if (_path.isEmpty())
			return;
		QDir dir(_path);
		const Filter filter(g_props.lastFilter);
		if (!dir.isRoot())
		{
			auto* up = new FileItem(_list, { QStringLiteral("..") });
			up->setData(0, kPathRole, QFileInfo(_path).absolutePath());
			up->setData(0, kDirRole, true);
			up->setData(0, kParentRole, true);
			up->setIcon(0, icon("parent_ico"));
		}
		QDir::Filters f = QDir::AllEntries | QDir::NoDotAndDotDot | QDir::System;
		if (g_props.showHidden)
			f |= QDir::Hidden;
		for (const QFileInfo& fi : dir.entryInfoList(f, QDir::NoSort))
		{
			const bool isDir = fi.isDir();
			if (!isDir && !filter.matches(fi.fileName()))
				continue;
			auto* item = new FileItem(_list);
			QString name = fi.fileName();
			QString ext;
			if (!isDir && !g_props.addExtToName)
			{
				const int dot = name.lastIndexOf(QLatin1Char('.'));
				if (dot > 0)
				{
					ext = name.mid(dot + 1);
					name = name.left(dot);
				}
			}
			item->setText(COL_NAME, isDir && g_props.viewBraces ? QStringLiteral("[%1]").arg(name) : name);
			item->setData(COL_NAME, kSortRole, name);
			item->setText(COL_EXT, ext);
			item->setData(COL_EXT, kSortRole, ext);
			if (!isDir)
			{
				item->setText(COL_SIZE, formatSize(fi.size()));
				item->setData(COL_SIZE, kSortRole, fi.size());
				item->setTextAlignment(COL_SIZE, Qt::AlignRight | Qt::AlignVCenter);
			}
			else
				item->setData(COL_SIZE, kSortRole, -1);
			item->setText(COL_DATE, formatDate(fi.lastModified()));
			item->setData(COL_DATE, kSortRole, fi.lastModified().toSecsSinceEpoch());
			item->setData(0, kPathRole, fi.absoluteFilePath());
			item->setData(0, kDirRole, isDir);
			if (g_props.useSystemIcons)
				item->setIcon(0, _iconProvider.icon(fi));
			else
				item->setIcon(0, icon(isDir ? "folder_ico" : "file_ico"));
			if (fi.isHidden())
				item->setForeground(0, palette().color(QPalette::Disabled, QPalette::Text));
			if (selected.contains(fi.absoluteFilePath()))
				item->setSelected(true);
			if (fi.absoluteFilePath() == current)
				_list->setCurrentItem(item, 0, QItemSelectionModel::NoUpdate);
		}
		_list->setSortingEnabled(true);
		_list->sortItems(_list->header()->sortIndicatorSection(), _list->header()->sortIndicatorOrder());
		for (int c = 0; c < 4; ++c)
			_list->resizeColumnToContents(c);
	}

	void applyFilter(const QString& text)
	{
		QString f = text.trimmed();
		if (f.isEmpty())
			f = QStringLiteral("*.*");
		g_props.lastFilter = f;
		g_props.filterHistory.removeAll(f);
		if (f != QLatin1String("*.*"))
			g_props.filterHistory.prepend(f);
		while (g_props.filterHistory.size() > 20)
			g_props.filterHistory.removeLast();
		const QSignalBlocker block(_filter);
		_filter->clear();
		_filter->addItems(g_props.filterHistory);
		_filter->setEditText(f);
		refresh();
	}

	void selectFile(const QString& file)
	{
		for (int i = 0; i < _list->topLevelItemCount(); ++i)
			if (_list->topLevelItem(i)->data(0, kPathRole).toString() == file)
			{
				_list->setCurrentItem(_list->topLevelItem(i));
				_list->scrollToItem(_list->topLevelItem(i));
				return;
			}
	}

	void gotoCurrentFile()
	{
		const QString file = currentFile();
		if (!QFileInfo(file).isAbsolute() || !QFileInfo::exists(file))
			return;
		setPath(QFileInfo(file).absolutePath());
		selectFile(file);
	}

	QStringList selectedPaths() const
	{
		QStringList paths;
		for (QTreeWidgetItem* i : _list->selectedItems())
			if (!i->data(0, kParentRole).toBool())
				paths << i->data(0, kPathRole).toString();
		return paths;
	}

	void activate(QTreeWidgetItem* item)
	{
		if (!item)
			return;
		const QString path = item->data(0, kPathRole).toString();
		if (item->data(0, kDirRole).toBool())
		{
			// the list is rebuilt by setPath: item is gone after it
			const QString from = _path;
			const bool parent = item->data(0, kParentRole).toBool();
			setPath(path);
			if (parent || path.length() < from.length())
				selectFile(from);
			return;
		}
		// the files selected are opened (upstream: Enter on several)
		QStringList files;
		for (const QString& p : selectedPaths())
			if (!QFileInfo(p).isDir())
				files << p;
		if (!files.contains(path))
			files = { path };
		for (const QString& f : files)
			openFile(f);
		focusEditor();
	}

	static void newFile(const QString& folder)
	{
		bool ok = false;
		const QString name = QInputDialog::getText(mainWindow(), QStringLiteral("New file"), QStringLiteral("New file name:"), QLineEdit::Normal, QString(), &ok);
		if (!ok || name.trimmed().isEmpty())
			return;
		const QString path = QDir(folder).filePath(name.trimmed());
		if (QFileInfo::exists(path))
		{
			nplx::messageBox("Explorer", "The file already exists.", true);
			return;
		}
		QFile f(path);
		if (!f.open(QIODevice::WriteOnly))
		{
			nplx::messageBox("Explorer", ("The file could not be created:\n" + f.errorString()).toStdString(), true);
			return;
		}
		f.close();
		openFile(path);
	}

	static void newFolder(const QString& folder)
	{
		bool ok = false;
		const QString name = QInputDialog::getText(mainWindow(), QStringLiteral("New folder"), QStringLiteral("New folder name:"), QLineEdit::Normal, QString(), &ok);
		if (!ok || name.trimmed().isEmpty())
			return;
		if (!QDir(folder).mkdir(name.trimmed()))
			nplx::messageBox("Explorer", "The folder could not be created.", true);
	}

	static void findInFiles(const QString& folder)
	{
		host().npp(NPPM_LAUNCHFINDINFILESDLG, reinterpret_cast<WPARAM>(folder.toStdWString().c_str()),
			reinterpret_cast<LPARAM>(g_props.lastFilter.toStdWString().c_str()));
	}

	static void openTerminal(const QString& folder)
	{
		for (const char* term : { "x-terminal-emulator", "gnome-terminal", "konsole", "xfce4-terminal", "mate-terminal", "lxterminal", "alacritty", "kitty", "xterm" })
		{
			const QString exe = QStandardPaths::findExecutable(QLatin1String(term));
			if (!exe.isEmpty() && QProcess::startDetached(exe, {}, folder))
				return;
		}
		nplx::messageBox("Explorer", "No terminal emulator found.", true);
	}

	void rename(const QString& path)
	{
		bool ok = false;
		const QFileInfo fi(path);
		const QString name = QInputDialog::getText(mainWindow(), QStringLiteral("Rename"), QStringLiteral("New name:"), QLineEdit::Normal, fi.fileName(), &ok);
		if (!ok || name.trimmed().isEmpty() || name == fi.fileName())
			return;
		const QString target = fi.absoluteDir().filePath(name.trimmed());
		if (QFileInfo::exists(target) || !QFile::rename(path, target))
		{
			nplx::messageBox("Explorer", "The item could not be renamed.", true);
			return;
		}
		refresh();
		selectFile(target);
	}

	void remove(const QStringList& paths)
	{
		if (paths.isEmpty())
			return;
		const QString what = paths.size() == 1 ? QStringLiteral("\"%1\"").arg(QFileInfo(paths.first()).fileName()) : QStringLiteral("these %1 items").arg(paths.size());
		if (!nplx::askYesNo("Explorer", QStringLiteral("Move %1 to the trash?").arg(what).toStdString()))
			return;
		QStringList failed;
		for (const QString& p : paths)
			if (!QFile::moveToTrash(p))
				failed << p;
		if (!failed.isEmpty())
			nplx::messageBox("Explorer", ("These could not be moved to the trash:\n" + failed.join(QLatin1Char('\n'))).toStdString(), true);
		refresh();
	}

	void folderMenu(const QString& folder, const QPoint& at)
	{
		QMenu menu(this);
		menu.addAction(QStringLiteral("New File..."), this, [folder] { newFile(folder); });
		menu.addAction(QStringLiteral("New Folder..."), this, [folder] { newFolder(folder); });
		menu.addSeparator();
		menu.addAction(QStringLiteral("Find in Files..."), this, [folder] { findInFiles(folder); });
		menu.addAction(QStringLiteral("Open Terminal Here"), this, [folder] { openTerminal(folder); });
		menu.addAction(QStringLiteral("Open in File Manager"), this, [folder] { QDesktopServices::openUrl(QUrl::fromLocalFile(folder)); });
		menu.addSeparator();
		menu.addAction(QStringLiteral("Copy Full Path"), this, [folder] { QApplication::clipboard()->setText(folder); });
		menu.addAction(QStringLiteral("Add to Favorites"), this, [folder] { addFavorite(0, folder); });
		menu.addSeparator();
		menu.addAction(QStringLiteral("Refresh"), this, [this] { refresh(); });
		menu.exec(at);
	}

	void listMenu(const QPoint& at)
	{
		const QStringList paths = selectedPaths();
		if (paths.isEmpty())
		{
			folderMenu(_path, at);
			return;
		}
		QStringList files;
		for (const QString& p : paths)
			if (!QFileInfo(p).isDir())
				files << p;
		QMenu menu(this);
		if (!files.isEmpty())
		{
			menu.addAction(QStringLiteral("Open"), this, [files] {
				for (const QString& f : files)
					openFile(f);
				focusEditor();
			});
			menu.addAction(QStringLiteral("Open in Other View"), this, [files] {
				for (const QString& f : files)
				{
					openFile(f);
					host().npp(NPPM_MENUCOMMAND, 0, IDM_VIEW_GOTO_ANOTHER_VIEW);
				}
			});
			menu.addAction(QStringLiteral("Open in New Instance"), this, [files] {
				QProcess::startDetached(QCoreApplication::applicationFilePath(), QStringList{ QStringLiteral("-multiInst") } + files);
			});
			menu.addAction(QStringLiteral("Open with Default Application"), this, [files] {
				for (const QString& f : files)
					QDesktopServices::openUrl(QUrl::fromLocalFile(f));
			});
		}
		else if (paths.size() == 1)
			menu.addAction(QStringLiteral("Open"), this, [this, p = paths.first()] { setPath(p); });
		menu.addSeparator();
		menu.addAction(QStringLiteral("New File..."), this, [this] { newFile(_path); });
		menu.addAction(QStringLiteral("New Folder..."), this, [this] { newFolder(_path); });
		if (paths.size() == 1)
			menu.addAction(QStringLiteral("Rename..."), this, [this, p = paths.first()] { rename(p); });
		menu.addAction(QStringLiteral("Move to Trash"), this, [this, paths] { remove(paths); });
		menu.addSeparator();
		menu.addAction(QStringLiteral("Copy Full Path"), this, [paths] { QApplication::clipboard()->setText(paths.join(QLatin1Char('\n'))); });
		menu.addAction(QStringLiteral("Copy File Name"), this, [paths] {
			QStringList names;
			for (const QString& p : paths)
				names << QFileInfo(p).fileName();
			QApplication::clipboard()->setText(names.join(QLatin1Char('\n')));
		});
		menu.addSeparator();
		const QString folder = paths.size() == 1 && QFileInfo(paths.first()).isDir() ? paths.first() : _path;
		menu.addAction(QStringLiteral("Find in Files..."), this, [folder] { findInFiles(folder); });
		menu.addAction(QStringLiteral("Open Terminal Here"), this, [folder] { openTerminal(folder); });
		if (paths.size() == 1)
			menu.addAction(QStringLiteral("Add to Favorites"), this, [p = paths.first()] { addFavorite(QFileInfo(p).isDir() ? 0 : 1, p); });
		menu.addSeparator();
		menu.addAction(QStringLiteral("Refresh"), this, [this] { refresh(); });
		menu.exec(at);
	}

protected:
	bool eventFilter(QObject* obj, QEvent* e) override
	{
		if (obj == _list && e->type() == QEvent::KeyPress)
		{
			auto* k = static_cast<QKeyEvent*>(e);
			switch (k->key())
			{
				case Qt::Key_Backspace:
					if (!QDir(_path).isRoot())
					{
						const QString from = _path;
						setPath(QFileInfo(_path).absolutePath());
						selectFile(from);
					}
					return true;
				case Qt::Key_F5: refresh(); return true;
				case Qt::Key_F2:
					if (selectedPaths().size() == 1)
						rename(selectedPaths().first());
					return true;
				case Qt::Key_Delete: remove(selectedPaths()); return true;
				case Qt::Key_Return:
				case Qt::Key_Enter: activate(_list->currentItem()); return true;
				case Qt::Key_Left:
					if (k->modifiers() & Qt::AltModifier)
					{
						goHistory(-1);
						return true;
					}
					break;
				case Qt::Key_Right:
					if (k->modifiers() & Qt::AltModifier)
					{
						goHistory(+1);
						return true;
					}
					break;
				default: break;
			}
		}
		return QWidget::eventFilter(obj, e);
	}

private:
	class PlainIcons : public QFileIconProvider
	{
	public:
		QIcon icon(const QFileInfo& fi) const override { return ::icon(fi.isDir() ? "folder_ico" : "file_ico"); }
		QIcon icon(IconType t) const override { return QFileIconProvider::icon(t); }
	};

	QString _path;
	std::vector<QString> _history;
	size_t _historyPos = 0;
	bool _selecting = false;
	QAction* _prev = nullptr;
	QAction* _next = nullptr;
	QSplitter* _splitter = nullptr;
	QFileSystemModel* _dirs = nullptr;
	QTreeView* _tree = nullptr;
	QTreeWidget* _list = nullptr;
	QComboBox* _filter = nullptr;
	QFileSystemWatcher* _watcher = nullptr;
	QTimer* _refreshTimer = nullptr;
	QFileIconProvider _iconProvider;
	PlainIcons _plainIcons;
};

// ---- the Favorites panel (upstream FavesDialog)

enum FavesCategory { FAVES_FOLDERS, FAVES_FILES, FAVES_WEB, FAVES_SESSIONS, FAVES_ITEM_MAX };
const char* const kFavesNames[] = { "[Folders]", "[Files]", "[Web]", "[Sessions]" };
enum ElemType { ELEM_MAIN, ELEM_GROUP, ELEM_LINK };
const int kTypeRole = Qt::UserRole;
const int kCatRole = Qt::UserRole + 1;
const int kLinkRole = Qt::UserRole + 2;

class FavesPanel : public QWidget
{
public:
	FavesPanel()
	{
		setObjectName(QStringLiteral("FavesPanel"));
		auto* layout = new QVBoxLayout(this);
		layout->setContentsMargins(0, 0, 0, 0);
		layout->setSpacing(2);
		auto* tb = new QToolBar(this);
		tb->setObjectName(QStringLiteral("toolbar"));
		tb->setIconSize(QSize(16, 16));
		tb->addAction(icon("linkNewFile"), QStringLiteral("Link Current File..."), this, [this] { linkCurrent(FAVES_FILES); });
		tb->addAction(icon("linkNewFolder"), QStringLiteral("Link Current Folder..."), this, [this] { linkCurrent(FAVES_FOLDERS); });
		tb->addSeparator();
		tb->addAction(icon("linkNew"), QStringLiteral("New Link..."), this, [this] {
			QTreeWidgetItem* item = _tree->currentItem();
			if (item && item->data(0, kTypeRole).toInt() == ELEM_LINK)
				item = item->parent();
			if (item)
				newLink(item);
		});
		tb->addAction(icon("linkDelete"), QStringLiteral("Delete Link"), this, [this] { deleteItem(_tree->currentItem()); });
		tb->addSeparator();
		tb->addAction(icon("linkEdit"), QStringLiteral("Edit Link..."), this, [this] { properties(_tree->currentItem()); });
		for (QAction* a : tb->actions())
			a->setObjectName(a->text());
		layout->addWidget(tb);
		_tree = new QTreeWidget(this);
		_tree->setObjectName(QStringLiteral("favorites"));
		_tree->setHeaderHidden(true);
		_tree->setContextMenuPolicy(Qt::CustomContextMenu);
		_tree->installEventFilter(this);
		connect(_tree, &QTreeWidget::itemActivated, this, [this](QTreeWidgetItem* item, int) { open(item); });
		connect(_tree, &QWidget::customContextMenuRequested, this, [this](const QPoint& pt) {
			if (QTreeWidgetItem* item = _tree->itemAt(pt))
				contextMenu(item, _tree->viewport()->mapToGlobal(pt));
		});
		connect(_tree, &QTreeWidget::itemExpanded, this, [this](QTreeWidgetItem*) { if (!_loading) save(); });
		connect(_tree, &QTreeWidget::itemCollapsed, this, [this](QTreeWidgetItem*) { if (!_loading) save(); });
		layout->addWidget(_tree);
		load();
	}

	QTreeWidget* tree() const { return _tree; }
	QTreeWidgetItem* root(int category) const { return _tree->topLevelItem(category); }

	static QString file() { return QString::fromStdString(host().pluginsConfigDir()) + QStringLiteral("/Favorites.dat"); }

	QTreeWidgetItem* addElement(QTreeWidgetItem* parent, ElemType type, const QString& name, const QString& link = QString())
	{
		auto* item = new QTreeWidgetItem(parent, { name });
		item->setData(0, kTypeRole, type);
		item->setData(0, kCatRole, parent->data(0, kCatRole));
		item->setData(0, kLinkRole, link);
		decorate(item);
		return item;
	}

	void decorate(QTreeWidgetItem* item)
	{
		const int type = item->data(0, kTypeRole).toInt();
		const int cat = item->data(0, kCatRole).toInt();
		const QString link = item->data(0, kLinkRole).toString();
		static const char* const catIcons[] = { "folder_ico", "file_ico", "web_ico", "session_ico" };
		item->setIcon(0, icon(type == ELEM_GROUP ? "group_ico" : catIcons[cat]));
		if (type == ELEM_LINK)
		{
			item->setToolTip(0, link);
			const bool missing = cat != FAVES_WEB && !QFileInfo::exists(link);
			item->setForeground(0, missing ? palette().color(QPalette::Disabled, QPalette::Text) : palette().color(QPalette::Text));
		}
	}

	// ---- Favorites.dat

	void load()
	{
		_loading = true;
		_tree->clear();
		for (int i = 0; i < FAVES_ITEM_MAX; ++i)
		{
			auto* r = new QTreeWidgetItem(_tree, { QString::fromLatin1(kFavesNames[i]) });
			r->setData(0, kTypeRole, ELEM_MAIN);
			r->setData(0, kCatRole, i);
			r->setIcon(0, icon(i == FAVES_WEB ? "web_ico" : (i == FAVES_SESSIONS ? "session_ico" : (i == FAVES_FILES ? "file_ico" : "folder_ico"))));
		}
		QFile f(file());
		if (f.open(QIODevice::ReadOnly))
		{
			const QByteArray bytes = f.readAll();
			QString text;
			if (bytes.startsWith("\xFF\xFE"))
				text = QString::fromUtf16(reinterpret_cast<const char16_t*>(bytes.constData() + 2), (bytes.size() - 2) / 2);
			else if (bytes.startsWith("\xEF\xBB\xBF"))
				text = QString::fromUtf8(bytes.mid(3));
			else
				nplx::messageBox("Error", "Error in file 'Favorites.dat'", true);
			text.remove(QLatin1Char('\r'));
			QStringList lines = text.split(QLatin1Char('\n'), Qt::SkipEmptyParts);
			int pos = 0;
			for (int i = 0; i < FAVES_ITEM_MAX && pos < lines.size(); ++i)
			{
				if (lines[pos] != QLatin1String(kFavesNames[i]))
				{
					nplx::messageBox("Error", "Error in file 'Favorites.dat'", true);
					break;
				}
				++pos;
				if (pos < lines.size() && lines[pos].startsWith(QLatin1String("Expand=")))
				{
					root(i)->setData(0, Qt::UserRole + 3, lines[pos].mid(7) == QLatin1String("1"));
					++pos;
				}
				readRecursive(root(i), lines, pos);
			}
		}
		// the expanded ones (after the tree is complete)
		std::function<void(QTreeWidgetItem*)> expand = [&](QTreeWidgetItem* item) {
			item->setExpanded(item->data(0, Qt::UserRole + 3).toBool());
			for (int i = 0; i < item->childCount(); ++i)
				expand(item->child(i));
		};
		for (int i = 0; i < FAVES_ITEM_MAX; ++i)
			expand(root(i));
		_loading = false;
	}

	void readRecursive(QTreeWidgetItem* parent, const QStringList& lines, int& pos)
	{
		while (pos < lines.size())
		{
			const QString& tag = lines[pos];
			if (tag == QLatin1String("#LINK"))
			{
				QString name, link;
				++pos;
				if (pos < lines.size() && lines[pos].startsWith(QLatin1String("\tName=")))
					name = lines[pos++].mid(6);
				if (pos < lines.size() && lines[pos].startsWith(QLatin1String("\tLink=")))
					link = lines[pos++].mid(6);
				addElement(parent, ELEM_LINK, name, link);
			}
			else if (tag == QLatin1String("#GROUP"))
			{
				QString name;
				bool expanded = false;
				++pos;
				if (pos < lines.size() && lines[pos].startsWith(QLatin1String("\tName=")))
					name = lines[pos++].mid(6);
				if (pos < lines.size() && lines[pos].startsWith(QLatin1String("\tExpand=")))
					expanded = lines[pos++].mid(8) == QLatin1String("1");
				QTreeWidgetItem* group = addElement(parent, ELEM_GROUP, name);
				group->setData(0, Qt::UserRole + 3, expanded);
				readRecursive(group, lines, pos);
			}
			else if (tag == QLatin1String("#END"))
			{
				++pos;
				return;
			}
			else
				return; // the next category, or garbage
		}
	}

	void writeRecursive(QTreeWidgetItem* parent, QString& out) const
	{
		for (int i = 0; i < parent->childCount(); ++i)
		{
			QTreeWidgetItem* item = parent->child(i);
			if (item->data(0, kTypeRole).toInt() == ELEM_GROUP)
			{
				out += QStringLiteral("#GROUP\n\tName=%1\n\tExpand=%2\n\n").arg(item->text(0)).arg(item->isExpanded() ? 1 : 0);
				writeRecursive(item, out);
				out += QStringLiteral("#END\n\n");
			}
			else
				out += QStringLiteral("#LINK\n\tName=%1\n\tLink=%2\n\n").arg(item->text(0), item->data(0, kLinkRole).toString());
		}
	}

	void save() const
	{
		QString out;
		for (int i = 0; i < FAVES_ITEM_MAX; ++i)
		{
			out += QStringLiteral("%1\nExpand=%2\n\n").arg(QLatin1String(kFavesNames[i])).arg(root(i)->isExpanded() ? 1 : 0);
			writeRecursive(root(i), out);
		}
		QDir().mkpath(QFileInfo(file()).absolutePath());
		QFile f(file());
		if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate))
			return;
		f.write("\xFF\xFE", 2);
		f.write(reinterpret_cast<const char*>(out.utf16()), out.size() * 2);
	}

	// ---- the commands

	void open(QTreeWidgetItem* item)
	{
		if (!item)
			return;
		if (item->data(0, kTypeRole).toInt() != ELEM_LINK)
			return; // expanded or collapsed by the tree
		const QString link = item->data(0, kLinkRole).toString();
		switch (item->data(0, kCatRole).toInt())
		{
			case FAVES_FOLDERS:
				if (QFileInfo(link).isDir())
					showExplorerAt(link);
				else
					nplx::messageBox("Explorer", ("Folder \"" + link + "\" not found.").toStdString(), true);
				break;
			case FAVES_FILES:
				if (QFileInfo::exists(link))
				{
					openFile(link);
					focusEditor();
				}
				else
					nplx::messageBox("Explorer", ("File \"" + link + "\" not found.").toStdString(), true);
				break;
			case FAVES_WEB: nplx::openUrl(link.toStdString()); break;
			case FAVES_SESSIONS:
				if (QFileInfo::exists(link))
					host().npp(NPPM_LOADSESSION, 0, reinterpret_cast<LPARAM>(link.toStdWString().c_str()));
				else
					nplx::messageBox("Explorer", ("Session \"" + link + "\" not found.").toStdString(), true);
				break;
			default: break;
		}
	}

	void openInOtherView(QTreeWidgetItem* item)
	{
		openFile(item->data(0, kLinkRole).toString());
		host().npp(NPPM_MENUCOMMAND, 0, IDM_VIEW_GOTO_ANOTHER_VIEW);
	}

	QTreeWidgetItem* addLink(QTreeWidgetItem* parent, const QString& name, const QString& link)
	{
		QTreeWidgetItem* item = addElement(parent, ELEM_LINK, name, link);
		sortChildren(parent);
		parent->setExpanded(true);
		_tree->setCurrentItem(item);
		save();
		return item;
	}

	// upstream: the groups first, then the links, by name
	static void sortChildren(QTreeWidgetItem* parent)
	{
		QList<QTreeWidgetItem*> children = parent->takeChildren();
		std::stable_sort(children.begin(), children.end(), [](QTreeWidgetItem* a, QTreeWidgetItem* b) {
			const int ta = a->data(0, kTypeRole).toInt(), tb = b->data(0, kTypeRole).toInt();
			if (ta != tb)
				return ta < tb;
			return QString::compare(a->text(0), b->text(0), Qt::CaseInsensitive) < 0;
		});
		parent->addChildren(children);
	}

	void newLink(QTreeWidgetItem* parent)
	{
		const int cat = parent->data(0, kCatRole).toInt();
		QString name, link;
		if (cat == FAVES_WEB)
			link = QStringLiteral("https://");
		if (!editLink(QStringLiteral("New element in %1").arg(parent->text(0)), name, &link, cat))
			return;
		addLink(parent, name, link);
	}

	void newGroup(QTreeWidgetItem* parent)
	{
		QString name;
		if (!editLink(QStringLiteral("New group in %1").arg(parent->text(0)), name, nullptr))
			return;
		QTreeWidgetItem* group = addElement(parent, ELEM_GROUP, name);
		sortChildren(parent);
		parent->setExpanded(true);
		_tree->setCurrentItem(group);
		save();
	}

	void linkCurrent(int cat)
	{
		const QString path = currentFile();
		if (!QFileInfo(path).isAbsolute())
			return;
		addFavorite(cat, cat == FAVES_FOLDERS ? QFileInfo(path).absolutePath() : path);
	}

	void addWithDialog(int cat, const QString& link)
	{
		QString name = QFileInfo(link).fileName();
		if (name.isEmpty())
			name = link;
		QString l = link;
		if (!editLink(QStringLiteral("New element in %1").arg(QLatin1String(kFavesNames[cat])), name, &l, cat))
			return;
		addLink(root(cat), name, l);
	}

	void addSession(QTreeWidgetItem* parent)
	{
		const QString path = QFileDialog::getOpenFileName(mainWindow(), QStringLiteral("Add existing Session"), QDir::homePath(),
			QStringLiteral("All types (*)"));
		if (path.isEmpty())
			return;
		QString name = QFileInfo(path).fileName();
		QString link = path;
		if (editLink(QStringLiteral("Add existing Session"), name, &link, FAVES_SESSIONS))
			addLink(parent, name, link);
	}

	void saveSession(QTreeWidgetItem* parent)
	{
		QString path;
		if (parent->data(0, kTypeRole).toInt() == ELEM_LINK)
			path = parent->data(0, kLinkRole).toString(); // upstream: "Save Current Session" over the session of the link
		else
		{
			path = QFileDialog::getSaveFileName(mainWindow(), QStringLiteral("Save Current Session"), QDir::homePath(), QStringLiteral("All types (*)"));
			if (path.isEmpty())
				return;
		}
		if (!host().npp(NPPM_SAVECURRENTSESSION, 0, reinterpret_cast<LPARAM>(path.toStdWString().c_str())))
		{
			nplx::messageBox("Explorer", "The session could not be saved.", true);
			return;
		}
		if (parent->data(0, kTypeRole).toInt() != ELEM_LINK)
		{
			QString name = QFileInfo(path).fileName();
			QString link = path;
			if (editLink(QStringLiteral("Save Current Session"), name, &link, FAVES_SESSIONS))
				addLink(parent, name, link);
		}
	}

	void deleteItem(QTreeWidgetItem* item)
	{
		if (!item || item->data(0, kTypeRole).toInt() == ELEM_MAIN)
			return;
		const bool group = item->data(0, kTypeRole).toInt() == ELEM_GROUP;
		if (!nplx::askYesNo("Explorer", QStringLiteral("Do you really want to delete the %1 \"%2\"?").arg(group ? QStringLiteral("group") : QStringLiteral("link"), item->text(0)).toStdString()))
			return;
		if (_clip == item || (_clip && isAncestor(item, _clip)))
			_clip = nullptr;
		delete item;
		save();
	}

	static bool isAncestor(QTreeWidgetItem* a, QTreeWidgetItem* b)
	{
		for (QTreeWidgetItem* p = b->parent(); p; p = p->parent())
			if (p == a)
				return true;
		return false;
	}

	void properties(QTreeWidgetItem* item)
	{
		if (!item || item->data(0, kTypeRole).toInt() == ELEM_MAIN)
			return;
		QString name = item->text(0);
		const bool link = item->data(0, kTypeRole).toInt() == ELEM_LINK;
		QString target = item->data(0, kLinkRole).toString();
		if (!editLink(QStringLiteral("Properties"), name, link ? &target : nullptr, item->data(0, kCatRole).toInt()))
			return;
		item->setText(0, name);
		item->setData(0, kLinkRole, target);
		decorate(item);
		sortChildren(item->parent());
		_tree->setCurrentItem(item);
		save();
	}

	static QTreeWidgetItem* cloneTree(QTreeWidgetItem* item)
	{
		QTreeWidgetItem* copy = item->clone();
		return copy;
	}

	void paste(QTreeWidgetItem* target)
	{
		if (!_clip)
			return;
		if (target->data(0, kTypeRole).toInt() == ELEM_LINK)
			target = target->parent();
		if (target->data(0, kCatRole) != _clip->data(0, kCatRole))
		{
			nplx::messageBox("Explorer", "Cannot paste an element into another category.", true);
			return;
		}
		if (_isCut && (target == _clip || isAncestor(_clip, target)))
			return;
		QTreeWidgetItem* item;
		if (_isCut)
		{
			item = _clip;
			item->parent()->removeChild(item);
			_clip = nullptr;
		}
		else
		{
			item = cloneTree(_clip);
			if (_clip->parent() == target)
				item->setText(0, QStringLiteral("Copy of ") + item->text(0));
		}
		target->addChild(item);
		sortChildren(target);
		target->setExpanded(true);
		_tree->setCurrentItem(item);
		save();
	}

	void contextMenu(QTreeWidgetItem* item, const QPoint& at)
	{
		QMenu menu(this);
		const int type = item->data(0, kTypeRole).toInt();
		const int cat = item->data(0, kCatRole).toInt();
		if (type == ELEM_MAIN || type == ELEM_GROUP)
		{
			if (cat != FAVES_SESSIONS)
			{
				menu.addAction(QStringLiteral("New Link..."), this, [this, item] { newLink(item); });
				menu.addAction(QStringLiteral("New Group..."), this, [this, item] { newGroup(item); });
			}
			else
			{
				menu.addAction(QStringLiteral("Add existing Session..."), this, [this, item] { addSession(item); });
				menu.addAction(QStringLiteral("Save Current Session..."), this, [this, item] { saveSession(item); });
				menu.addAction(QStringLiteral("New Group..."), this, [this, item] { newGroup(item); });
			}
			if (type == ELEM_GROUP)
			{
				menu.addSeparator();
				addEditActions(menu, item);
				menu.addSeparator();
				menu.addAction(QStringLiteral("Properties..."), this, [this, item] { properties(item); });
			}
			else if (_clip)
			{
				menu.addSeparator();
				menu.addAction(QStringLiteral("Paste"), this, [this, item] { paste(item); });
			}
		}
		else
		{
			menu.addAction(QStringLiteral("Open"), this, [this, item] { open(item); });
			if (cat == FAVES_FILES)
			{
				menu.addAction(QStringLiteral("Open in Other View"), this, [this, item] { openInOtherView(item); });
				menu.addAction(QStringLiteral("Open in New Instance"), this, [item] {
					QProcess::startDetached(QCoreApplication::applicationFilePath(), { QStringLiteral("-multiInst"), item->data(0, kLinkRole).toString() });
				});
			}
			else if (cat == FAVES_SESSIONS)
				menu.addAction(QStringLiteral("Save Current Session"), this, [this, item] { saveSession(item); });
			menu.addSeparator();
			addEditActions(menu, item);
			menu.addSeparator();
			menu.addAction(QStringLiteral("Properties..."), this, [this, item] { properties(item); });
		}
		menu.exec(at);
	}

	void addEditActions(QMenu& menu, QTreeWidgetItem* item)
	{
		menu.addAction(QStringLiteral("Copy"), this, [this, item] {
			_clip = item;
			_isCut = false;
		});
		menu.addAction(QStringLiteral("Cut"), this, [this, item] {
			_clip = item;
			_isCut = true;
		});
		if (_clip)
			menu.addAction(QStringLiteral("Paste"), this, [this, item] { paste(item); });
		menu.addAction(QStringLiteral("Delete"), this, [this, item] { deleteItem(item); });
	}

protected:
	bool eventFilter(QObject* obj, QEvent* e) override
	{
		if (obj == _tree && e->type() == QEvent::KeyPress)
		{
			auto* k = static_cast<QKeyEvent*>(e);
			if (k->key() == Qt::Key_Delete)
			{
				deleteItem(_tree->currentItem());
				return true;
			}
			if (k->key() == Qt::Key_Return || k->key() == Qt::Key_Enter)
			{
				open(_tree->currentItem());
				return true;
			}
		}
		return QWidget::eventFilter(obj, e);
	}

private:
	QTreeWidget* _tree = nullptr;
	QTreeWidgetItem* _clip = nullptr;
	bool _isCut = false;
	bool _loading = false;
};

// ---- the panels, the menu

QPointer<ExplorerPanel> g_explorer;
QPointer<FavesPanel> g_faves;
DockedWidgetData g_explorerDock, g_favesDock;
FuncItem g_menu[9];
enum { CMD_EXPLORER = 0, CMD_FAVES = 1, CMD_GOTO = 3, CMD_CLEAR_FILTER = 4, CMD_OPTIONS = 6, CMD_HELP = 8 };

void ensureExplorer()
{
	if (g_explorer)
		return;
	ensureProps();
	g_explorer = new ExplorerPanel;
	g_explorerDock.hClient = g_explorer.data();
	g_explorerDock.pszName = "Explorer";
	g_explorerDock.dlgID = CMD_EXPLORER;
	g_explorerDock.uMask = DWS_DF_CONT_LEFT;
	g_explorerDock.pszModuleName = "Explorer.so";
	host().npp(NPPM_DMMREGASDCKDLG, 0, reinterpret_cast<LPARAM>(&g_explorerDock));
}

void ensureFaves()
{
	if (g_faves)
		return;
	g_faves = new FavesPanel;
	g_favesDock.hClient = g_faves.data();
	g_favesDock.pszName = "Favorites";
	g_favesDock.dlgID = CMD_FAVES;
	g_favesDock.uMask = DWS_DF_CONT_LEFT;
	g_favesDock.pszModuleName = "Explorer.so";
	host().npp(NPPM_DMMREGASDCKDLG, 0, reinterpret_cast<LPARAM>(&g_favesDock));
}

void showPanel(QWidget* panel, int cmd, bool show)
{
	host().npp(show ? NPPM_DMMSHOW : NPPM_DMMHIDE, 0, reinterpret_cast<LPARAM>(panel));
	host().setMenuCheck(g_menu[cmd], show);
}

void toggleExplorer()
{
	ensureExplorer();
	showPanel(g_explorer, CMD_EXPLORER, !g_explorer->isVisible());
}

void toggleFaves()
{
	ensureFaves();
	showPanel(g_faves, CMD_FAVES, !g_faves->isVisible());
}

void ExplorerPanel::toggleFavesFromExplorer() { toggleFaves(); }

void showExplorerAt(const QString& path)
{
	ensureExplorer();
	if (!g_explorer->isVisible())
		showPanel(g_explorer, CMD_EXPLORER, true);
	g_explorer->setPath(path);
}

void addFavorite(int category, const QString& link)
{
	ensureFaves();
	if (!g_faves->isVisible())
		showPanel(g_faves, CMD_FAVES, true);
	g_faves->addWithDialog(category, link);
}

void gotoPath()
{
	ensureProps();
	bool ok = false;
	const QString start = g_explorer ? g_explorer->path() : g_props.currentPath;
	const QString path = QInputDialog::getText(mainWindow(), QStringLiteral("Go to Path"), QStringLiteral("Path:"), QLineEdit::Normal, start, &ok).trimmed();
	if (!ok || path.isEmpty())
		return;
	const QString expanded = path.startsWith(QLatin1Char('~')) ? QDir::homePath() + path.mid(1) : path;
	const QFileInfo fi(expanded);
	if (fi.isDir())
		showExplorerAt(expanded);
	else if (fi.isFile())
	{
		showExplorerAt(fi.absolutePath());
		g_explorer->selectFile(fi.absoluteFilePath());
	}
	else
		nplx::messageBox("Explorer", ("Path \"" + path + "\" not found.").toStdString(), true);
}

void clearFilter()
{
	ensureProps();
	ensureExplorer();
	g_explorer->applyFilter(QStringLiteral("*.*"));
}

void optionsDlg()
{
	ensureProps();
	QDialog dlg(mainWindow());
	dlg.setObjectName(QStringLiteral("ExplorerOptions"));
	dlg.setWindowTitle(QStringLiteral("Explorer Options"));
	auto* form = new QFormLayout(&dlg);
	auto check = [&](const char* name, const QString& text, bool value) {
		auto* c = new QCheckBox(text, &dlg);
		c->setObjectName(QLatin1String(name));
		c->setChecked(value);
		form->addRow(c);
		return c;
	};
	QCheckBox* longInfo = check("viewLong", QStringLiteral("Show size and date"), g_props.viewLong);
	auto* sizeFmt = new QComboBox(&dlg);
	sizeFmt->setObjectName(QStringLiteral("sizeFormat"));
	for (const char* s : kSizeFmt)
		sizeFmt->addItem(QLatin1String(s));
	sizeFmt->setCurrentIndex(g_props.fmtSize);
	form->addRow(QStringLiteral("Size format:"), sizeFmt);
	auto* dateFmt = new QComboBox(&dlg);
	dateFmt->setObjectName(QStringLiteral("dateFormat"));
	for (const char* s : kDateFmt)
		dateFmt->addItem(QLatin1String(s));
	dateFmt->setCurrentIndex(g_props.fmtDate);
	form->addRow(QStringLiteral("Date format:"), dateFmt);
	auto enable = [=](bool on) {
		sizeFmt->setEnabled(on);
		dateFmt->setEnabled(on);
	};
	enable(g_props.viewLong);
	QObject::connect(longInfo, &QCheckBox::toggled, &dlg, enable);
	QCheckBox* sepExt = check("separateExt", QStringLiteral("Separate the extension"), !g_props.addExtToName);
	QCheckBox* braces = check("viewBraces", QStringLiteral("Show braces around folder names"), g_props.viewBraces);
	QCheckBox* autoUpd = check("autoUpdate", QStringLiteral("Auto update"), g_props.autoUpdate);
	QCheckBox* hidden = check("showHidden", QStringLiteral("Show hidden files and folders"), g_props.showHidden);
	QCheckBox* sysIcons = check("useSystemIcons", QStringLiteral("Use the system icons"), g_props.useSystemIcons);
	auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
	form->addRow(buttons);
	QObject::connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
	QObject::connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
	if (dlg.exec() != QDialog::Accepted)
		return;
	g_props.viewLong = longInfo->isChecked();
	g_props.fmtSize = sizeFmt->currentIndex();
	g_props.fmtDate = dateFmt->currentIndex();
	g_props.addExtToName = !sepExt->isChecked();
	g_props.viewBraces = braces->isChecked();
	g_props.autoUpdate = autoUpd->isChecked();
	g_props.showHidden = hidden->isChecked();
	g_props.useSystemIcons = sysIcons->isChecked();
	saveProps();
	if (g_explorer)
		g_explorer->applyOptions();
}

void helpDlg()
{
	nplx::messageBox("Explorer", QStringLiteral("Explorer %1\n\nBy Jens Lorenz, 64-bit version by oviradoi; NotePadLX port. GNU GPL v2.\n\n"
		"Explorer: the folders as a tree, the files of the folder as a list.\n"
		"  Enter or double-click: open; Backspace: the parent folder; F2: rename; Delete: move to the trash; F5: refresh;\n"
		"  Alt+Left, Alt+Right: the previous and next folder.\n"
		"  Filter: *.cpp;*.h, and [^pattern] leaves out the names matching pattern.\n\n"
		"Favorites: links to folders, files, web pages and sessions, in groups.\n\n"
		"https://github.com/oviradoi/npp-explorer-plugin").arg(QLatin1String(kVersion)).toStdString());
}

ShortcutKey g_keyExplorer{ true, true, true, 'E' };
ShortcutKey g_keyFaves{ true, true, true, 'V' };

FuncItem* menuItems()
{
	static bool done = false;
	if (!done)
	{
		done = true;
		auto set = [](int i, const char* name, PFUNCPLUGINCMD fn, ShortcutKey* key = nullptr) {
			nplx::setItemName(g_menu[i], name);
			g_menu[i]._pFunc = fn;
			g_menu[i]._pShKey = key;
		};
		set(CMD_EXPLORER, "&Explorer...", toggleExplorer, &g_keyExplorer);
		set(CMD_FAVES, "&Favorites...", toggleFaves, &g_keyFaves);
		set(CMD_GOTO, "&Go to Path...", gotoPath);
		set(CMD_CLEAR_FILTER, "&Clear Filter", clearFilter);
		set(CMD_OPTIONS, "Explorer &Options...", optionsDlg);
		set(CMD_HELP, "&Help...", helpDlg);
	}
	return g_menu;
}

std::string g_iconPaths[2][2];
toolbarIconsWithDarkMode g_tbIcons[2];

void onNotify(SCNotification* n)
{
	if (n->nmhdr.hwndFrom != host().data()._nppHandle)
		return;
	switch (n->nmhdr.code)
	{
		case NPPN_READY: break;
		case NPPN_TBMODIFICATION:
		{
			const char* names[] = { "explore", "Heart" };
			for (int i = 0; i < 2; ++i)
			{
				g_iconPaths[i][0] = (pluginDir() + QStringLiteral("/icons/") + QLatin1String(names[i]) + QStringLiteral(".png")).toStdString();
				g_tbIcons[i] = toolbarIconsWithDarkMode{ nullptr, g_iconPaths[i][0].c_str(), g_iconPaths[i][0].c_str() };
				host().npp(NPPM_ADDTOOLBARICON_FORDARKMODE, static_cast<WPARAM>(g_menu[i]._cmdID), reinterpret_cast<LPARAM>(&g_tbIcons[i]));
			}
			break;
		}
		case NPPN_SHUTDOWN:
			saveProps();
			if (g_faves)
				g_faves->save();
			break;
		default: break;
	}
}

LRESULT onMessage(UINT, WPARAM, LPARAM) { return TRUE; }

} // namespace

// NPLX: for the tests
NPLX_PLUGIN_EXPORT void* nplxExplorerPanel() { return g_explorer.data(); }
NPLX_PLUGIN_EXPORT void* nplxExplorerFaves() { return g_faves.data(); }
NPLX_PLUGIN_EXPORT void nplxExplorerSetPath(const char* path)
{
	ensureExplorer();
	g_explorer->setPath(QString::fromUtf8(path));
}
NPLX_PLUGIN_EXPORT void nplxExplorerReload()
{
	loadProps();
	if (g_explorer)
		g_explorer->applyOptions();
	if (g_faves)
		g_faves->load();
}

NPLX_PLUGIN_ENTRY_POINTS(kPluginName, menuItems(), 9, onNotify, onMessage)
