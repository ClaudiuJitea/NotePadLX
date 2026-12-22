// xsvViewer++ for NotePadLX: the grid and its host, rewritten on Qt from upstream Grid.cpp and TableHost.cpp.
// Copyright (C) 2026 Markus Galhuber. GPL-3.0 (LICENSE).

#include "TableView.h"

#include <QApplication>
#include <QClipboard>
#include <QComboBox>
#include <QContextMenuEvent>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QPainter>
#include <QPushButton>
#include <QScrollBar>
#include <QTimer>
#include <QToolTip>
#include <QVBoxLayout>

#include <algorithm>
#include <climits>
#include <cmath>

#include "Plugin.h"

using namespace xsv;

namespace
{
	constexpr int kDragScrollMs = 60;
	constexpr int kFilterDelayMs = 250;
	constexpr int kDragThreshold = 4;
	constexpr int kResizeGrip = 4;
	constexpr int kMaxCellChars = 1024; // nobody reads more than this in one cell on screen
	constexpr int kMaxTipChars = 4000;
	constexpr size_t kMaxFitCells = 400000; // NPLX: Qt measures every cell exactly, so fewer than upstream's 2000000
	constexpr int kDefaultManualWidth = 120;
	constexpr size_t kMaxStatCells = 4000000;

	QColor qc(Color c) { return QColor(static_cast<int>(c & 0xFF), static_cast<int>((c >> 8) & 0xFF), static_cast<int>((c >> 16) & 0xFF)); }

	QColor mix(const QColor& a, const QColor& b, double t)
	{
		auto ch = [t](int from, int to) { return static_cast<int>(std::lround(from + (to - from) * t)); };
		return QColor(ch(a.red(), b.red()), ch(a.green(), b.green()), ch(a.blue(), b.blue()));
	}

	double luminance(const QColor& c) { return 0.299 * c.red() + 0.587 * c.green() + 0.114 * c.blue(); }

	QColor scaleColor(const Options& o, double position)
	{
		return position < 0.5 ? mix(qc(o.scaleLow), qc(o.scaleMid), position * 2) : mix(qc(o.scaleMid), qc(o.scaleHigh), (position - 0.5) * 2);
	}

	// Single-line display: line breaks and tabs must not disturb the row.
	QString flatten(QString text)
	{
		for (QChar& c : text)
		{
			if (c == QLatin1Char('\n'))
				c = QChar(0x21B5);
			else if (c == QLatin1Char('\r') || c == QLatin1Char('\t'))
				c = QLatin1Char(' ');
		}
		return text;
	}

	struct Named
	{
		const char* name;
		const char* delimiter;
	};
	constexpr Named kDelimiters[] = { { "Tab", "\t" }, { "Comma", "," }, { "Semicolon", ";" }, { "Pipe", "|" }, { "Space", " " } };

	QString delimiterName(const std::string& delimiter)
	{
		for (const Named& entry : kDelimiters)
			if (delimiter == entry.delimiter)
				return QString::fromLatin1(entry.name);
		return QString::fromStdString(delimiter);
	}

	QString grouped(size_t value)
	{
		const QString digits = QString::number(value);
		QString out;
		for (int i = 0; i < digits.size(); ++i)
		{
			if (i && (digits.size() - i) % 3 == 0)
				out += QLatin1Char(',');
			out += digits[i];
		}
		return out;
	}

	QString compact(double value) { return QString::number(value, 'g', 15); }

	QString codePageName(unsigned codePage)
	{
		if (codePage == 65001)
			return QStringLiteral("UTF-8");
		if (codePage == 0)
			return QStringLiteral("ANSI");
		return QStringLiteral("CP%1").arg(codePage);
	}

	const QString kDot = QStringLiteral("  \u00B7  ");
}

// ---- Grid ------------------------------------------------------------------------------------

Grid::Grid(QWidget* parent, TableHost* host) : QAbstractScrollArea(parent), host_(host)
{
	setObjectName(QStringLiteral("grid"));
	setFocusPolicy(Qt::StrongFocus);
	setFrameShape(QFrame::NoFrame);
	viewport()->setMouseTracking(true);
	viewport()->setAutoFillBackground(false);
	setAttribute(Qt::WA_InputMethodEnabled, false);
	horizontalScrollBar()->setSingleStep(20);
	dragScroll_ = new QTimer(this);
	dragScroll_->setInterval(kDragScrollMs);
	connect(dragScroll_, &QTimer::timeout, this, [this] {
		const QPoint p = viewport()->mapFromGlobal(QCursor::pos());
		extendDragSelection(p.x(), p.y());
	});
	filterTimer_ = new QTimer(this);
	filterTimer_->setSingleShot(true);
	filterTimer_->setInterval(kFilterDelayMs);
	connect(filterTimer_, &QTimer::timeout, this, [this] {
		if (filterEdit_ && doc_ && filterPosition_ < doc_->visibleColumns())
			doc_->setColumnFilter(doc_->fileColumn(filterPosition_), doc_->encode(filterEdit_->text()));
	});
	rebuildFonts();
}

void Grid::setDocument(Document* document)
{
	commitFilterEdit(false);
	doc_ = document;
	autoWidthsFor_ = SIZE_MAX;
	refresh(true);
}

void Grid::refresh(bool structure)
{
	if (structure)
	{
		measure();
		if (doc_)
			computeAutoWidths();
		rebuildColumnEdges();
		updateScrollBars();
		placeFilterEdit();
	}
	size_t reveal;
	if (doc_ && doc_->takeRevealColumn(reveal))
	{
		doc_->selection.cursorColumn = doc_->selection.anchorColumn = reveal;
		ensureVisible(doc_->selection.cursorRow, reveal);
	}
	else if (doc_ && !structure)
		updateScrollBars(); // the scroll position is shared with the other window showing the document
	viewport()->update();
}

void Grid::optionsChanged()
{
	rebuildFonts();
	autoWidthsFor_ = SIZE_MAX;
	refresh(true);
}

void Grid::fitColumns()
{
	if (doc_)
		doc_->fitAllColumns();
}

// ---- Geometry --------------------------------------------------------------------------------

void Grid::rebuildFonts()
{
	const Options& o = plugin::options();
	font_ = QFont(QString::fromStdString(o.fontFace));
	if (o.fontFace == "Segoe UI" && !QFontInfo(font_).exactMatch())
		font_ = QApplication::font(); // NPLX: upstream's default face is a Windows one
	font_.setPointSize(std::max(o.fontSize, 1));
	headerFont_ = font_;
	headerFont_.setWeight(o.headerBold ? QFont::DemiBold : QFont::Normal);
	textHeight_ = QFontMetrics(font_).height();
}

void Grid::measure()
{
	const Options& o = plugin::options();
	cellPadding_ = o.cellPadding;
	rowHeight_ = textHeight_ * o.linesPerRow + 2 * o.rowPadding;
	headerHeight_ = textHeight_ + 2 * (o.rowPadding + 2);
	filterHeight_ = textHeight_ + 2 * o.rowPadding;
	gutterWidth_ = 0;
	if (o.showRowNumbers && doc_)
	{
		const std::string digits = std::to_string(std::max<size_t>(doc_->table().rowCount(), 999));
		gutterWidth_ = static_cast<int>(digits.size()) * QFontMetrics(font_).horizontalAdvance(QLatin1Char('0')) + 2 * cellPadding_;
	}
}

int Grid::measureWidth(const QString& text) const { return QFontMetrics(font_).horizontalAdvance(text); }

void Grid::computeAutoWidths()
{
	if (!doc_ || autoWidthsFor_ == doc_->contentVersion())
		return;
	autoWidthsFor_ = doc_->contentVersion();
	const Table& table = doc_->table();
	const size_t columns = table.columnCount();
	const Options& o = plugin::options();
	autoWidths_.assign(columns, 0);
	if (!columns)
		return;
	const int padding = 2 * cellPadding_;
	const int sortRoom = 16;
	const QFontMetrics header(headerFont_), body(font_);
	for (size_t c = 0; c < columns; ++c)
		autoWidths_[c] = header.horizontalAdvance(flatten(doc_->decode(table.columnNames()[c]))) + padding + sortRoom;
	const size_t rows = std::min({ static_cast<size_t>(std::max(o.autoFitRows, 0)), table.rowCount(), kMaxFitCells / columns });
	for (size_t r = 0; r < rows; ++r)
	{
		table.readRow(r, cells_);
		for (size_t c = 0; c < cells_.size() && c < columns; ++c)
		{
			const CellText cell = doc_->present(c, table.cellText(cells_[c], scratch_), format_);
			if (cell.text.empty())
				continue;
			const std::string_view shown = cell.text.substr(0, kMaxCellChars);
			autoWidths_[c] = std::max(autoWidths_[c], body.horizontalAdvance(flatten(doc_->decode(shown))) + padding);
		}
	}
	const int low = o.minColumnWidth, high = o.maxAutoColumnWidth;
	for (int& width : autoWidths_)
		width = std::clamp(width, low, std::max(low, high));
}

