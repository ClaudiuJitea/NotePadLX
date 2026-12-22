// NppFTP for NotePadLX: the panel (toolbar, tree of profiles or remote files, transfer queue) and the output panel.
// GPL v3 or later.

#pragma once

#include "Session.h"

#include <QHash>
#include <QSet>
#include <QTreeWidget>
#include <QWidget>

class QAction;
class QMenu;
class QPlainTextEdit;
class QSplitter;
class QToolBar;
class QToolButton;

namespace nppftp
{
class FtpWindow;

class FileTree : public QTreeWidget
{
public:
	explicit FileTree(FtpWindow& window);

protected:
	void keyPressEvent(QKeyEvent* e) override;
	void startDrag(Qt::DropActions) override;
	void dragEnterEvent(QDragEnterEvent* e) override;
	void dragMoveEvent(QDragMoveEvent* e) override;
	void dropEvent(QDropEvent* e) override;

private:
	FtpWindow& _window;
};

class FtpWindow : public QWidget
{
public:
	explicit FtpWindow(Settings& settings);

	QPlainTextEdit* output() const { return _output; }
	std::function<void(const QString&)> onInfo;   // the state, for the title of the panel
	std::function<void(bool)> onOutput;           // show or hide the output panel
	std::function<void()> onNeedPanel;            // an error: show both panels
	std::function<void(const QString&)> onOpen;   // a file to open in the editor
	std::function<QString()> currentFile;

	void fileSaved(const QString& path);
	void uploadCurrentFile();
	void updateToolbar();
	void outputVisible(bool visible);
	void focusTree();
	void shutDown();

private:
	friend class FileTree;
	enum Kind { RemoteItem, RootFolder, ProfileFolder, ProfileItem };
	enum Role { KindRole = Qt::UserRole, PathRole, DirRole, LinkRole, LoadedRole };
	enum class Clip { None, Copy, Cut };

	static Kind kind(const QTreeWidgetItem* i) { return static_cast<Kind>(i->data(0, KindRole).toInt()); }
	static bool isDir(const QTreeWidgetItem* i) { return i->data(0, DirRole).toBool(); }
	static QByteArray path(const QTreeWidgetItem* i) { return i->data(0, PathRole).toByteArray(); }
	bool remote(const QTreeWidgetItem* i) const { return i && kind(i) == RemoteItem; }
	QTreeWidgetItem* selected() const { return _tree->currentItem(); }
	QTreeWidgetItem* folderOf(QTreeWidgetItem* i) const { return isDir(i) ? i : i->parent(); }

	void buildToolbar();
	void log(LogKind kind, const QString& text);
	void state(const QString& text);

	// profiles
	void showProfileTree();
	QTreeWidgetItem* profileFolder(const QString& path);
	ProfilePtr profileOf(const QTreeWidgetItem* i) const;
	void profilesChanged(bool select = false, const ProfilePtr& what = {});
	void createProfile(QTreeWidgetItem* folder);
	void createProfileFolder(QTreeWidgetItem* folder);
	bool deleteProfileItem(QTreeWidgetItem* i);
	void dropProfile(QTreeWidgetItem* item, QTreeWidgetItem* folder, bool move);
	void renameFolder(const QString& from, const QString& to);
	void fillConnectMenu(QMenu& menu);

	// connection
	bool connectTo(const ProfilePtr& profile);
	bool disconnectSession(bool ask = true);
	void clearCaches();
	Environment environment(const Profile& p) const { return p.environment(_settings.dir); }
	QList<PathMap> maps(const Profile& p) const { return p.cache + _settings.globalMaps(); }

	// files
	OperationPtr operation(Operation::Type type, const QByteArray& path, const QByteArray& target = {});
	void refresh(const QByteArray& dir) { _session.add(operation(Operation::GetDir, dir)); }
	void openDirectory(const QByteArray& dir);
	void download(QTreeWidgetItem* i, const QString& to = {});
	void upload(const QString& local, const QByteArray& remotePath);
	void uploadInto(const QString& local, QTreeWidgetItem* where);
	void downloadAs(QTreeWidgetItem* i);
	void uploadOther(QTreeWidgetItem* i);
	void createIn(QTreeWidgetItem* dir, bool folder);
	void removeItem(QTreeWidgetItem* i);
	void rename(QTreeWidgetItem* i, const QString& name);
	void chmod(QTreeWidgetItem* i);
	void dropFile(QTreeWidgetItem* item, QTreeWidgetItem* folder, bool move);

	QTreeWidgetItem* findRemote(const QByteArray& path) const;
	QTreeWidgetItem* addRemote(QTreeWidgetItem* parent, const RemoteFile& f);
	void fillDirectory(const QByteArray& dir, QList<RemoteFile> files);

	void activate(QTreeWidgetItem* i);
	void remove(QTreeWidgetItem* i);
	void mark(QTreeWidgetItem* i, Clip clip);
	void unmark();
	void paste(QTreeWidgetItem* i);
	void drop(QTreeWidgetItem* item, QTreeWidgetItem* folder, bool move);
	void edited(QTreeWidgetItem* i);
	void contextMenu(const QPoint& at);
	void queueMenu(const QPoint& at);

	void operationStarted(const OperationPtr& op);
	void operationEnded(const OperationPtr& op);
	QTreeWidgetItem* queueItem(const OperationPtr& op) const { return _queueItems.value(op.get()); }

	Settings& _settings;
	Session _session;
	QToolBar* _toolbar = nullptr;
	QToolButton* _connect = nullptr;
	QAction *_openDir = nullptr, *_download = nullptr, *_upload = nullptr, *_refresh = nullptr, *_abort = nullptr, *_messages = nullptr;
	FileTree* _tree = nullptr;
	QTreeWidget* _queue = nullptr;
	QSplitter* _splitter = nullptr;
	QPlainTextEdit* _output = nullptr;
	QHash<Operation*, QTreeWidgetItem*> _queueItems;
	QHash<QString, QByteArray> _downloaded; // cached files by local path: names that aren't UTF-8 are kept exactly
	QSet<QString> _emptyFolders;            // folders the user made that hold no profile yet
	ProfilePtr _current;                    // of the connection
	std::weak_ptr<Profile> _lastUsed;
	QTreeWidgetItem* _clipItem = nullptr;
	Clip _clip = Clip::None;
	bool _busy = false, _connecting = false, _connected = false, _filling = false;
};
}
