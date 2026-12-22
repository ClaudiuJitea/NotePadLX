// The docked panel of Graph Builder: see GraphPanel.h. MIT license (see LICENSE).

#include "GraphPanel.h"

#include "NplxTheme.h"

#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QColorDialog>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFile>
#include <QFontDatabase>
#include <QFontDialog>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPrintDialog>
#include <QPrinter>
#include <QPushButton>
#include <QRegularExpression>
#include <QSaveFile>
#include <QScrollArea>
#include <QSlider>
#include <QSplitter>
#include <QStackedWidget>
#include <QTextBrowser>
#include <QTextDocument>
#include <QTimer>
#include <QToolBar>
#include <QToolButton>
#include <QTreeWidget>
#include <QVBoxLayout>
#include <QXmlStreamReader>

#include <cmath>

namespace gb
{

namespace
{

constexpr int kSeriesLimit = 20000;
constexpr int kUndoDepth = 20;
constexpr int kHistoryLimit = 20;
constexpr int kMarks = 10;
constexpr int kSeriesRole = Qt::UserRole + 1; // the index of a series; formulas have Qt::UserRole
const char* const kShareSite = "https://pisarev.github.io/mathparser-live/demo/"; // upstream's page reads the same link
const char* const kShareMark = "#s=1.";

enum Column { kText, kValue, kTrace, kRemove };

QVector<FormulaItem> freshSheet()
{
	QVector<FormulaItem> v(2);
	v[0].text = QStringLiteral("Sin(X)");
	v[1].text = QStringLiteral("Cos(X) / 2");
	return v;
}

QString shortNumber(double v)
{
	const double a = std::fabs(v);
	if (a >= 1000 || (a < 0.01 && a > 0))
		return QString::number(v, 'e', 1);
	return plainNumber(v, 2);
}

QIcon swatch(const QColor& c)
{
	QPixmap p(24, 24);
	p.fill(Qt::transparent);
	QPainter g(&p);
	g.setRenderHint(QPainter::Antialiasing);
	g.setPen(Qt::NoPen);
	g.setBrush(c);
	g.drawEllipse(3, 3, 18, 18);
	return QIcon(p);
}

Qt::PenStyle dashStyle(const QString& s)
{
	return s == QLatin1String("dash") ? Qt::DashLine : s == QLatin1String("dot") ? Qt::DotLine : s == QLatin1String("dashdot") ? Qt::DashDotLine : Qt::SolidLine;
}

double niceStep(double unitsPerPixel, double room)
{
	const double raw = std::fabs(unitsPerPixel) * room;
	if (!(raw > 0) || !std::isfinite(raw))
		return 1;
	const double mag = std::pow(10, std::floor(std::log10(raw))), norm = raw / mag;
	return (norm <= 1 ? 1 : norm <= 2 ? 2 : norm <= 5 ? 5 : 10) * mag;
}

bool plottable(const QString& s)
{
	for (const QChar c : s)
		if (c.isLetterOrNumber())
			return true;
	return false;
}

QStringList sift(const QString& text) // the lines that may be formulas
{
	QStringList out;
	for (const QString& line : text.split(QLatin1Char('\n')))
	{
		const QString s = line.trimmed();
		if (!s.isEmpty() && s.size() <= 200 && plottable(s) && !out.contains(s))
			out += s;
	}
	return out;
}

}

// ---- the plot

PlotView::PlotView(GraphPanel* panel) : QWidget(panel), _panel(panel)
{
	setObjectName(QStringLiteral("GraphBuilderPlot"));
	setMouseTracking(true);
	setMinimumSize(120, 90);
	setFocusPolicy(Qt::ClickFocus);
	setCursor(Qt::CrossCursor);
}

void PlotView::paintEvent(QPaintEvent*)
{
	QPainter p(this);
	paintOn(p, rect(), false);
}

void PlotView::paintOn(QPainter& p, const QRectF& area, bool forPrint)
{
	const GraphPanel& g = *_panel;
	const Options& opt = g.options();
	const Result& r = g.result();
	const double w = area.width(), h = area.height();
	const bool dark = !forPrint && nplx::darkTheme();
	const QColor back = forPrint ? QColor(Qt::white) : palette().color(QPalette::Base);
	const QColor text = forPrint ? QColor(Qt::black) : palette().color(QPalette::Text);
	const auto mix = [&](int percent) {
		return QColor((text.red() * percent + back.red() * (100 - percent)) / 100, (text.green() * percent + back.green() * (100 - percent)) / 100,
			(text.blue() * percent + back.blue() * (100 - percent)) / 100);
	};
	const QColor accent = dark ? QColor(0x6b, 0xa6, 0xff) : QColor(0x2f, 0x6f, 0xeb);
	const double hw = g.hw, hh = forPrint ? g.hw * h / w : g.hh;
	const auto toX = [&](double x) { return std::clamp((x - g.cx + hw) / (hw * 2) * w, -1e6, 1e6); };
	const auto toY = [&](double y) { return std::clamp(h - (y - g.cy + hh) / (hh * 2) * h, -1e6, 1e6); };
	p.save();
	p.translate(area.topLeft());
	p.setClipRect(QRectF(0, 0, w, h));
	p.fillRect(QRectF(0, 0, w, h), back);
	QFont small = font();
	small.setPixelSize(11);
	p.setFont(small);

	if (opt.grid)
	{
		p.setPen(QPen(mix(dark ? 14 : 12), 1));
		const auto step = [](double want, double half, double px) { return std::max(std::fabs(want) > 1e-9 ? std::fabs(want) : 1.0, half * 2 / std::max(1.0, px / 4)); };
		const double sx = step(opt.hSpacing, hw, w), sy = step(opt.vSpacing, hh, h);
		const double x0 = std::ceil((g.cx - hw) / sx), y0 = std::ceil((g.cy - hh) / sy);
		for (int i = 0; i < 4000 && (x0 + i) * sx <= g.cx + hw; ++i)
			p.drawLine(QPointF(std::round(toX((x0 + i) * sx)) + .5, 0), QPointF(std::round(toX((x0 + i) * sx)) + .5, h));
		for (int i = 0; i < 4000 && (y0 + i) * sy <= g.cy + hh; ++i)
			p.drawLine(QPointF(0, std::round(toY((y0 + i) * sy)) + .5), QPointF(w, std::round(toY((y0 + i) * sy)) + .5));
	}
	if (opt.axis)
	{
		p.setPen(QPen(mix(45), 1.2));
		p.drawLine(QPointF(0, std::round(toY(0)) + .5), QPointF(w, std::round(toY(0)) + .5));
		p.drawLine(QPointF(std::round(toX(0)) + .5, 0), QPointF(std::round(toX(0)) + .5, h));
		p.setPen(mix(65));
		const auto label = [](double v, double one) {
			const int digits = one >= 1 ? 0 : std::min(6, static_cast<int>(std::ceil(-std::log10(one) - 1e-9)));
			const QString s = std::fabs(v) >= 1e7 ? QString::number(v, 'g', 6) : QString::number(v, 'f', digits);
			return s == QLatin1String("-0") ? QStringLiteral("0") : s;
		};
		// the numbers stay in the picture when the axis is out of it
		const double ax = std::clamp(toX(0), 40.0, std::max(40.0, w)), ay = std::clamp(toY(0), 0.0, std::max(0.0, h - 18));
		const double sx = niceStep(hw * 2 / std::max(1.0, w), 56), sy = niceStep(hh * 2 / std::max(1.0, h), 56);
		const double x0 = std::ceil((g.cx - hw) / sx), y0 = std::ceil((g.cy - hh) / sy);
		for (int i = 0; i < 400 && (x0 + i) * sx <= g.cx + hw; ++i)
			if (x0 + i != 0)
				p.drawText(QRectF(toX((x0 + i) * sx) - 40, ay + 3, 80, 15), Qt::AlignCenter, label((x0 + i) * sx, sx));
		for (int i = 0; i < 400 && (y0 + i) * sy <= g.cy + hh; ++i)
			if (y0 + i != 0)
				p.drawText(QRectF(ax - 87, toY((y0 + i) * sy) - 8, 80, 16), Qt::AlignRight | Qt::AlignVCenter, label((y0 + i) * sy, sy));
	}

	p.setRenderHint(QPainter::Antialiasing, opt.smooth);
	const QVector<FormulaItem>& items = g.formulas();
	for (int i = 0; i < items.size() && i < static_cast<int>(r.curves.size()); ++i)
	{
		if (!items[i].on)
			continue;
		QPen pen(g.inkOf(i), (items[i].wide ? items[i].wide : opt.penWidth) + .8, dashStyle(items[i].dash), Qt::RoundCap, Qt::RoundJoin);
		if (pen.style() != Qt::SolidLine)
			pen.setCapStyle(Qt::FlatCap);
		p.setPen(pen);
		for (const auto& piece : r.curves[static_cast<size_t>(i)].pieces)
		{
			QPolygonF line;
			line.reserve(static_cast<qsizetype>(piece.size()));
			for (const Point& q : piece)
				line += QPointF(toX(static_cast<double>(q.x)), toY(static_cast<double>(q.y)));
			p.drawPolyline(line);
		}
	}
	p.setRenderHint(QPainter::Antialiasing);
	for (int i = 0; i < g.series().size(); ++i)
	{
		const SeriesItem& s = g.series()[i];
		if (!s.on)
			continue;
		p.setPen(Qt::NoPen);
		p.setBrush(g.seriesColor(i));
		const double radius = std::max(1.5, opt.penWidth + 1.2);
		for (const QPointF& q : s.points)
		{
			const QPointF c(toX(q.x()), toY(q.y()));
			if (QRectF(-radius, -radius, w + 2 * radius, h + 2 * radius).contains(c))
				p.drawEllipse(c, radius, radius);
		}
	}

	if (opt.sign)
	{
		QFont font;
		if (opt.signFont.isEmpty() || !font.fromString(opt.signFont))
		{
			font = QFontDatabase::systemFont(QFontDatabase::FixedFont);
			font.setPixelSize(12);
		}
		p.setFont(font);
		const QFontMetricsF fm(font);
		QVector<int> rows;
		for (int i = 0; i < items.size() && i < static_cast<int>(r.curves.size()); ++i)
			if (items[i].on && r.curves[static_cast<size_t>(i)].formula)
				rows += i;
		const double line = std::max(20.0, fm.height() + 4), gap = 4, margin = std::max(0, opt.signMargin);
		const bool atTop = opt.signLayout >= 2, atRight = opt.signLayout == 1 || opt.signLayout == 3;
		p.setOpacity(std::clamp(opt.signBlend, 0, 255) / 255.0);
		for (int k = 0; k < rows.size(); ++k)
		{
			const QString s = fm.elidedText(items[rows[k]].text, Qt::ElideRight, w * 0.7);
			const double bw = fm.horizontalAdvance(s) + 12;
			const QRectF box(atRight ? std::max(0.0, w - margin - bw) : margin, atTop ? margin + k * (line + gap) : h - margin - (rows.size() - k) * (line + gap) + gap, bw, line);
			p.setPen(QPen(mix(25), 1));
			p.setBrush(back);
			p.drawRoundedRect(box, 6, 6);
			p.setPen(g.inkOf(rows[k]));
			p.drawText(box, Qt::AlignCenter, s);
		}
		p.setOpacity(1);
	}
	if (opt.peak)
	{
		p.setPen(Qt::NoPen);
		p.setBrush(mix(70));
		const auto all = [&](const std::vector<Point>& list, bool top) {
			QVector<QPointF> kept;
			for (const Point& q : list)
			{
				const QPointF at(toX(static_cast<double>(q.x)), toY(static_cast<double>(q.y)));
				if (std::any_of(kept.begin(), kept.end(), [&](const QPointF& o) { return std::hypot(o.x() - at.x(), o.y() - at.y()) < opt.markSpacing; }))
					continue;
				kept += at;
				double angle = top ? -M_PI / 2 : M_PI / 2;
				if (r.task.polar)
					angle = std::atan2(at.y() - toY(0), at.x() - toX(0)) + (top ? 0 : M_PI);
				const double c = std::cos(angle), s = std::sin(angle);
				p.drawPolygon(QPolygonF { QPointF(at.x() + c * 11, at.y() + s * 11), QPointF(at.x() + c * 3 - s * 4.5, at.y() + s * 3 + c * 4.5),
					QPointF(at.x() + c * 3 + s * 4.5, at.y() + s * 3 - c * 4.5) });
			}
		};
		all(r.maxima, true);
		all(r.minima, false);
	}
	if (opt.cross)
	{
		QFont bold = small;
		bold.setPixelSize(10);
		bold.setBold(true);
		p.setFont(bold);
		for (size_t i = 0; i < r.crossings.size(); ++i)
		{
			const QPointF at(toX(static_cast<double>(r.crossings[i].p.x)), toY(static_cast<double>(r.crossings[i].p.y)));
			p.setPen(QPen(accent, 1.6));
			p.setBrush(back);
			p.drawEllipse(at, 4.5, 4.5);
			p.setPen(Qt::NoPen);
			p.drawEllipse(at - QPointF(0, 14), 7.5, 7.5);
			p.setPen(mix(75));
			p.drawText(QRectF(at.x() - 15, at.y() - 22, 30, 16), Qt::AlignCenter, crossingName(i));
		}
	}
	if (opt.trace && g.tracing && !forPrint)
	{
		p.setOpacity(.5);
		p.setPen(QPen(accent, 1, Qt::DashLine));
		const double t = static_cast<double>(g.traceParam);
		if (g.polar())
		{
			const double far = (std::hypot(hw, hh) + std::hypot(g.cx, g.cy)) * 4;
			p.drawLine(QPointF(toX(-std::cos(t) * far), toY(-std::sin(t) * far)), QPointF(toX(std::cos(t) * far), toY(std::sin(t) * far)));
		}
		else
			p.drawLine(QPointF(toX(t), 0), QPointF(toX(t), h));
		p.setOpacity(1);
		for (size_t i = 0; i < g.tracePoints.size(); ++i)
		{
			const Point& q = g.tracePoints[i];
			if (!std::isfinite(q.x) || !std::isfinite(q.y))
				continue;
			p.setPen(QPen(back, 1.5));
			p.setBrush(g.inkOf(static_cast<int>(i)));
			p.drawEllipse(QPointF(toX(static_cast<double>(q.x)), toY(static_cast<double>(q.y))), 3.5, 3.5);
		}
	}
	p.restore();
}

void PlotView::resizeEvent(QResizeEvent*) { _panel->sizeChanged(); }

void PlotView::mousePressEvent(QMouseEvent* e)
{
	if (e->button() != Qt::LeftButton)
		return;
	_dragging = true;
	_from = e->position();
	_fromX = _panel->cx;
	_fromY = _panel->cy;
	setCursor(Qt::ClosedHandCursor);
}

void PlotView::mouseMoveEvent(QMouseEvent* e)
{
	if (_dragging)
	{
		_panel->cx = _fromX - (e->position().x() - _from.x()) / width() * _panel->hw * 2;
		_panel->cy = _fromY + (e->position().y() - _from.y()) / height() * _panel->hh * 2;
		_panel->showTrace(false, 0);
		_panel->viewChanged();
		return;
	}
	const double x = e->position().x() / width() * _panel->hw * 2 - _panel->hw + _panel->cx;
	const double y = (height() - e->position().y()) / height() * _panel->hh * 2 - _panel->hh + _panel->cy;
	double param = x;
	if (_panel->polar())
	{
		param = std::atan2(y, x);
		if (param < 0)
			param += 2 * M_PI;
	}
	_panel->showTrace(true, param);
}

void PlotView::mouseReleaseEvent(QMouseEvent* e)
{
	if (e->button() == Qt::LeftButton && _dragging)
	{
		_dragging = false;
		setCursor(Qt::CrossCursor);
	}
}

void PlotView::leaveEvent(QEvent*)
{
	if (!_dragging)
		_panel->showTrace(false, 0);
}

void PlotView::wheelEvent(QWheelEvent* e)
{
	e->accept();
	if (e->angleDelta().y() == 0)
		return;
	const double fx = e->position().x() / width() * 2 - 1, fy = 1 - e->position().y() / height() * 2;
	const double ax = _panel->cx + fx * _panel->hw, ay = _panel->cy + fy * _panel->hh;
	const double k = std::max(0.05, 1 + (e->angleDelta().y() < 0 ? _panel->options().zoomOut : -_panel->options().zoomIn));
	_panel->hw *= k;
	_panel->hh *= k;
	_panel->cx = ax - fx * _panel->hw;
	_panel->cy = ay - fy * _panel->hh;
	_panel->viewChanged();
}

// ---- the panel

GraphPanel::GraphPanel(Host host, QWidget* parent) : QWidget(parent), _host(std::move(host)), _items(freshSheet())
{
	setObjectName(QStringLiteral("GraphBuilderPanel"));
	setWindowTitle(QStringLiteral("Graph Builder"));
	for (int i = 0; i < kMarks; ++i)
		_bookmarks.append(QJsonValue());
	auto* all = new QVBoxLayout(this);
	all->setContentsMargins(4, 4, 4, 4);
	all->setSpacing(4);

	auto* top = new QHBoxLayout;
	const auto button = [this](const QString& text, const QString& tip, const char* name) {
		auto* b = new QToolButton(this);
		b->setText(text);
		b->setToolTip(tip);
		b->setObjectName(QString::fromLatin1(name));
		b->setAutoRaise(true);
		return b;
	};
	_rect = button(QStringLiteral("XY"), QStringLiteral("Cartesian coordinates"), "GraphBuilderRect");
	_polarButton = button(QStringLiteral("r\u03B8"), QStringLiteral("Polar coordinates: the formula gives the radius at the angle X (or T)"), "GraphBuilderPolar");
	for (QToolButton* b : { _rect, _polarButton })
	{
		b->setCheckable(true);
		b->setAutoExclusive(true);
		b->setAutoRaise(false);
		top->addWidget(b);
	}
	_rect->setChecked(true);
	connect(_rect, &QToolButton::clicked, this, [this] { setPolar(false, true); });
	connect(_polarButton, &QToolButton::clicked, this, [this] { setPolar(true, true); });
	top->addWidget(new QLabel(QStringLiteral("\u0192(x) ="), this));
	_field = new QLineEdit(QStringLiteral("Sin(X)"), this);
	_field->setObjectName(QStringLiteral("GraphBuilderFormula"));
	_field->setPlaceholderText(QStringLiteral("type a formula and press Enter"));
	connect(_field, &QLineEdit::returnPressed, this, [this] {
		commitField(true);
		_field->selectAll();
	});
	top->addWidget(_field, 1);
	_historyButton = button(QStringLiteral("\u25BE"), QStringLiteral("Formula history"), "GraphBuilderHistory");
	connect(_historyButton, &QToolButton::clicked, this, [this] { fillHistory(); });
	top->addWidget(_historyButton);
	auto* draw = button(QStringLiteral("Build"), QStringLiteral("Add the formula and draw"), "GraphBuilderBuild");
	connect(draw, &QToolButton::clicked, this, [this] { commitField(false); build(); });
	top->addWidget(draw);
	all->addLayout(top);

	auto* bar = new QToolBar(this);
	bar->setObjectName(QStringLiteral("GraphBuilderBar"));
	bar->setToolButtonStyle(Qt::ToolButtonTextOnly);
	const auto action = [&](const char* text, const char* tip, const char* name, auto&& fn) {
		QAction* a = bar->addAction(QString::fromLatin1(text));
		a->setToolTip(QString::fromLatin1(tip));
		a->setObjectName(QString::fromLatin1(name));
		connect(a, &QAction::triggered, this, fn);
		return a;
	};
	action("To tab", "Report to a new tab", "GraphBuilderToTab", [this] { toEditor(true); });
	action("To caret", "Report at the caret", "GraphBuilderToCaret", [this] { toEditor(false); });
	_liveAction = action("Live", "Live pick-up from the editor. Release it to pick up only on Alt+Shift+B", "GraphBuilderLive", [this](bool on) { setLive(on); });
	_liveAction->setCheckable(true);
	_liveAction->setChecked(true);
	_reportAction = action("Report", "Facts about the functions", "GraphBuilderReport", [this](bool on) { showReport(on); });
	_reportAction->setCheckable(true);
	action("Settings", "Settings", "GraphBuilderSettingsAction", [this] { openSettings(); });
	action("Syntax", "Signs and functions", "GraphBuilderSyntax", [this] { openReference(); });
	bar->addSeparator();
	action("Copy", "Copy state to the clipboard", "GraphBuilderCopy", [this] { copyState(); });
	action("Paste", "Paste a state, formulas or a table from the clipboard", "GraphBuilderPaste", [this] { pasteState(); });
	action("Print", "Print the plot and the report", "GraphBuilderPrint", [this] { print(); });
	bar->addSeparator();
	_undoAction = action("Undo", "Nothing to undo", "GraphBuilderUndo", [this] { stepUndo(true); });
	_redoAction = action("Redo", "Nothing to redo", "GraphBuilderRedo", [this] { stepUndo(false); });
	action("Clear", "Clear the panel", "GraphBuilderClear", [this] { clearAll(); });
	_undoAction->setEnabled(false);
	_redoAction->setEnabled(false);
	all->addWidget(bar);

	auto* split = new QSplitter(Qt::Vertical, this);
	split->setObjectName(QStringLiteral("GraphBuilderSplit"));
	split->setChildrenCollapsible(false);
	_stack = new QStackedWidget(split);
	_stack->setObjectName(QStringLiteral("GraphBuilderStack"));
	_plot = new PlotView(this);
	_stack->addWidget(_plot);
	_report = new QTextBrowser(_stack);
	_report->setObjectName(QStringLiteral("GraphBuilderReportView"));
	_stack->addWidget(_report);

	auto* below = new QWidget(split);
	auto* under = new QVBoxLayout(below);
	under->setContentsMargins(0, 0, 0, 0);
	under->setSpacing(2);
	auto* tools = new QToolBar(below);
	tools->setObjectName(QStringLiteral("GraphBuilderTools"));
	const auto toggle = [&](const char* text, const char* tip, bool Options::* member) {
		QAction* a = tools->addAction(QString::fromLatin1(text));
		a->setToolTip(QString::fromLatin1(tip));
		a->setObjectName(QStringLiteral("GraphBuilder") + QString::fromLatin1(text));
		a->setCheckable(true);
		a->setChecked(_opt.*member);
		connect(a, &QAction::triggered, this, [this, member](bool on) {
			_opt.*member = on;
			if (_settingsRefresh)
				_settingsRefresh();
			_plot->update();
			build();
		});
		_toggles += a;
	};
	toggle("Grid", "Grid", &Options::grid);
	toggle("Axes", "Axes", &Options::axis);
	toggle("Trace", "Curve tracing", &Options::trace);
	toggle("Intersections", "Intersections", &Options::cross);
	toggle("Extrema", "Extrema", &Options::peak);
	toggle("Labels", "Curve labels", &Options::sign);
	tools->addSeparator();
	const auto zoom = [&](const QString& text, const char* tip, const char* name, auto&& fn) {
		QAction* a = tools->addAction(text);
		a->setToolTip(QString::fromLatin1(tip));
		a->setObjectName(QString::fromLatin1(name));
		connect(a, &QAction::triggered, this, fn);
	};
	zoom(QStringLiteral("+"), "Zoom in", "GraphBuilderZoomIn", [this] {
		hw *= 1 - _opt.zoomIn;
		hh *= 1 - _opt.zoomIn;
		viewChanged();
	});
	zoom(QStringLiteral("\u2212"), "Zoom out", "GraphBuilderZoomOut", [this] {
		hw *= 1 + _opt.zoomOut;
		hh *= 1 + _opt.zoomOut;
		viewChanged();
	});
	zoom(QStringLiteral("0;0"), "Back to origin", "GraphBuilderOrigin", [this] {
		cx = cy = 0;
		viewChanged();
	});
	zoom(QStringLiteral("Fit"), "Fit the view", "GraphBuilderFit", [this] { fit(); });
	under->addWidget(tools);
	_heading = new QLabel(below);
	under->addWidget(_heading);
	_list = new QTreeWidget(below);
	_list->setObjectName(QStringLiteral("GraphBuilderList"));
	_list->setColumnCount(4);
	_list->setHeaderLabels({ QStringLiteral("Function"), QStringLiteral("Value"), QStringLiteral("Trace"), QString() });
	_list->setRootIsDecorated(false);
	_list->setUniformRowHeights(true);
	_list->setSelectionMode(QAbstractItemView::SingleSelection);
	_list->setContextMenuPolicy(Qt::CustomContextMenu);
	_list->header()->setStretchLastSection(false);
	_list->header()->setMinimumSectionSize(24);
	_list->header()->setSectionResizeMode(kText, QHeaderView::Stretch);
	_list->header()->setSectionResizeMode(kValue, QHeaderView::ResizeToContents);
	_list->header()->setSectionResizeMode(kTrace, QHeaderView::ResizeToContents);
	_list->header()->setSectionResizeMode(kRemove, QHeaderView::Fixed);
	_list->header()->resizeSection(kRemove, 28);
	connect(_list, &QTreeWidget::itemClicked, this, &GraphPanel::itemClicked);
	connect(_list, &QTreeWidget::itemDoubleClicked, this, [this](QTreeWidgetItem* item, int column) {
		if (column == kText && item->data(0, Qt::UserRole).isValid())
			editFormula(item->data(0, Qt::UserRole).toInt());
	});
	connect(_list, &QTreeWidget::itemChanged, this, [this](QTreeWidgetItem* item, int column) {
		if (_syncing || (column != kText && column != kTrace))
			return;
		const bool on = item->checkState(column) == Qt::Checked;
		if (const QVariant s = item->data(0, kSeriesRole); s.isValid())
		{
			_series[s.toInt()].on = on;
			_plot->update();
			return;
		}
		FormulaItem& f = _items[item->data(0, Qt::UserRole).toInt()];
		(column == kText ? f.on : f.trace) = on;
		QTimer::singleShot(0, this, [this] { changed(); });
	});
	connect(_list, &QTreeWidget::customContextMenuRequested, this, &GraphPanel::listMenu);
	under->addWidget(_list, 1);
	_fitNote = new QLabel(below);
	_fitNote->setObjectName(QStringLiteral("GraphBuilderFitNote"));
	_fitNote->setWordWrap(true);
	_fitNote->hide();
	under->addWidget(_fitNote);
	split->addWidget(_stack);
	split->addWidget(below);
	split->setStretchFactor(0, 3);
	split->setStretchFactor(1, 1);
	all->addWidget(split, 1);

	auto* marks = new QHBoxLayout;
	marks->setSpacing(1);
	for (int i = 0; i < kMarks; ++i)
	{
		QToolButton* b = button(QString::number(i + 1), QString(), "GraphBuilderMark");
		b->setObjectName(QStringLiteral("GraphBuilderMark%1").arg(i + 1));
		b->setContextMenuPolicy(Qt::CustomContextMenu);
		connect(b, &QToolButton::clicked, this, [this, i] {
			const bool full = _bookmarks[i].isObject();
			const auto keys = QApplication::keyboardModifiers();
			if (!full && (keys & Qt::ShiftModifier))
				return;
			bookmark(i, !full || (keys & Qt::ControlModifier) ? QStringLiteral("save") : (keys & Qt::ShiftModifier) ? QStringLiteral("drop") : QStringLiteral("load"));
		});
		connect(b, &QWidget::customContextMenuRequested, this, [this, i, b](const QPoint& at) { bookmarkMenu(i, b->mapToGlobal(at)); });
		_marks += b;
		marks->addWidget(b);
	}
	marks->addStretch(1);
	marks->addWidget(new QLabel(QStringLiteral("Quality"), this));
	_quality = new QSlider(Qt::Horizontal, this);
	_quality->setObjectName(QStringLiteral("GraphBuilderQuality"));
	_quality->setRange(1, 100);
	_quality->setMinimumWidth(50);
	connect(_quality, &QSlider::valueChanged, this, [this](int v) {
		_qualityValue->setText(QString::number(v));
		if (_syncing)
			return;
		_opt.quality = v;
		_opt.autoquality = false;
		if (_settingsRefresh)
			_settingsRefresh();
		viewChanged();
	});
	marks->addWidget(_quality, 1);
	_qualityValue = new QLabel(this);
	marks->addWidget(_qualityValue);
	QToolButton* refresh = button(QStringLiteral("\u21BB"), QStringLiteral("Recalculate"), "GraphBuilderRefresh");
	connect(refresh, &QToolButton::clicked, this, [this] { build(); });
	marks->addWidget(refresh);
	all->addLayout(marks);

	auto* foot = new QHBoxLayout;
	_status = new QLabel(QStringLiteral("ready"), this);
	_status->setObjectName(QStringLiteral("GraphBuilderStatus"));
	_status->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
	foot->addWidget(_status, 1);
	_view = new QLabel(this);
	_view->setToolTip(QStringLiteral("Current zoom and visible width; view center"));
	foot->addWidget(_view);
	all->addLayout(foot);

	_later = new QTimer(this);
	_later->setSingleShot(true);
	connect(_later, &QTimer::timeout, this, [this] { build(); });
	_statusTimer = new QTimer(this);
	_statusTimer->setSingleShot(true);
	connect(_statusTimer, &QTimer::timeout, this, [this] { say(_facts); });

	load();
	syncControls();
	fillList();
	drawMarks();
	_later->start(0);
}

GraphPanel::~GraphPanel()
{
	if (_cancel)
		*_cancel = true;
	if (_thread.joinable())
		_thread.join();
	delete _settings;
	delete _reference;
}

QColor GraphPanel::paletteColor(const QString& name) const
{
	static const QRgb light[] = { 0x2f6feb, 0xd6453c, 0x12a594, 0xc2701c, 0x8e4ec6 }, dark[] = { 0x6ba6ff, 0xff8a80, 0x4fd1c5, 0xf0a868, 0xc79bf0 };
	const int i = std::clamp(name.mid(3).toInt() - 1, 0, 4);
	return QColor((nplx::darkTheme() ? dark : light)[i]);
}

QColor GraphPanel::inkOf(int i) const
{
	if (i < 0 || i >= _items.size())
		return Qt::gray;
	if (const QColor own(_items[i].ink); !_items[i].ink.isEmpty() && own.isValid())
		return own;
	return paletteColor(_opt.multicolor ? QStringLiteral("--c%1").arg(i % 5 + 1) : _opt.penColor);
}

QColor GraphPanel::seriesColor(int i) const { return paletteColor(QStringLiteral("--c%1").arg((_items.size() + i) % 5 + 1)); }

Look GraphPanel::look() const
{
	Look l;
	for (int i = 0; i < _items.size(); ++i)
		l.colors += inkOf(i);
	const QPalette p = palette();
	const QColor a = p.color(QPalette::Text), b = p.color(QPalette::Base);
	l.dim = QColor((a.red() * 2 + b.red()) / 3, (a.green() * 2 + b.green()) / 3, (a.blue() * 2 + b.blue()) / 3);
	l.decimals = _opt.decimals;
	return l;
}

Task GraphPanel::task() const
{
	Task t;
	for (const FormulaItem& f : _items)
		t.curves += Task::Curve { f.text, f.on };
	t.polar = _polar;
	t.centerX = cx;
	t.centerY = cy;
	t.halfX = hw;
	t.halfY = hh;
	t.polarAngle = _opt.polarAngle;
	t.width = std::max(50, _plot->width());
	t.height = std::max(50, _plot->height());
	t.quality = _opt.quality;
	t.autoquality = _opt.autoquality;
	t.precise = _opt.precise;
	t.crossings = _opt.cross;
	t.extremes = _opt.peak;
	t.calcTime = _opt.calcTime;
	t.overlapTime = _opt.overlapTime;
	t.markSpacing = _opt.markSpacing;
	return t;
}

void GraphPanel::build()
{
	_later->stop();
	if (_cancel)
		*_cancel = true;
	if (_thread.joinable())
		_thread.join();
	_cancel = std::make_shared<std::atomic<bool>>(false);
	const quint64 number = ++_number;
	_facts = QStringLiteral("computing...");
	if (!_statusTimer->isActive())
		say(_facts);
	_thread = std::thread([this, t = task(), cancel = _cancel, number] {
		auto r = std::make_shared<Result>(calculate(t, cancel.get()));
		if (!*cancel) // the destructor waits for this thread: the panel is there
			QMetaObject::invokeMethod(this, [this, number, r] { finished(number, r); }, Qt::QueuedConnection);
	});
}

void GraphPanel::finished(quint64 number, std::shared_ptr<Result> r)
{
	if (number != _number)
		return;
	_result = std::move(*r);
	{
		QString s = _result.firstError();
		if (s.isEmpty())
		{
			s = QStringLiteral("%1 points, %2 ms").arg(_result.points).arg(_result.ms);
			static const QRegularExpression caret(QStringLiteral("[\\w.)]\\s*\\^\\s*[\\w.(]"));
			for (const FormulaItem& f : _items)
				if (f.on && f.text.contains(caret))
				{
					s = QStringLiteral("^ is not a power - use x ** 2  |  ") + s;
					break;
				}
		}
		_facts = s;
		if (!_statusTimer->isActive())
			say(s);
	}
	if (_stack->currentIndex() == 1)
		_report->setHtml(htmlReport(_result, look()));
	_plot->update();
}

void GraphPanel::say(const QString& text, int ms)
{
	_status->setText(text);
	_status->setToolTip(text);
	if (ms > 0)
		_statusTimer->start(ms);
}

void GraphPanel::viewChanged(bool soon)
{
	hw = std::clamp(hw, 1e-9, 1e12);
	hh = std::clamp(hh, 1e-9, 1e12);
	_view->setText(statusText());
	_plot->update();
	if (_settingsRefresh)
		_settingsRefresh();
	if (soon)
		_later->start(static_cast<int>(std::clamp<qint64>(_result.ms / 2, 40, 600)));
	else
		build();
}

QString GraphPanel::statusText() const
{
	const double zoom = 10 / hw;
	const QString z = zoom >= 100 || zoom <= 0.01 ? QString::number(zoom, 'e', 1) : plainNumber(zoom, 1);
	return QStringLiteral("%1x \u00B7 %2 | %3; %4").arg(z, shortNumber(hw * 2), shortNumber(cx), shortNumber(cy));
}

void GraphPanel::sizeChanged()
{
	if (_plot->width() < 2 || _plot->height() < 2)
		return;
	if (_opt.keepRatio)
		hh = hw * _plot->height() / _plot->width();
	viewChanged();
}

void GraphPanel::themeChanged()
{
	fillList();
	_plot->update();
	if (_stack->currentIndex() == 1)
		_report->setHtml(htmlReport(_result, look()));
}

void GraphPanel::showTrace(bool on, Real param)
{
	tracing = on && _opt.trace;
	traceParam = param;
	tracePoints.assign(static_cast<size_t>(_items.size()), Point { NAN, NAN, param });
	if (tracing)
	{
		Context c;
		c.deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(50);
		for (int i = 0; i < _items.size() && i < static_cast<int>(_result.curves.size()); ++i)
			if (_items[i].on && _items[i].trace && _result.curves[static_cast<size_t>(i)].formula)
				tracePoints[static_cast<size_t>(i)] = pointOf(*_result.curves[static_cast<size_t>(i)].formula, param, _polar, c);
	}
	fillValues();
	_plot->update();
}

void GraphPanel::fillValues()
{
	const bool before = std::exchange(_syncing, true);
	QString head = QStringLiteral("Functions: %1").arg(_items.size());
	if (!_series.isEmpty())
		head += QStringLiteral("   Series: %1").arg(_series.size());
	if (tracing)
		head += _polar ? QStringLiteral("   \u03B8 %1\u00B0").arg(static_cast<double>(traceParam) * 180 / M_PI, 0, 'f', 2)
					   : QStringLiteral("   x %1").arg(static_cast<double>(traceParam), 0, 'f', _opt.decimals);
	_heading->setText(head);
	for (int i = 0; i < _items.size() && i < _list->topLevelItemCount(); ++i)
	{
		QString s = QStringLiteral("-");
		if (tracing && i < static_cast<int>(tracePoints.size()) && std::isfinite(tracePoints[static_cast<size_t>(i)].y))
		{
			const Point& p = tracePoints[static_cast<size_t>(i)];
			s = QString::number(static_cast<double>(_polar ? p.x * std::cos(traceParam) + p.y * std::sin(traceParam) : p.y), 'f', _opt.decimals);
		}
		_list->topLevelItem(i)->setText(kValue, s);
	}
	_syncing = before;
}

void GraphPanel::fillList()
{
	const bool before = std::exchange(_syncing, true);
	_list->clear();
	const auto row = [&](const QString& text, const QColor& color, bool on) {
		auto* item = new QTreeWidgetItem(_list);
		item->setText(kText, text);
		item->setIcon(kText, swatch(color));
		item->setCheckState(kText, on ? Qt::Checked : Qt::Unchecked);
		item->setText(kRemove, QStringLiteral("\u2715"));
		item->setToolTip(kRemove, QStringLiteral("Remove"));
		item->setTextAlignment(kValue, Qt::AlignRight | Qt::AlignVCenter);
		return item;
	};
	for (int i = 0; i < _items.size(); ++i)
	{
		QTreeWidgetItem* item = row(_items[i].text, inkOf(i), _items[i].on);
		item->setData(0, Qt::UserRole, i);
		item->setToolTip(kText, _items[i].text + (_items[i].editor ? QStringLiteral("\n(from the editor, the next one replaces it)") : QString()));
		item->setCheckState(kTrace, _items[i].trace ? Qt::Checked : Qt::Unchecked);
		item->setToolTip(kTrace, QStringLiteral("Live tracing of this curve"));
		if (_items[i].editor)
		{
			QFont f = item->font(kText);
			f.setItalic(true);
			item->setFont(kText, f);
		}
	}
	for (int i = 0; i < _series.size(); ++i)
	{
		const SeriesItem& s = _series[i];
		const QString label = (s.name.isEmpty() ? QString() : s.name + QStringLiteral(": ")) + QStringLiteral("%1 points").arg(s.points.size());
		QTreeWidgetItem* item = row(label, seriesColor(i), s.on);
		item->setData(0, kSeriesRole, i);
		item->setText(kValue, QStringLiteral("fit \u25BE"));
		item->setToolTip(kValue, QStringLiteral("Fit a formula to these points"));
		QStringList notes { label };
		if (s.editor)
			notes += QStringLiteral("shown selection, the next one replaces it");
		if (s.cut)
			notes += QStringLiteral("shown only the first %1").arg(kSeriesLimit);
		if (s.skipped)
			notes += QStringLiteral("rows skipped %1").arg(s.skipped);
		item->setToolTip(kText, notes.join(QLatin1Char('\n')));
	}
	_syncing = before;
	if (!_fitFor.isEmpty() && std::none_of(_items.begin(), _items.end(), [this](const FormulaItem& f) { return f.text == _fitFor; }))
	{
		_fitFor.clear();
		_fitNote->hide();
	}
	fillValues();
}

void GraphPanel::changed()
{
	_cleared = _items.isEmpty();
	tracing = false;
	_result.curves.clear(); // the numbers of the curves are not these any more
	_result.crossings.clear();
	_result.maxima.clear();
	_result.minima.clear();
	_result.same.clear();
	fillList();
	_plot->update();
	build();
}

void GraphPanel::syncControls()
{
	const bool before = std::exchange(_syncing, true);
	(_polar ? _polarButton : _rect)->setChecked(true);
	const bool on[] = { _opt.grid, _opt.axis, _opt.trace, _opt.cross, _opt.peak, _opt.sign };
	for (int i = 0; i < _toggles.size(); ++i)
		_toggles[i]->setChecked(on[i]);
	_quality->setValue(_opt.quality);
	_qualityValue->setText(QString::number(_opt.quality));
	_liveAction->setChecked(_live);
	_view->setText(statusText());
	if (_settingsRefresh)
		_settingsRefresh();
	_syncing = before;
}

// ---- the formulas

void GraphPanel::typeFormula(const QString& text)
{
	const QString s = text.trimmed();
	if (!s.isEmpty() && s.size() <= 200 && !s.contains(QLatin1Char('\n')))
	{
		_field->setText(s);
		_field->selectAll();
	}
}

void GraphPanel::commitField(bool always)
{
	const QString s = _field->text().trimmed();
	if (s.isEmpty())
		return;
	const bool there = std::any_of(_items.begin(), _items.end(), [&](const FormulaItem& f) { return f.text == s; });
	if (there && !always)
		return;
	QStringList& h = _history[_polar ? 1 : 0];
	h.removeAll(s);
	h.prepend(s);
	h = h.mid(0, kHistoryLimit);
	if (!there) // the same curve twice says nothing
	{
		FormulaItem f;
		f.text = s;
		_items += f;
	}
	changed();
}

void GraphPanel::fillHistory()
{
	QMenu menu(this);
	menu.setObjectName(QStringLiteral("GraphBuilderHistoryMenu"));
	for (const QString& s : _history[_polar ? 1 : 0])
		connect(menu.addAction(QString(s).replace(QLatin1Char('&'), QStringLiteral("&&"))), &QAction::triggered, this, [this, s] {
			_field->setText(s);
			_field->setFocus();
		});
	if (menu.isEmpty())
		menu.addAction(QStringLiteral("Nothing here yet - formulas you enter will appear"))->setEnabled(false);
	menu.exec(_historyButton->mapToGlobal(QPoint(0, _historyButton->height())));
}

void GraphPanel::suggest(const QString& formula)
{
	const QString s = formula.trimmed();
	if (!_live || s.isEmpty())
		return;
	_field->setText(s);
	for (FormulaItem& f : _items)
		if (f.editor)
		{
			if (f.text == s)
				return;
			f.text = s;
			f.preview = false;
			changed();
			return;
		}
	FormulaItem f;
	f.text = s;
	f.editor = true;
	_items += f;
	changed();
}

void GraphPanel::dropPreview(int which)
{
	const auto mine = [&](const FormulaItem& f) { return f.editor && (which == 0 || f.preview); };
	_items.erase(std::remove_if(_items.begin(), _items.end(), mine), _items.end());
	_series.erase(std::remove_if(_series.begin(), _series.end(), [](const SeriesItem& s) { return s.editor; }), _series.end());
	_previewOf.clear();
}

void GraphPanel::preview(const QString& selection)
{
	if (!_live || selection == _previewOf)
		return;
	const bool empty = selection.trimmed().isEmpty();
	const qsizetype before = _items.size() + _series.size();
	dropPreview(empty ? 1 : 0);
	if (empty && before == _items.size() + _series.size())
		return;
	const QVector<Table> tables = parseTables(selection);
	if (!tables.isEmpty())
	{
		for (const Table& t : tables)
			if (std::none_of(_series.begin(), _series.end(), [&](const SeriesItem& s) { return s.points == t.points; }))
				addSeries(t, true);
	}
	else
	{
		const QStringList lines = sift(selection);
		for (const QString& s : lines)
		{
			if (std::any_of(_items.begin(), _items.end(), [&](const FormulaItem& f) { return f.text == s; }))
				continue;
			FormulaItem f;
			f.text = s;
			f.editor = f.preview = true;
			_items += f;
		}
		if (lines.size() == 1)
			_field->setText(lines[0]);
	}
	_previewOf = selection;
	changed();
}

void GraphPanel::adopt(const QString& selection)
{
	if (selection.trimmed().isEmpty())
		return;
	remember(QStringLiteral("plotting of the selection"));
	dropPreview(0);
	const QVector<Table> tables = parseTables(selection);
	for (const Table& t : tables)
		addSeries(t, false);
	if (tables.isEmpty())
		for (const QString& s : sift(selection))
			if (std::none_of(_items.begin(), _items.end(), [&](const FormulaItem& f) { return f.text == s; }))
			{
				FormulaItem f;
				f.text = s;
				_items += f;
			}
	_previewOf = selection; // it is there already
	changed();
}

void GraphPanel::addSeries(const Table& t, bool fromEditor)
{
	SeriesItem s;
	s.name = t.name.isEmpty() ? QStringLiteral("series %1").arg(_series.size() + 1) : t.name;
	s.cut = t.points.size() > kSeriesLimit;
	s.points = t.points.mid(0, kSeriesLimit);
	s.skipped = t.skipped;
	s.editor = fromEditor;
	_series += s;
}

void GraphPanel::applyFit(int index, const QString& kind, int degree)
{
	const SeriesItem s = _series.value(index);
	const Fit f = fitSeries(s.points, kind, degree, _opt.decimals);
	if (f.text.isEmpty())
	{
		_fitFor.clear();
		_fitNote->setStyleSheet(nplx::textColorSheet(nplx::errorColor()));
		_fitNote->setText(QStringLiteral("the fit did not work out: ") + f.error);
		_fitNote->show();
		return;
	}
	remember(QStringLiteral("formula fitted to series ") + s.name);
	FormulaItem item;
	item.text = f.text;
	_items += item;
	_fitFor = f.text;
	_fitNote->setStyleSheet(QString());
	_fitNote->setText(QStringLiteral("<b>%1</b><br>%2. %3").arg(f.text.toHtmlEscaped(), f.quality, f.note.toHtmlEscaped()));
	_fitNote->show();
	changed();
}

void GraphPanel::editFormula(int index)
{
	QInputDialog d(this);
	d.setObjectName(QStringLiteral("GraphBuilderEdit"));
	d.setWindowTitle(QStringLiteral("Graph Builder"));
	d.setLabelText(QStringLiteral("Formula:"));
	d.setTextValue(_items.value(index).text);
	d.resize(420, d.sizeHint().height());
	if (d.exec() != QDialog::Accepted || index >= _items.size())
		return;
	const QString s = d.textValue().trimmed();
	if (s.isEmpty() || s == _items[index].text)
		return;
	remember(QStringLiteral("editing formula ") + _items[index].text);
	_items[index].text = s;
	_items[index].editor = _items[index].preview = false;
	changed();
}

void GraphPanel::itemClicked(QTreeWidgetItem* item, int column)
{
	const QVariant s = item->data(0, kSeriesRole);
	if (column == kRemove)
	{
		const int i = s.isValid() ? s.toInt() : item->data(0, Qt::UserRole).toInt();
		QTimer::singleShot(0, this, [this, i, isSeries = s.isValid()] {
			if (isSeries && i < _series.size())
			{
				remember(QStringLiteral("removal of data series ") + _series[i].name);
				_series.removeAt(i);
			}
			else if (!isSeries && i < _items.size())
			{
				remember(QStringLiteral("removal of formula ") + _items[i].text);
				_items.removeAt(i);
			}
			changed();
		});
	}
	else if (column == kValue && s.isValid())
		listMenu(_list->visualItemRect(item).bottomLeft());
}

void GraphPanel::listMenu(const QPoint& at)
{
	QTreeWidgetItem* item = _list->itemAt(at);
	if (!item)
		item = _list->currentItem();
	if (!item)
		return;
	QMenu menu(this);
	menu.setObjectName(QStringLiteral("GraphBuilderListMenu"));
	if (const QVariant s = item->data(0, kSeriesRole); s.isValid())
	{
		const int i = s.toInt();
		static const struct { const char* text; const char* kind; int degree; } fits[] = { { "Line: y = a\u00B7x + b", "line", 0 }, { "Polynomial of degree 2 (parabola)", "poly", 2 },
			{ "Polynomial of degree 3", "poly", 3 }, { "Polynomial of degree 4", "poly", 4 }, { "Polynomial of degree 5", "poly", 5 },
			{ "Exponential: y = a\u00B7e^bx, needs y > 0", "exp", 0 }, { "Power: y = a\u00B7x^b, needs x > 0 and y > 0", "power", 0 },
			{ "Logarithmic: y = a\u00B7ln x + b, needs x > 0", "log", 0 } };
		menu.addSection(QStringLiteral("Fit a formula"));
		for (const auto& f : fits)
			connect(menu.addAction(QString::fromUtf8(f.text)), &QAction::triggered, this, [this, i, f] { applyFit(i, QString::fromLatin1(f.kind), f.degree); });
		menu.exec(_list->viewport()->mapToGlobal(at));
		return;
	}
	const int i = item->data(0, Qt::UserRole).toInt();
	const auto look = [this, i](auto&& fn) {
		return [this, i, fn] {
			if (i < _items.size())
				fn(_items[i]);
			fillList();
			_plot->update();
		};
	};
	connect(menu.addAction(QStringLiteral("Edit...")), &QAction::triggered, this, [this, i] { editFormula(i); });
	connect(menu.addAction(QStringLiteral("Copy the formula")), &QAction::triggered, this, [this, i] { QApplication::clipboard()->setText(_items.value(i).text); });
	menu.addSeparator();
	QMenu* colors = menu.addMenu(QStringLiteral("Colour"));
	for (int k = 1; k <= 5; ++k)
	{
		static const char* const names[] = { "Blue", "Red", "Teal", "Orange", "Violet" };
		const QColor c = paletteColor(QStringLiteral("--c%1").arg(k));
		connect(colors->addAction(swatch(c), QString::fromLatin1(names[k - 1])), &QAction::triggered, this, look([c](FormulaItem& f) { f.ink = c.name(); }));
	}
	connect(colors->addAction(QStringLiteral("Other...")), &QAction::triggered, this, [this, i] {
		const QColor c = QColorDialog::getColor(inkOf(i), this);
		if (c.isValid() && i < _items.size())
		{
			_items[i].ink = c.name();
			fillList();
			_plot->update();
		}
	});
	QMenu* widths = menu.addMenu(QStringLiteral("Width"));
	for (int k = 1; k <= 3; ++k)
	{
		QAction* a = widths->addAction(QString::number(k));
		a->setCheckable(true);
		a->setChecked(_items[i].wide == k);
		connect(a, &QAction::triggered, this, look([k](FormulaItem& f) { f.wide = f.wide == k ? 0 : k; }));
	}
	QMenu* dashes = menu.addMenu(QStringLiteral("Line"));
	for (const auto& [text, id] : { std::pair { "Solid", "" }, { "Dashed", "dash" }, { "Dotted", "dot" }, { "Dash-dot", "dashdot" } })
	{
		QAction* a = dashes->addAction(QString::fromLatin1(text));
		a->setCheckable(true);
		a->setChecked(_items[i].dash == QLatin1String(id));
		connect(a, &QAction::triggered, this, look([id = QString::fromLatin1(id)](FormulaItem& f) { f.dash = id; }));
	}
	connect(menu.addAction(QStringLiteral("Same as the rest")), &QAction::triggered, this, look([](FormulaItem& f) {
		f.ink.clear();
		f.dash.clear();
		f.wide = 0;
	}));
	menu.exec(_list->viewport()->mapToGlobal(at));
}

void GraphPanel::setLive(bool on)
{
	_live = on;
	_liveAction->setChecked(on);
	if (!on)
	{
		dropPreview(0);
		changed();
	}
}

void GraphPanel::setPolar(bool on, bool switchSheet)
{
	if (on == _polar)
		return;
	_polar = on;
	if (switchSheet) // each coordinate system has its own formulas
	{
		QVector<FormulaItem> next = _hasOtherSheet ? _otherSheet : freshSheet();
		_otherSheet = _items;
		_hasOtherSheet = true;
		_items = next;
	}
	syncControls();
	changed();
}

void GraphPanel::clearAll()
{
	if (_items.isEmpty() && _series.isEmpty())
		return;
	remember(QStringLiteral("clearing of the panel"));
	_items.clear();
	_series.clear();
	_field->clear();
	changed();
}

void GraphPanel::remember(const QString& what)
{
	_undo += Undo { what, state() };
	if (_undo.size() > kUndoDepth)
		_undo.removeFirst();
	_redo.clear();
	_undoAction->setEnabled(true);
	_undoAction->setToolTip(QStringLiteral("Undo: ") + what);
	_redoAction->setEnabled(false);
}

void GraphPanel::stepUndo(bool back)
{
	QVector<Undo>& from = back ? _undo : _redo;
	QVector<Undo>& to = back ? _redo : _undo;
	if (from.isEmpty())
		return;
	const Undo one = from.takeLast();
	to += Undo { one.what, state() };
	applyState(one.state);
	_undoAction->setEnabled(!_undo.isEmpty());
	_undoAction->setToolTip(_undo.isEmpty() ? QStringLiteral("Nothing to undo") : QStringLiteral("Undo: ") + _undo.last().what);
	_redoAction->setEnabled(!_redo.isEmpty());
	_redoAction->setToolTip(_redo.isEmpty() ? QStringLiteral("Nothing to redo") : QStringLiteral("Redo: ") + _redo.last().what);
}

void GraphPanel::fit()
{
	Task t = task();
	for (int i = 0; i < t.curves.size(); ++i)
		t.curves[i].on = t.curves[i].on && _items[i].trace;
	const FitView v = fitView(t);
	if (!v.ok)
	{
		say(QStringLiteral("could not fit: ") + v.note, 4000);
		return;
	}
	cx = v.centerX;
	cy = v.centerY;
	hw = v.halfX;
	hh = v.halfY;
	if (_opt.keepRatio && _plot->width() > 0)
	{
		const double shape = static_cast<double>(_plot->height()) / _plot->width();
		hw = std::max(hw, hh / shape);
		hh = hw * shape;
	}
	viewChanged(false);
}

// ---- the state: the JSON of upstream's page

QJsonObject GraphPanel::optionsJson() const
{
	QJsonObject o = _opt.rest;
	const auto put = [&](const char* k, const QJsonValue& v) { o.insert(QString::fromLatin1(k), v); };
	put("maxX", hw); put("maxY", hh); put("centerX", cx); put("centerY", cy);
	put("grid", _opt.grid); put("axis", _opt.axis); put("trace", _opt.trace); put("cross", _opt.cross); put("peak", _opt.peak); put("sign", _opt.sign);
	put("smooth", _opt.smooth); put("multicolor", _opt.multicolor); put("autoquality", _opt.autoquality); put("precise", _opt.precise);
	put("quality", _opt.quality); put("penWidth", _opt.penWidth); put("decimals", _opt.decimals); put("hSpacing", _opt.hSpacing); put("vSpacing", _opt.vSpacing);
	put("polarAngle", _opt.polarAngle); put("calcTime", _opt.calcTime); put("overlapTime", _opt.overlapTime); put("zoomIn", _opt.zoomIn); put("zoomOut", _opt.zoomOut);
	put("markSpacing", _opt.markSpacing); put("keepRatio", _opt.keepRatio); put("penColor", _opt.penColor);
	put("signLayout", _opt.signLayout); put("signMargin", _opt.signMargin); put("signBlend", _opt.signBlend);
	if (!_opt.signFont.isEmpty())
		put("signFont", _opt.signFont);
	return o;
}

void GraphPanel::applyOptions(const QJsonObject& o)
{
	const auto num = [&](const char* k, double& v, double min, double max) { v = std::clamp(o.value(QString::fromLatin1(k)).toDouble(v), min, max); };
	const auto whole = [&](const char* k, int& v, int min, int max) { v = static_cast<int>(std::clamp(o.value(QString::fromLatin1(k)).toDouble(v), static_cast<double>(min), static_cast<double>(max))); };
	const auto flag = [&](const char* k, bool& v) { v = o.value(QString::fromLatin1(k)).toBool(v); };
	num("maxX", hw, 1e-9, 1e12); num("maxY", hh, 1e-9, 1e12); num("centerX", cx, -1e12, 1e12); num("centerY", cy, -1e12, 1e12);
	flag("grid", _opt.grid); flag("axis", _opt.axis); flag("trace", _opt.trace); flag("cross", _opt.cross); flag("peak", _opt.peak); flag("sign", _opt.sign);
	flag("smooth", _opt.smooth); flag("multicolor", _opt.multicolor); flag("autoquality", _opt.autoquality); flag("precise", _opt.precise); flag("keepRatio", _opt.keepRatio);
	whole("quality", _opt.quality, 1, 100); whole("penWidth", _opt.penWidth, 1, 20); whole("decimals", _opt.decimals, 0, 15);
	whole("calcTime", _opt.calcTime, 50, 600000); whole("overlapTime", _opt.overlapTime, 50, 600000); whole("markSpacing", _opt.markSpacing, 0, 1000);
	whole("signLayout", _opt.signLayout, 0, 3); whole("signMargin", _opt.signMargin, 0, 1000); whole("signBlend", _opt.signBlend, 0, 255);
	num("hSpacing", _opt.hSpacing, 0, 1e12); num("vSpacing", _opt.vSpacing, 0, 1e12); num("polarAngle", _opt.polarAngle, 1, 360000);
	num("zoomIn", _opt.zoomIn, 0.001, 0.95); num("zoomOut", _opt.zoomOut, 0.001, 100);
	_opt.penColor = o.value(QLatin1String("penColor")).toString(_opt.penColor);
	_opt.signFont = o.value(QLatin1String("signFont")).toString(_opt.signFont);
	for (const char* k : { "accuracy", "overlapDepth" })
		if (o.contains(QLatin1String(k)))
			_opt.rest.insert(QLatin1String(k), o.value(QLatin1String(k)));
}

namespace
{
QJsonArray writeFormulas(const QVector<FormulaItem>& items, bool share)
{
	QJsonArray a;
	for (const FormulaItem& f : items)
	{
		QJsonObject o { { QStringLiteral("text"), f.text }, { QStringLiteral("on"), f.on }, { QStringLiteral("trace"), f.trace } };
		if (f.editor && !share)
		{
			o.insert(QStringLiteral("editor"), true);
			o.insert(QStringLiteral("from"), f.preview ? QStringLiteral("preview") : QStringLiteral("suggest"));
		}
		if (!f.ink.isEmpty())
			o.insert(QStringLiteral("ink"), f.ink);
		if (!f.dash.isEmpty())
			o.insert(QStringLiteral("dash"), f.dash);
		if (f.wide)
			o.insert(QStringLiteral("wide"), f.wide);
		a.append(o);
	}
	return a;
}
}

QVector<FormulaItem> GraphPanel::readFormulas(const QJsonArray& a)
{
	QVector<FormulaItem> items;
	for (const QJsonValue& v : a)
	{
		FormulaItem f;
		f.text = v[QLatin1String("text")].toString().trimmed();
		f.on = v[QLatin1String("on")].toBool(true);
		f.trace = v[QLatin1String("trace")].toBool(true);
		f.editor = v[QLatin1String("editor")].toBool(false);
		f.preview = v[QLatin1String("from")].toString() == QLatin1String("preview");
		f.ink = v[QLatin1String("ink")].toString();
		f.dash = v[QLatin1String("dash")].toString();
		f.wide = std::clamp(v[QLatin1String("wide")].toInt(), 0, 20);
		if (!f.text.isEmpty() && items.size() < 200)
			items += f;
	}
	return items;
}

QJsonObject GraphPanel::state(bool share) const
{
	const QString own = _polar ? QStringLiteral("polar") : QStringLiteral("rect"), other = _polar ? QStringLiteral("rect") : QStringLiteral("polar");
	QJsonObject s { { QStringLiteral("cs"), own }, { QStringLiteral("formulas"), writeFormulas(_items, share) }, { QStringLiteral("cleared"), _items.isEmpty() },
		{ QStringLiteral("live"), _live }, { QStringLiteral("options"), optionsJson() } };
	if (_hasOtherSheet)
		s.insert(QStringLiteral("sheets"), QJsonObject { { other, QJsonObject { { QStringLiteral("formulas"), writeFormulas(_otherSheet, share) }, { QStringLiteral("cleared"), _otherSheet.isEmpty() } } } });
	if (!share) // a link carries the result, not the measurements
	{
		QJsonArray all;
		for (const SeriesItem& one : _series)
		{
			if (one.editor)
				continue;
			QJsonArray points;
			for (const QPointF& p : one.points)
				points.append(QJsonObject { { QStringLiteral("x"), p.x() }, { QStringLiteral("y"), p.y() } });
			all.append(QJsonObject { { QStringLiteral("name"), one.name }, { QStringLiteral("on"), one.on }, { QStringLiteral("points"), points } });
		}
		s.insert(QStringLiteral("series"), all);
	}
	return s;
}

void GraphPanel::applyState(const QJsonObject& s)
{
	if (!s.value(QLatin1String("formulas")).isArray())
		return;
	_live = s.value(QLatin1String("live")).toBool(_live);
	_polar = s.value(QLatin1String("cs")).toString() == QLatin1String("polar");
	applyOptions(s.value(QLatin1String("options")).toObject());
	_items = readFormulas(s.value(QLatin1String("formulas")).toArray());
	const QJsonValue other = s.value(QLatin1String("sheets")).toObject().value(_polar ? QLatin1String("rect") : QLatin1String("polar"));
	_hasOtherSheet = other.isObject();
	_otherSheet = readFormulas(other[QLatin1String("formulas")].toArray());
	_series.clear();
	for (const QJsonValue& v : s.value(QLatin1String("series")).toArray())
	{
		SeriesItem one;
		one.name = v[QLatin1String("name")].toString();
		one.on = v[QLatin1String("on")].toBool(true);
		for (const QJsonValue& p : v[QLatin1String("points")].toArray())
			one.points += QPointF(p[QLatin1String("x")].toDouble(), p[QLatin1String("y")].toDouble());
		if (one.points.size() > 1)
			_series += one;
	}
	_previewOf.clear();
	if (_opt.keepRatio && _plot->width() > 0)
		hh = hw * _plot->height() / _plot->width();
	syncControls();
	changed();
}

void GraphPanel::save() const
{
	QJsonObject root { { QStringLiteral("state"), state() }, { QStringLiteral("bookmarks"), _bookmarks } };
	root.insert(QStringLiteral("history"), QJsonObject { { QStringLiteral("rect"), QJsonArray::fromStringList(_history[0]) }, { QStringLiteral("polar"), QJsonArray::fromStringList(_history[1]) } });
	QSaveFile f(_host.configFile);
	if (f.open(QIODevice::WriteOnly))
	{
		f.write(QJsonDocument(root).toJson());
		f.commit();
	}
}

void GraphPanel::load()
{
	QFile f(_host.configFile);
	if (!f.open(QIODevice::ReadOnly))
		return;
	const QJsonObject root = QJsonDocument::fromJson(f.readAll()).object();
	const QJsonValue h = root.value(QLatin1String("history"));
	for (int i = 0; i < 2; ++i)
		for (const QJsonValue& v : h[i ? QLatin1String("polar") : QLatin1String("rect")].toArray())
			if (_history[i].size() < kHistoryLimit && v.isString())
				_history[i] += v.toString();
	const QJsonArray marks = root.value(QLatin1String("bookmarks")).toArray();
	for (int i = 0; i < kMarks && i < marks.size(); ++i)
		if (marks[i].isObject())
			_bookmarks[i] = marks[i];
	QJsonObject s = root.value(QLatin1String("state")).toObject();
	if (!s.isEmpty())
	{
		applyState(s);
		dropPreview(0); // what the editor showed then
	}
}

void GraphPanel::bookmark(int slot, const QString& mode, int from)
{
	if (mode == QLatin1String("save"))
		_bookmarks[slot] = state();
	else if (mode == QLatin1String("load"))
	{
		remember(QStringLiteral("bookmark %1").arg(slot + 1));
		applyState(_bookmarks[slot].toObject());
	}
	else if (mode == QLatin1String("copy") && from >= 0 && from < kMarks && from != slot)
		_bookmarks[slot] = QJsonValue(_bookmarks[from]);
	else if (mode == QLatin1String("drop"))
		_bookmarks[slot] = QJsonValue();
	drawMarks();
	save();
}

void GraphPanel::drawMarks()
{
	for (int i = 0; i < _marks.size(); ++i)
	{
		const bool full = _bookmarks[i].isObject();
		QFont f = font();
		f.setBold(full);
		_marks[i]->setFont(f);
		_marks[i]->setCheckable(full);
		_marks[i]->setChecked(full);
		_marks[i]->setToolTip(full ? QStringLiteral("Restore state %1\nCtrl+click: write over, Shift+click: clear").arg(i + 1) : QStringLiteral("Remember state %1").arg(i + 1));
	}
}

void GraphPanel::bookmarkMenu(int slot, const QPoint& at)
{
	QMenu menu(this);
	menu.setObjectName(QStringLiteral("GraphBuilderMarkMenu"));
	const bool full = _bookmarks[slot].isObject();
	if (full)
	{
		connect(menu.addAction(QStringLiteral("Write over")), &QAction::triggered, this, [this, slot] { bookmark(slot, QStringLiteral("save")); });
		connect(menu.addAction(QStringLiteral("Copy")), &QAction::triggered, this, [this, slot] { _markClip = slot; });
	}
	if (_markClip >= 0 && _markClip != slot && _bookmarks[_markClip].isObject())
		connect(menu.addAction(QStringLiteral("Paste from %1").arg(_markClip + 1)), &QAction::triggered, this, [this, slot] { bookmark(slot, QStringLiteral("copy"), _markClip); });
	if (full)
		connect(menu.addAction(QStringLiteral("Clear")), &QAction::triggered, this, [this, slot] { bookmark(slot, QStringLiteral("drop")); });
	if (!menu.isEmpty())
		menu.exec(at);
}

void GraphPanel::copyState()
{
	const QByteArray code = QJsonDocument(state(true)).toJson(QJsonDocument::Compact).toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals);
	QApplication::clipboard()->setText(QLatin1String(kShareSite) + QLatin1String(kShareMark) + QString::fromLatin1(code));
	say(QStringLiteral("the state is in the clipboard, as a link"), 3000);
}