int Grid::columnWidth(size_t fileColumn) const
{
	const int manual = fileColumn < doc_->layout().columns.size() ? doc_->layout().columns[fileColumn].width : 0;
	if (manual > 0)
		return manual;
	return fileColumn < autoWidths_.size() ? autoWidths_[fileColumn] : kDefaultManualWidth;
}

void Grid::rebuildColumnEdges()
{
	const size_t count = doc_ ? doc_->visibleColumns() : 0;
	edges_.resize(count + 1);
	edges_[0] = 0;
	for (size_t i = 0; i < count; ++i)
		edges_[i + 1] = edges_[i] + columnWidth(doc_->fileColumn(i));
}

int Grid::bodyTop() const { return headerHeight_ + (plugin::options().showFilterRow ? filterHeight_ : 0); }

int Grid::visibleRows() const { return std::max(0, viewport()->height() - bodyTop()) / std::max(rowHeight_, 1); }

int Grid::viewportWidth() const
{
	const long long frozen = doc_ ? edges_[doc_->frozenColumns()] : 0;
	return static_cast<int>(std::max<long long>(0, viewport()->width() - gutterWidth_ - frozen));
}

void Grid::updateScrollBars()
{
	settingBars_ = true;
	if (!doc_)
	{
		verticalScrollBar()->setRange(0, 0);
		horizontalScrollBar()->setRange(0, 0);
		settingBars_ = false;
		return;
	}
	const long long maxRow = static_cast<long long>(doc_->viewRows()) - std::max(visibleRows(), 1);
	doc_->scrollRow = static_cast<size_t>(std::clamp<long long>(static_cast<long long>(doc_->scrollRow), 0, std::max(maxRow, 0LL)));
	const long long maxX = edges_.back() - edges_[doc_->frozenColumns()] - viewportWidth();
	doc_->scrollX = static_cast<int>(std::clamp<long long>(doc_->scrollX, 0, std::max(maxX, 0LL)));
	verticalScrollBar()->setRange(0, static_cast<int>(std::min<long long>(std::max(maxRow, 0LL), INT_MAX)));
	verticalScrollBar()->setPageStep(std::max(visibleRows(), 1));
	verticalScrollBar()->setValue(static_cast<int>(doc_->scrollRow));
	horizontalScrollBar()->setRange(0, static_cast<int>(std::min<long long>(std::max(maxX, 0LL), INT_MAX)));
	horizontalScrollBar()->setPageStep(std::max(viewportWidth(), 1));
	horizontalScrollBar()->setValue(doc_->scrollX);
	settingBars_ = false;
}

void Grid::scrollContentsBy(int, int)
{
	if (settingBars_ || !doc_)
		return;
	doc_->scrollRow = static_cast<size_t>(std::max(verticalScrollBar()->value(), 0));
	doc_->scrollX = horizontalScrollBar()->value();
	placeFilterEdit();
	viewport()->update();
}

void Grid::resizeEvent(QResizeEvent* e)
{
	QAbstractScrollArea::resizeEvent(e);
	updateScrollBars();
	placeFilterEdit();
}

int Grid::columnScreenX(size_t position) const
{
	const long long x = edges_[position];
	const long long screen = gutterWidth_ + x - (position < doc_->frozenColumns() ? 0 : doc_->scrollX);
	return static_cast<int>(std::clamp<long long>(screen, INT_MIN / 2, INT_MAX / 2));
}

size_t Grid::positionAt(int x) const
{
	const size_t count = doc_->visibleColumns();
	const size_t frozen = doc_->frozenColumns();
	long long content = x - gutterWidth_;
	if (content >= edges_[frozen])
		content += doc_->scrollX;
	const auto found = std::upper_bound(edges_.begin(), edges_.end(), content);
	const size_t position = static_cast<size_t>(found - edges_.begin());
	return position == 0 || position > count ? SIZE_MAX : position - 1;
}

size_t Grid::rowAt(int y) const
{
	const long long row = static_cast<long long>(doc_->scrollRow) + (y - bodyTop()) / rowHeight_;
	return static_cast<size_t>(std::clamp<long long>(row, 0, static_cast<long long>(doc_->viewRows()) - 1));
}

Grid::Hit Grid::hitTest(int x, int y) const
{
	Hit hit;
	if (!doc_)
		return hit;
	const bool inGutter = x < gutterWidth_;
	if (y < headerHeight_)
	{
		if (inGutter)
		{
			hit.zone = Zone::Corner;
			return hit;
		}
		// The grip belongs to the column left of the line, and reaches a little into the next one.
		for (int offset : { kResizeGrip, -kResizeGrip })
		{
			const size_t position = positionAt(x + offset);
			if (position == SIZE_MAX)
				continue;
			const int right = columnScreenX(position) + columnWidth(doc_->fileColumn(position));
			if (std::abs(x - right) <= kResizeGrip)
			{
				hit.zone = Zone::ResizeEdge;
				hit.position = position;
				return hit;
			}
		}
		hit.position = positionAt(x);
		hit.zone = hit.position == SIZE_MAX ? Zone::None : Zone::Header;
		return hit;
	}
	if (plugin::options().showFilterRow && y < bodyTop())
	{
		hit.position = inGutter ? SIZE_MAX : positionAt(x);
		hit.zone = hit.position == SIZE_MAX ? Zone::None : Zone::Filter;
		return hit;
	}
	if (doc_->viewRows() == 0 || y < bodyTop())
		return hit;
	if (static_cast<size_t>((y - bodyTop()) / rowHeight_) + doc_->scrollRow >= doc_->viewRows())
		return hit;
	hit.row = rowAt(y);
	if (inGutter)
	{
		hit.zone = Zone::Gutter;
		return hit;
	}
	hit.position = positionAt(x);
	hit.zone = hit.position == SIZE_MAX ? Zone::None : Zone::Cell;
	return hit;
}

// ---- Painting --------------------------------------------------------------------------------

void Grid::drawText(QPainter& p, const QString& text, const QRect& cell, Align align, const QColor& color)
{
	if (text.isEmpty())
		return;
	const QRect area(cell.left() + cellPadding_, cell.top(), cell.width() - 2 * cellPadding_, cell.height());
	if (area.width() <= 0)
		return;
	p.setPen(color);
	Qt::Alignment flags = align == Align::Right ? Qt::AlignRight : (align == Align::Center ? Qt::AlignHCenter : Qt::AlignLeft);
	if (plugin::options().linesPerRow > 1)
	{
		const int top = (rowHeight_ - textHeight_ * plugin::options().linesPerRow) / 2;
		p.drawText(area.adjusted(0, top, 0, 0), static_cast<int>(flags | Qt::AlignTop | Qt::TextWordWrap), text);
		return;
	}
	const QString shown = p.fontMetrics().elidedText(flatten(text), Qt::ElideRight, area.width());
	p.drawText(area, static_cast<int>(flags | Qt::AlignVCenter | Qt::TextSingleLine), shown);
}

void Grid::selectedRange(size_t& firstRow, size_t& lastRow, size_t& firstColumn, size_t& lastColumn) const
{
	const Selection& s = doc_->selection;
	firstRow = std::min(s.anchorRow, s.cursorRow);
	lastRow = std::max(s.anchorRow, s.cursorRow);
	firstColumn = std::min(s.anchorColumn, s.cursorColumn);
	lastColumn = std::max(s.anchorColumn, s.cursorColumn);
	if (s.wholeRows)
	{
		firstColumn = 0;
		lastColumn = doc_->visibleColumns() ? doc_->visibleColumns() - 1 : 0;
	}
	if (s.wholeColumns)
	{
		firstRow = 0;
		lastRow = doc_->viewRows() ? doc_->viewRows() - 1 : 0;
	}
}

bool Grid::isSelected(size_t viewRow, size_t position) const
{
	size_t firstRow, lastRow, firstColumn, lastColumn;
	selectedRange(firstRow, lastRow, firstColumn, lastColumn);
	return viewRow >= firstRow && viewRow <= lastRow && position >= firstColumn && position <= lastColumn;
}

