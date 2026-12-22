// The table on screen, rewritten on Qt from upstream src/plugin/Grid.* and TableHost.*:
//  - Grid: a virtual, custom-painted grid. Only what is on screen is ever parsed or painted.
//  - TableHost: a grid with its toolbar and status bar. One sits over each editor view, one in the dock panel.
#pragma once

#include <QAbstractScrollArea>
#include <QFont>
#include <QPointer>
#include <QWidget>

#include <string>
#include <vector>

#include "Document.h"
#include "Export.h"

class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QTimer;
class TableHost;

class Grid : public QAbstractScrollArea
{
public:
	Grid(QWidget* parent, TableHost* host);
	void setDocument(Document* document);
	Document* document() const { return doc_; }
	void refresh(bool structure);  // data or layout changed
	void optionsChanged();         // fonts, sizes or colours changed
	void fitColumns();             // back to content width for every column
	void copySelection(xsv::ExportFormat format, bool header);
	void beginFilterEdit(size_t position);

	// for the tests
	int columnScreenX(size_t position) const;
	int columnWidth(size_t fileColumn) const;
	int rowHeight() const { return rowHeight_; }
	int bodyTop() const;
	int gutterWidth() const { return gutterWidth_; }
	int headerHeight() const { return headerHeight_; }

protected:
	bool event(QEvent* e) override;
	bool viewportEvent(QEvent* e) override;
	void paintEvent(QPaintEvent* e) override;
	void resizeEvent(QResizeEvent* e) override;
	void keyPressEvent(QKeyEvent* e) override;
	void mousePressEvent(QMouseEvent* e) override;
	void mouseMoveEvent(QMouseEvent* e) override;
	void mouseReleaseEvent(QMouseEvent* e) override;
	void mouseDoubleClickEvent(QMouseEvent* e) override;
	void wheelEvent(QWheelEvent* e) override;
	void contextMenuEvent(QContextMenuEvent* e) override;
	void focusInEvent(QFocusEvent* e) override;
	void focusOutEvent(QFocusEvent* e) override;
	void scrollContentsBy(int dx, int dy) override;

private:
	enum class Zone
	{
		None,
		Corner,
		Header,
		ResizeEdge,
		Filter,
		Gutter,
		Cell
	};
	enum class Drag
	{
		None,
		Resize,
		HeaderPress,
		Reorder,
		Cells,
		Rows
	};
	struct Hit
	{
		Zone zone = Zone::None;
		size_t position = 0; // column position
		size_t row = 0;      // view row
	};

	bool handleKey(QKeyEvent* e, bool apply);
	void rebuildFonts();
	void measure();
	void computeAutoWidths();
	void rebuildColumnEdges();
	void updateScrollBars();
	int visibleRows() const;
	int viewportWidth() const;
	Hit hitTest(int x, int y) const;
	size_t rowAt(int y) const;
	size_t positionAt(int x) const;
	int measureWidth(const QString& text) const;

	void paintBody(QPainter& p);
	void paintRowCells(QPainter& p, size_t rowIndex, size_t viewRow, int y, size_t first, size_t last, int clipLeft, int clipRight);
	void paintHeader(QPainter& p);
	void paintHeaderCell(QPainter& p, size_t position, int clipLeft, int clipRight);
	void paintFilterRow(QPainter& p);
	void paintGutter(QPainter& p);
	void drawText(QPainter& p, const QString& text, const QRect& cell, xsv::Align align, const QColor& color);
	void selectedRange(size_t& firstRow, size_t& lastRow, size_t& firstColumn, size_t& lastColumn) const;
	bool isSelected(size_t viewRow, size_t position) const;

	void scrollTo(size_t row, int x);
	void ensureVisible(size_t row, size_t position);
	void moveCursor(long long rows, long long columns, bool extend);
	void setCursor(size_t row, size_t position, bool extend);
	void selectionChanged();
	void extendDragSelection(int x, int y);
	void headerMenu(size_t position, const QPoint& global);
	void cellMenu(size_t viewRow, size_t position, const QPoint& global);
	void commitFilterEdit(bool focusGrid);
	void placeFilterEdit();
	void zoom(int steps);

	TableHost* host_;
	Document* doc_ = nullptr;
	QFont font_, headerFont_;
	int textHeight_ = 16;
	int rowHeight_ = 22;
	int headerHeight_ = 26;
	int filterHeight_ = 24;
	int gutterWidth_ = 0;
	int cellPadding_ = 6;
	std::vector<int> autoWidths_;  // by file column
	std::vector<long long> edges_; // left edge of each visible column; one extra at the end
	size_t autoWidthsFor_ = SIZE_MAX;
	bool settingBars_ = false;

	Drag drag_ = Drag::None;
	QPoint dragOrigin_;
	size_t dragPosition_ = 0;
	int dragStartWidth_ = 0;
	size_t dropPosition_ = 0;
	bool shiftAtPress_ = false;
	QTimer* dragScroll_ = nullptr;

	QLineEdit* filterEdit_ = nullptr;
	size_t filterPosition_ = SIZE_MAX;
	QTimer* filterTimer_ = nullptr;

	std::vector<xsv::Cell> cells_;
	std::string scratch_, format_;
};

class TableHost : public QWidget, public DocumentObserver
{
public:
	enum class Mode
	{
		InTab,
		Panel
	};
	TableHost(Mode mode, QWidget* parent);
	~TableHost() override;
	Grid* grid() { return grid_; }
	Document* document() const { return doc_; }
	void attach(Document* document);
	void documentChanged(bool structure) override;
	void optionsChanged();
	void focusFilter();
	QString leftStatus() const;
	QString rightStatus() const;

protected:
	// over an editor, nothing the table leaves may reach the editor under it
	void keyPressEvent(QKeyEvent* e) override;
	void mousePressEvent(QMouseEvent* e) override;
	void mouseReleaseEvent(QMouseEvent* e) override;
	void mouseDoubleClickEvent(QMouseEvent* e) override;
	void wheelEvent(QWheelEvent* e) override;
	void contextMenuEvent(QContextMenuEvent* e) override;

private:
	void syncToolbar(bool replaceTypedText = false);
	void applyRowFilter();
	void commitDelimiterText();
	void changeParse(void (*change)(xsv::ParseOptions&, int), int value);
	void updateSelectionStats();
	void updateStatus();

	Mode mode_;
	Grid* grid_;
	Document* doc_ = nullptr;
	QWidget* toolbar_;
	QWidget* status_;
	QComboBox *delimiter_, *quote_, *header_;
	QLineEdit* filter_;
	QPushButton *filterRow_, *fit_, *columns_, *options_, *text_ = nullptr;
	QLabel *left_, *right_;
	QTimer* filterTimer_;
	bool syncing_ = false;
	xsv::SelectionStats stats_;
	bool haveStats_ = false;
	Selection statsSelection_;
	size_t statsView_ = 0;
};