QByteArray GraphPanel::clipboardState(const QString& text, bool& broken) const
{
	const qsizetype at = text.indexOf(QLatin1String(kShareMark));
	broken = false;
	const QByteArray json = at < 0 ? text.toUtf8() : QByteArray::fromBase64(text.mid(at + static_cast<qsizetype>(qstrlen(kShareMark))).trimmed().toLatin1(), QByteArray::Base64UrlEncoding);
	if (QJsonDocument::fromJson(json).object().value(QLatin1String("formulas")).isArray())
		return json;
	broken = at >= 0;
	return {};
}

void GraphPanel::pasteState()
{
	const QString text = QApplication::clipboard()->text();
	bool broken = false;
	const QByteArray json = clipboardState(text, broken);
	if (broken || text.trimmed().isEmpty())
	{
		say(QStringLiteral("The clipboard does not contain any valid data"), 4000);
		return;
	}
	remember(QStringLiteral("pasting from the clipboard"));
	if (!json.isEmpty())
	{
		applyState(QJsonDocument::fromJson(json).object());
		return;
	}
	const QVector<Table> tables = parseTables(text);
	if (!tables.isEmpty())
	{
		for (const Table& t : tables)
			addSeries(t, false);
		changed();
		return;
	}
	_items.clear();
	for (const QString& s : sift(text).mid(0, 8))
	{
		FormulaItem f;
		f.text = s;
		_items += f;
	}
	changed();
}