void Grid::paintRowCells(QPainter& p, size_t rowIndex, size_t viewRow, int y, size_t first, size_t last, int clipLeft, int clipRight)
{
	const Options& options = plugin::options();
	const Palette& pal = plugin::palette();
	const Table& table = doc_->table();
	const QColor rowBackground = options.zebra && (rowIndex + doc_->scrollRow) % 2 ? qc(pal.zebra) : qc(pal.background);
	const bool focused = hasFocus();
	for (size_t position = first; position <= last && position < doc_->visibleColumns(); ++position)
	{
		const size_t column = doc_->fileColumn(position);
		const int left = columnScreenX(position);
		const int right = left + columnWidth(column);
		if (right <= clipLeft || left >= clipRight)
			continue;
		const QRect cell(QPoint(std::max(left, clipLeft), y), QPoint(std::min(right, clipRight) - 1, y + rowHeight_ - 1));
		CellText shown;
		if (column < cells_.size())
			shown = doc_->present(column, table.cellText(cells_[column], scratch_), format_);
		else
			shown.missing = true;
		QColor background = rowBackground;
		QColor color = shown.missing && options.dimMissing ? qc(pal.missingText) : qc(pal.text);
		double position01;
		if (shown.numeric && doc_->scalePosition(column, shown.value, position01))
		{
			background = scaleColor(options, position01);
			color = luminance(background) < 140 ? Qt::white : Qt::black;
		}
		if (isSelected(viewRow, position))
		{
			background = focused ? qc(pal.selection) : mix(qc(pal.selection), qc(pal.background), 0.45);
			color = qc(pal.selectionText);
		}
		p.fillRect(cell, background);
		QString text;
		if (column >= cells_.size() && options.dimMissing)
			text = QString(QChar(0x2026));
		else
			text = doc_->decode(shown.text.substr(0, kMaxCellChars));
		drawText(p, text, QRect(left, y, right - left, rowHeight_), doc_->alignOf(column), color);
		if (options.showGridV)
			p.fillRect(QRect(cell.right(), y, 1, rowHeight_), qc(pal.grid));
	}
}

void Grid::paintBody(QPainter& p)
{
	const Options& options = plugin::options();
	const Palette& pal = plugin::palette();
	const QRect client = viewport()->rect();
	const int top = bodyTop();
	const size_t rows = doc_->viewRows();
	if (doc_->visibleColumns() == 0)
		return;
	const size_t frozen = doc_->frozenColumns();
	const int frozenRight = gutterWidth_ + static_cast<int>(edges_[frozen]);
	const size_t atFrozen = positionAt(frozenRight);
	const size_t firstScrolled = std::max(frozen, atFrozen == SIZE_MAX ? frozen : atFrozen);
	const size_t atRight = positionAt(client.right());
	const size_t lastScrolled = atRight == SIZE_MAX ? doc_->visibleColumns() - 1 : atRight;
	const size_t count = static_cast<size_t>(std::max(client.bottom() + 1 - top, 0) / rowHeight_) + 1;
	int y = top;
	p.setFont(font_);
	for (size_t i = 0; i < count && doc_->scrollRow + i < rows; ++i, y += rowHeight_)
	{
		const size_t viewRow = doc_->scrollRow + i;
		doc_->table().readRow(doc_->sourceRow(viewRow), cells_);
		p.setClipRect(QRect(QPoint(frozenRight, top), client.bottomRight()));
		paintRowCells(p, i, viewRow, y, firstScrolled, lastScrolled, frozenRight, client.right() + 1);
		if (frozen)
		{
			p.setClipRect(QRect(QPoint(gutterWidth_, top), QPoint(frozenRight - 1, client.bottom())));
			paintRowCells(p, i, viewRow, y, 0, frozen - 1, gutterWidth_, frozenRight);
		}
		p.setClipping(false);
		if (options.showGridH)
			p.fillRect(QRect(gutterWidth_, y + rowHeight_ - 1, client.width() - gutterWidth_, 1), qc(pal.grid));
	}
	if (frozen)
		p.fillRect(QRect(frozenRight - 1, top, 2, client.height() - top), qc(pal.frozenLine));

	// the cursor frame around the current cell
	const Selection& s = doc_->selection;
	if (rows && s.cursorRow >= doc_->scrollRow && s.cursorRow < doc_->scrollRow + count && s.cursorColumn < doc_->visibleColumns())
	{
		const int left = columnScreenX(s.cursorColumn);
		const int right = left + columnWidth(doc_->fileColumn(s.cursorColumn));
		const int rowTop = top + static_cast<int>(s.cursorRow - doc_->scrollRow) * rowHeight_;
		const int clipLeft = s.cursorColumn < frozen ? gutterWidth_ : frozenRight;
		const QColor frame = hasFocus() ? qc(pal.cursor) : mix(qc(pal.cursor), qc(pal.background), 0.5);
		const int t = 2;
		const int l = std::max(left, clipLeft), r = std::max(right, clipLeft);
		if (r > l)
		{
			p.fillRect(QRect(l, rowTop, r - l, t), frame);
			p.fillRect(QRect(l, rowTop + rowHeight_ - t, r - l, t), frame);
			if (left >= clipLeft)
				p.fillRect(QRect(left, rowTop, t, rowHeight_), frame);
			p.fillRect(QRect(r - t, rowTop, t, rowHeight_), frame);
		}
	}
}

void Grid::paintHeaderCell(QPainter& p, size_t position, int clipLeft, int clipRight)
{
	const Palette& pal = plugin::palette();
	const size_t column = doc_->fileColumn(position);
	const int left = columnScreenX(position);
	const int right = left + columnWidth(column);
	if (right <= clipLeft || left >= clipRight)
		return;
	const QString name = flatten(doc_->decode(doc_->table().columnNames()[column]));
	// sorted columns show a small triangle, with the key's rank if several are in use
	int arrowSpace = 0;
	const auto& sort = doc_->sort();
	const auto key = std::find_if(sort.begin(), sort.end(), [&](const SortKey& k) { return k.column == column; });
	if (key != sort.end())
		arrowSpace = 14 + (sort.size() > 1 ? 8 : 0);
	p.setFont(headerFont_);
	p.setPen(qc(pal.headerText));
	const QRect area(left + cellPadding_, 0, right - left - 2 * cellPadding_ - arrowSpace, headerHeight_);
	if (area.width() > 0)
	{
		const Align align = doc_->alignOf(column);
		const Qt::Alignment h = align == Align::Right ? Qt::AlignRight : (align == Align::Center ? Qt::AlignHCenter : Qt::AlignLeft);
		p.drawText(area, static_cast<int>(h | Qt::AlignVCenter | Qt::TextSingleLine), p.fontMetrics().elidedText(name, Qt::ElideRight, area.width()));
	}
	if (key != sort.end())
	{
		const int half = 4;
		const int cx = right - cellPadding_ - half - (sort.size() > 1 ? 8 : 0);
		const int cy = headerHeight_ / 2;
		const bool up = !key->descending;
		const QPoint triangle[3] = { { cx - half, cy + (up ? half / 2 : -half / 2) }, { cx + half, cy + (up ? half / 2 : -half / 2) },
			{ cx, cy + (up ? -half / 2 - 1 : half / 2 + 1) } };
		p.setPen(qc(pal.accent));
		p.setBrush(qc(pal.accent));
		p.drawPolygon(triangle, 3);
		p.setBrush(Qt::NoBrush);
		if (sort.size() > 1)
		{
			const QChar rank(static_cast<char16_t>(u'1' + std::min<ptrdiff_t>(key - sort.begin(), 8)));
			p.setFont(font_);
			p.drawText(QRect(cx + half + 1, 0, right - cx - half - 1, headerHeight_), Qt::AlignLeft | Qt::AlignVCenter, QString(rank));
		}
	}
	// a filtered column is marked along the bottom of its header
	if (!doc_->columnFilter(column).empty())
		p.fillRect(QRect(left, headerHeight_ - 3, right - 1 - left, 3), qc(pal.accent));
	p.fillRect(QRect(right - 1, 4, 1, headerHeight_ - 8), qc(pal.grid));
}

void Grid::paintHeader(QPainter& p)
{
	const Palette& pal = plugin::palette();
	const QRect client = viewport()->rect();
	p.fillRect(QRect(0, 0, client.width(), headerHeight_), qc(pal.headerBackground));
	if (doc_->visibleColumns())
	{
		const size_t frozen = doc_->frozenColumns();
		const int frozenRight = gutterWidth_ + static_cast<int>(edges_[frozen]);
		p.setClipRect(QRect(frozenRight, 0, client.width() - frozenRight, headerHeight_));
		const size_t first = positionAt(frozenRight);
		for (size_t position = first == SIZE_MAX ? frozen : std::max(first, frozen); position < doc_->visibleColumns(); ++position)
		{
			if (columnScreenX(position) > client.right())
				break;
			paintHeaderCell(p, position, frozenRight, client.right() + 1);
		}
		if (frozen)
		{
			p.setClipRect(QRect(gutterWidth_, 0, frozenRight - gutterWidth_, headerHeight_));
			for (size_t position = 0; position < frozen; ++position)
				paintHeaderCell(p, position, gutterWidth_, frozenRight);
		}
		p.setClipping(false);
		if (frozen)
			p.fillRect(QRect(frozenRight - 1, 0, 2, headerHeight_), qc(pal.frozenLine));
	}
	p.fillRect(QRect(0, headerHeight_ - 1, client.width(), 1), qc(pal.grid));
	if (drag_ == Drag::Reorder && doc_->visibleColumns())
	{
		const size_t lastPos = doc_->visibleColumns() - 1;
		const int x = dropPosition_ < doc_->visibleColumns() ? columnScreenX(dropPosition_) : columnScreenX(lastPos) + columnWidth(doc_->fileColumn(lastPos));
		p.fillRect(QRect(x - 1, 0, 2, client.height()), qc(pal.accent));
	}
}

