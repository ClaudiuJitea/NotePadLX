// LogRAM for NotePadLX: the workspace that covers the editor. MIT license.
#pragma once

#include "LogEngine.h"
#include "SshLog.h"

#include <QAbstractScrollArea>
#include <QHash>
#include <QPointer>
#include <QStringList>
#include <QTimer>
#include <QWidget>

#include <functional>
#include <map>
#include <memory>
#include <thread>
#include <vector>

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QProgressBar;
class QPushButton;
class QSplitter;
class QToolButton;

namespace logram
{
struct Settings // LogRAM.Npp.json, the original's names
{
	QString language = QStringLiteral("zh");
	int sshBackend = 1;
	QStringList recentFiles, searchHistory;
	void load(const QString& path);
	void save(const QString& path) const;
	void remember(const QString& query);
};

// two columns, "Line" and the text; it asks for the rows that it shows
class Grid : public QAbstractScrollArea
{
public:
	explicit Grid(QWidget* parent);

	std::function<qint64()> count;
	std::function<qint64(qint64)> number;     // the line number of a row
	std::function<QString(qint64)> rowText;
	std::function<bool(qint64)> pinned;
	std::function<QColor(qint64)> back;       // an invalid color: none
	std::function<void(qint64)> numberClicked, rowClicked, pinRow;
	std::function<void()> scrolled;
	QString header, copyText, pinText, unpinText;

	int rows() const;
	qint64 top() const;
	void setTop(qint64 t);
	void refresh();
	void select(qint64 row);
	void clearSelection();
	bool isSelected(qint64 row) const;
	void copy() const;
	void page(int direction);

protected:
	void paintEvent(QPaintEvent*) override;
	void resizeEvent(QResizeEvent*) override;
	void mousePressEvent(QMouseEvent*) override;
	void mouseMoveEvent(QMouseEvent*) override;
	void mouseReleaseEvent(QMouseEvent*) override;
	void wheelEvent(QWheelEvent*) override;
	void keyPressEvent(QKeyEvent*) override;
	void contextMenuEvent(QContextMenuEvent*) override;
	void scrollContentsBy(int, int) override;

private:
	int rowHeight() const;
	int numberWidth() const;
	qint64 rowAt(int y) const;
	qint64 _from = -1, _to = -1; // the selection
	bool _dragging = false;
	int _textWidth = 0;
};

struct PinnedLine
{
	quint64 line; // from 0
	QString text;
};

struct Session
{
	std::shared_ptr<LocalLog> local;
	std::shared_ptr<SshLog> remote;

	std::vector<quint64> matches; // lines, from 0
	QHash<quint64, QString> remoteTexts;
	QHash<quint64, QString> page; // the lines of a remote log around the shown ones
	quint64 pageStart = 0, pageEnd = 0;
	std::map<quint64, QString> pinned;
	std::vector<PinnedLine> secondary;
	QString secondaryQuery;
	bool sidePinned = true;
	qint64 pinnedTop = 0, secondaryTop = 0;
	bool findOpen = false;
	QString findText;
	bool findCase = false;
	std::vector<int> findHits;
	int findCurrent = -1;
	QString queryText;
	bool regex = false, caseSensitive = false, live = false;
	Query active;
	bool hasActive = false;
	qint64 sourceTop = 0, resultsTop = 0;

	bool isRemote() const { return remote != nullptr; }
	QString path() const { return local ? local->path() : remote->target.uri(); }
	quint64 lineCount() const { return local ? local->lineCount() : remote->lineCount; }
	quint64 totalMatches() const { return remote ? std::max<quint64>(remote->matchCount, matches.size()) : matches.size(); }
	Encoding encoding() const { return local ? local->encoding() : remote->encoding; }
	bool hasLine(quint64 line) const { return local ? line < local->lineCount() : page.contains(line); }
	QString sourceText(quint64 line, size_t cut = 0) const { return local ? local->line(line, cut) : page.value(line); }
	QString resultText(size_t i, size_t cut = 0) const { return local ? local->line(matches[i], cut) : remoteTexts.value(matches[i]); }
	bool togglePin(quint64 line, const QString& text);
	void clearMatches();
	void removeMatchesFrom(quint64 line);
	int updateFind(const QString& text, bool caseSensitive, int preferred);
};

class Viewer : public QWidget
{
public:
	Viewer(QString settingsPath, QString workerDir);
	~Viewer() override;

