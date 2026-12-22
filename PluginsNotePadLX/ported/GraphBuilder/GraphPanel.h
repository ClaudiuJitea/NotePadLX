// The docked panel of Graph Builder: the plot, the list of functions, bookmarks and settings. MIT license (see LICENSE).
#pragma once

#include "Graph.h"
#include "Report.h"
#include "Tables.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QPointer>
#include <QWidget>

#include <functional>
#include <thread>

class QLabel;
class QLineEdit;
class QPainter;
class QSlider;
class QSplitter;
class QStackedWidget;
class QTextBrowser;
class QTimer;
class QToolButton;
class QTreeWidget;
class QTreeWidgetItem;
class QAction;

namespace gb
{

struct Options // the names of upstream's page
{
	bool grid = true, axis = true, trace = true, cross = true, peak = true, sign = true;
	bool smooth = true, multicolor = true, autoquality = true, precise = false, keepRatio = true;
	int quality = 18, penWidth = 1, decimals = 6, calcTime = 5000, overlapTime = 1000, markSpacing = 14;
	int signLayout = 1, signMargin = 16, signBlend = 235;
	double hSpacing = 1, vSpacing = 1, polarAngle = 360, zoomIn = 0.1, zoomOut = 0.1;
	QString penColor = QStringLiteral("--c1");
	QString signFont; // QFont::toString; empty: the fixed font
	QJsonObject rest; // options of upstream that have no meaning here (accuracy, overlapDepth)
};

struct FormulaItem
{
	QString text;
	bool on = true, trace = true;
	bool editor = false; // it came from the editor, the next one replaces it
	bool preview = false; // from the selection (else from the line)
	QString ink, dash;   // the user's own look: a color, dash|dot|dashdot
	int wide = 0;
};

struct SeriesItem
{
	QString name;
	QVector<QPointF> points;
	bool on = true, editor = false, cut = false;
	int skipped = 0;
};

class PlotView;

class GraphPanel : public QWidget
{
public:
	struct Host // the editor's side
	{
		std::function<void(const QString& text, bool newDocument)> toEditor;
		QString configFile;    // GraphBuilder.json
		QString referenceFile; // syntax.xml
	};
	GraphPanel(Host host, QWidget* parent = nullptr);
	~GraphPanel() override;

	void suggest(const QString& formula);  // the formula of the line under the mouse or the caret
	void preview(const QString& selection); // shown until the selection changes
	void adopt(const QString& selection);  // added for good
	void typeFormula(const QString& text); // into the field
	bool live() const { return _live; }
	void save() const;
	void themeChanged();

	// for the plot
	const Options& options() const { return _opt; }
	const Result& result() const { return _result; }
	const QVector<FormulaItem>& formulas() const { return _items; }
	const QVector<SeriesItem>& series() const { return _series; }
	bool polar() const { return _polar; }
	QColor paletteColor(const QString& name) const; // --c1 .. --c5
	QColor inkOf(int formula) const;
	QColor seriesColor(int index) const;
	double cx = 0, cy = 0, hw = 10, hh = 3.2; // the view: the middle and the half sizes
	void viewChanged(bool soon = true);       // calculate again
	void sizeChanged();
	void showTrace(bool on, Real param);
	QString statusText() const;
	std::vector<Point> tracePoints; // one per formula, NaN: none
	bool tracing = false;
	Real traceParam = 0;

private:
	Task task() const;
	void build();
	void finished(quint64 number, std::shared_ptr<Result> r);
	void fillList();
	void fillValues();
	void fillHistory();
	void syncControls();
	void drawMarks();
	void setPolar(bool on, bool switchSheet);
	void setLive(bool on);
	void commitField(bool always);
	void remember(const QString& what);
	void stepUndo(bool back);
	void dropPreview(int which); // 0: everything of the editor, 1: only the selection's
	void addSeries(const Table& t, bool fromEditor);
	void applyFit(int series, const QString& kind, int degree);
	void editFormula(int index);
	void itemClicked(QTreeWidgetItem* item, int column);
	void listMenu(const QPoint& at);
	void bookmark(int slot, const QString& mode, int from = -1);
	void bookmarkMenu(int slot, const QPoint& at);
	void copyState();
	void pasteState();
	void clearAll();
	void print();
	void toEditor(bool newDocument);
	void showReport(bool on);
	void fit();
	void openSettings();
	void openReference();
	void say(const QString& text, int ms = 0);
	void changed(); // the list of formulas or series
	QJsonObject optionsJson() const;
	void applyOptions(const QJsonObject& o);
	QJsonObject state(bool share = false) const;
	void applyState(const QJsonObject& s);
	static QVector<FormulaItem> readFormulas(const QJsonArray& a);
	void load();
	Look look() const;
	QByteArray clipboardState(const QString& text, bool& broken) const;

	Host _host;
	Options _opt;
	QVector<FormulaItem> _items, _otherSheet;
	bool _hasOtherSheet = false, _cleared = false, _polar = false, _live = true, _syncing = false;
	QVector<SeriesItem> _series;
	QString _previewOf;
	Result _result;
	struct Undo
	{
		QString what;
		QJsonObject state;
	};
	QVector<Undo> _undo, _redo;
	QStringList _history[2]; // Cartesian, polar
	QJsonArray _bookmarks;   // ten states, null: empty
	int _markClip = -1;
	QString _fitFor;
	QString _facts; // the status line when no message is held

	std::thread _thread;
	std::shared_ptr<std::atomic<bool>> _cancel;
	quint64 _number = 0;
	QTimer* _later = nullptr;
	QTimer* _statusTimer = nullptr;

	PlotView* _plot = nullptr;
	QLineEdit* _field = nullptr;
	QToolButton *_rect = nullptr, *_polarButton = nullptr, *_historyButton = nullptr;
	QAction *_liveAction = nullptr, *_reportAction = nullptr, *_undoAction = nullptr, *_redoAction = nullptr;
	QVector<QAction*> _toggles;
	QTreeWidget* _list = nullptr;
	QLabel *_fitNote = nullptr, *_status = nullptr, *_view = nullptr, *_qualityValue = nullptr, *_heading = nullptr;
	QStackedWidget* _stack = nullptr;
	QTextBrowser* _report = nullptr;
	QSlider* _quality = nullptr;
	QVector<QToolButton*> _marks;
	QPointer<QWidget> _settings;
	QPointer<QWidget> _reference;
	std::function<void()> _settingsRefresh;
};

class PlotView : public QWidget
{
public:
	explicit PlotView(GraphPanel* panel);
	void paintOn(QPainter& p, const QRectF& area, bool forPrint);

protected:
	void paintEvent(QPaintEvent*) override;
	void resizeEvent(QResizeEvent*) override;
	void mousePressEvent(QMouseEvent* e) override;
	void mouseMoveEvent(QMouseEvent* e) override;
	void mouseReleaseEvent(QMouseEvent* e) override;
	void leaveEvent(QEvent*) override;
	void wheelEvent(QWheelEvent* e) override;

private:
	GraphPanel* _panel;
	bool _dragging = false;
	QPointF _from;
	double _fromX = 0, _fromY = 0;
};

}