void Grid::paintFilterRow(QPainter& p)
{
	const Palette& pal = plugin::palette();
	const QRect client = viewport()->rect();
	const int top = headerHeight_;
	p.fillRect(QRect(0, top, client.width(), filterHeight_), qc(pal.background));
	p.setFont(font_);
	const size_t frozen = doc_->frozenColumns();
	const int frozenRight = gutterWidth_ + static_cast<int>(edges_[frozen]);
	for (size_t position = 0; position < doc_->visibleColumns(); ++position)
	{
		const int left = columnScreenX(position);
		const int right = left + columnWidth(doc_->fileColumn(position));
		const int clipLeft = position < frozen ? gutterWidth_ : frozenRight;
		if (right <= clipLeft || left > client.right())
			continue;
		p.setClipRect(QRect(clipLeft, top, (position < frozen ? frozenRight : client.right() + 1) - clipLeft, filterHeight_));
		const size_t column = doc_->fileColumn(position);
		const std::string& filter = doc_->columnFilter(column);
		const QRect cell(left, top, right - left, filterHeight_);
		if (filter.empty())
			drawText(p, QStringLiteral("filter"), cell, Align::Left, qc(pal.missingText));
		else
			drawText(p, doc_->decode(filter), cell, Align::Left, doc_->columnFilterValid(column) ? qc(pal.accent) : QColor(220, 50, 47));
		p.fillRect(QRect(right - 1, top + 3, 1, filterHeight_ - 6), qc(pal.grid));
	}
	p.setClipping(false);
	p.fillRect(QRect(0, top + filterHeight_ - 1, client.width(), 1), qc(pal.grid));
}

void Grid::paintGutter(QPainter& p)
{
	if (!gutterWidth_)
		return;
	const Palette& pal = plugin::palette();
	const QRect client = viewport()->rect();
	const int top = bodyTop();
	p.fillRect(QRect(0, top, gutterWidth_, client.height() - top), qc(pal.gutterBackground));
	p.setFont(font_);
	size_t firstRow, lastRow, firstColumn, lastColumn;
	selectedRange(firstRow, lastRow, firstColumn, lastColumn);
	const size_t rows = doc_->viewRows();
	int y = top;
	for (size_t row = doc_->scrollRow; row < rows && y <= client.bottom(); ++row, y += rowHeight_)
	{
		const bool selected = row >= firstRow && row <= lastRow && rows;
		const QRect cell(0, y, gutterWidth_ - 1, rowHeight_);
		if (selected)
			p.fillRect(cell, mix(qc(pal.selection), qc(pal.gutterBackground), 0.5));
		p.setPen(qc(pal.gutterText));
		p.drawText(cell.adjusted(0, 0, -cellPadding_, 0), Qt::AlignRight | Qt::AlignVCenter, QString::number(doc_->sourceRow(row) + 1));
	}
	p.fillRect(QRect(gutterWidth_ - 1, 0, 1, client.height()), qc(pal.grid));
	if (plugin::options().showFilterRow)
		p.fillRect(QRect(0, headerHeight_, gutterWidth_ - 1, filterHeight_), qc(pal.headerBackground));
}

void Grid::paintEvent(QPaintEvent*)
{
	QPainter p(viewport());
	const Palette& pal = plugin::palette();
	p.fillRect(viewport()->rect(), qc(pal.background));
	if (!doc_ || !doc_->loaded())
		return;
	paintBody(p);
	paintGutter(p);
	if (plugin::options().showFilterRow)
		paintFilterRow(p);
	paintHeader(p);
	if (gutterWidth_)
		p.fillRect(QRect(0, 0, gutterWidth_ - 1, headerHeight_ - 1), qc(pal.headerBackground));
}

// ---- Interaction -----------------------------------------------------------------------------

void Grid::scrollTo(size_t row, int x)
{
	doc_->scrollRow = row;
	doc_->scrollX = x;
	updateScrollBars();
	placeFilterEdit();
	viewport()->update();
}

void Grid::ensureVisible(size_t row, size_t position)
{
	if (!doc_)
		return;
	size_t top = doc_->scrollRow;
	const size_t page = static_cast<size_t>(std::max(visibleRows(), 1));
	if (row < top)
		top = row;
	else if (row >= top + page)
		top = row - page + 1;
	int x = doc_->scrollX;
	const size_t frozen = doc_->frozenColumns();
	if (position >= frozen && position < doc_->visibleColumns())
	{
		const long long left = edges_[position] - edges_[frozen];
		const long long width = edges_[position + 1] - edges_[position];
		const int view = viewportWidth();
		if (left < x)
			x = static_cast<int>(left);
		else if (left + width > x + view)
			x = static_cast<int>(std::min(left, left + width - view));
	}
	scrollTo(top, x);
}

void Grid::selectionChanged()
{
	doc_->notify(false);
}

void Grid::setCursor(size_t row, size_t position, bool extend)
{
	Selection& s = doc_->selection;
	s.cursorRow = row;
	s.cursorColumn = position;
	if (!extend)
	{
		s.anchorRow = row;
		s.anchorColumn = position;
	}
	s.wholeRows = s.wholeColumns = false;
	ensureVisible(row, position);
	selectionChanged();
}

void Grid::moveCursor(long long rows, long long columns, bool extend)
{
	if (!doc_ || !doc_->viewRows() || !doc_->visibleColumns())
		return;
	const Selection& s = doc_->selection;
	const long long row = std::clamp<long long>(static_cast<long long>(s.cursorRow) + rows, 0, static_cast<long long>(doc_->viewRows()) - 1);
	const long long column = std::clamp<long long>(static_cast<long long>(s.cursorColumn) + columns, 0, static_cast<long long>(doc_->visibleColumns()) - 1);
	setCursor(static_cast<size_t>(row), static_cast<size_t>(column), extend);
}

void Grid::zoom(int steps)
{
	Options& o = plugin::options();
	const int size = std::clamp(o.fontSize + steps, 6, 40);
	if (size == o.fontSize)
		return;
	o.fontSize = size;
	plugin::optionsChanged();
}

// Every key the grid takes, before the editor's shortcuts see it (upstream's message hook).
bool Grid::handleKey(QKeyEvent* e, bool apply)
{
	if (!doc_)
		return false;
	const bool ctrl = e->modifiers() & Qt::ControlModifier;
	const bool shift = e->modifiers() & Qt::ShiftModifier;
	if (e->modifiers() & (Qt::AltModifier | Qt::MetaModifier))
		return false;
	const long long page = std::max(visibleRows() - 1, 1);
	const long long rows = static_cast<long long>(doc_->viewRows());
	const long long columns = static_cast<long long>(doc_->visibleColumns());
	auto run = [apply](auto&& f) {
		if (apply)
			f();
		return true;
	};
	switch (e->key())
	{
		case Qt::Key_Up: return run([&] { moveCursor(ctrl ? -rows : -1, 0, shift); });
		case Qt::Key_Down: return run([&] { moveCursor(ctrl ? rows : 1, 0, shift); });
		case Qt::Key_Left: return run([&] { moveCursor(0, ctrl ? -columns : -1, shift); });
		case Qt::Key_Right: return run([&] { moveCursor(0, ctrl ? columns : 1, shift); });
		case Qt::Key_PageUp:
		case Qt::Key_PageDown:
			if (ctrl)
				return false; // Ctrl+PgUp/PgDn switch tabs
			return run([&] { moveCursor(e->key() == Qt::Key_PageDown ? page : -page, 0, shift); });
		case Qt::Key_Home: return run([&] { moveCursor(ctrl ? -rows : 0, -columns, shift); });
		case Qt::Key_End: return run([&] { moveCursor(ctrl ? rows : 0, columns, shift); });
		case Qt::Key_Tab:
		case Qt::Key_Backtab:
			if (ctrl)
				return false; // Ctrl+Tab belongs to NotePadLX
			return run([&] { moveCursor(0, (shift || e->key() == Qt::Key_Backtab) ? -1 : 1, false); });
		case Qt::Key_Return:
		case Qt::Key_Enter:
			return run([&] {
				if (doc_->viewRows() && doc_->visibleColumns())
					plugin::showCellInText(*doc_, doc_->sourceRow(doc_->selection.cursorRow), doc_->fileColumn(doc_->selection.cursorColumn));
			});
		case Qt::Key_Escape:
			return run([&] {
				if (doc_->filtered())
					doc_->clearFilters();
			});
		case Qt::Key_F2:
			return run([&] {
				if (plugin::options().showFilterRow)
					beginFilterEdit(doc_->selection.cursorColumn);
			});
		case Qt::Key_Plus:
		case Qt::Key_Equal:
			if (!ctrl)
				return false;
			return run([&] { zoom(1); });
		case Qt::Key_Minus:
			if (!ctrl)
				return false;
			return run([&] { zoom(-1); });
		default: break;
	}
	if (!ctrl)
		return false;
	switch (e->key())
	{
		case Qt::Key_A:
			return run([&] {
				doc_->selection.wholeRows = doc_->selection.wholeColumns = true;
				selectionChanged();
			});
		case Qt::Key_C: return run([&] { copySelection(ExportFormat::Tsv, shift); });
		case Qt::Key_F:
			if (shift)
				return false;
			return run([&] { host_->focusFilter(); });
		case Qt::Key_L:
			if (!shift)
				return false;
			return run([&] {
				plugin::options().showFilterRow = !plugin::options().showFilterRow;
				plugin::optionsChanged();
			});
		default: return false;
	}
}