// ---- the report

void GraphPanel::showReport(bool on)
{
	_reportAction->setChecked(on);
	_stack->setCurrentIndex(on ? 1 : 0);
	if (on)
		_report->setHtml(htmlReport(_result, look()));
}

void GraphPanel::toEditor(bool newDocument)
{
	const Result r = calculate(task()); // what is on the screen may be on its way
	if (std::none_of(r.curves.begin(), r.curves.end(), [](const Curve& c) { return c.formula != nullptr; }))
	{
		say(QStringLiteral("there is no curve to report"), 4000);
		return;
	}
	_host.toEditor(markdownReport(r, look()), newDocument);
}

void GraphPanel::print()
{
	QPrinter printer(QPrinter::HighResolution);
	QPrintDialog dialog(&printer, this);
	dialog.setObjectName(QStringLiteral("GraphBuilderPrintDialog"));
	if (dialog.exec() != QDialog::Accepted)
		return;
	QPainter p(&printer);
	const double scale = printer.logicalDpiX() / 96.0;
	p.scale(scale, scale);
	const QRectF page(0, 0, printer.pageRect(QPrinter::DevicePixel).width() / scale, printer.pageRect(QPrinter::DevicePixel).height() / scale);
	const double plotHeight = std::min(page.height() * 0.5, page.width() * hh / hw);
	_plot->paintOn(p, QRectF(0, 0, page.width(), plotHeight), true);
	Look l = look();
	l.dim = QColor(0x55, 0x55, 0x55);
	QTextDocument doc;
	doc.setDefaultStyleSheet(QStringLiteral("body { color: black; }"));
	doc.setHtml(QStringLiteral("<body>") + htmlReport(_result, l) + QStringLiteral("</body>"));
	doc.setTextWidth(page.width());
	for (double at = 0, top = plotHeight + 12; at < doc.size().height();)
	{
		const double room = page.height() - top;
		p.save();
		p.translate(0, top - at);
		doc.drawContents(&p, QRectF(0, at, page.width(), room));
		p.restore();
		at += room;
		top = 0;
		if (at < doc.size().height())
			printer.newPage();
	}
}

