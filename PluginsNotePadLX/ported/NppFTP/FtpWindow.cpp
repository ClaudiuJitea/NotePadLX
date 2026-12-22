// NppFTP for NotePadLX: see FtpWindow.h. GPL v3 or later. After FTPWindow.cpp, ProfilesWindow.cpp, Treeview.cpp and
// QueueWindow.cpp of the original.

#include "FtpWindow.h"

#include "Dialogs.h"
#include "NplxPluginKit.h"
#include "NplxTheme.h"

#include <QApplication>
#include <QDir>
#include <QDrag>
#include <QDragEnterEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QHeaderView>
#include <QKeyEvent>
#include <QLocale>
#include <QMenu>
#include <QMimeData>
#include <QPlainTextEdit>
#include <QScopedValueRollback>
#include <QSplitter>
#include <QStyle>
#include <QToolBar>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>

namespace nppftp
{
namespace
{
const char kMime[] = "application/x-nplx-nppftp";

bool ask(const char* title, const char* text) { return nplx::askYesNo(title, text); }

QString sizeText(qint64 size)
{
	if (size <= 0)
		return QStringLiteral("Size: 0");
	static const char* const units[] = { "Bytes", "KB", "MB", "GB", "TB" };
	double v = static_cast<double>(size);
	int i = 0;
	for (; v >= 1024 && i < 4; ++i)
		v /= 1024;
	return QStringLiteral("Size: %1 %2").arg(v, 0, 'f', 1).arg(QLatin1String(units[i]));
}
}

FileTree::FileTree(FtpWindow& window) : _window(window)
{
	setObjectName(QStringLiteral("NppFTPTree"));
	setHeaderHidden(true);
	setEditTriggers(QAbstractItemView::EditKeyPressed);
	setDragEnabled(true);
	setAcceptDrops(true);
	setDropIndicatorShown(true);
	setContextMenuPolicy(Qt::CustomContextMenu);
	setExpandsOnDoubleClick(false);
	setUniformRowHeights(true);
}

void FileTree::keyPressEvent(QKeyEvent* e)
{
	QTreeWidgetItem* i = currentItem();
	if (e->key() == Qt::Key_Escape)
		_window.unmark();
	else if (!i)
		QTreeWidget::keyPressEvent(e);
	else if (e->matches(QKeySequence::Copy))
		_window.mark(i, FtpWindow::Clip::Copy);
	else if (e->matches(QKeySequence::Cut))
		_window.mark(i, FtpWindow::Clip::Cut);
	else if (e->matches(QKeySequence::Paste))
		_window.paste(i);
	else if (e->key() == Qt::Key_Delete && e->modifiers() == Qt::NoModifier)
		_window.remove(i);
	else if ((e->key() == Qt::Key_Return || e->key() == Qt::Key_Enter) && state() != EditingState)
		_window.activate(i);
	else
		QTreeWidget::keyPressEvent(e);
}

void FileTree::startDrag(Qt::DropActions)
{
	QTreeWidgetItem* i = currentItem();
	if (!i || !i->parent())
		return;
	auto* data = new QMimeData;
	data->setData(QLatin1String(kMime), "1");
	auto* drag = new QDrag(this);
	drag->setMimeData(data);
	drag->exec(Qt::MoveAction | Qt::CopyAction, Qt::MoveAction);
}

void FileTree::dragEnterEvent(QDragEnterEvent* e)
{
	if ((e->source() == this && e->mimeData()->hasFormat(QLatin1String(kMime))) || (_window._connected && e->mimeData()->hasUrls()))
		e->acceptProposedAction();
}

void FileTree::dragMoveEvent(QDragMoveEvent* e)
{
	QTreeWidget::dragMoveEvent(e); // scrolls near the edges
	QTreeWidgetItem* i = itemAt(e->position().toPoint());
	if (i && (e->source() == this || (_window.remote(i) && e->mimeData()->hasUrls())))
		e->acceptProposedAction();
	else
		e->ignore();
}

void FileTree::dropEvent(QDropEvent* e)
{
	QTreeWidgetItem* target = itemAt(e->position().toPoint());
	if (!target)
		return;
	e->acceptProposedAction();
	if (e->source() == this)
	{
		QTreeWidgetItem* item = currentItem();
		const bool move = !(e->modifiers() & Qt::ControlModifier);
		// after the drag has ended: a question may come up, and the item may be deleted
		QMetaObject::invokeMethod(this, [this, item, target, move] {
			if (item && item == currentItem() && item != target)
				_window.drop(item, _window.folderOf(target), move);
		}, Qt::QueuedConnection);
	}
	else if (_window.remote(target))
		for (const QUrl& url : e->mimeData()->urls())
			if (url.isLocalFile())
				_window.uploadInto(url.toLocalFile(), target);
}

FtpWindow::FtpWindow(Settings& settings) : _settings(settings)
{
	setObjectName(QStringLiteral("NppFTPWindow"));
	auto* v = new QVBoxLayout(this);
	v->setContentsMargins(0, 0, 0, 0);
	v->setSpacing(0);
	_tree = new FileTree(*this);
	buildToolbar();
	v->addWidget(_toolbar);
	_splitter = new QSplitter(Qt::Vertical);
	_splitter->addWidget(_tree);
	_queue = new QTreeWidget;
	_queue->setObjectName(QStringLiteral("NppFTPQueue"));
	_queue->setRootIsDecorated(false);
	_queue->setHeaderLabels({ QStringLiteral("Action"), QStringLiteral("Progress"), QStringLiteral("File") });
	_queue->setContextMenuPolicy(Qt::CustomContextMenu);
	_splitter->addWidget(_queue);
	const int first = static_cast<int>(1000 * _settings.splitRatio);
	_splitter->setSizes({ first, 1000 - first });
	v->addWidget(_splitter);
	connect(_splitter, &QSplitter::splitterMoved, this, [this] {
		const QList<int> sizes = _splitter->sizes();
		if (sizes[0] > 0 && sizes[1] > 0)
			_settings.splitRatio = double(sizes[0]) / (sizes[0] + sizes[1]);
	});

	_output = new QPlainTextEdit;
	_output->setObjectName(QStringLiteral("NppFTPOutput"));
	_output->setReadOnly(true);
	_output->setMaximumBlockCount(10000);
	_output->setContextMenuPolicy(Qt::CustomContextMenu);
	connect(_output, &QWidget::customContextMenuRequested, this, [this](const QPoint& at) {
		QMenu menu(_output);
		menu.addAction(QStringLiteral("&Copy"), _output, &QPlainTextEdit::copy)->setEnabled(_output->textCursor().hasSelection());
		menu.addAction(QStringLiteral("Clea&r contents"), _output, &QPlainTextEdit::clear);
		menu.exec(_output->mapToGlobal(at));
	});

	connect(_tree, &QTreeWidget::currentItemChanged, this, [this] { updateToolbar(); });
	connect(_tree, &QTreeWidget::itemDoubleClicked, this, [this](QTreeWidgetItem* i) { activate(i); });
	connect(_tree, &QWidget::customContextMenuRequested, this, [this](const QPoint& at) { contextMenu(at); });
	connect(_tree, &QTreeWidget::itemExpanded, this, [this](QTreeWidgetItem* i) {
		if (!_filling && remote(i) && !i->data(0, LoadedRole).toBool())
			refresh(path(i));
	});
	connect(_tree, &QTreeWidget::itemChanged, this, [this](QTreeWidgetItem* i) {
		if (!_filling) // the user has edited the name; the tree may be rebuilt, so not from inside the editor
			QMetaObject::invokeMethod(this, [this, i, name = i->text(0)] {
				const auto items = _tree->findItems(name, Qt::MatchExactly | Qt::MatchCaseSensitive | Qt::MatchRecursive);
				if (items.contains(i))
					edited(i);
			}, Qt::QueuedConnection);
	});
	connect(_queue, &QWidget::customContextMenuRequested, this, [this](const QPoint& at) { queueMenu(at); });

	_session.onLog = [this](LogKind k, const QString& t) { log(k, t); };
	_session.onTrust = [this](const QSslCertificate& c) {
		_settings.certificates += c;
		_settings.save();
	};
	_session.onQuestion = [this](const Question& q, QString* answer) {
		if (q.kind == Question::YesNo)
			return nplx::askYesNo(q.title.toStdString(), q.text.toStdString());
		return askText(window(), q.title, q.text, *answer, q.kind == Question::Password);
	};
	_session.onQueued = [this](const OperationPtr& op) {
		if (!op->transfer())
			return;
		auto* i = new QTreeWidgetItem({ op->type == Operation::Download ? QStringLiteral("Download") : op->type == Operation::Upload ? QStringLiteral("Upload") : QStringLiteral("Copy"),
			QStringLiteral("0.0%"), display(op->path) });
		i->setData(0, Qt::UserRole, QVariant::fromValue(op));
		_queue->addTopLevelItem(i);
		_queueItems.insert(op.get(), i);
	};
	_session.onRemoved = [this](const OperationPtr& op) { delete _queueItems.take(op.get()); };
	_session.onProgress = [this](const OperationPtr& op) {
		if (QTreeWidgetItem* i = queueItem(op))
		{
			const double p = op->progress;
			i->setText(1, p < 0 ? QStringLiteral("??") : QStringLiteral("%1%").arg(p, 0, 'f', 1));
		}
	};
	_session.onStart = [this](const OperationPtr& op) { operationStarted(op); };
	_session.onEnd = [this](const OperationPtr& op) { operationEnded(op); };

	showProfileTree();
}

void FtpWindow::buildToolbar()
{
	_toolbar = new QToolBar;
	_toolbar->setObjectName(QStringLiteral("NppFTPToolbar"));
	_toolbar->setIconSize({ 16, 16 });
	const auto icon = [this](QStyle::StandardPixmap p) { return style()->standardIcon(p); };
	_connect = new QToolButton;
	_connect->setObjectName(QStringLiteral("NppFTPConnect"));
	_connect->setIcon(icon(QStyle::SP_DriveNetIcon));
	_connect->setToolTip(QStringLiteral("(Dis)Connect"));
	_connect->setPopupMode(QToolButton::MenuButtonPopup);
	auto* profiles = new QMenu(_connect);
	_connect->setMenu(profiles);
	connect(profiles, &QMenu::aboutToShow, this, [this, profiles] { fillConnectMenu(*profiles); });
	connect(_connect, &QToolButton::clicked, this, [this] {
		if (_session.running())
			disconnectSession();
		else if (const ProfilePtr p = selected() ? profileOf(selected()) : ProfilePtr())
			connectTo(p);
		else
			_connect->showMenu();
	});
	_toolbar->addWidget(_connect);
	_toolbar->addSeparator();
	const auto action = [&](const char* name, QStyle::StandardPixmap p, const QString& text, auto slot) {
		QAction* a = _toolbar->addAction(icon(p), text);
		a->setObjectName(QLatin1String(name));
		connect(a, &QAction::triggered, this, slot);
		return a;
	};
	const auto control = [] { return bool(QApplication::keyboardModifiers() & Qt::ControlModifier); };
	_openDir = action("openDirectory", QStyle::SP_DirOpenIcon, QStringLiteral("Open Directory"), [this] {
		QString dir;
		if (askText(window(), QStringLiteral("Open Directory"), QStringLiteral("Enter directory name:"), dir) && !dir.trimmed().isEmpty())
			openDirectory(dir.trimmed().toUtf8());
	});
	_download = action("download", QStyle::SP_ArrowDown, QStringLiteral("Download file"), [this, control] { control() ? downloadAs(selected()) : download(selected()); });
	_upload = action("upload", QStyle::SP_ArrowUp, QStringLiteral("Upload file"), [this, control] { control() ? uploadOther(selected()) : uploadCurrentFile(); });
	_refresh = action("refresh", QStyle::SP_BrowserReload, QStringLiteral("Refresh"), [this] { refresh(path(selected())); });
	_abort = action("abort", QStyle::SP_BrowserStop, QStringLiteral("Abort"), [this] { _session.abortTransfer(); });
	_toolbar->addSeparator();
	auto* settings = new QToolButton;
	settings->setObjectName(QStringLiteral("NppFTPSettingsButton"));
	settings->setIcon(icon(QStyle::SP_FileDialogDetailedView));
	settings->setToolTip(QStringLiteral("Settings"));
	settings->setPopupMode(QToolButton::InstantPopup);
	auto* menu = new QMenu(settings);
	menu->addAction(QStringLiteral("&General settings"), this, [this] { showGlobalSettings(window(), _settings); });
	menu->addAction(QStringLiteral("&Profile settings"), this, [this] {
		showProfiles(window(), _settings, selected() ? profileOf(selected()) : ProfilePtr(), [this] { profilesChanged(); });
		profilesChanged();
	});
	settings->setMenu(menu);
	_toolbar->addWidget(settings);
	_messages = action("messages", QStyle::SP_MessageBoxInformation, QStringLiteral("Show messages window"), [this](bool on) { onOutput(on); });
	_messages->setCheckable(true);
}

void FtpWindow::outputVisible(bool visible)
{
	_messages->setChecked(visible);
	_settings.outputShown = visible;
}

void FtpWindow::focusTree() { _tree->setFocus(); }

void FtpWindow::log(LogKind kind, const QString& text)
{
	if (kind == LogKind::Debug && !_settings.debugMode)
		return;
	QTextCharFormat format;
	if (kind == LogKind::Error)
		format.setForeground(nplx::errorColor());
	else if (kind == LogKind::Client)
		format.setForeground(nplx::infoColor());
	QTextCursor c(_output->document());
	c.movePosition(QTextCursor::End);
	if (!_output->document()->isEmpty())
		c.insertBlock();
	c.setCharFormat(format);
	c.insertText(text);
	c.movePosition(QTextCursor::End);
	if (!_output->textCursor().hasSelection())
	{
		_output->setTextCursor(c);
		_output->ensureCursorVisible();
	}
}

void FtpWindow::state(const QString& text)
{
	if (onInfo)
		onInfo(text);
}

void FtpWindow::updateToolbar()
{
	const QTreeWidgetItem* i = selected();
	const bool file = _connected && remote(i);
	_connect->setEnabled(_session.running() || !_settings.profiles.isEmpty());
	_abort->setEnabled(_busy);
	_openDir->setEnabled(file);
	_download->setEnabled(file && !isDir(i));
	_refresh->setEnabled(file && isDir(i));
	_upload->setEnabled(file && currentFile && QFileInfo(currentFile()).isFile());
}

// --- profiles

QTreeWidgetItem* FtpWindow::profileFolder(const QString& folderPath)
{
	QTreeWidgetItem* at = _tree->topLevelItem(0);
	QString full;
	for (const QString& part : folderPath.split(QLatin1Char('/'), Qt::SkipEmptyParts))
	{
		full += full.isEmpty() ? part : QLatin1Char('/') + part;
		QTreeWidgetItem* next = nullptr;
		for (int i = 0; i < at->childCount() && !next; ++i)
			if (kind(at->child(i)) == ProfileFolder && at->child(i)->text(0) == part)
				next = at->child(i);
		if (!next)
		{
			next = new QTreeWidgetItem({ part });
			next->setIcon(0, style()->standardIcon(QStyle::SP_DirIcon));
			next->setData(0, KindRole, ProfileFolder);
			next->setData(0, PathRole, full.toUtf8());
			next->setData(0, DirRole, true);
			next->setFlags(next->flags() | Qt::ItemIsEditable);
			int row = 0; // the folders first
			while (row < at->childCount() && kind(at->child(row)) == ProfileFolder && at->child(row)->text(0).compare(part, Qt::CaseInsensitive) < 0)
				++row;
			at->insertChild(row, next);
		}
		at = next;
	}
	return at;
}

void FtpWindow::showProfileTree()
{
	const QScopedValueRollback guard(_filling, true);
	_clipItem = nullptr;
	_clip = Clip::None;
	_tree->clear();
	auto* root = new QTreeWidgetItem({ QStringLiteral("Profiles") });
	root->setIcon(0, style()->standardIcon(QStyle::SP_DirHomeIcon));
	root->setData(0, KindRole, RootFolder);
	root->setData(0, DirRole, true);
	_tree->addTopLevelItem(root);
	for (const QString& folder : std::as_const(_emptyFolders))
		profileFolder(folder);
	const ProfilePtr last = _lastUsed.lock();
	QTreeWidgetItem* show = nullptr;
	for (qsizetype n = 0; n < _settings.profiles.size(); ++n)
	{
		const ProfilePtr& p = _settings.profiles[n];
		auto* i = new QTreeWidgetItem({ p->name });
		i->setIcon(0, style()->standardIcon(QStyle::SP_DriveNetIcon));
		i->setData(0, KindRole, ProfileItem);
		i->setData(0, PathRole, QByteArray::number(n));
		i->setFlags(i->flags() | Qt::ItemIsEditable);
		profileFolder(p->parent)->addChild(i);
		if (p == last)
			show = i;
	}
	root->setExpanded(true);
	if (show)
	{
		for (QTreeWidgetItem* up = show->parent(); up; up = up->parent())
			up->setExpanded(true);
		_tree->setCurrentItem(show);
	}
	updateToolbar();
}

ProfilePtr FtpWindow::profileOf(const QTreeWidgetItem* i) const
{
	return i && kind(i) == ProfileItem ? _settings.profiles.value(path(i).toLongLong()) : ProfilePtr();
}

void FtpWindow::profilesChanged(bool select, const ProfilePtr& what)
{
	_settings.sort();
	if (_session.running())
	{
		updateToolbar();
		return;
	}
	QSet<QByteArray> open;
	for (QTreeWidgetItemIterator it(_tree); *it; ++it)
		if (kind(*it) == ProfileFolder && (*it)->isExpanded())
			open.insert(path(*it));
	const QString current = selected() ? selected()->text(0) : QString();
	showProfileTree();
	const QScopedValueRollback guard(_filling, true);
	for (QTreeWidgetItemIterator it(_tree); *it; ++it)
	{
		if (kind(*it) == ProfileFolder && open.contains(path(*it)))
			(*it)->setExpanded(true);
		if (what ? profileOf(*it) == what : !select && (*it)->text(0) == current)
		{
			for (QTreeWidgetItem* up = (*it)->parent(); up; up = up->parent())
				up->setExpanded(true);
			_tree->setCurrentItem(*it);
		}
	}
}

void FtpWindow::createProfile(QTreeWidgetItem* folder)
{
	auto p = std::make_shared<Profile>();
	p->name = QStringLiteral("New profile");
	p->parent = QString::fromUtf8(path(folder));
	_settings.profiles += p;
	profilesChanged(true, p);
	showProfiles(window(), _settings, p, [] {});
	profilesChanged(true, p);
	_tree->setFocus();
	if (profileOf(selected()) == p)
		_tree->editItem(selected());
}

void FtpWindow::createProfileFolder(QTreeWidgetItem* folder)
{
	const QString base = QString::fromUtf8(path(folder)) + (kind(folder) == RootFolder ? QString() : QStringLiteral("/"));
	QString name = QStringLiteral("New Folder");
	const auto exists = [&] {
		for (int i = 0; i < folder->childCount(); ++i)
			if (kind(folder->child(i)) == ProfileFolder && folder->child(i)->text(0) == name)
				return true;
		return false;
	};
	for (int n = 2; exists(); ++n)
		name = QStringLiteral("New Folder %1").arg(n);
	_emptyFolders.insert(base + name);
	profilesChanged();
	const QScopedValueRollback guard(_filling, true);
	QTreeWidgetItem* i = profileFolder(base + name);
	i->parent()->setExpanded(true);
	_tree->setCurrentItem(i);
	_tree->setFocus();
	_tree->editItem(i);
}

bool FtpWindow::deleteProfileItem(QTreeWidgetItem* i)
{
	if (remote(i))
		return false;
	if (kind(i) == RootFolder)
		return true;
	if (const ProfilePtr p = profileOf(i))
	{
		if (!ask("Deleting Profile", "Are you sure you want to delete Profile?"))
			return true;
		_settings.profiles.removeAll(p);
	}
	else
	{
		if (!ask("Deleting Folder and all Profiles", "Are you sure you want to delete this Folder and all subitems?"))
			return true;
		const QString folder = QString::fromUtf8(path(i));
		const auto inside = [&](const QString& f) { return f == folder || f.startsWith(folder + QLatin1Char('/')); };
		_settings.profiles.removeIf([&](const ProfilePtr& p) { return inside(p->parent); });
		_emptyFolders.removeIf([&](const QString& f) { return inside(f); });
	}
	_settings.save();
	profilesChanged(true);
	return true;
}

void FtpWindow::renameFolder(const QString& from, const QString& to)
{
	const auto change = [&](const QString& f) { return f == from ? to : f.startsWith(from + QLatin1Char('/')) ? to + f.mid(from.size()) : f; };
	for (const ProfilePtr& p : std::as_const(_settings.profiles))
		p->parent = change(p->parent);
	QSet<QString> folders;
	for (const QString& f : std::as_const(_emptyFolders))
		folders.insert(change(f));
	_emptyFolders = folders;
}

void FtpWindow::dropProfile(QTreeWidgetItem* item, QTreeWidgetItem* folder, bool move)
{
	const QString target = QString::fromUtf8(path(folder));
	if (const ProfilePtr p = profileOf(item))
	{
		ProfilePtr shown = p;
		const bool samePlace = p->parent == target;
		if (!move)
		{
			shown = std::make_shared<Profile>(*p);
			if (samePlace)
				shown->name = QStringLiteral("Copy of ") + p->name;
			_settings.profiles += shown;
		}
		shown->parent = target;
		_settings.save();
		profilesChanged(true, shown);
		if (!move && samePlace)
			_tree->editItem(selected());
		return;
	}
	const QString from = QString::fromUtf8(path(item));
	if (kind(item) != ProfileFolder || target == from || target.startsWith(from + QLatin1Char('/')))
		return;
	const QString to = target.isEmpty() ? item->text(0) : target + QLatin1Char('/') + item->text(0);
	if (move)
		renameFolder(from, to);
	else if (to != from)
	{
		const QList<ProfilePtr> all = _settings.profiles;
		for (const ProfilePtr& p : all)
			if (p->parent == from || p->parent.startsWith(from + QLatin1Char('/')))
			{
				auto copy = std::make_shared<Profile>(*p);
				copy->parent = to + p->parent.mid(from.size());
				_settings.profiles += copy;
			}
	}
	_settings.save();
	profilesChanged();
}

void FtpWindow::fillConnectMenu(QMenu& menu)
{
	menu.clear();
	QHash<QString, QMenu*> folders;
	for (const ProfilePtr& p : std::as_const(_settings.profiles))
	{
		QMenu* m = &menu;
		if (!p->parent.isEmpty())
		{
			QMenu*& sub = folders[p->parent];
			if (!sub)
				sub = menu.addMenu(QString(p->parent).replace(QLatin1Char('&'), QLatin1String("&&")));
			m = sub;
		}
		m->addAction(QString(p->name).replace(QLatin1Char('&'), QLatin1String("&&")), this, [this, p] { connectTo(p); })->setEnabled(!_session.running());
	}
}

// --- the connection

bool FtpWindow::connectTo(const ProfilePtr& profile)
{
	if (_session.running())
	{
		log(LogKind::Error, QStringLiteral("[NppFTP] Cannot start FTP session"));
		return false;
	}
	Profile p = *profile;
	p.clamp();
	if (p.askPassword && (p.security != ModeSftp || (p.methods & MethodPassword)))
	{
		p.password.clear();
		if (!askText(window(), QStringLiteral("Enter password"), QStringLiteral("Please enter the password to connect to the server"), p.password, true))
			return false;
	}
	if (p.askPassphrase && p.security == ModeSftp && (p.methods & MethodKey))
	{
		p.passphrase.clear();
		if (!askText(window(), QStringLiteral("Enter passphrase"), QStringLiteral("Please enter the passphrase to decrypt private key:"), p.passphrase, true))
			return false;
	}
	_current = profile;
	_lastUsed = profile;
	_connecting = true;
	log(LogKind::Message, QStringLiteral("[NppFTP] Connecting to profile: %1...").arg(p.name));
	state(QStringLiteral("Connecting"));
	_session.start(p, _settings.certificates, _settings.dir + QStringLiteral("/known_hosts"));
	updateToolbar();
	return true;
}

bool FtpWindow::disconnectSession(bool question)
{
	if (!_session.running())
		return true;
	if (question && _session.transfersLeft() && !ask("Closing connection", "There are still transfers running, do you want to close the connection?"))
		return false;
	QApplication::setOverrideCursor(Qt::WaitCursor);
	_session.stop();
	QApplication::restoreOverrideCursor();
	_queueItems.clear();
	_queue->clear();
	if (_settings.clearCache && _connected)
		clearCaches();
	_downloaded.clear();
	_connected = _connecting = _busy = false;
	_current.reset();
	log(LogKind::Message, QStringLiteral("[NppFTP] Disconnected."));
	state(QStringLiteral("Disconnected"));
	showProfileTree();
	return true;
}

void FtpWindow::clearCaches()
{
	const Environment env = environment(_session.profile());
	for (const PathMap& map : maps(_session.profile()))
	{
		const QString dir = expandLocal(map.local, env);
		// never a folder that can't be a cache: the home folder, one above it, or the root
		if (!QDir::isAbsolutePath(dir) || dir == QLatin1String("/") || (QDir::homePath() + QLatin1Char('/')).startsWith(dir + QLatin1Char('/')) || !QFileInfo(dir).isDir())
			continue;
		log(LogKind::Debug, QStringLiteral("[FTPCache] Clearing cache in '%1'").arg(dir));
		if (_settings.clearCachePermanent ? !QDir(dir).removeRecursively() : !QFile::moveToTrash(dir))
			log(LogKind::Error, QStringLiteral("[FTPCache] Unable to clear the cache in '%1'").arg(dir));
	}
}

void FtpWindow::shutDown()
{
	disconnectSession(false);
	_settings.save();
}

// --- operations

OperationPtr FtpWindow::operation(Operation::Type type, const QByteArray& p, const QByteArray& target)
{
	auto op = std::make_shared<Operation>();
	op->type = type;
	op->path = p;
	op->target = target;
	return op;
}

void FtpWindow::operationStarted(const OperationPtr& op)
{
	if (op->transfer())
		_busy = true;
	updateToolbar();
}

void FtpWindow::operationEnded(const OperationPtr& op)
{
	const QString name = display(op->path);
	const auto result = [&](const QString& good, const QString& bad) {
		log(op->ok ? LogKind::Message : LogKind::Error, QStringLiteral("[NppFTP] ") + (op->ok ? good : bad));
	};
	if (op->transfer())
	{
		_busy = false;
		updateToolbar();
		if (!op->ok)
		{
			QApplication::beep();
			onNeedPanel();
		}
	}
	switch (op->type)
	{
		case Operation::Connect:
		{
			_connecting = false;
			if (!op->ok)
			{
				log(LogKind::Error, QStringLiteral("[NppFTP] Unable to connect"));
				disconnectSession(false);
				onNeedPanel();
				break;
			}
			_connected = true;
			log(LogKind::Message, QStringLiteral("[NppFTP] Connected"));
			state(QStringLiteral("Connected to %1").arg(_session.profile().name));
			{
				const QScopedValueRollback guard(_filling, true);
				_clipItem = nullptr;
				_tree->clear();
				RemoteFile root;
				root.path = "/";
				root.type = RemoteFile::Dir;
				QTreeWidgetItem* at = addRemote(nullptr, root);
				QByteArray full;
				for (const QByteArray& part : op->path.split('/'))
				{
					if (part.isEmpty())
						continue;
					at->setData(0, LoadedRole, true);
					at->setExpanded(true);
					root.path = full = full + '/' + part;
					at = addRemote(at, root);
				}
				_tree->setCurrentItem(at);
			}
			refresh(op->path);
			break;
		}
		case Operation::GetDir:
			for (const auto& [dir, files] : std::as_const(op->dirs))
				fillDirectory(dir, files);
			if (!op->ok)
				if (QTreeWidgetItem* i = findRemote(op->path); i && !i->childCount())
				{
					const QScopedValueRollback guard(_filling, true);
					i->setExpanded(false); // so that it can be tried again
				}
			result(QStringLiteral("Loaded directory %1").arg(name), QStringLiteral("Failure retrieving contents of directory %1").arg(name));
			break;
		case Operation::Download:
			result(QStringLiteral("Download of %1 succeeded.").arg(name), QStringLiteral("Download of %1 failed").arg(name));
			if (op->ok && (op->openAfter || ask("Download complete", "The download is complete. Do you wish to open the file?")))
				onOpen(op->local);
			break;
		case Operation::Upload:
			result(QStringLiteral("Upload of %1 succeeded.").arg(name), QStringLiteral("Upload of %1 failed").arg(op->local));
			if (op->ok)
				if (const QByteArray dir = remoteParent(op->path); findRemote(dir)) // only a folder that is shown
					refresh(dir);
			break;
		case Operation::Copy:
			result(QStringLiteral("Copied %1 to %2").arg(name, display(op->target)), QStringLiteral("Unable to perform copy operation %1").arg(name));
			if (op->ok)
				refresh(remoteParent(op->target));
			break;
		case Operation::MakeDir:
			result(QStringLiteral("Created directory %1").arg(name), QStringLiteral("Unable to create directory %1").arg(name));
			break;
		case Operation::RemoveDir:
			result(QStringLiteral("Removed directory %1").arg(name), QStringLiteral("Unable to remove directory %1").arg(name));
			break;
		case Operation::MakeFile:
			result(QStringLiteral("Created file %1").arg(name), QStringLiteral("Unable to create file %1").arg(name));
			break;
		case Operation::RemoveFile:
			result(QStringLiteral("Deleted file %1").arg(name), QStringLiteral("Unable to delete file %1").arg(name));
			break;
		case Operation::Rename:
			result(QStringLiteral("Renamed %1 to %2").arg(name, display(op->target)), QStringLiteral("Unable to rename file %1").arg(name));
			break;
		case Operation::Chmod:
			result(QStringLiteral("Chmod %1 to %2").arg(name, display(op->target)), QStringLiteral("Unable to chmod file %1").arg(name));
			break;
		case Operation::NoOp:
			break;
	}
	updateToolbar();
}

// --- the remote tree

QTreeWidgetItem* FtpWindow::findRemote(const QByteArray& wanted) const
{
	QTreeWidgetItem* at = _connected ? _tree->topLevelItem(0) : nullptr;
	QByteArray full;
	for (const QByteArray& part : wanted.split('/'))
	{
		if (part.isEmpty() || !at)
			continue;
		full += '/' + part;
		QTreeWidgetItem* next = nullptr;
		for (int i = 0; i < at->childCount() && !next; ++i)
			if (path(at->child(i)) == full)
				next = at->child(i);
		at = next;
	}
	return at;
}

QTreeWidgetItem* FtpWindow::addRemote(QTreeWidgetItem* parent, const RemoteFile& f)
{
	const bool dir = f.type == RemoteFile::Dir || (f.type == RemoteFile::Link && !f.linkToFile);
	auto* i = new QTreeWidgetItem({ parent ? display(remoteName(f.path)) : QStringLiteral("/") });
	i->setData(0, KindRole, RemoteItem);
	i->setData(0, PathRole, f.path);
	i->setData(0, DirRole, dir);
	i->setData(0, LinkRole, f.type == RemoteFile::Link);
	i->setData(0, LoadedRole, !dir);
	i->setIcon(0, style()->standardIcon(f.type == RemoteFile::Link ? (dir ? QStyle::SP_DirLinkIcon : QStyle::SP_FileLinkIcon) : dir ? QStyle::SP_DirIcon : QStyle::SP_FileIcon));
	i->setChildIndicatorPolicy(dir ? QTreeWidgetItem::ShowIndicator : QTreeWidgetItem::DontShowIndicator);
	if (parent)
		i->setFlags(i->flags() | Qt::ItemIsEditable);
	QStringList tip;
	if (!dir)
		tip += sizeText(f.size);
	if (!f.mode.isEmpty())
		tip += QStringLiteral("Mod: ") + f.mode;
	if (f.modified.isValid())
		tip += QLocale().toString(f.modified.toLocalTime(), QLocale::ShortFormat);
	i->setToolTip(0, tip.join(QLatin1Char('\n')));
	parent ? parent->addChild(i) : _tree->addTopLevelItem(i);
	return i;
}

void FtpWindow::fillDirectory(const QByteArray& dir, QList<RemoteFile> files)
{
	QTreeWidgetItem* parent = findRemote(dir);
	if (!parent)
		return;
	const QScopedValueRollback guard(_filling, true);
	unmark();
	const QByteArray current = selected() ? path(selected()) : QByteArray();
	QHash<QByteArray, QTreeWidgetItem*> old; // open folders stay as they are
	const auto children = parent->takeChildren();
	for (QTreeWidgetItem* c : children)
		old.insert(path(c), c);
	const auto isFolder = [](const RemoteFile& f) { return f.type == RemoteFile::Dir || (f.type == RemoteFile::Link && !f.linkToFile); };
	std::stable_sort(files.begin(), files.end(), [&](const RemoteFile& a, const RemoteFile& b) {
		if (isFolder(a) != isFolder(b))
			return isFolder(a);
		const int c = display(remoteName(a.path)).compare(display(remoteName(b.path)), Qt::CaseInsensitive);
		return c ? c < 0 : a.path < b.path;
	});
	for (const RemoteFile& f : std::as_const(files))
	{
		QTreeWidgetItem* i = addRemote(parent, f);
		QTreeWidgetItem* before = old.value(f.path);
		if (before && isDir(before) && isDir(i) && before->data(0, LoadedRole).toBool())
		{
			const bool open = before->isExpanded();
			i->addChildren(before->takeChildren());
			i->setData(0, LoadedRole, true);
			i->setExpanded(open);
		}
	}
	qDeleteAll(children);
	parent->setData(0, LoadedRole, true);
	parent->setExpanded(true);
	QTreeWidgetItem* select = current.isEmpty() ? nullptr : findRemote(current);
	_tree->setCurrentItem(select ? select : parent);
}

void FtpWindow::openDirectory(const QByteArray& input)
{
	const QByteArray base = selected() && remote(selected()) ? path(folderOf(selected())) : QByteArray("/");
	const QByteArray wanted = QDir::cleanPath(QString::fromLatin1(input.startsWith('/') ? input : joinRemote(base, input))).toLatin1();
	auto op = operation(Operation::GetDir, wanted);
	// the folders on the way that aren't loaded yet are read first
	QByteArray full = "/";
	for (const QByteArray& part : wanted.split('/'))
	{
		if (part.isEmpty())
			continue;
		const QByteArray next = joinRemote(full, part);
		if (!findRemote(next))
			op->parents += full;
		full = next;
	}
	_session.add(op);
}

// --- transfers

void FtpWindow::download(QTreeWidgetItem* i, const QString& to)
{
	if (!remote(i) || isDir(i))
		return;
	const Profile& p = _session.profile();
	const bool cached = to.isEmpty();
	auto op = operation(Operation::Download, path(i));
	op->local = cached ? localFromExternal(maps(p), path(i), environment(p)) : to;
	op->openAfter = cached;
	op->ascii = p.ascii(i->text(0));
	if (op->local.isEmpty())
	{
		log(LogKind::Error, QStringLiteral("[NppFTP] No cache map holds %1").arg(display(path(i))));
		return;
	}
	if (cached)
		_downloaded.insert(op->local, path(i));
	_session.add(op);
}

void FtpWindow::downloadAs(QTreeWidgetItem* i)
{
	if (!remote(i) || isDir(i))
		return;
	const QString to = QFileDialog::getSaveFileName(window(), QStringLiteral("Save file as"), QDir::homePath() + QLatin1Char('/') + i->text(0));
	if (!to.isEmpty())
		download(i, to);
}

void FtpWindow::upload(const QString& local, const QByteArray& remotePath)
{
	auto op = operation(Operation::Upload, remotePath);
	op->local = local;
	op->ascii = _session.profile().ascii(QFileInfo(local).fileName());
	_session.add(op);
}

void FtpWindow::uploadInto(const QString& local, QTreeWidgetItem* where)
{
	if (!_connected || !where || !remote(where))
		return;
	upload(local, joinRemote(path(folderOf(where)), QFileInfo(local).fileName().toUtf8()));
}

void FtpWindow::uploadCurrentFile()
{
	const QString file = currentFile();
	if (QFileInfo(file).isFile())
		uploadInto(file, selected());
}

void FtpWindow::uploadOther(QTreeWidgetItem* i)
{
	const QString file = QFileDialog::getOpenFileName(window(), QStringLiteral("Upload other file"));
	if (!file.isEmpty())
		uploadInto(file, i);
}

void FtpWindow::fileSaved(const QString& file)
{
	const auto external = [&](const Profile& p) { return externalFromLocal(maps(p), file, environment(p)); };
	if (_session.running() && !external(_session.profile()).isEmpty())
	{
		const QByteArray known = _downloaded.value(QDir::cleanPath(file));
		upload(file, known.isEmpty() ? external(_session.profile()) : known);
		return;
	}
	for (const ProfilePtr& p : std::as_const(_settings.profiles)) // another server's file: connect there
	{
		const QByteArray target = p->host.isEmpty() ? QByteArray() : external(*p);
		if (target.isEmpty())
			continue;
		if (disconnectSession() && connectTo(p))
			upload(file, target);
		return;
	}
}

// --- commands on files

void FtpWindow::createIn(QTreeWidgetItem* dir, bool folder)
{
	const QByteArray base = path(dir);
	QString name = folder ? QStringLiteral("New directory") : QStringLiteral("New file");
	if (!askText(window(), folder ? QStringLiteral("Creating directory") : QStringLiteral("Creating file"),
			folder ? QStringLiteral("Please enter the name of the new directory:") : QStringLiteral("Please enter the name of the new file:"), name))
		return;
	const QByteArray target = joinRemote(base, name.toUtf8());
	if (!safeRemoteName(name.toUtf8()))
	{
		log(LogKind::Error, QStringLiteral("[NppFTP] Not a valid name: %1").arg(name));
		return;
	}
	if (!folder && findRemote(target) && !ask("Creating file", "A file/directory by the same name already exists. Do you want to create a new blank file ?"))
		return;
	_session.add(operation(folder ? Operation::MakeDir : Operation::MakeFile, target));
	refresh(base);
}

void FtpWindow::removeItem(QTreeWidgetItem* i)
{
	if (!i->parent())
		return;
	const QByteArray what = path(i);
	const bool link = i->data(0, LinkRole).toBool(), dir = isDir(i) && !link; // a link is removed itself, not its folder
	if (dir ? !ask("Deleting directory", "Are you sure you want to delete this directory?") : !ask("Deleting file", "Are you sure you want to delete this file?"))
		return;
	_session.add(operation(dir ? Operation::RemoveDir : Operation::RemoveFile, what));
	refresh(remoteParent(what));
}

void FtpWindow::rename(QTreeWidgetItem* i, const QString& name)
{
	const QByteArray from = path(i), dir = remoteParent(from), to = joinRemote(dir, name.toUtf8());
	if (!safeRemoteName(name.toUtf8()))
		log(LogKind::Error, QStringLiteral("[NppFTP] Not a valid name: %1").arg(name));
	else if (!findRemote(to) || ask("Target item exists", "Are you sure you want to overwrite existing item?"))
		_session.add(operation(Operation::Rename, from, to));
	refresh(dir); // also shows the old name again when it can't be renamed
}

void FtpWindow::chmod(QTreeWidgetItem* i)
{
	const QByteArray what = path(i);
	QString mode;
	if (!askText(window(), QStringLiteral("Change Permissions"), QStringLiteral("Please enter the number of permissions:"), mode))
		return;
	const QByteArray octal = mode.trimmed().toLatin1();
	if (octal.isEmpty() || octal.size() > 4 || !std::all_of(octal.begin(), octal.end(), [](char c) { return c >= '0' && c <= '7'; }))
	{
		log(LogKind::Error, QStringLiteral("[NppFTP] The permissions are an octal number, like 644"));
		return;
	}
	_session.add(operation(Operation::Chmod, what, octal));
	refresh(remoteParent(what));
}

void FtpWindow::dropFile(QTreeWidgetItem* item, QTreeWidgetItem* folder, bool move)
{
	const QByteArray from = path(item), dir = path(folder), to = joinRemote(dir, remoteName(from));
	if (!item->parent() || to == from || dir == from || dir.startsWith(from + '/'))
		return;
	if (!move && isDir(item))
	{
		log(LogKind::Error, QStringLiteral("[NppFTP] Can't copy directories"));
		return;
	}
	if (findRemote(to) && !ask("Target item exists", "Are you sure you want to overwrite existing item?"))
		return;
	_session.add(operation(move ? Operation::Rename : Operation::Copy, from, to));
	if (move)
	{
		refresh(remoteParent(from));
		refresh(dir);
	}
}

// --- the tree's own commands

void FtpWindow::activate(QTreeWidgetItem* i)
{
	if (const ProfilePtr p = profileOf(i))
		connectTo(p);
	else if (isDir(i))
		i->setExpanded(!i->isExpanded());
	else
		download(i);
}

void FtpWindow::remove(QTreeWidgetItem* i)
{
	if (!deleteProfileItem(i))
		removeItem(i);
}

void FtpWindow::mark(QTreeWidgetItem* i, Clip clip)
{
	unmark();
	if (!i->parent())
		return;
	_clipItem = i;
	_clip = clip;
	if (clip == Clip::Cut)
	{
		const QScopedValueRollback guard(_filling, true);
		i->setForeground(0, palette().brush(QPalette::Disabled, QPalette::Text));
	}
}

void FtpWindow::unmark()
{
	if (_clipItem)
	{
		const QScopedValueRollback guard(_filling, true);
		_clipItem->setData(0, Qt::ForegroundRole, QVariant());
	}
	_clipItem = nullptr;
	_clip = Clip::None;
}

void FtpWindow::paste(QTreeWidgetItem* i)
{
	QTreeWidgetItem* item = _clipItem;
	const bool move = _clip == Clip::Cut;
	unmark();
	if (item)
		drop(item, folderOf(i), move);
}

void FtpWindow::drop(QTreeWidgetItem* item, QTreeWidgetItem* folder, bool move)
{
	if (!folder || remote(item) != remote(folder))
		return;
	remote(item) ? dropFile(item, folder, move) : dropProfile(item, folder, move);
}

void FtpWindow::edited(QTreeWidgetItem* i)
{
	const QString name = i->text(0);
	if (remote(i))
	{
		if (name != display(remoteName(path(i))))
			rename(i, name);
		return;
	}
	const QString plain = name.trimmed();
	if (const ProfilePtr p = profileOf(i))
	{
		if (!plain.isEmpty())
			p->name = plain;
		_settings.save();
		profilesChanged(true, p);
	}
	else if (kind(i) == ProfileFolder)
	{
		const QString from = QString::fromUtf8(path(i));
		if (!plain.isEmpty() && !plain.contains(QLatin1Char('/')))
			renameFolder(from, from.left(from.lastIndexOf(QLatin1Char('/')) + 1) + plain);
		_settings.save();
		profilesChanged();
	}
}

void FtpWindow::contextMenu(const QPoint& at)
{
	QTreeWidgetItem* i = _tree->itemAt(at);
	if (!i)
		return;
	QMenu menu(_tree);
	menu.setObjectName(QStringLiteral("NppFTPTreeMenu"));
	const auto edit = [this, i] { _tree->editItem(i); };
	const auto cut = [&](const QString& text) { menu.addAction(text, this, [this, i] { mark(i, Clip::Cut); }); };
	const auto copy = [&](const QString& text) { menu.addAction(text, this, [this, i] { mark(i, Clip::Copy); }); };
	const auto pasteItem = [&] { menu.addAction(QStringLiteral("&Paste"), this, [this, i] { paste(i); })->setEnabled(_clipItem); };
	switch (kind(i))
	{
		case ProfileItem:
			menu.setDefaultAction(menu.addAction(QStringLiteral("&Connect"), this, [this, i] { connectTo(profileOf(i)); }));
			menu.addAction(QStringLiteral("&Edit Profile"), this, [this, i] {
				const ProfilePtr p = profileOf(i);
				showProfiles(window(), _settings, p, [] {});
				profilesChanged(true, p);
			});
			menu.addSeparator();
			menu.addAction(QStringLiteral("&Rename Profile"), this, edit);
			menu.addAction(QStringLiteral("&Delete Profile"), this, [this, i] { remove(i); });
			menu.addSeparator();
			copy(QStringLiteral("&Copy Profile"));
			cut(QStringLiteral("&Cut Profile"));
			break;
		case RootFolder:
		case ProfileFolder:
			menu.addAction(QStringLiteral("&Create new Profile"), this, [this, i] { createProfile(i); });
			menu.addSeparator();
			menu.setDefaultAction(menu.addAction(QStringLiteral("&Create new Folder"), this, [this, i] { createProfileFolder(i); }));
			if (kind(i) == ProfileFolder)
			{
				menu.addAction(QStringLiteral("&Rename Folder"), this, edit);
				menu.addAction(QStringLiteral("&Delete Folder"), this, [this, i] { remove(i); });
				menu.addSeparator();
				copy(QStringLiteral("&Copy Folder"));
				cut(QStringLiteral("&Cut Folder"));
			}
			menu.addSeparator();
			pasteItem();
			break;
		case RemoteItem:
			if (i->data(0, LinkRole).toBool() && (QApplication::keyboardModifiers() & Qt::ShiftModifier))
				menu.addAction(QStringLiteral("&Switch link type"), this, [this, i] {
					const QScopedValueRollback guard(_filling, true);
					const bool dir = !isDir(i);
					i->setData(0, DirRole, dir);
					i->setData(0, LoadedRole, !dir);
					i->setIcon(0, style()->standardIcon(dir ? QStyle::SP_DirLinkIcon : QStyle::SP_FileLinkIcon));
					i->setChildIndicatorPolicy(dir ? QTreeWidgetItem::ShowIndicator : QTreeWidgetItem::DontShowIndicator);
				});
			else if (isDir(i))
			{
				menu.addAction(QStringLiteral("Create new &directory"), this, [this, i] { createIn(i, true); });
				menu.addAction(QStringLiteral("&Create new file"), this, [this, i] { createIn(i, false); });
				menu.addSeparator();
				if (i->parent())
				{
					menu.addAction(QStringLiteral("&Rename Directory"), this, edit);
					menu.addAction(QStringLiteral("D&elete directory"), this, [this, i] { removeItem(i); });
					menu.addSeparator();
				}
				menu.addAction(QStringLiteral("&Upload current file here"), this, [this, i] { uploadInto(currentFile(), i); })->setEnabled(QFileInfo(currentFile()).isFile());
				menu.addAction(QStringLiteral("Upload &other file here..."), this, [this, i] { uploadOther(i); });
				menu.addSeparator();
				menu.addAction(QStringLiteral("Re&fresh"), this, [this, i] { refresh(path(i)); });
				menu.addSeparator();
				if (i->parent())
					cut(QStringLiteral("&Cut Folder"));
				pasteItem();
				if (i->parent())
					menu.addAction(QStringLiteral("Permissions"), this, [this, i] { chmod(i); });
			}
			else
			{
				menu.addAction(QStringLiteral("&Download file"), this, [this, i] { download(i); });
				menu.addAction(QStringLiteral("&Save file as..."), this, [this, i] { downloadAs(i); });
				menu.addSeparator();
				menu.addAction(QStringLiteral("&Rename File"), this, edit);
				menu.addAction(QStringLiteral("D&elete File"), this, [this, i] { removeItem(i); });
				menu.addSeparator();
				copy(QStringLiteral("&Copy File"));
				cut(QStringLiteral("&Cut File"));
				menu.addSeparator();
				menu.addAction(QStringLiteral("Permissions"), this, [this, i] { chmod(i); });
			}
			break;
	}
	// the tree can be refilled while the menu is open: the chosen action must not meet a deleted item
	connect(_tree->model(), &QAbstractItemModel::rowsAboutToBeRemoved, &menu, [&menu] { menu.close(); });
	connect(_tree->model(), &QAbstractItemModel::modelAboutToBeReset, &menu, [&menu] { menu.close(); });
	menu.exec(_tree->viewport()->mapToGlobal(at));
}

void FtpWindow::queueMenu(const QPoint& at)
{
	const QTreeWidgetItem* i = _queue->itemAt(at);
	if (!i)
		return;
	const auto op = i->data(0, Qt::UserRole).value<OperationPtr>();
	QMenu menu(_queue);
	if (op->running)
		menu.addAction(QStringLiteral("&Abort operation"), this, [this, op] {
			if (op->running)
				_session.abortTransfer();
		});
	else
		menu.addAction(QStringLiteral("&Remove operation from queue"), this, [this, op] { _session.cancel(op); });
	menu.exec(_queue->viewport()->mapToGlobal(at));
}
}