bool Grid::event(QEvent* e)
{
	if (e->type() == QEvent::ShortcutOverride && handleKey(static_cast<QKeyEvent*>(e), false))
	{
		e->accept();
		return true;
	}
	if (e->type() == QEvent::KeyPress)
	{
		auto* k = static_cast<QKeyEvent*>(e);
		if ((k->key() == Qt::Key_Tab || k->key() == Qt::Key_Backtab) && handleKey(k, true))
			return true; // not the focus chain
	}
	return QAbstractScrollArea::event(e);
}

void Grid::keyPressEvent(QKeyEvent* e)
{
	if (handleKey(e, true))
		e->accept();
	else
		QAbstractScrollArea::keyPressEvent(e);
}

void Grid::focusInEvent(QFocusEvent* e)
{
	QAbstractScrollArea::focusInEvent(e);
	plugin::activateViewOf(this);
	viewport()->update();
}

void Grid::focusOutEvent(QFocusEvent* e)
{
	QAbstractScrollArea::focusOutEvent(e);
	viewport()->update();
}

void Grid::mousePressEvent(QMouseEvent* e)
{
	if (filterEdit_ && filterEdit_->isVisible())
		commitFilterEdit(false);
	setFocus(Qt::MouseFocusReason);
	if (!doc_ || e->button() != Qt::LeftButton)
		return;
	const int x = static_cast<int>(e->position().x()), y = static_cast<int>(e->position().y());
	const Hit hit = hitTest(x, y);
	const bool shift = e->modifiers() & Qt::ShiftModifier;
	const bool ctrl = e->modifiers() & Qt::ControlModifier;
	dragOrigin_ = QPoint(x, y);
	switch (hit.zone)
	{
		case Zone::Corner:
			doc_->selection.wholeRows = doc_->selection.wholeColumns = true;
			selectionChanged();
			break;
		case Zone::ResizeEdge:
			drag_ = Drag::Resize;
			dragPosition_ = hit.position;
			dragStartWidth_ = columnWidth(doc_->fileColumn(hit.position));
			break;
		case Zone::Header:
			if (ctrl)
			{
				Selection& s = doc_->selection;
				s.anchorColumn = s.cursorColumn = hit.position;
				s.wholeColumns = true;
				s.wholeRows = false;
				selectionChanged();
				break;
			}
			drag_ = Drag::HeaderPress;
			dragPosition_ = hit.position;
			shiftAtPress_ = shift;
			break;
		case Zone::Filter: beginFilterEdit(hit.position); break;
		case Zone::Gutter:
			doc_->selection.cursorRow = hit.row;
			if (!shift)
				doc_->selection.anchorRow = hit.row;
			doc_->selection.wholeRows = true;
			doc_->selection.wholeColumns = false;
			drag_ = Drag::Rows;
			dragScroll_->start();
			selectionChanged();
			break;
		case Zone::Cell:
			setCursor(hit.row, hit.position, shift);
			drag_ = Drag::Cells;
			dragScroll_->start();
			break;
		default: break;
	}
}

void Grid::extendDragSelection(int x, int y)
{
	if (!doc_ || !doc_->viewRows() || !doc_->visibleColumns())
		return;
	const QRect client = viewport()->rect();
	// past an edge: scroll that way
	if (y < bodyTop() && doc_->scrollRow > 0)
		scrollTo(doc_->scrollRow - 1, doc_->scrollX);
	else if (y > client.bottom())
		scrollTo(doc_->scrollRow + 1, doc_->scrollX);
	const size_t row = rowAt(std::clamp(y, bodyTop(), client.bottom()));
	Selection& s = doc_->selection;
	if (drag_ == Drag::Rows)
	{
		s.cursorRow = row;
		selectionChanged();
		return;
	}
	if (x > client.right())
		scrollTo(doc_->scrollRow, doc_->scrollX + 20);
	else if (x < gutterWidth_ && doc_->scrollX > 0)
		scrollTo(doc_->scrollRow, std::max(doc_->scrollX - 20, 0));
	size_t position = positionAt(std::clamp(x, gutterWidth_, client.right()));
	if (position == SIZE_MAX)
		position = doc_->visibleColumns() - 1;
	if (s.cursorRow != row || s.cursorColumn != position)
	{
		s.cursorRow = row;
		s.cursorColumn = position;
		selectionChanged();
	}
}

void Grid::mouseMoveEvent(QMouseEvent* e)
{
	if (!doc_)
		return;
	const int x = static_cast<int>(e->position().x()), y = static_cast<int>(e->position().y());
	switch (drag_)
	{
		case Drag::Resize:
			doc_->setWidth(doc_->fileColumn(dragPosition_), std::max(dragStartWidth_ + x - dragOrigin_.x(), 8));
			return;
		case Drag::HeaderPress:
			if (std::abs(x - dragOrigin_.x()) > kDragThreshold)
				drag_ = Drag::Reorder;
			else
				return;
			[[fallthrough]];
		case Drag::Reorder:
		{
			const size_t position = positionAt(x);
			if (position == SIZE_MAX)
				dropPosition_ = x < gutterWidth_ ? 0 : doc_->visibleColumns();
			else
			{
				const int left = columnScreenX(position);
				dropPosition_ = x - left > columnWidth(doc_->fileColumn(position)) / 2 ? position + 1 : position;
			}
			viewport()->update();
			return;
		}
		case Drag::Cells:
		case Drag::Rows: extendDragSelection(x, y); return;
		default: break;
	}
	viewport()->setCursor(hitTest(x, y).zone == Zone::ResizeEdge ? Qt::SizeHorCursor : Qt::ArrowCursor);
}

void Grid::mouseReleaseEvent(QMouseEvent*)
{
	const Drag drag = drag_;
	drag_ = Drag::None;
	dragScroll_->stop();
	if (!doc_)
		return;
	switch (drag)
	{
		case Drag::HeaderPress:
			if (dragPosition_ < doc_->visibleColumns())
				doc_->toggleSort(doc_->fileColumn(dragPosition_), shiftAtPress_);
			break;
		case Drag::Reorder:
			if (dropPosition_ != dragPosition_ && dropPosition_ != dragPosition_ + 1)
				doc_->moveColumn(dragPosition_, dropPosition_);
			viewport()->update();
			break;
		default: break;
	}
}

void Grid::mouseDoubleClickEvent(QMouseEvent* e)
{
	if (!doc_ || e->button() != Qt::LeftButton)
		return;
	const int x = static_cast<int>(e->position().x()), y = static_cast<int>(e->position().y());
	const Hit hit = hitTest(x, y);
	if (hit.zone == Zone::ResizeEdge)
		doc_->setWidth(doc_->fileColumn(hit.position), 0);
	else if (hit.zone == Zone::Cell)
		plugin::showCellInText(*doc_, doc_->sourceRow(hit.row), doc_->fileColumn(hit.position));
	else
		mousePressEvent(e);
}

void Grid::wheelEvent(QWheelEvent* e)
{
	if (e->modifiers() & Qt::ControlModifier)
	{
		const int steps = e->angleDelta().y() / 120;
		if (steps)
			zoom(steps);
		e->accept();
		return;
	}
	QAbstractScrollArea::wheelEvent(e);
}