// ---- the settings

void GraphPanel::openSettings()
{
	if (_settings)
	{
		_settings->show();
		_settings->raise();
		return;
	}
	auto* d = new QDialog(this);
	d->setObjectName(QStringLiteral("GraphBuilderSettings"));
	d->setWindowTitle(QStringLiteral("Graph Builder settings"));
	d->setAttribute(Qt::WA_DeleteOnClose);
	_settings = d;
	auto* all = new QVBoxLayout(d);
	auto* scroll = new QScrollArea(d);
	scroll->setWidgetResizable(true);
	scroll->setFrameShape(QFrame::NoFrame);
	auto* inner = new QWidget(scroll);
	auto* column = new QVBoxLayout(inner);
	auto refresh = std::make_shared<std::vector<std::function<void()>>>();
	QFormLayout* form = nullptr;
	const auto group = [&](const char* title) {
		auto* box = new QGroupBox(QString::fromLatin1(title), inner);
		form = new QFormLayout(box);
		column->addWidget(box);
	};
	const auto apply = [this] {
		syncControls();
		viewChanged(false);
	};
	const auto number = [&](const char* label, const char* name, std::function<double()> get, std::function<void(double)> set) {
		auto* e = new QLineEdit(inner);
		e->setObjectName(QString::fromLatin1(name));
		form->addRow(QString::fromLatin1(label), e);
		const auto show = [e, get] {
			if (!e->hasFocus())
				e->setText(QString::number(get(), 'g', 12));
		};
		refresh->push_back(show);
		connect(e, &QLineEdit::editingFinished, this, [e, get, set, apply] {
			bool ok = false;
			const double v = QString(e->text()).replace(QLatin1Char(','), QLatin1Char('.')).toDouble(&ok);
			if (ok && std::isfinite(v) && e->text() != QString::number(get(), 'g', 12))
			{
				set(v);
				apply();
			}
			e->setText(QString::number(get(), 'g', 12));
		});
	};
	const auto option = [&](const char* label, const char* key) { // by its name, with the limits of applyOptions
		const QString k = QString::fromLatin1(key);
		number(label, key, [this, k] { return optionsJson().value(k).toDouble(); }, [this, k](double v) { applyOptions({ { k, v } }); });
	};
	const auto check = [&](const char* label, const char* name, bool Options::* member) {
		auto* c = new QCheckBox(QString::fromLatin1(label), inner);
		c->setObjectName(QString::fromLatin1(name));
		form->addRow(c);
		refresh->push_back([this, c, member] { c->setChecked(_opt.*member); });
		connect(c, &QCheckBox::clicked, this, [this, member, apply](bool on) {
			_opt.*member = on;
			if (member == &Options::keepRatio && on)
				sizeChanged();
			fillList();
			apply();
		});
	};
	group("View");
	option("Center X", "centerX");
	option("Center Y", "centerY");
	number("Width", "maxX", [this] { return hw * 2; }, [this](double v) {
		if (v > 0)
		{
			if (_opt.keepRatio)
				hh *= v / 2 / hw;
			hw = v / 2;
		}
	});
	number("Height", "maxY", [this] { return hh * 2; }, [this](double v) {
		if (v > 0)
		{
			if (_opt.keepRatio)
				hw *= v / 2 / hh;
			hh = v / 2;
		}
	});
	check("Keep proportions", "keepRatio", &Options::keepRatio);
	option("Grid step X", "hSpacing");
	option("Grid step Y", "vSpacing");
	option("Polar angle (360: one turn)", "polarAngle");
	group("Curve");
	option("Pen width", "penWidth");
	auto* pen = new QComboBox(inner);
	pen->setObjectName(QStringLiteral("penColor"));
	int k = 0;
	for (const char* name : { "Blue", "Red", "Teal", "Orange", "Violet" })
		pen->addItem(swatch(paletteColor(QStringLiteral("--c%1").arg(++k))), QString::fromLatin1(name));
	form->addRow(QStringLiteral("Pen color"), pen);
	refresh->push_back([this, pen] { pen->setCurrentIndex(std::clamp(_opt.penColor.mid(3).toInt() - 1, 0, 4)); });
	connect(pen, &QComboBox::activated, this, [this, apply](int i) {
		_opt.penColor = QStringLiteral("--c%1").arg(i + 1);
		_opt.multicolor = false;
		fillList();
		apply();
	});
	check("Smoothing", "smooth", &Options::smooth);
	check("Each formula its own color", "multicolor", &Options::multicolor);
	check("Pick quality automatically", "autoquality", &Options::autoquality);
	group("Precision");
	option("Decimal places", "decimals");
	check("High precision", "precise", &Options::precise);
	group("Marks");
	option("Minimum spacing, px", "markSpacing");
	group("Curve labels");
	check("Show", "sign", &Options::sign);
	auto* place = new QComboBox(inner);
	place->setObjectName(QStringLiteral("signLayout"));
	place->addItems({ QStringLiteral("Bottom left"), QStringLiteral("Bottom right"), QStringLiteral("Top left"), QStringLiteral("Top right") });
	form->addRow(QStringLiteral("Position"), place);
	refresh->push_back([this, place] { place->setCurrentIndex(_opt.signLayout); });
	connect(place, &QComboBox::activated, this, [this, apply](int i) {
		_opt.signLayout = i;
		apply();
	});
	option("Opacity (0 to 255)", "signBlend");
	option("Margin", "signMargin");
	auto* font = new QPushButton(QStringLiteral("Choose font..."), inner);
	form->addRow(QStringLiteral("Label font"), font);
	connect(font, &QPushButton::clicked, this, [this] {
		QFont old = QFontDatabase::systemFont(QFontDatabase::FixedFont);
		if (!_opt.signFont.isEmpty())
			old.fromString(_opt.signFont);
		bool ok = false;
		const QFont f = QFontDialog::getFont(&ok, old, this);
		if (ok)
		{
			_opt.signFont = f.toString();
			_plot->update();
		}
	});
	group("Computation limits");
	option("Computation time, ms", "calcTime");
	option("Intersection search, ms", "overlapTime");
	auto* note = new QLabel(QStringLiteral("When time runs out, computation stops and returns what it has."), inner);
	note->setWordWrap(true);
	form->addRow(note);
	group("Zoom");
	option("Zoom-in step", "zoomIn");
	option("Zoom-out step", "zoomOut");
	column->addStretch(1);
	scroll->setWidget(inner);
	all->addWidget(scroll);
	auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close, d);
	connect(buttons, &QDialogButtonBox::rejected, d, &QDialog::close);
	all->addWidget(buttons);
	_settingsRefresh = [refresh] {
		for (const auto& f : *refresh)
			f();
	};
	connect(d, &QObject::destroyed, this, [this] { _settingsRefresh = nullptr; });
	connect(d, &QDialog::finished, this, [this] { _settingsRefresh = nullptr; });
	_settingsRefresh();
	d->resize(380, 560);
	d->show();
}