	std::function<void()> hideRequested;
	std::function<void(const QString& uri, const QString& title)> sshOpened;

	void setChinese(bool chinese);
	void openPath(const QString& path);
	void openSsh(bool returnIfCancelled);
	void closePath(const QString& path);
	void closeAll();
	void focusQuery();
	bool isBusy() const { return _busy; }
	bool hasSession(const QString& path) const { return find(path) != nullptr; }

protected:
	bool event(QEvent* e) override;
	void keyPressEvent(QKeyEvent* e) override;
	void changeEvent(QEvent* e) override;
	bool eventFilter(QObject* o, QEvent* e) override;

private:
	using SessionPtr = std::shared_ptr<Session>;
	QString L(const char* zh, const char* en) const;
	void build();
	void translate();
	void makeIcons();
	bool handleKey(QKeyEvent* e, bool run);
	bool inResults() const;

	SessionPtr find(const QString& path) const;
	void select(const SessionPtr& s);
	void rememberControls();
	void loadLocal(const QString& path, Encoding e, const SessionPtr& replaces);
	void loadRemote(const SshTarget& t, Encoding e, const SessionPtr& replaces);
	void remoteReady(const std::shared_ptr<SshLog>& log, const SessionPtr& replaces);
	void replaceSession(const SessionPtr& old, const SessionPtr& now);
	void reload(Encoding e);
	void search();
	void exportResults();
	void advanced();
	void goToLine();
	void showMatch(int i);
	void navigate(int direction);
	void jumpTo(quint64 line);
	void tick();
	void refreshLive();
	void refreshRemote();

	// one operation at a time; the last one asked for meanwhile runs after it
	bool begin(const QString& status, bool background = false);
	void finish(const QString& error, bool cancelled, const QString& status = {});
	void runLocal(std::function<void(const std::atomic_bool&)> work, std::function<void(const QString&, bool)> done);
	Progress progressTo();
	void cancelOperation();
	void setControls();
	void whenFree(std::function<void()> fn);

	void ensurePage();
	void fetchPage(const SessionPtr& s, quint64 start, std::function<void()> then);
	void loadMoreResults(bool all, std::function<void()> then);
	void needResults();
	static void takeResults(const SessionPtr& s, const QJsonObject& o);

	void openFind();
	void closeFind();
	void runFind(bool toSource, int preferred = -1, bool reveal = true);
	void navigateFind(int delta);
	void revealFind(bool toSource);
	void findAll();
	void updateFindUi();
	void placeFind();
	void updateSide();
	void togglePin(quint64 line, const QString& text);
	void updatePages();
	void documentStatus();
	void status(const QString& s);
	void error(const QString& s);
	bool dark() const;

	QString _settingsPath, _workerDir;
	Settings _settings;
	std::vector<SessionPtr> _sessions;
	SessionPtr _current;

	Grid *_source, *_results, *_side;
	QSplitter *_split, *_resultsSplit;
	QWidget *_sidePane, *_findBar;
	QComboBox* _query;
	QToolButton *_search, *_cancel, *_regex, *_case, *_advanced, *_refresh, *_live, *_ssh, *_go, *_previous, *_next, *_export, *_encoding;
	QLabel *_lineLabel, *_status, *_count, *_findCount;
	QLineEdit *_line, *_findInput;
	QToolButton *_findCase, *_findPrev, *_findNext, *_findAll, *_findClose, *_pinnedTab, *_secondaryTab, *_sideClear;
	QProgressBar* _progress;
	QTimer _timer, _findDelay;

	bool _busy = false, _background = false, _updating = false, _documentStatus = false, _dialog = false, _pageRunning = false;
	std::shared_ptr<std::atomic_bool> _cancelFlag;
	std::atomic_int _percent { 0 };
	std::thread _thread;
	std::shared_ptr<SshSession> _remoteSession; // of the running operation
	qint64 _remoteId = 0;
	std::function<void()> _queued;
	qint64 _highlighted = -1;
	int _selectedMatch = -1;
	int _ticks = 0;
};
}