bool Grid::viewportEvent(QEvent* e)
{
	// the cut-off text of a cell or a header, when hovering
	if (e->type() == QEvent::ToolTip && doc_ && plugin::options().tooltips && drag_ == Drag::None)
	{
		auto* help = static_cast<QHelpEvent*>(e);
		const Hit hit = hitTest(help->pos().x(), help->pos().y());
		std::string_view text;
		size_t column = 0;
		if (hit.zone == Zone::Header)
		{
			column = doc_->fileColumn(hit.position);
			text = doc_->table().columnNames()[column];
		}
		else if (hit.zone == Zone::Cell)
		{
			column = doc_->fileColumn(hit.position);
			doc_->table().readRow(doc_->sourceRow(hit.row), cells_);
			if (column < cells_.size())
				text = doc_->table().cellText(cells_[column], scratch_);
		}
		const QString shown = doc_->decode(text.substr(0, kMaxTipChars));
		const int width = columnWidth(column) - 2 * cellPadding_;
		if (!shown.isEmpty() && (measureWidth(shown) > width || shown.contains(QLatin1Char('\n'))))
			QToolTip::showText(help->globalPos(), shown, viewport());
		else
			QToolTip::hideText();
		return true;
	}
	return QAbstractScrollArea::viewportEvent(e);
}

void Grid::contextMenuEvent(QContextMenuEvent* e)
{
	if (!doc_)
		return;
	if (e->reason() == QContextMenuEvent::Keyboard)
	{
		if (!doc_->viewRows() || !doc_->visibleColumns())
			return;
		const Selection& s = doc_->selection;
		const int y = bodyTop() + static_cast<int>(s.cursorRow - std::min(s.cursorRow, doc_->scrollRow)) * rowHeight_ + rowHeight_;
		cellMenu(s.cursorRow, s.cursorColumn, viewport()->mapToGlobal(QPoint(columnScreenX(s.cursorColumn), y)));
		return;
	}
	const Hit hit = hitTest(e->pos().x(), e->pos().y());
	if (hit.zone == Zone::Header || hit.zone == Zone::ResizeEdge)
		headerMenu(hit.position, e->globalPos());
	else if (hit.zone == Zone::Cell)
	{
		if (!isSelected(hit.row, hit.position))
			setCursor(hit.row, hit.position, false);
		cellMenu(hit.row, hit.position, e->globalPos());
	}
}

void Grid::headerMenu(size_t position, const QPoint& global)
{
	if (position >= doc_->visibleColumns())
		return;
	const size_t column = doc_->fileColumn(position);
	const ColumnLayout layout = doc_->layout().columns[column];
	QMenu menu(this);
	menu.setObjectName(QStringLiteral("xsvHeaderMenu"));
	auto add = [&menu](const QString& text, bool enabled = true) {
		QAction* a = menu.addAction(text);
		a->setEnabled(enabled);
		return a;
	};
	QAction* sortAsc = add(QStringLiteral("Sort ascending"));
	QAction* sortDesc = add(QStringLiteral("Sort descending"));
	QAction* sortClear = add(QStringLiteral("Clear sort"), !doc_->sort().empty());
	menu.addSeparator();
	QAction* filterColumn = add(QStringLiteral("Filter this column..."));
	QAction* selectColumn = add(QStringLiteral("Select column"));
	menu.addSeparator();
	QMenu* align = menu.addMenu(QStringLiteral("Alignment"));
	const char* alignNames[] = { "Automatic", "Left", "Center", "Right" };
	QAction* alignActions[4];
	for (int i = 0; i < 4; ++i)
	{
		alignActions[i] = align->addAction(QString::fromLatin1(alignNames[i]));
		alignActions[i]->setCheckable(true);
		alignActions[i]->setChecked(static_cast<int>(layout.align) == i);
	}
	QMenu* decimals = menu.addMenu(QStringLiteral("Decimals"));
	QAction* decInherit = decimals->addAction(QStringLiteral("Use default"));
	decInherit->setCheckable(true);
	decInherit->setChecked(layout.decimals == kDecimalsInherit);
	QAction* decRaw = decimals->addAction(QStringLiteral("As in the file"));
	decRaw->setCheckable(true);
	decRaw->setChecked(layout.decimals == kDecimalsRaw);
	decimals->addSeparator();
	QAction* decActions[9];
	for (int d = 0; d <= 8; ++d)
	{
		decActions[d] = decimals->addAction(QString::number(d));
		decActions[d]->setCheckable(true);
		decActions[d]->setChecked(layout.decimals == d);
	}
	menu.addSeparator();
	QAction* fitColumn = add(QStringLiteral("Fit width"));
	QAction* fitAll = add(QStringLiteral("Fit all columns"));
	QAction* setWidth = add(QStringLiteral("Set width..."));
	menu.addSeparator();
	QAction* freeze = add(QStringLiteral("Freeze up to this column"));
	QAction* unfreeze = add(QStringLiteral("Unfreeze"), doc_->frozenColumns() != 0);
	menu.addSeparator();
	QAction* hide = add(QStringLiteral("Hide column"), doc_->visibleColumns() > 1);
	QAction* showAll = add(QStringLiteral("Show all columns"));
	QAction* columnsDlg = add(QStringLiteral("Columns..."));

	QPointer<Grid> self(this);
	QAction* chosen = menu.exec(global);
	// the menu runs its own event loop, so timers may have changed the table while it was open
	if (!chosen || !self || !doc_ || column >= doc_->table().columnCount())
		return;
	for (int i = 0; i < 4; ++i)
		if (chosen == alignActions[i])
			return doc_->setAlign(column, static_cast<Align>(i));
	if (chosen == decInherit)
		return doc_->setDecimals(column, kDecimalsInherit);
	if (chosen == decRaw)
		return doc_->setDecimals(column, kDecimalsRaw);
	for (int d = 0; d <= 8; ++d)
		if (chosen == decActions[d])
			return doc_->setDecimals(column, d);
	if (chosen == sortAsc)
		doc_->setSort(column, false);
	else if (chosen == sortDesc)
		doc_->setSort(column, true);
	else if (chosen == sortClear)
		doc_->clearSort();
	else if (chosen == filterColumn)
	{
		if (!plugin::options().showFilterRow)
		{
			plugin::options().showFilterRow = true;
			plugin::optionsChanged();
		}
		beginFilterEdit(position);
	}
	else if (chosen == selectColumn)
	{
		Selection& s = doc_->selection;
		s.anchorColumn = s.cursorColumn = position;
		s.wholeColumns = true;
		s.wholeRows = false;
		selectionChanged();
	}
	else if (chosen == fitColumn)
		doc_->setWidth(column, 0);
	else if (chosen == fitAll)
		fitColumns();
	else if (chosen == setWidth)
	{
		int width = layout.width > 0 ? layout.width : (column < autoWidths_.size() ? autoWidths_[column] : kDefaultManualWidth);
		if (plugin::promptNumber(this, QStringLiteral("Column width (pixels):"), width))
			doc_->setWidth(column, std::max(width, 1));
	}
	else if (chosen == freeze)
		doc_->setFrozen(position + 1);
	else if (chosen == unfreeze)
		doc_->setFrozen(0);
	else if (chosen == hide)
		doc_->setHidden(column, true);
	else if (chosen == showAll)
		doc_->setAllHidden(false);
	else if (chosen == columnsDlg)
		plugin::showColumnsDialog(*doc_, this);
}

void Grid::cellMenu(size_t viewRow, size_t position, const QPoint& global)
{
	if (viewRow >= doc_->viewRows() || position >= doc_->visibleColumns())
		return;
	const size_t column = doc_->fileColumn(position);
	const size_t source = doc_->sourceRow(viewRow);
	QMenu menu(this);
	menu.setObjectName(QStringLiteral("xsvCellMenu"));
	QAction* copy = menu.addAction(QStringLiteral("Copy\tCtrl+C"));
	QAction* copyHeader = menu.addAction(QStringLiteral("Copy with header\tCtrl+Shift+C"));
	QAction* copyCsv = menu.addAction(QStringLiteral("Copy as CSV"));
	QAction* copyMd = menu.addAction(QStringLiteral("Copy as Markdown table"));
	menu.addSeparator();
	QAction* only = menu.addAction(QStringLiteral("Show only this value"));
	QAction* exclude = menu.addAction(QStringLiteral("Hide this value"));
	QAction* clear = menu.addAction(QStringLiteral("Clear all filters\tEsc"));
	clear->setEnabled(doc_->filtered());
	menu.addSeparator();
	QAction* showText = menu.addAction(QStringLiteral("Show in text\tEnter"));
	QPointer<Grid> self(this);
	QAction* chosen = menu.exec(global);
	// positions in the view mean nothing now; the source row and file column still do
	if (!chosen || !self || !doc_ || source >= doc_->table().rowCount() || column >= doc_->table().columnCount())
		return;
	auto valueOfCell = [&] {
		doc_->table().readRow(source, cells_);
		return column < cells_.size() ? std::string(doc_->table().cellText(cells_[column], scratch_)) : std::string();
	};
	if (chosen == copy)
		copySelection(ExportFormat::Tsv, false);
	else if (chosen == copyHeader)
		copySelection(ExportFormat::Tsv, true);
	else if (chosen == copyCsv)
		copySelection(ExportFormat::Csv, true);
	else if (chosen == copyMd)
		copySelection(ExportFormat::Markdown, true);
	else if (chosen == only)
		doc_->setColumnFilter(column, "==" + valueOfCell());
	else if (chosen == exclude)
		doc_->setColumnFilter(column, "!==" + valueOfCell());
	else if (chosen == clear)
		doc_->clearFilters();
	else if (chosen == showText)
		plugin::showCellInText(*doc_, source, column);
}