// ---- the reference of signs and functions

void GraphPanel::openReference()
{
	if (_reference)
	{
		_reference->show();
		_reference->raise();
		return;
	}
	struct Item
	{
		QString section, name, also, params, means, example, says;
	};
	auto items = std::make_shared<QVector<Item>>();
	QFile f(_host.referenceFile);
	if (f.open(QIODevice::ReadOnly))
	{
		QXmlStreamReader xml(&f);
		QString section;
		while (!xml.atEnd())
			if (xml.readNext() == QXmlStreamReader::StartElement)
			{
				const QXmlStreamAttributes a = xml.attributes();
				const auto v = [&](const char* n) { return a.value(QLatin1String(n)).toString(); };
				if (xml.name() == QLatin1String("section"))
					section = v("title");
				else if (xml.name() == QLatin1String("item"))
					*items += Item { section, v("name"), v("also"), v("params"), v("means"), v("example"), xml.readElementText() };
			}
	}
	auto* d = new QDialog(this);
	d->setObjectName(QStringLiteral("GraphBuilderReference"));
	d->setWindowTitle(QStringLiteral("Signs and functions"));
	d->setAttribute(Qt::WA_DeleteOnClose);
	_reference = d;
	auto* all = new QVBoxLayout(d);
	auto* find = new QLineEdit(d);
	find->setObjectName(QStringLiteral("GraphBuilderReferenceFind"));
	find->setPlaceholderText(QStringLiteral("Search: a name, a meaning or an example"));
	find->setClearButtonEnabled(true);
	all->addWidget(find);
	auto* list = new QTextBrowser(d);
	list->setObjectName(QStringLiteral("GraphBuilderReferenceList"));
	all->addWidget(list, 1);
	auto* foot = new QHBoxLayout;
	auto* note = new QLabel(d);
	foot->addWidget(note, 1);
	auto* close = new QPushButton(QStringLiteral("Close"), d);
	connect(close, &QPushButton::clicked, d, &QDialog::close);
	foot->addWidget(close);
	all->addLayout(foot);
	const auto draw = [this, items, list, note, find] {
		const QString need = find->text().trimmed();
		const QString dim = look().dim.name(), warn = nplx::errorColor().name();
		QString html, section;
		int shown = 0;
		for (const Item& i : *items)
		{
			if (!need.isEmpty() && !(i.name + QLatin1Char(' ') + i.also + QLatin1Char(' ') + i.means + QLatin1Char(' ') + i.example + QLatin1Char(' ') + i.says).contains(need, Qt::CaseInsensitive))
				continue;
			++shown;
			if (i.section != section)
			{
				section = i.section;
				html += QStringLiteral("<h3>%1</h3>").arg(section.toHtmlEscaped());
			}
			const bool trap = i.also.contains(QLatin1Char('^'));
			html += QStringLiteral("<p><code><b%1>%2</b></code>").arg(trap ? QStringLiteral(" style=\"color: %1;\"").arg(warn) : QString(), i.name.toHtmlEscaped());
			if (!i.also.isEmpty())
				html += QStringLiteral(" <code>%1</code>").arg(i.also.toHtmlEscaped());
			if (!i.params.isEmpty())
				html += QStringLiteral(" (%1)").arg(i.params.toHtmlEscaped());
			html += QStringLiteral(" &nbsp; <b>%1</b> - %2 &nbsp; <code style=\"color: %3;\">%4</code></p>").arg(i.means.toHtmlEscaped(), i.says.toHtmlEscaped(), dim, i.example.toHtmlEscaped());
		}
		list->setHtml(items->isEmpty() ? QStringLiteral("<p>The reference cannot be read.</p>") : shown ? html : QStringLiteral("<p>Nothing found.</p>"));
		note->setText(need.isEmpty() ? QStringLiteral("all of them: %1").arg(shown) : QStringLiteral("shown: %1").arg(shown));
	};
	connect(find, &QLineEdit::textChanged, d, draw);
	draw();
	d->resize(620, 560);
	d->show();
	find->setFocus();
}

}