void Grid::copySelection(ExportFormat format, bool header)
{
	if (!doc_ || !doc_->visibleColumns() || !doc_->viewRows())
		return;
	size_t firstRow, lastRow, firstColumn, lastColumn;
	selectedRange(firstRow, lastRow, firstColumn, lastColumn);
	std::vector<size_t> columns;
	for (size_t position = firstColumn; position <= lastColumn; ++position)
		columns.push_back(doc_->fileColumn(position));
	QApplication::setOverrideCursor(Qt::WaitCursor);
	const std::string text = exportTable(doc_->table(), doc_->viewOrNull(), firstRow, lastRow, columns, format, header);
	QApplication::clipboard()->setText(doc_->decode(text));
	QApplication::restoreOverrideCursor();
}

void Grid::beginFilterEdit(size_t position)
{
	if (!doc_ || position >= doc_->visibleColumns())
		return;
	if (!filterEdit_)
	{
		filterEdit_ = new QLineEdit(viewport());
		filterEdit_->setObjectName(QStringLiteral("columnFilter"));
		filterEdit_->setFrame(false);
		connect(filterEdit_, &QLineEdit::textEdited, filterTimer_, [this] { filterTimer_->start(); });
		connect(filterEdit_, &QLineEdit::returnPressed, this, [this] { commitFilterEdit(true); });
		connect(filterEdit_, &QLineEdit::editingFinished, this, [this] { commitFilterEdit(false); });
	}
	filterPosition_ = position;
	ensureVisible(doc_->selection.cursorRow, position);
	filterEdit_->setFont(font_);
	filterEdit_->setText(doc_->decode(doc_->columnFilter(doc_->fileColumn(position))));
	placeFilterEdit();
	filterEdit_->show();
	filterEdit_->setFocus();
	filterEdit_->selectAll();
}

void Grid::commitFilterEdit(bool focusGrid)
{
	if (!filterEdit_ || !filterEdit_->isVisible())
		return;
	filterTimer_->stop();
	if (doc_ && filterPosition_ < doc_->visibleColumns())
		doc_->setColumnFilter(doc_->fileColumn(filterPosition_), doc_->encode(filterEdit_->text()));
	filterPosition_ = SIZE_MAX;
	filterEdit_->hide();
	if (focusGrid)
		setFocus();
	viewport()->update();
}

void Grid::placeFilterEdit()
{
	if (!filterEdit_ || !filterEdit_->isVisible())
		return;
	if (!doc_ || filterPosition_ >= doc_->visibleColumns() || !plugin::options().showFilterRow)
	{
		filterEdit_->hide();
		return;
	}
	const int left = columnScreenX(filterPosition_);
	filterEdit_->setGeometry(left + 1, headerHeight_ + 1, columnWidth(doc_->fileColumn(filterPosition_)) - 2, filterHeight_ - 2);
}

// ---- TableHost -------------------------------------------------------------------------------

TableHost::TableHost(Mode mode, QWidget* parent) : QWidget(parent), mode_(mode)
{
	setObjectName(mode == Mode::InTab ? QStringLiteral("xsvViewerTable") : QStringLiteral("xsvViewerPanel"));
	setAutoFillBackground(true);
	auto* v = new QVBoxLayout(this);
	v->setContentsMargins(0, 0, 0, 0);
	v->setSpacing(0);
	toolbar_ = new QWidget;
	toolbar_->setAutoFillBackground(true);
	auto* t = new QHBoxLayout(toolbar_);
	t->setContentsMargins(4, 3, 4, 3);
	t->setSpacing(4);
	delimiter_ = new QComboBox;
	delimiter_->setObjectName(QStringLiteral("delimiter"));
	delimiter_->setEditable(true);
	delimiter_->setInsertPolicy(QComboBox::NoInsert);
	delimiter_->addItem(QStringLiteral("Auto"));
	for (const Named& entry : kDelimiters)
		delimiter_->addItem(QString::fromLatin1(entry.name));
	delimiter_->setMinimumContentsLength(12);
	quote_ = new QComboBox;
	quote_->setObjectName(QStringLiteral("quote"));
	quote_->addItems({ QStringLiteral("Quote: \""), QStringLiteral("Quote: '"), QStringLiteral("Quote: none") });
	header_ = new QComboBox;
	header_->setObjectName(QStringLiteral("header"));
	header_->addItems({ QStringLiteral("Header: auto"), QStringLiteral("Header: yes"), QStringLiteral("Header: no") });
	filter_ = new QLineEdit;
	filter_->setObjectName(QStringLiteral("filter"));
	filter_->setPlaceholderText(QStringLiteral("Filter rows  (Ctrl+F)  e.g.  abc   >0.5   /regex/"));
	filter_->setClearButtonEnabled(true);
	auto button = [](const char* name, const QString& text) {
		auto* b = new QPushButton(text);
		b->setObjectName(QString::fromLatin1(name));
		b->setFocusPolicy(Qt::TabFocus);
		return b;
	};
	filterRow_ = button("filterRow", QStringLiteral("Column filters"));
	fit_ = button("fit", QStringLiteral("Fit"));
	columns_ = button("columns", QStringLiteral("Columns"));
	options_ = button("options", QStringLiteral("Options"));
	t->addWidget(delimiter_);
	t->addWidget(quote_);
	t->addWidget(header_);
	t->addWidget(filter_, 1);
	t->addWidget(filterRow_);
	t->addWidget(fit_);
	t->addWidget(columns_);
	t->addWidget(options_);
	if (mode_ == Mode::InTab)
	{
		text_ = button("text", QStringLiteral("Text"));
		t->addWidget(text_);
	}
	v->addWidget(toolbar_);
	grid_ = new Grid(this, this);
	v->addWidget(grid_, 1);
	status_ = new QWidget;
	status_->setAutoFillBackground(true);
	auto* s = new QHBoxLayout(status_);
	s->setContentsMargins(6, 2, 6, 2);
	left_ = new QLabel;
	left_->setObjectName(QStringLiteral("statusLeft"));
	right_ = new QLabel;
	right_->setObjectName(QStringLiteral("statusRight"));
	right_->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
	s->addWidget(left_, 1);
	s->addWidget(right_);
	v->addWidget(status_);
	setFocusProxy(grid_);

	filterTimer_ = new QTimer(this);
	filterTimer_->setSingleShot(true);
	filterTimer_->setInterval(kFilterDelayMs);
	connect(filterTimer_, &QTimer::timeout, this, [this] { applyRowFilter(); });
	connect(filter_, &QLineEdit::textEdited, filterTimer_, [this] { filterTimer_->start(); });
	connect(filter_, &QLineEdit::textChanged, this, [this](const QString& text) {
		if (!syncing_ && text.isEmpty()) // the clear button
			applyRowFilter();
	});
	connect(filter_, &QLineEdit::returnPressed, this, [this] {
		filterTimer_->stop();
		applyRowFilter();
		grid_->setFocus();
	});
	connect(filter_, &QLineEdit::editingFinished, this, [this] {
		if (filterTimer_->isActive())
		{
			filterTimer_->stop();
			applyRowFilter();
		}
	});
	connect(delimiter_, &QComboBox::activated, this, [this](int index) {
		if (syncing_ || index < 0)
			return;
		changeParse([](ParseOptions& p, int i) { p.delimiter = i == 0 ? "" : kDelimiters[i - 1].delimiter; }, index);
		grid_->setFocus();
	});
	connect(delimiter_->lineEdit(), &QLineEdit::editingFinished, this, [this] {
		if (!syncing_)
			commitDelimiterText();
	});
	connect(quote_, &QComboBox::activated, this, [this](int index) {
		if (syncing_)
			return;
		changeParse([](ParseOptions& p, int i) { p.quote = i == 0 ? '"' : (i == 1 ? '\'' : '\0'); }, index);
		grid_->setFocus();
	});
	connect(header_, &QComboBox::activated, this, [this](int index) {
		if (syncing_)
			return;
		changeParse([](ParseOptions& p, int i) { p.header = static_cast<Tri>(i); }, index);
		grid_->setFocus();
	});
	connect(filterRow_, &QPushButton::clicked, this, [this] {
		plugin::options().showFilterRow = !plugin::options().showFilterRow;
		plugin::optionsChanged();
		grid_->setFocus();
	});
	connect(fit_, &QPushButton::clicked, this, [this] {
		grid_->fitColumns();
		grid_->setFocus();
	});
	connect(columns_, &QPushButton::clicked, this, [this] {
		if (doc_)
			plugin::showColumnsDialog(*doc_, this);
	});
	connect(options_, &QPushButton::clicked, this, [this] { plugin::showOptionsDialog(this); });
	if (text_)
		connect(text_, &QPushButton::clicked, this, [] { plugin::toggleTable(); });
}

TableHost::~TableHost()
{
	if (doc_)
		doc_->removeObserver(this);
}

void TableHost::attach(Document* document)
{
	if (document == doc_)
	{
		if (doc_)
			documentChanged(true);
		return;
	}
	if (doc_)
		doc_->removeObserver(this);
	doc_ = document;
	if (doc_)
		doc_->addObserver(this);
	haveStats_ = false;
	grid_->setDocument(doc_);
	syncToolbar(true);
	updateSelectionStats();
	updateStatus();
}

void TableHost::documentChanged(bool structure)
{
	if (structure)
	{
		syncToolbar();
		haveStats_ = false;
	}
	grid_->refresh(structure);
	updateSelectionStats();
	updateStatus();
}

void TableHost::optionsChanged()
{
	const Options& o = plugin::options();
	const Palette& p = plugin::palette();
	toolbar_->setVisible(o.showToolbar);
	status_->setVisible(o.showStatusBar);
	QPalette bars = palette();
	bars.setColor(QPalette::Window, qc(p.headerBackground));
	bars.setColor(QPalette::WindowText, qc(p.headerText));
	toolbar_->setPalette(bars);
	status_->setPalette(bars);
	QPalette own = palette();
	own.setColor(QPalette::Window, qc(p.background));
	setPalette(own);
	filterRow_->setText(o.showFilterRow ? QStringLiteral("Hide column filters") : QStringLiteral("Column filters"));
	grid_->optionsChanged();
}

void TableHost::focusFilter()
{
	if (!plugin::options().showToolbar)
	{
		plugin::options().showToolbar = true;
		plugin::optionsChanged();
	}
	filter_->setFocus();
	filter_->selectAll();
}

void TableHost::applyRowFilter()
{
	if (doc_)
		doc_->setGlobalFilter(doc_->encode(filter_->text()));
}

void TableHost::syncToolbar(bool replaceTypedText)
{
	if (!doc_ || !doc_->loaded())
		return;
	syncing_ = true;
	// filters can also be cleared elsewhere, and the box must not claim one that is gone
	if (replaceTypedText || !filter_->hasFocus())
	{
		const QString applied = doc_->decode(doc_->globalFilter());
		if (filter_->text() != applied)
			filter_->setText(applied);
	}
	const ParseOptions& parse = doc_->parseOptions();
	// the "Auto" entry names what was detected, so the guess is visible
	const QString autoLabel = QStringLiteral("Auto (%1)").arg(delimiterName(doc_->table().dialect().delimiter));
	delimiter_->setItemText(0, autoLabel);
	if (replaceTypedText || !delimiter_->lineEdit()->hasFocus())
		delimiter_->setEditText(parse.delimiter.empty() ? autoLabel : delimiterName(parse.delimiter));
	quote_->setCurrentIndex(parse.quote == '"' ? 0 : (parse.quote == '\'' ? 1 : 2));
	header_->setCurrentIndex(static_cast<int>(parse.header));
	syncing_ = false;
}

void TableHost::changeParse(void (*change)(ParseOptions&, int), int value)
{
	if (!doc_)
		return;
	ParseOptions parse = doc_->parseOptions();
	change(parse, value);
	QApplication::setOverrideCursor(Qt::WaitCursor);
	doc_->setParseOptions(parse);
	QApplication::restoreOverrideCursor();
}

void TableHost::commitDelimiterText()
{
	if (!doc_)
		return;
	const QString text = delimiter_->currentText();
	std::string delimiter;
	if (!text.startsWith(QLatin1String("Auto")))
	{
		delimiter = text.toStdString();
		for (const Named& entry : kDelimiters)
			if (text == QLatin1String(entry.name))
				delimiter = entry.delimiter;
		if (delimiter == "\\t")
			delimiter = "\t";
	}
	if (delimiter == doc_->parseOptions().delimiter)
		return;
	ParseOptions parse = doc_->parseOptions();
	parse.delimiter = delimiter;
	doc_->setParseOptions(parse);
}

void TableHost::updateSelectionStats()
{
	// scrolling lands here too; a large selection should not be summed again for that
	if (doc_ && haveStats_ && doc_->selection == statsSelection_ && doc_->viewVersion() == statsView_)
		return;
	haveStats_ = false;
	if (doc_ && doc_->viewRows() && doc_->visibleColumns())
	{
		const Selection& s = doc_->selection;
		statsSelection_ = s;
		statsView_ = doc_->viewVersion();
		size_t firstRow = std::min(s.anchorRow, s.cursorRow), lastRow = std::max(s.anchorRow, s.cursorRow);
		size_t firstColumn = std::min(s.anchorColumn, s.cursorColumn), lastColumn = std::max(s.anchorColumn, s.cursorColumn);
		if (s.wholeRows)
		{
			firstColumn = 0;
			lastColumn = doc_->visibleColumns() - 1;
		}
		if (s.wholeColumns)
		{
			firstRow = 0;
			lastRow = doc_->viewRows() - 1;
		}
		const size_t cells = (lastRow - firstRow + 1) * (lastColumn - firstColumn + 1);
		if (cells > 1 && cells <= kMaxStatCells)
		{
			std::vector<size_t> columns;
			for (size_t i = firstColumn; i <= lastColumn; ++i)
				columns.push_back(doc_->fileColumn(i));
			stats_ = computeSelectionStats(doc_->table(), doc_->viewOrNull(), firstRow, lastRow, columns, doc_->missing());
			haveStats_ = true;
		}
	}
}

QString TableHost::leftStatus() const
{
	if (!doc_ || !doc_->loaded())
		return QString();
	const Table& table = doc_->table();
	QString text;
	if (doc_->viewRows() == table.rowCount())
		text = grouped(table.rowCount()) + QStringLiteral(" rows");
	else
		text = grouped(doc_->viewRows()) + QStringLiteral(" of ") + grouped(table.rowCount()) + QStringLiteral(" rows");
	text += kDot + grouped(doc_->visibleColumns());
	if (doc_->visibleColumns() != table.columnCount())
		text += QStringLiteral(" of ") + grouped(table.columnCount());
	text += QStringLiteral(" columns") + kDot + delimiterName(table.dialect().delimiter) + kDot + codePageName(doc_->codePage());
	if (table.dialect().decimalComma)
		text += kDot + QStringLiteral("decimal comma");
	if (table.dialect().rowNamesHeader)
		text += kDot + QStringLiteral("R row names");
	if (table.raggedRows())
		text += kDot + grouped(table.raggedRows()) + QStringLiteral(" uneven rows");
	if (table.unbalancedQuotes())
		text += kDot + grouped(table.unbalancedQuotes()) + QStringLiteral(" unclosed quotes");
	return text;
}

QString TableHost::rightStatus() const
{
	if (!haveStats_)
		return QString();
	QString text = grouped(stats_.cells) + QStringLiteral(" cells");
	if (stats_.numbers)
		text += kDot + QStringLiteral("n ") + grouped(stats_.numbers) + kDot + QStringLiteral("sum ") + compact(stats_.sum) + kDot +
				QStringLiteral("mean ") + compact(stats_.mean()) + kDot + QStringLiteral("min ") + compact(stats_.min) + kDot +
				QStringLiteral("max ") + compact(stats_.max);
	return text;
}

void TableHost::keyPressEvent(QKeyEvent* e) { e->accept(); }
void TableHost::mousePressEvent(QMouseEvent* e) { e->accept(); }
void TableHost::mouseReleaseEvent(QMouseEvent* e) { e->accept(); }
void TableHost::mouseDoubleClickEvent(QMouseEvent* e) { e->accept(); }
void TableHost::wheelEvent(QWheelEvent* e) { e->accept(); }
void TableHost::contextMenuEvent(QContextMenuEvent* e) { e->accept(); }

void TableHost::updateStatus()
{
	left_->setText(leftStatus());
	right_->setText(rightStatus());
}
