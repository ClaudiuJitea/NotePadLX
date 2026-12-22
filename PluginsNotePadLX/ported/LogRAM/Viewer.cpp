// LogRAM for NotePadLX: the workspace that covers the editor. MIT license.
// NPLX: written anew with Qt after ViewerForm.cs, ViewerForm.SearchPane.cs, LogSession.cs and ViewerSettings.cs. The
//       original runs it in a second process (.NET); here it is a widget of the editor, and the reading and the
//       searching run on their own threads.
// NPLX: the encoding of a log is chosen in the status row of the workspace (the original catches the commands of the
//       Encoding menu).

#include "Viewer.h"
#include "NplxIcons.h"

#include "Dialogs.h"
#include "NplxPluginKit.h"
#include "NplxTheme.h"

#include <QAction>
#include <QActionGroup>
#include <QApplication>
#include <QClipboard>
#include <QComboBox>
#include <QContextMenuEvent>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFontDatabase>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonDocument>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QProgressBar>
#include <QSaveFile>
#include <QScrollBar>
#include <QSplitter>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>
#include <climits>

namespace logram
{
namespace
{
constexpr size_t kShown = 65536; // bytes of a line that are drawn; Copy takes the whole line

QString number(quint64 n) { return QLocale(QLocale::English).toString(n); }

QStringList strings(const QJsonValue& v)
{
	QStringList r;
	const QJsonArray a = v.toArray();
	for (const QJsonValue& i : a)
		if (!i.toString().trimmed().isEmpty())
			r += i.toString();
	return r;
}
}

// ---- settings ----

void Settings::load(const QString& path)
{
	QFile f(path);
	if (!f.open(QIODevice::ReadOnly))
		return;
	const QJsonObject o = QJsonDocument::fromJson(f.readAll()).object();
	language = o.value(QLatin1String("Language")).toString() == QLatin1String("en") ? QStringLiteral("en") : QStringLiteral("zh");
	sshBackend = o.value(QLatin1String("SshBackend")).toInt(1) == 0 ? 0 : 1;
	recentFiles = strings(o.value(QLatin1String("RecentFiles")));
	searchHistory = strings(o.value(QLatin1String("SearchHistory")));
}

void Settings::save(const QString& path) const
{
	QDir().mkpath(QFileInfo(path).absolutePath());
	QSaveFile f(path);
	if (!f.open(QIODevice::WriteOnly))
		return;
	f.write(QJsonDocument(QJsonObject { { QStringLiteral("Language"), language }, { QStringLiteral("SshBackend"), sshBackend },
							  { QStringLiteral("RecentFiles"), QJsonArray::fromStringList(recentFiles) },
							  { QStringLiteral("SearchHistory"), QJsonArray::fromStringList(searchHistory) } })
				.toJson(QJsonDocument::Compact));
	f.commit();
}

void Settings::remember(const QString& query)
{
	searchHistory.removeAll(query);
	searchHistory.prepend(query);
	while (searchHistory.size() > 20)
		searchHistory.removeLast();
}

// ---- the grid ----

Grid::Grid(QWidget* parent) : QAbstractScrollArea(parent)
{
	setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
	viewport()->setMouseTracking(true);
	setFocusPolicy(Qt::StrongFocus);
	setFrameShape(QFrame::NoFrame);
}

int Grid::rowHeight() const { return fontMetrics().height() + 4; }

int Grid::numberWidth() const
{
	const qint64 n = count ? count() : 0;
	const qint64 biggest = n > 0 ? number(std::min(n - 1, top() + rows())) : 0;
	return std::max(70, fontMetrics().horizontalAdvance(QString::number(biggest)) + 20);
}

int Grid::rows() const { return std::max(1, (viewport()->height() - rowHeight()) / rowHeight()); }
qint64 Grid::top() const { return verticalScrollBar()->value(); }

void Grid::setTop(qint64 t)
{
	refresh();
	verticalScrollBar()->setValue(static_cast<int>(std::clamp<qint64>(t, 0, INT_MAX)));
}

void Grid::refresh()
{
	const qint64 n = count ? count() : 0;
	verticalScrollBar()->setPageStep(rows());
	verticalScrollBar()->setRange(0, static_cast<int>(std::clamp<qint64>(n - rows(), 0, INT_MAX)));
	horizontalScrollBar()->setPageStep(viewport()->width());
	horizontalScrollBar()->setSingleStep(fontMetrics().horizontalAdvance(QLatin1Char(' ')) * 4);
	horizontalScrollBar()->setRange(0, std::max(0, _textWidth - (viewport()->width() - numberWidth())));
	if (_to >= n)
		_from = _to = -1;
	viewport()->update();
}

void Grid::select(qint64 row)
{
	_from = _to = row;
	viewport()->update();
}

void Grid::clearSelection() { select(-1); }
bool Grid::isSelected(qint64 row) const { return _from >= 0 && row >= std::min(_from, _to) && row <= std::max(_from, _to); }

void Grid::copy() const
{
	if (_from < 0 || !rowText)
		return;
	QString s;
	for (qint64 r = std::min(_from, _to); r <= std::max(_from, _to); ++r)
	{
		if (!s.isEmpty())
			s += QLatin1Char('\n');
		s += QString::number(number(r)) + QLatin1Char('\t') + rowText(r);
		if (s.size() > 512 * 1024 * 1024)
			break;
	}
	QApplication::clipboard()->setText(s);
}

void Grid::page(int direction) { verticalScrollBar()->setValue(static_cast<int>(std::clamp<qint64>(top() + direction * rows(), 0, INT_MAX))); }

void Grid::scrollContentsBy(int, int dy)
{
	viewport()->update();
	if (dy != 0 && scrolled)
		scrolled();
}

void Grid::resizeEvent(QResizeEvent* e)
{
	QAbstractScrollArea::resizeEvent(e);
	refresh();
	if (scrolled)
		scrolled();
}

void Grid::paintEvent(QPaintEvent*)
{
	QPainter p(viewport());
	const QPalette pal = palette();
	const int h = rowHeight(), w = viewport()->width(), nw = numberWidth();
	const QColor line = nplx::darkTheme() ? QColor(70, 70, 70) : QColor(215, 215, 215);
	const QColor accent = nplx::darkTheme() ? QColor(75, 163, 211) : QColor(27, 111, 157);
	p.fillRect(viewport()->rect(), pal.color(QPalette::Base));
	p.fillRect(QRect(0, 0, w, h), pal.color(QPalette::Button));
	p.setPen(pal.color(QPalette::ButtonText));
	p.drawText(QRect(6, 0, nw - 10, h), Qt::AlignVCenter | Qt::AlignLeft, windowTitle());
	p.drawText(QRect(nw + 6, 0, w - nw - 10, h), Qt::AlignVCenter | Qt::AlignLeft, header);
	const qint64 n = count ? count() : 0;
	const int cw = std::max(1, fontMetrics().horizontalAdvance(QLatin1Char('m')));
	const int off = horizontalScrollBar()->value();
	int widest = 0;
	for (int i = 0; i <= rows() && top() + i < n; ++i)
	{
		const qint64 row = top() + i;
		const QRect r(0, h * (i + 1), w, h);
		const bool sel = isSelected(row);
		const QColor b = back ? back(row) : QColor();
		if (sel)
			p.fillRect(r, pal.color(QPalette::Highlight));
		else if (b.isValid())
			p.fillRect(r, b);
		const bool pin = pinned && pinned(row);
		p.setPen(sel ? pal.color(QPalette::HighlightedText) : pin ? accent : pal.color(QPalette::PlaceholderText));
		p.drawText(QRect(6, r.y(), nw - 14, h), Qt::AlignVCenter | Qt::AlignRight, QString::number(number(row)));
		if (pin)
			p.fillRect(QRect(0, r.y(), 3, h), accent);

		QString t = rowText ? rowText(row) : QString();
		t.replace(QLatin1Char('\t'), QLatin1String("    "));
		for (QChar& c : t)
			if (c.unicode() < 32)
				c = QChar(0x2400 + c.unicode());
		int x = nw + 6 - off;
		if (t.size() > 2000) // only the part that is seen
		{
			widest = std::max<int>(widest, static_cast<int>(t.size()) * cw);
			const int first = std::max(0, off / cw - 8);
			t = t.mid(first, w / cw + 24);
			x += first * cw;
		}
		else
			widest = std::max(widest, fontMetrics().horizontalAdvance(t));
		p.save();
		p.setClipRect(QRect(nw + 1, r.y(), w - nw - 1, h));
		p.setPen(sel ? pal.color(QPalette::HighlightedText) : pal.color(QPalette::Text));
		p.drawText(QPoint(x, r.y() + 2 + fontMetrics().ascent()), t);
		p.restore();
	}
	p.setPen(line);
	p.drawLine(nw, 0, nw, viewport()->height());
	p.drawLine(0, h, w, h);
	if (widest + 12 != _textWidth)
	{
		_textWidth = widest + 12;
		QMetaObject::invokeMethod(this, [this, w, nw] { horizontalScrollBar()->setRange(0, std::max(0, _textWidth - (w - nw))); }, Qt::QueuedConnection);
	}
}

qint64 Grid::rowAt(int y) const
{
	if (y < rowHeight())
		return -1;
	const qint64 r = top() + y / rowHeight() - 1;
	return count && r < count() ? r : -1;
}

void Grid::mousePressEvent(QMouseEvent* e)
{
	e->accept();
	const qint64 r = rowAt(static_cast<int>(e->position().y()));
	if (r < 0)
		return;
	if (e->button() == Qt::RightButton)
	{
		if (!isSelected(r))
			select(r);
		return;
	}
	if (e->button() != Qt::LeftButton)
		return;
	const bool onNumber = e->position().x() < numberWidth();
	if (e->modifiers() & Qt::ShiftModifier && _from >= 0)
	{
		_to = r;
		viewport()->update();
		return;
	}
	select(r);
	_dragging = !onNumber;
	if (onNumber && numberClicked)
		numberClicked(r);
}

void Grid::mouseMoveEvent(QMouseEvent* e)
{
	e->accept();
	const qint64 r = rowAt(static_cast<int>(e->position().y()));
	viewport()->setCursor(r >= 0 && e->position().x() < numberWidth() ? Qt::PointingHandCursor : Qt::ArrowCursor);
	if (_dragging && r >= 0 && r != _to)
	{
		_to = r;
		viewport()->update();
	}
}

void Grid::mouseReleaseEvent(QMouseEvent* e)
{
	e->accept();
	if (_dragging && _from == _to && _from >= 0 && rowClicked)
		rowClicked(_from);
	_dragging = false;
}

void Grid::wheelEvent(QWheelEvent* e)
{
	QAbstractScrollArea::wheelEvent(e);
	e->accept(); // never the editor behind
}

void Grid::keyPressEvent(QKeyEvent* e)
{
	const qint64 n = count ? count() : 0;
	const bool shift = e->modifiers() & Qt::ShiftModifier;
	const auto move = [&](qint64 to) {
		if (n == 0)
			return;
		to = std::clamp<qint64>(to, 0, n - 1);
		_to = to;
		if (!shift || _from < 0)
			_from = to;
		if (to < top())
			setTop(to);
		else if (to >= top() + rows())
			setTop(to - rows() + 1);
		viewport()->update();
	};
	if (e->matches(QKeySequence::Copy))
		return copy();
	if (e->matches(QKeySequence::SelectAll) && n > 0)
	{
		_from = 0;
		_to = n - 1;
		viewport()->update();
		return;
	}
	const qint64 at = _to < 0 ? top() : _to;
	switch (e->key())
	{
		case Qt::Key_Up: return move(_to < 0 ? at : at - 1);
		case Qt::Key_Down: return move(_to < 0 ? at : at + 1);
		case Qt::Key_Home: return move(0);
		case Qt::Key_End: return move(n - 1);
		case Qt::Key_PageUp: return page(-1);
		case Qt::Key_PageDown: return page(1);
		case Qt::Key_Left: horizontalScrollBar()->triggerAction(QAbstractSlider::SliderSingleStepSub); return;
		case Qt::Key_Right: horizontalScrollBar()->triggerAction(QAbstractSlider::SliderSingleStepAdd); return;
		case Qt::Key_Return:
		case Qt::Key_Enter:
			if (_to >= 0 && rowClicked)
				rowClicked(_to);
			return;
		default: break;
	}
	e->ignore();
}

void Grid::contextMenuEvent(QContextMenuEvent* e)
{
	e->accept();
	const qint64 r = e->reason() == QContextMenuEvent::Mouse ? rowAt(e->pos().y()) : _to;
	QMenu m(this);
	m.setObjectName(QStringLiteral("LogRAMMenu"));
	QAction* pin = m.addAction(r >= 0 && pinned && pinned(r) ? unpinText : pinText, this, [this, r] { pinRow(r); });
	pin->setEnabled(r >= 0);
	m.addSeparator();
	m.addAction(copyText, this, [this] { copy(); })->setEnabled(_from >= 0);
	m.exec(e->globalPos());
}

// ---- a log with its matches ----

bool Session::togglePin(quint64 line, const QString& text)
{
	if (pinned.erase(line) > 0)
		return false;
	pinned[line] = text;
	return true;
}

void Session::clearMatches()
{
	matches.clear();
	remoteTexts.clear();
	findHits.clear();
	findCurrent = -1;
	secondary.clear();
	secondaryQuery.clear();
	secondaryTop = 0;
	resultsTop = 0;
	hasActive = false;
	if (remote)
	{
		remote->hasQuery = false;
		remote->matchCount = remote->returned = remote->lastReturnedLine = 0;
	}
}

void Session::removeMatchesFrom(quint64 line)
{
	const auto it = std::lower_bound(matches.begin(), matches.end(), line);
	for (auto i = it; i != matches.end(); ++i)
		remoteTexts.remove(*i);
	matches.erase(it, matches.end());
}

int Session::updateFind(const QString& text, bool sensitive, int preferred)
{
	findText = text;
	findCase = sensitive;
	findHits.clear();
	findCurrent = -1;
	if (text.isEmpty() || matches.empty())
		return 0;
	if (local)
		findHits = local->findIn(matches, text, sensitive);
	else
		for (size_t i = 0; i < matches.size(); ++i)
			if (remoteTexts.value(matches[i]).contains(text, sensitive ? Qt::CaseSensitive : Qt::CaseInsensitive))
				findHits.push_back(static_cast<int>(i));
	if (findHits.empty())
		return 0;
	auto it = std::lower_bound(findHits.begin(), findHits.end(), preferred);
	if (preferred < 0 || it == findHits.end() || *it != preferred)
		it = std::lower_bound(findHits.begin(), findHits.end(), static_cast<int>(resultsTop));
	findCurrent = it == findHits.end() ? 0 : static_cast<int>(it - findHits.begin());
	return static_cast<int>(findHits.size());
}

// ---- the workspace ----

Viewer::Viewer(QString settingsPath, QString workerDir) : _settingsPath(std::move(settingsPath)), _workerDir(std::move(workerDir))
{
	setObjectName(QStringLiteral("LogRAMWorkspace"));
	setAutoFillBackground(true);
	setFocusPolicy(Qt::StrongFocus);
	_settings.load(_settingsPath);
	build();
	translate();
	makeIcons();
	setControls();
	documentStatus();
	_timer.setInterval(100);
	connect(&_timer, &QTimer::timeout, this, [this] { tick(); });
	_timer.start();
	_findDelay.setSingleShot(true);
	_findDelay.setInterval(120);
	connect(&_findDelay, &QTimer::timeout, this, [this] { runFind(false); });
}

Viewer::~Viewer()
{
	if (_cancelFlag)
		*_cancelFlag = true;
	if (_thread.joinable())
		_thread.join();
	for (const SessionPtr& s : _sessions)
		if (s->remote && s->remote->session)
			s->remote->session->shutdown();
	if (_remoteSession)
		_remoteSession->shutdown();
	_settings.save(_settingsPath);
}

QString Viewer::L(const char* zh, const char* en) const { return QString::fromUtf8(_settings.language == QLatin1String("en") ? en : zh); }
bool Viewer::dark() const { return nplx::darkTheme(); }

void Viewer::build()
{
	auto* root = new QVBoxLayout(this);
	root->setContentsMargins(0, 0, 0, 0);
	root->setSpacing(0);
	_split = new QSplitter(Qt::Vertical, this);
	root->addWidget(_split, 1);

	_source = new Grid(_split);
	_source->setObjectName(QStringLiteral("source"));
	auto* lower = new QWidget(_split);
	auto* lowerBox = new QVBoxLayout(lower);
	lowerBox->setContentsMargins(0, 0, 0, 0);
	lowerBox->setSpacing(0);
	_split->setChildrenCollapsible(false);

	auto* bar = new QWidget(lower);
	auto* h = new QHBoxLayout(bar);
	h->setContentsMargins(4, 3, 4, 3);
	h->setSpacing(3);
	_query = new QComboBox(bar);
	_query->setObjectName(QStringLiteral("query"));
	_query->setEditable(true);
	_query->setInsertPolicy(QComboBox::NoInsert);
	_query->setCompleter(nullptr);
	_query->addItems(_settings.searchHistory);
	_query->setCurrentIndex(-1);
	_query->setMinimumWidth(120);
	h->addWidget(_query, 1);
	const auto button = [&](const char* name, bool checkable, std::function<void()> fn) {
		auto* b = new QToolButton(bar);
		b->setObjectName(QString::fromLatin1(name));
		b->setAutoRaise(true);
		b->setCheckable(checkable);
		b->setFocusPolicy(Qt::NoFocus);
		h->addWidget(b);
		if (fn)
			connect(b, &QToolButton::clicked, this, fn);
		return b;
	};
	_search = button("search", false, [this] { search(); });
	_cancel = button("cancel", false, [this] { cancelOperation(); });
	h->addSpacing(8);
	_regex = button("regex", true, {});
	_case = button("case", true, {});
	_advanced = button("advanced", false, [this] { advanced(); });
	h->addSpacing(8);
	_refresh = button("refresh", false, [this] {
		if (_current)
			reload(_current->encoding());
	});
	_live = button("live", true, [this] {
		if (_current)
			_current->live = _live->isChecked();
		translate();
	});
	_ssh = button("ssh", false, [this] { openSsh(false); });
	h->addSpacing(8);
	_lineLabel = new QLabel(bar);
	h->addWidget(_lineLabel);
	_line = new QLineEdit(QStringLiteral("1"), bar);
	_line->setObjectName(QStringLiteral("line"));
	_line->setFixedWidth(90);
	h->addWidget(_line);
	_go = button("go", false, [this] { goToLine(); });
	h->addSpacing(8);
	_previous = button("previous", false, [this] { navigate(-1); });
	_next = button("next", false, [this] { navigate(1); });
	_export = button("export", false, [this] { exportResults(); });
	lowerBox->addWidget(bar);

	_resultsSplit = new QSplitter(Qt::Horizontal, lower);
	_resultsSplit->setChildrenCollapsible(false);
	lowerBox->addWidget(_resultsSplit, 1);
	_results = new Grid(_resultsSplit);
	_results->setObjectName(QStringLiteral("results"));
	_sidePane = new QWidget(_resultsSplit);
	auto* sideBox = new QVBoxLayout(_sidePane);
	sideBox->setContentsMargins(0, 0, 0, 0);
	sideBox->setSpacing(0);
	auto* sideBar = new QHBoxLayout;
	sideBar->setContentsMargins(4, 2, 4, 2);
	const auto tab = [&](const char* name) {
		auto* b = new QToolButton(_sidePane);
		b->setObjectName(QString::fromLatin1(name));
		b->setAutoRaise(true);
		b->setFocusPolicy(Qt::NoFocus);
		return b;
	};
	_pinnedTab = tab("pinnedTab");
	_pinnedTab->setCheckable(true);
	_secondaryTab = tab("secondaryTab");
	_secondaryTab->setCheckable(true);
	_sideClear = tab("sideClear");
	sideBar->addWidget(_pinnedTab);
	sideBar->addWidget(_secondaryTab);
	sideBar->addStretch(1);
	sideBar->addWidget(_sideClear);
	sideBox->addLayout(sideBar);
	_side = new Grid(_sidePane);
	_side->setObjectName(QStringLiteral("side"));
	sideBox->addWidget(_side, 1);
	_sidePane->hide();
	_resultsSplit->setStretchFactor(0, 58);
	_resultsSplit->setStretchFactor(1, 42);

	_findBar = new QFrame(_results);
	_findBar->setObjectName(QStringLiteral("findBar"));
	static_cast<QFrame*>(_findBar)->setFrameShape(QFrame::StyledPanel);
	_findBar->setAutoFillBackground(true);
	auto* f = new QHBoxLayout(_findBar);
	f->setContentsMargins(4, 3, 4, 3);
	f->setSpacing(2);
	_findInput = new QLineEdit(_findBar);
	_findInput->setObjectName(QStringLiteral("findInput"));
	_findInput->setMinimumWidth(140);
	f->addWidget(_findInput);
	const auto findButton = [&](const char* name, const QString& text) {
		auto* b = new QToolButton(_findBar);
		b->setObjectName(QString::fromLatin1(name));
		b->setText(text);
		b->setFocusPolicy(Qt::NoFocus);
		return b;
	};
	_findCase = findButton("findCase", QStringLiteral("Aa"));
	_findCase->setCheckable(true);
	_findCount = new QLabel(_findBar);
	_findCount->setObjectName(QStringLiteral("findCount"));
	_findCount->setMinimumWidth(56);
	_findCount->setAlignment(Qt::AlignCenter);
	_findPrev = findButton("findPrev", QStringLiteral("↑"));
	_findNext = findButton("findNext", QStringLiteral("↓"));
	_findAll = findButton("findAll", {});
	_findClose = findButton("findClose", QStringLiteral("×"));
	for (QWidget* w : std::initializer_list<QWidget*> { _findCase, _findCount, _findPrev, _findNext, _findAll, _findClose })
		f->addWidget(w);
	_findBar->hide();

	auto* bottom = new QWidget(this);
	auto* sb = new QHBoxLayout(bottom);
	sb->setContentsMargins(6, 2, 6, 2);
	_status = new QLabel(bottom);
	_status->setObjectName(QStringLiteral("status"));
	_status->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
	_count = new QLabel(bottom);
	_count->setObjectName(QStringLiteral("count"));
	_encoding = new QToolButton(bottom);
	_encoding->setObjectName(QStringLiteral("encoding"));
	_encoding->setAutoRaise(true);
	_encoding->setFocusPolicy(Qt::NoFocus);
	_encoding->setPopupMode(QToolButton::InstantPopup);
	auto* menu = new QMenu(_encoding);
	menu->addAction(QStringLiteral("UTF-8"), this, [this] { reload(Encoding::Utf8); });
	menu->addAction(QStringLiteral("GBK"), this, [this] { reload(Encoding::Gbk); });
	_encoding->setMenu(menu);
	_progress = new QProgressBar(bottom);
	_progress->setObjectName(QStringLiteral("progress"));
	_progress->setRange(0, 100);
	_progress->setTextVisible(false);
	_progress->setFixedSize(95, 12);
	sb->addWidget(_status, 1);
	sb->addWidget(_count);
	sb->addWidget(_encoding);
	sb->addWidget(_progress);
	root->addWidget(bottom);
	_split->setSizes({ 500, 500 });

	// what the grids show
	const auto pinColorBack = [](const QColor& d, const QColor& l) { return nplx::darkTheme() ? d : l; };
	_source->count = [this] { return _current ? static_cast<qint64>(_current->lineCount()) : 0; };
	_source->number = [](qint64 r) { return r + 1; };
	_source->rowText = [this](qint64 r) { return _current ? _current->sourceText(static_cast<quint64>(r), kShown) : QString(); };
	_source->pinned = [this](qint64 r) { return _current && _current->pinned.count(static_cast<quint64>(r)) > 0; };
	_source->back = [this, pinColorBack](qint64 r) { return r == _highlighted ? pinColorBack(QColor(75, 65, 20), QColor(255, 245, 185)) : QColor(); };
	_source->numberClicked = _source->pinRow = [this](qint64 r) {
		if (_current && _current->hasLine(static_cast<quint64>(r)))
			togglePin(static_cast<quint64>(r), _current->sourceText(static_cast<quint64>(r)));
	};
	_source->scrolled = [this] {
		if (_current && !_updating)
			_current->sourceTop = _source->top();
		ensurePage();
	};
	_results->count = [this] { return _current ? static_cast<qint64>(_current->totalMatches()) : 0; };
	_results->number = [this](qint64 r) {
		return _current && static_cast<size_t>(r) < _current->matches.size() ? static_cast<qint64>(_current->matches[static_cast<size_t>(r)]) + 1 : 0;
	};
	_results->rowText = [this](qint64 r) {
		return _current && static_cast<size_t>(r) < _current->matches.size() ? _current->resultText(static_cast<size_t>(r), kShown) : QStringLiteral("…");
	};
	_results->pinned = [this](qint64 r) {
		return _current && static_cast<size_t>(r) < _current->matches.size() && _current->pinned.count(_current->matches[static_cast<size_t>(r)]) > 0;
	};
	_results->back = [this, pinColorBack](qint64 r) {
		if (!_current || !_current->findOpen || _current->findCurrent < 0 || static_cast<size_t>(_current->findCurrent) >= _current->findHits.size())
			return QColor();
		return _current->findHits[static_cast<size_t>(_current->findCurrent)] == r ? pinColorBack(QColor(45, 78, 102), QColor(207, 232, 247)) : QColor();
	};
	_results->numberClicked = _results->pinRow = [this](qint64 r) {
		if (_current && static_cast<size_t>(r) < _current->matches.size())
			togglePin(_current->matches[static_cast<size_t>(r)], _current->resultText(static_cast<size_t>(r)));
	};
	_results->rowClicked = [this](qint64 r) { showMatch(static_cast<int>(r)); };
	_results->scrolled = [this] {
		if (_current && !_updating)
			_current->resultsTop = _results->top();
		needResults();
	};
	const auto sideItem = [this](qint64 r) -> PinnedLine {
		if (!_current)
			return {};
		if (_current->sidePinned)
		{
			if (static_cast<size_t>(r) >= _current->pinned.size())
				return {};
			auto it = _current->pinned.begin();
			std::advance(it, r);
			return { it->first, it->second };
		}
		return static_cast<size_t>(r) < _current->secondary.size() ? _current->secondary[static_cast<size_t>(r)] : PinnedLine {};
	};
	_side->count = [this] { return _current ? static_cast<qint64>(_current->sidePinned ? _current->pinned.size() : _current->secondary.size()) : 0; };
	_side->number = [sideItem](qint64 r) { return static_cast<qint64>(sideItem(r).line) + 1; };
	_side->rowText = [sideItem](qint64 r) { return sideItem(r).text; };
	_side->pinned = [this, sideItem](qint64 r) { return _current && _current->pinned.count(sideItem(r).line) > 0; };
	_side->numberClicked = _side->pinRow = [this, sideItem](qint64 r) {
		const PinnedLine i = sideItem(r);
		const bool wasPinned = _current->sidePinned;
		togglePin(i.line, i.text);
		if (!wasPinned && !_current->secondary.empty()) // stay in the found lines
		{
			_current->sidePinned = false;
			updateSide();
		}
	};
	_side->rowClicked = [this, sideItem](qint64 r) { jumpTo(sideItem(r).line); };
	_side->scrolled = [this] {
		if (_current && !_updating)
			(_current->sidePinned ? _current->pinnedTop : _current->secondaryTop) = _side->top();
	};

	connect(_query->lineEdit(), &QLineEdit::returnPressed, this, [this] { search(); });
	connect(_line, &QLineEdit::returnPressed, this, [this] { goToLine(); });
	connect(_pinnedTab, &QToolButton::clicked, this, [this] {
		if (_current)
			_current->sidePinned = true;
		updateSide();
	});
	connect(_secondaryTab, &QToolButton::clicked, this, [this] {
		if (_current)
			_current->sidePinned = false;
		updateSide();
	});
	connect(_sideClear, &QToolButton::clicked, this, [this] {
		if (!_current)
			return;
		if (_current->sidePinned)
			_current->pinned.clear();
		else
		{
			_current->secondary.clear();
			_current->secondaryQuery.clear();
		}
		updateSide();
		updatePages();
	});
	connect(_findInput, &QLineEdit::textChanged, this, [this] {
		if (_updating || !_current)
			return;
		if (_current->matches.size() > 5000 && !_findInput->text().isEmpty())
			_findDelay.start();
		else
			runFind(false);
	});
	connect(_findCase, &QToolButton::toggled, this, [this] {
		if (!_updating && _current)
			runFind(false);
	});
	connect(_findPrev, &QToolButton::clicked, this, [this] { navigateFind(-1); });
	connect(_findNext, &QToolButton::clicked, this, [this] { navigateFind(1); });
	connect(_findAll, &QToolButton::clicked, this, [this] { findAll(); });
	connect(_findClose, &QToolButton::clicked, this, [this] { closeFind(); });
	_findInput->installEventFilter(this);
	_results->installEventFilter(this);
}

void Viewer::translate()
{
	const auto name = [](QToolButton* b, const QString& text, const QString& tip) {
		b->setText(text);
		b->setToolTip(tip);
		b->setAccessibleName(tip);
	};
	name(_search, L("搜索", "Search"), L("开始搜索（Enter / Ctrl+F）", "Search (Enter / Ctrl+F)"));
	name(_cancel, L("取消", "Cancel"), L("取消当前操作（Esc）", "Cancel current operation (Esc)"));
	name(_regex, QStringLiteral(".*"), L("正则表达式", "Regular expression"));
	name(_case, QStringLiteral("Aa"), L("区分大小写", "Match case"));
	name(_advanced, L("高级", "Adv"), L("高级搜索：自定义包含/排除关键词", "Advanced search: custom include/exclude keywords"));
	name(_refresh, L("刷新", "Refresh"), L("重新读取当前文件", "Reload current file"));
	name(_live, L("实时", "Live"), _live->isChecked() ? L("停止实时刷新", "Stop live refresh") : L("实时增量刷新当前文件", "Incrementally refresh the current file"));
	name(_ssh, QStringLiteral("SSH"), L("打开 SSH 日志", "Open SSH log"));
	name(_go, L("跳转", "Go"), L("跳转到指定行（Ctrl+G）", "Go to line (Ctrl+G)"));
	name(_previous, L("上一结果", "Previous"), L("上一结果（Shift+F3）", "Previous result (Shift+F3)"));
	name(_next, L("下一结果", "Next"), L("下一结果（F3）", "Next result (F3)"));
	name(_export, L("导出", "Export"), L("导出搜索结果", "Export search results"));
	_lineLabel->setText(L("行号", "Line"));
	_query->setToolTip(L("关键词、正则或 in(...);notin(...)，Enter 搜索", "Text, regex or in(...);notin(...); Enter to search"));
	_query->lineEdit()->setPlaceholderText(L("搜索文本或正则", "Search text or regex"));
	for (Grid* g : { _source, _results, _side })
	{
		g->setWindowTitle(L("行号", "Line")); // the header of the first column
		g->copyText = L("复制", "Copy");
		g->pinText = L("固定此行", "Pin line");
		g->unpinText = L("取消固定", "Unpin line");
	}
	_source->header = L("原文 / 上下文", "Source / context");
	_results->header = L("搜索结果", "Search results");
	_findInput->setPlaceholderText(L("在搜索结果中查找", "Find in results"));
	name(_findCase, QStringLiteral("Aa"), L("区分大小写", "Match case"));
	name(_findPrev, QStringLiteral("↑"), L("上一个匹配（Shift+Enter）", "Previous match (Shift+Enter)"));
	name(_findNext, QStringLiteral("↓"), L("下一个匹配（Enter）", "Next match (Enter)"));
	name(_findAll, L("全部", "All"), L("在右侧显示全部匹配行", "Show all matches in right pane"));
	name(_findClose, QStringLiteral("×"), L("关闭查找（Esc）", "Close find (Esc)"));
	_sideClear->setText(L("清空", "Clear"));
	updateSide();
	updateFindUi();
	updatePages();
}

// the line icons of the plugin kit (the original draws its own)
void Viewer::makeIcons()
{
	const std::pair<QToolButton*, const char*> icons[] = { { _search, "search" }, { _cancel, "stop" }, { _refresh, "refresh" }, { _live, "last" }, { _go, "arrow_right" },
		{ _previous, "chevron_up" }, { _next, "chevron_down" }, { _export, "upload" } };
	for (const auto& [button, name] : icons)
	{
		button->setIcon(nplx::icon(QLatin1String(name)));
		button->setIconSize(QSize(20, 20));
		button->setToolButtonStyle(Qt::ToolButtonIconOnly);
	}
}

void Viewer::changeEvent(QEvent* e)
{
	QWidget::changeEvent(e);
	if ((e->type() == QEvent::PaletteChange || e->type() == QEvent::StyleChange) && _export)
		makeIcons();
}

void Viewer::setChinese(bool chinese)
{
	_settings.language = chinese ? QStringLiteral("zh") : QStringLiteral("en");
	translate();
	documentStatus();
}

// ---- keys: nothing of what is typed here reaches the editor behind ----

bool Viewer::inResults() const
{
	const QWidget* w = window()->focusWidget();
	return w && _resultsSplit->isAncestorOf(w);
}

bool Viewer::handleKey(QKeyEvent* e, bool run)
{
	const auto mods = e->modifiers() & ~Qt::KeypadModifier;
	const bool findKeys = !_busy && _current && _current->findOpen && !_current->findHits.empty() && inResults();
	if (mods == Qt::ControlModifier && e->key() == Qt::Key_F)
	{
		if (run)
		{
			if (inResults())
				openFind();
			else
				focusQuery();
		}
	}
	else if (mods == Qt::ControlModifier && e->key() == Qt::Key_G)
	{
		if (run)
		{
			_line->setFocus();
			_line->selectAll();
		}
	}
	else if ((mods == Qt::NoModifier || mods == Qt::ShiftModifier) && e->key() == Qt::Key_F3)
	{
		const int d = mods == Qt::ShiftModifier ? -1 : 1;
		if (run && !_busy)
		{
			if (findKeys)
				navigateFind(d);
			else
				navigate(d);
		}
	}
	else if (mods == Qt::NoModifier && e->key() == Qt::Key_Escape)
	{
		if (run)
		{
			if (!_busy && _current && _current->findOpen && inResults())
				closeFind();
			else
				cancelOperation();
		}
	}
	else if (mods == Qt::ControlModifier && (e->key() == Qt::Key_C || e->key() == Qt::Key_A))
		return false; // the widget with the focus has them
	else
		return false;
	return true;
}

bool Viewer::event(QEvent* e)
{
	switch (e->type())
	{
		case QEvent::ShortcutOverride:
		{
			auto* k = static_cast<QKeyEvent*>(e);
			if (handleKey(k, false) || k->matches(QKeySequence::Copy) || k->matches(QKeySequence::SelectAll))
			{
				e->accept();
				return true;
			}
			break;
		}
		case QEvent::MouseButtonPress:
		case QEvent::MouseButtonRelease:
		case QEvent::MouseButtonDblClick:
		case QEvent::MouseMove:
		case QEvent::Wheel:
		case QEvent::ContextMenu:
			e->accept();
			return true;
		default: break;
	}
	return QWidget::event(e);
}

void Viewer::keyPressEvent(QKeyEvent* e)
{
	handleKey(e, true);
	e->accept();
}

bool Viewer::eventFilter(QObject* o, QEvent* e)
{
	if (o == _results && e->type() == QEvent::Resize)
		QMetaObject::invokeMethod(this, [this] { placeFind(); }, Qt::QueuedConnection);
	if (o == _findInput && e->type() == QEvent::KeyPress)
	{
		auto* k = static_cast<QKeyEvent*>(e);
		if (k->key() == Qt::Key_Return || k->key() == Qt::Key_Enter)
		{
			if (!_busy)
				navigateFind(k->modifiers() & Qt::ShiftModifier ? -1 : 1);
			return true;
		}
	}
	return QWidget::eventFilter(o, e);
}

void Viewer::focusQuery()
{
	_query->setFocus();
	_query->lineEdit()->selectAll();
}

// ---- operations ----

bool Viewer::begin(const QString& s, bool background)
{
	if (_busy)
		return false;
	_busy = true;
	_background = background;
	_percent = 0;
	_cancelFlag = std::make_shared<std::atomic_bool>(false);
	if (!s.isEmpty())
		status(s);
	if (!background)
		setControls();
	return true;
}

void Viewer::finish(const QString& err, bool cancelled, const QString& s)
{
	_busy = false;
	const bool background = std::exchange(_background, false);
	_remoteSession.reset();
	_remoteId = 0;
	setControls();
	updatePages();
	if (cancelled)
		status(L("已取消，保留已返回的结果", "Cancelled; returned matches retained"));
	else if (!err.isEmpty() && background)
		status(err);
	else if (!err.isEmpty())
		error(err);
	else if (!s.isEmpty())
		status(s);
	if (!_busy)
		if (const std::function<void()> fn = std::exchange(_queued, {}))
			fn();
}

void Viewer::whenFree(std::function<void()> fn)
{
	if (_busy)
		_queued = std::move(fn);
	else
		fn();
}

Progress Viewer::progressTo()
{
	return [this](quint64 done, quint64 total) { _percent = total == 0 ? 0 : static_cast<int>(100 * done / total); };
}

void Viewer::cancelOperation()
{
	if (!_busy)
		return;
	if (_cancelFlag)
		*_cancelFlag = true;
	if (_remoteSession)
		_remoteSession->cancel(_remoteId);
}

void Viewer::runLocal(std::function<void(const std::atomic_bool&)> work, std::function<void(const QString&, bool)> done)
{
	if (_thread.joinable())
		_thread.join();
	const std::shared_ptr<std::atomic_bool> flag = _cancelFlag;
	_thread = std::thread([this, flag, work = std::move(work), done = std::move(done)] {
		QString err;
		bool cancelled = false;
		try
		{
			work(*flag);
		}
		catch (const Cancelled&)
		{
			cancelled = true;
		}
		catch (const QString& e)
		{
			err = e;
		}
		catch (const std::exception& e)
		{
			err = QString::fromUtf8(e.what());
		}
		QMetaObject::invokeMethod(this, [done, err, cancelled] { done(err, cancelled); }, Qt::QueuedConnection);
	});
}

void Viewer::setControls()
{
	const bool free = (!_busy || _background) && !_dialog;
	const bool ready = free && _current;
	_ssh->setEnabled(free);
	for (QWidget* w : std::initializer_list<QWidget*> { _refresh, _live, _search, _regex, _case, _advanced, _encoding, _go, _line })
		w->setEnabled(ready);
	_query->setEnabled(_current != nullptr); // it keeps the focus while it searches
	const bool matches = _current && !_current->matches.empty();
	_export->setEnabled(free && matches);
	_previous->setEnabled(matches);
	_next->setEnabled(matches);
	_cancel->setEnabled(_busy && !_background);
	_progress->setVisible(_busy && !_background);
	_progress->setValue(0);
	_encoding->setText(_current && _current->encoding() == Encoding::Gbk ? QStringLiteral("GBK") : QStringLiteral("UTF-8"));
	updateFindUi();
}

void Viewer::status(const QString& s)
{
	_documentStatus = false;
	_status->setText(s);
	_status->setToolTip(s);
}

void Viewer::error(const QString& s)
{
	status(s);
	nplx::post([s] { nplx::messageBox("LogRAM", s.toStdString(), true); });
}

void Viewer::documentStatus()
{
	QString s;
	const auto mb = [](double bytes) { return QLocale(QLocale::English).toString(bytes / 1048576.0, 'f', 1); };
	if (!_current)
		s = L("打开日志开始查看", "Open a log to begin");
	else if (_current->local)
		s = QStringLiteral("%1 | %2 | %3 MB").arg(QFileInfo(_current->path()).fileName(), encodingName(_current->encoding()), mb(static_cast<double>(_current->local->memory())));
	else
	{
		const SshLog& r = *_current->remote;
		s = QStringLiteral("%1 (%2) | %3 | SSH: Python v%4 | ").arg(QFileInfo(r.target.path).fileName(), r.target.host, encodingName(r.encoding), r.session->version());
		s += r.session->freeMemory() < 0 ? L("无法获取远程内存", "Remote memory unavailable")
										 : L("远程可用 %1 MB · 占用 %2 MB", "Free %1 MB · Worker %2 MB")
											   .arg(mb(static_cast<double>(r.session->freeMemory())), mb(static_cast<double>(r.session->workerMemory())));
	}
	status(s);
	_documentStatus = true;
}

void Viewer::updatePages()
{
	const quint64 lines = _current ? _current->lineCount() : 0, matches = _current ? _current->matches.size() : 0, total = _current ? _current->totalMatches() : 0;
	const bool was = std::exchange(_updating, true);
	_source->setTop(_current ? _current->sourceTop : 0);
	_results->setTop(_current ? _current->resultsTop : 0);
	_updating = was;
	_count->setText(total > matches
			? L("%1 行 | 已回传 %2 / %3 条结果", "%1 lines | %2 / %3 matches").arg(number(lines), number(matches), number(total))
			: L("%1 行 | %2 条结果", "%1 lines | %2 matches").arg(number(lines), number(matches)));
	ensurePage();
}

void Viewer::tick()
{
	if (_busy && !_background)
	{
		_progress->setValue(_percent);
		updatePages();
		return;
	}
	if (_busy || _dialog || !_current || !isVisible())
		return;
	++_ticks;
	if (_current->local)
	{
		if (_current->live && _ticks % 3 == 0)
			refreshLive();
	}
	else if (_current->live ? _ticks % 10 == 0 : _ticks % 20 == 0)
		refreshRemote();
}

// ---- logs ----

Viewer::SessionPtr Viewer::find(const QString& path) const
{
	for (const SessionPtr& s : _sessions)
		if (s->path() == path)
			return s;
	return {};
}

void Viewer::rememberControls()
{
	if (!_current)
		return;
	_current->queryText = _query->currentText();
	_current->regex = _regex->isChecked();
	_current->caseSensitive = _case->isChecked();
}

void Viewer::select(const SessionPtr& s)
{
	rememberControls();
	_current = s;
	_highlighted = -1;
	_selectedMatch = -1;
	_updating = true;
	_query->setCurrentText(s ? s->queryText : QString());
	_regex->setChecked(s && s->regex);
	_case->setChecked(s && s->caseSensitive);
	_live->setChecked(s && s->live);
	_findDelay.stop();
	_findInput->setText(s ? s->findText : QString());
	_findCase->setChecked(s && s->findCase);
	_findBar->setVisible(s && s->findOpen);
	_updating = false;
	_source->clearSelection();
	_results->clearSelection();
	placeFind();
	updateSide();
	updatePages();
	setControls();
	documentStatus();
}

void Viewer::replaceSession(const SessionPtr& old, const SessionPtr& now)
{
	const auto it = std::find(_sessions.begin(), _sessions.end(), old);
	if (it == _sessions.end())
		_sessions.push_back(now);
	else
	{
		now->queryText = old->queryText;
		now->regex = old->regex;
		now->caseSensitive = old->caseSensitive;
		now->live = old->live;
		now->sourceTop = old->sourceTop;
		for (const auto& [line, text] : old->pinned)
			if (line < now->lineCount())
				now->pinned[line] = now->local ? now->local->line(line) : text;
		*it = now;
	}
	_current.reset(); // its controls are in "now" already
	select(now);
}

void Viewer::openPath(const QString& path)
{
	if (const SessionPtr s = find(path))
	{
		if (s != _current && _busy && !_background)
			return whenFree([this, path] { openPath(path); });
		if (s != _current)
			select(s);
		return;
	}
	if (_busy)
		return whenFree([this, path] { openPath(path); });
	SshTarget t;
	if (SshTarget::parse(path, t))
		loadRemote(t, Encoding::Utf8, {});
	else
		loadLocal(path, Encoding::Utf8, {});
}

void Viewer::reload(Encoding e)
{
	if (!_current)
		return;
	rememberControls();
	const SessionPtr s = _current;
	whenFree([this, s, e] {
		if (_current != s)
			return;
		if (s->local)
			loadLocal(s->path(), e, s);
		else
			loadRemote(s->remote->target, e, s);
	});
}

void Viewer::loadLocal(const QString& path, Encoding e, const SessionPtr& replaces)
{
	if (!begin(replaces ? L("正在重新加载…", "Reloading…") : L("正在加载日志…", "Loading log…")))
		return;
	auto log = std::make_shared<LocalLog>(path, e);
	runLocal([log, progress = progressTo()](const std::atomic_bool& c) { log->open(c, progress); },
		[this, log, replaces](const QString& err, bool cancelled) {
			const bool wanted = !replaces || std::find(_sessions.begin(), _sessions.end(), replaces) != _sessions.end();
			if (err.isEmpty() && !cancelled && wanted)
			{
				auto s = std::make_shared<Session>();
				s->local = log;
				replaceSession(replaces, s);
			}
			finish(err, cancelled);
			if (err.isEmpty() && !cancelled && !_busy)
				documentStatus();
		});
}

void Viewer::loadRemote(const SshTarget& t, Encoding e, const SessionPtr& replaces)
{
	if (!begin(replaces ? L("正在重新加载…", "Reloading…") : L("正在加载日志…", "Loading log…")))
		return;
	auto log = std::make_shared<SshLog>();
	log->target = t;
	log->encoding = e;
	log->session = std::make_shared<SshSession>(_workerDir);
	_remoteSession = log->session;
	const std::weak_ptr<SshLog> weak = log;
	log->session->connectTo(t.host, [this, log, replaces](const QString& err) {
		if (!err.isEmpty() || *_cancelFlag)
			return QMetaObject::invokeMethod(this, [this, log, err] {
				log->session->shutdown();
				finish(err, err.isEmpty());
			}, Qt::QueuedConnection), void();
		log->open([this, log, replaces](const QString& e2, bool cancelled) {
			if (e2.isEmpty() && !cancelled)
				return remoteReady(log, replaces);
			QMetaObject::invokeMethod(this, [this, log, e2, cancelled] {
				log->session->shutdown();
				finish(e2, cancelled);
			}, Qt::QueuedConnection);
		}, &_remoteId);
	});
}

// in an operation, with the log open
void Viewer::remoteReady(const std::shared_ptr<SshLog>& log, const SessionPtr& replaces)
{
	auto s = std::make_shared<Session>();
	s->remote = log;
	const quint64 start = replaces ? static_cast<quint64>(replaces->sourceTop) : 0;
	fetchPage(s, start, [this, s, replaces] {
		replaceSession(replaces, s);
		finish({}, false);
		documentStatus();
	});
}

void Viewer::openSsh(bool returnIfCancelled)
{
	if (_dialog)
		return;
	if (_busy)
		return whenFree([this, returnIfCancelled] { openSsh(returnIfCancelled); });
	_dialog = true;
	setControls();
	SshDialog d(_workerDir, _settings.language != QLatin1String("en"), window());
	const bool ok = d.exec() == QDialog::Accepted && d.log();
	_dialog = false;
	setControls();
	if (!ok)
	{
		if (returnIfCancelled && !_current && hideRequested)
			hideRequested();
		return;
	}
	const std::shared_ptr<SshLog> log = d.log();
	const QString uri = log->target.uri();
	const QString title = QStringLiteral("%1 (%2)").arg(QFileInfo(log->target.path).fileName(), log->target.host);
	const SessionPtr old = find(uri);
	if (old && old->remote->session->connected())
	{
		log->session->shutdown();
		select(old);
	}
	else if (begin(L("正在加载日志…", "Loading log…")))
	{
		_remoteSession = log->session;
		remoteReady(log, old);
	}
	if (sshOpened)
		sshOpened(uri, title);
}

void Viewer::closePath(const QString& path)
{
	const SessionPtr s = find(path);
	if (!s)
		return;
	if (s == _current)
		cancelOperation();
	_sessions.erase(std::find(_sessions.begin(), _sessions.end(), s));
	if (s == _current)
	{
		_current.reset();
		select({});
	}
}

void Viewer::closeAll()
{
	_queued = {};
	cancelOperation();
	_sessions.clear();
	_current.reset();
	select({});
}

void Viewer::fetchPage(const SessionPtr& s, quint64 start, std::function<void()> then)
{
	const quint64 total = s->lineCount();
	if (total == 0)
		return then();
	start = std::min(start, total - 1);
	const int lines = std::clamp(_source->rows() * 2, 100, 500);
	s->remote->session->request(QStringLiteral("read"), { { QStringLiteral("startLine"), static_cast<qint64>(start + 1) }, { QStringLiteral("maxLines"), lines } },
		[this, s, start, lines, then](const QJsonObject& o, const QString& err, bool) {
			if (err.isEmpty())
			{
				s->page.clear();
				const QJsonArray a = o.value(QLatin1String("lines")).toArray();
				quint64 last = start;
				for (const QJsonValue& v : a)
				{
					last = static_cast<quint64>(v.toObject().value(QLatin1String("lineNumber")).toInteger());
					s->page[last - 1] = v.toObject().value(QLatin1String("text")).toString();
				}
				s->pageStart = start;
				s->pageEnd = std::max<quint64>(last, start + (a.size() < lines && last < s->lineCount() ? 0 : static_cast<quint64>(lines)));
			}
			else if (s == _current)
				status(err);
			then();
		});
}

void Viewer::ensurePage()
{
	if (!_current || !_current->remote || _pageRunning || !_current->remote->session->connected())
		return;
	const SessionPtr s = _current;
	const quint64 first = static_cast<quint64>(_source->top());
	const quint64 last = std::min(s->lineCount(), first + static_cast<quint64>(_source->rows()));
	if (last == 0 || (first >= s->pageStart && last <= s->pageEnd))
		return;
	_pageRunning = true;
	fetchPage(s, first, [this, s, first] {
		_pageRunning = false;
		if (s != _current)
			return ensurePage();
		_source->refresh();
		if (static_cast<quint64>(_source->top()) != first) // scrolled on meanwhile
			ensurePage();
	});
}

// ---- search ----

void Viewer::takeResults(const SessionPtr& s, const QJsonObject& o)
{
	const QJsonArray a = o.value(QLatin1String("results")).toArray();
	for (const QJsonValue& v : a)
	{
		const QJsonObject r = v.toObject();
		const quint64 line = static_cast<quint64>(r.value(QLatin1String("lineNumber")).toInteger());
		if (line == 0 || (!s->matches.empty() && s->matches.back() >= line - 1))
			continue;
		s->matches.push_back(line - 1);
		s->remoteTexts[line - 1] = r.value(QLatin1String("text")).toString();
		s->remote->lastReturnedLine = line;
	}
	s->remote->returned = s->matches.size();
}

void Viewer::search()
{
	if (!_current)
		return;
	if (_query->currentText().trimmed().isEmpty())
		return _query->setFocus();
	if (_busy)
	{
		if (_background)
			whenFree([this] { search(); });
		return;
	}
	rememberControls();
	const SessionPtr s = _current;
	const Query q = makeQuery(s->queryText, s->regex, s->caseSensitive);
	begin(L("正在搜索…", "Searching…"));
	s->clearMatches();
	_selectedMatch = -1;
	_highlighted = -1;
	updateSide();
	updatePages();
	auto watch = std::make_shared<QElapsedTimer>();
	watch->start();
	const auto done = [this, s, q, watch](const QString& err, bool cancelled) {
		QString text;
		const bool shown = s == _current;
		if (err.isEmpty() && !cancelled)
		{
			s->active = q;
			s->hasActive = true;
			_settings.remember(s->queryText);
			_settings.save(_settingsPath);
			const QString now = _query->currentText();
			_query->clear();
			_query->addItems(_settings.searchHistory);
			_query->setCurrentText(now);
			text = L("匹配 %1 行，用时 %2 秒", "%1 matches in %2s").arg(number(s->totalMatches())).arg(static_cast<double>(watch->elapsed()) / 1000.0, 0, 'f', 2);
		}
		if (shown && err.isEmpty() && !cancelled)
		{
			if (s->findOpen && !s->findText.isEmpty())
				runFind(false);
			if (!s->matches.empty())
				showMatch(0);
		}
		finish(err, cancelled, shown ? text : QString());
	};
	if (s->local)
	{
		const LocalLog::Batch batch = [this, s](std::vector<quint64>&& lines) {
			QMetaObject::invokeMethod(this, [s, l = std::move(lines)] { s->matches.insert(s->matches.end(), l.begin(), l.end()); }, Qt::QueuedConnection);
		};
		runLocal([log = s->local, q, batch, progress = progressTo()](const std::atomic_bool& c) { log->search(q, 0, c, batch, progress); }, done);
		return;
	}
	s->remote->query = q;
	_remoteSession = s->remote->session;
	_remoteId = _remoteSession->request(QStringLiteral("search"), s->remote->searchArguments(1, false),
		[s, done](const QJsonObject& o, const QString& err, bool cancelled) {
			if (err.isEmpty() && !cancelled)
			{
				SshLog& r = *s->remote;
				r.matchCount = static_cast<quint64>(o.value(QLatin1String("matchCount")).toInteger());
				r.lastLineMatched = o.value(QLatin1String("lastLineMatched")).toBool();
				r.searchedThrough = r.lineCount;
				r.hasQuery = true;
				takeResults(s, o);
			}
			done(err, cancelled);
		}, progressTo());
}

// the next part of the matches of a remote log: up to the shown ones, or all of them
void Viewer::needResults()
{
	if (!_current || !_current->remote || !_current->remote->hasMore() || _busy || _updating)
		return;
	if (_results->top() + 2 * _results->rows() < static_cast<qint64>(_current->matches.size()))
		return;
	loadMoreResults(false, {});
}

void Viewer::loadMoreResults(bool all, std::function<void()> then)
{
	const SessionPtr s = _current;
	if (!begin(all ? L("正在回传全部搜索结果…", "Loading all search results…") : L("正在加载更多搜索结果…", "Loading more search results…")))
		return;
	auto next = std::make_shared<std::function<void()>>();
	*next = [this, s, all, then, next] {
		SshLog& r = *s->remote;
		const bool enough = !all && _results->top() + _results->rows() < static_cast<qint64>(s->matches.size());
		if (s != _current || !r.hasMore() || enough)
		{
			QMetaObject::invokeMethod(this, [this, then, next, ok = s == _current && !r.hasMore()] {
				*next = {};
				finish({}, false);
				documentStatus();
				if (then && ok)
					then();
			}, Qt::QueuedConnection);
			return;
		}
		_percent = static_cast<int>(100 * r.returned / std::max<quint64>(1, r.matchCount));
		_remoteSession = r.session;
		_remoteId = r.session->request(QStringLiteral("search"), r.searchArguments(r.lastReturnedLine + 1, true),
			[this, s, next](const QJsonObject& o, QString err, bool cancelled) {
				const size_t before = s->matches.size();
				if (err.isEmpty() && !cancelled)
				{
					takeResults(s, o);
					if (s->matches.size() == before)
						err = L("远程日志的匹配结果已变化，请刷新后重新搜索。", "Remote matches changed. Refresh the log and search again.");
				}
				if (err.isEmpty() && !cancelled)
					return (*next)();
				QMetaObject::invokeMethod(this, [this, next, err, cancelled] {
					*next = {};
					finish(err, cancelled);
				}, Qt::QueuedConnection);
			});
	};
	(*next)();
}

void Viewer::exportResults()
{
	if (_busy || _dialog || !_current || _current->matches.empty())
		return;
	_dialog = true;
	const QString path = QFileDialog::getSaveFileName(window(), L("导出搜索结果", "Export search results"), QStringLiteral("LogRAM-results.txt"), QStringLiteral("UTF-8 text (*.txt)"));
	_dialog = false;
	if (path.isEmpty() || !_current)
		return;
	for (const SessionPtr& s : _sessions)
		if (s->local && QFileInfo(s->path()) == QFileInfo(path))
			return error(L("不能覆盖已打开的日志文件。", "Cannot overwrite an open source log."));
	const SessionPtr s = _current;
	begin(L("正在导出…", "Exporting…"));
	runLocal([s, path, progress = progressTo()](const std::atomic_bool& c) {
		QSaveFile f(path);
		if (!f.open(QIODevice::WriteOnly))
			throw f.errorString();
		for (size_t i = 0; i < s->matches.size(); ++i)
		{
			if ((i & 255) == 0)
			{
				if (c)
					throw Cancelled {};
				progress(i, s->matches.size());
			}
			f.write(QByteArray::number(s->matches[i] + 1) + '\t' + s->resultText(i).toUtf8() + '\n');
		}
		if (!f.commit())
			throw f.errorString();
	}, [this](const QString& err, bool cancelled) { finish(err, cancelled, L("导出完成", "Export complete")); });
}

void Viewer::advanced()
{
	if (_busy || _dialog || !_current)
		return;
	_dialog = true;
	AdvancedDialog d(_query->currentText(), _settings.language != QLatin1String("en"), window());
	const bool ok = d.exec() == QDialog::Accepted;
	_dialog = false;
	if (!ok || d.query().isEmpty() || !_current)
		return;
	_regex->setChecked(false);
	_query->setCurrentText(d.query());
	search();
}

void Viewer::showMatch(int i)
{
	if (!_current || i < 0 || static_cast<size_t>(i) >= _current->matches.size())
		return;
	_selectedMatch = i;
	if (i < _results->top() || i >= _results->top() + _results->rows())
		_current->resultsTop = i;
	_results->select(i);
	jumpTo(_current->matches[static_cast<size_t>(i)]);
}

void Viewer::jumpTo(quint64 line)
{
	if (!_current || line >= _current->lineCount())
		return;
	_highlighted = static_cast<qint64>(line);
	_current->sourceTop = std::max<qint64>(0, _highlighted - _source->rows() / 2);
	_line->setText(QString::number(line + 1));
	updatePages();
	_source->select(_highlighted);
}

void Viewer::navigate(int direction)
{
	if (!_current || _current->matches.empty())
		return;
	const int last = static_cast<int>(_current->matches.size()) - 1;
	showMatch(_selectedMatch < 0 ? (direction > 0 ? 0 : last) : std::clamp(_selectedMatch + direction, 0, last));
}

void Viewer::goToLine()
{
	if (!_current)
		return;
	bool ok = false;
	const quint64 line = _line->text().trimmed().toULongLong(&ok);
	if (!ok || line < 1 || line > _current->lineCount())
		return error(L("请输入日志范围内的行号。", "Enter a line number within this log."));
	_highlighted = static_cast<qint64>(line) - 1;
	_current->sourceTop = _highlighted;
	updatePages();
	_source->select(_highlighted);
	_source->setFocus();
}

// ---- follow ----

void Viewer::refreshLive()
{
	const SessionPtr s = _current;
	const QFileInfo fi(s->path());
	if (!fi.exists() || !fi.isReadable())
	{
		s->live = false;
		_live->setChecked(false);
		return status(QStringLiteral("%1: %2").arg(s->path(), L("文件不存在。", "The file does not exist.")));
	}
	if (static_cast<quint64>(fi.size()) == s->local->size())
		return;
	begin({}, true);
	auto a = std::make_shared<LocalLog::Append>();
	const bool follow = _source->top() + _source->rows() >= static_cast<qint64>(s->lineCount());
	runLocal([log = s->local, a](const std::atomic_bool& c) { *a = log->readAppended(c); },
		[this, s, a, follow](const QString& err, bool cancelled) {
			if (!err.isEmpty() || cancelled || a->truncated)
			{
				s->live = false;
				if (s == _current)
					_live->setChecked(false);
				finish(err, cancelled, a->truncated ? L("日志已截断，请刷新重新加载。", "Log truncated; refresh to reload.") : QString());
				return;
			}
			const quint64 first = a->oldLineCount > 0 ? a->oldLineCount - 1 : 0; // the last line may have grown
			try
			{
				s->local->commit(*a);
			}
			catch (const std::bad_alloc&)
			{
				s->live = false;
				return finish(L("内存不足，无法构造日志索引。", "Out of memory while building the log index."), false);
			}
			if (const auto it = s->pinned.find(first); it != s->pinned.end())
				it->second = s->local->line(first);
			if (follow)
				s->sourceTop = std::max<qint64>(0, static_cast<qint64>(s->lineCount()) - _source->rows());
			const auto end = [this, s](const QString& e, bool c) {
				finish(e, c);
				if (s == _current && e.isEmpty() && !_busy)
					documentStatus();
			};
			if (!s->hasActive)
				return end({}, false);
			auto found = std::make_shared<std::vector<quint64>>();
			runLocal([log = s->local, q = s->active, first, found](const std::atomic_bool& c) {
				log->search(q, first, c, [found](std::vector<quint64>&& l) { found->insert(found->end(), l.begin(), l.end()); }, {});
			}, [s, first, found, end](const QString& e, bool c) {
				if (e.isEmpty() && !c)
				{
					s->removeMatchesFrom(first);
					s->matches.insert(s->matches.end(), found->begin(), found->end());
					while (!s->findHits.empty() && static_cast<size_t>(s->findHits.back()) >= s->matches.size())
						s->findHits.pop_back();
					if (static_cast<size_t>(s->findCurrent + 1) > s->findHits.size())
						s->findCurrent = static_cast<int>(s->findHits.size()) - 1;
				}
				end(e, c);
			});
		});
}

void Viewer::refreshRemote()
{
	const SessionPtr s = _current;
	if (!s->remote->session->connected())
	{
		if (s->live)
		{
			s->live = false;
			_live->setChecked(false);
		}
		if (_documentStatus)
			documentStatus();
		return;
	}
	if (!begin({}, true))
		return;
	const bool document = _documentStatus;
	_remoteSession = s->remote->session;
	const auto stop = [this, s](const QString& err, bool cancelled, const QString& text) {
		s->live = false;
		if (s == _current)
			_live->setChecked(false);
		finish(err, cancelled, text);
	};
	if (!s->live)
	{
		_remoteSession->request(QStringLiteral("memory"), {}, [this, s, document](const QJsonObject&, const QString&, bool) {
			QMetaObject::invokeMethod(this, [this, s, document] {
				finish({}, false);
				if (s == _current && document && !_busy)
					documentStatus();
			}, Qt::QueuedConnection);
		});
		return;
	}
	const bool follow = _source->top() + _source->rows() >= static_cast<qint64>(s->lineCount());
	_remoteSession->request(QStringLiteral("refresh"), {}, [this, s, follow, stop, document](const QJsonObject& o, const QString& err, bool cancelled) {
		if (!err.isEmpty() || cancelled)
			return QMetaObject::invokeMethod(this, [stop, err, cancelled] { stop(err, cancelled, {}); }, Qt::QueuedConnection), void();
		SshLog& r = *s->remote;
		if (o.value(QLatin1String("isTruncated")).toBool())
		{
			r.hasQuery = false;
			return stop({}, false, L("日志已截断，请刷新重新加载。", "Log truncated; refresh to reload."));
		}
		const quint64 size = static_cast<quint64>(o.value(QLatin1String("newFileSize")).toInteger());
		const quint64 oldLines = r.lineCount;
		if (size == r.size)
		{
			finish({}, false);
			if (s == _current && document && !_busy)
				documentStatus();
			return;
		}
		r.size = size;
		r.lineCount = static_cast<quint64>(o.value(QLatin1String("newLineCount")).toInteger());
		if (oldLines <= s->pageEnd)
			s->pageStart = s->pageEnd = 0;
		if (follow)
			s->sourceTop = std::max<qint64>(0, static_cast<qint64>(r.lineCount) - _source->rows());
		const auto end = [this, s] {
			finish({}, false);
			if (s == _current && !_busy)
				documentStatus();
		};
		if (!r.hasQuery || !s->hasActive)
			return end();
		const quint64 first = std::max<quint64>(1, r.searchedThrough); // from 1: the last line may have grown
		QJsonObject args = r.searchArguments(first, false);
		if (r.hasMore())
			args[QStringLiteral("maxResults")] = 0; // what is here stays without a gap
		r.session->request(QStringLiteral("search"), args, [this, s, first, end, stop](const QJsonObject& so, const QString& e, bool c) {
			if (!e.isEmpty() || c)
				return QMetaObject::invokeMethod(this, [stop, e, c] { stop(e, c, {}); }, Qt::QueuedConnection), void();
			SshLog& l = *s->remote;
			s->removeMatchesFrom(first - 1);
			l.matchCount = l.matchCount - (l.lastLineMatched ? 1 : 0) + static_cast<quint64>(so.value(QLatin1String("matchCount")).toInteger());
			l.lastLineMatched = so.value(QLatin1String("lastLineMatched")).toBool();
			l.searchedThrough = l.lineCount;
			takeResults(s, so);
			l.lastReturnedLine = s->matches.empty() ? 0 : s->matches.back() + 1;
			end();
		});
	});
}

// ---- pinned lines and the find in the results ----

void Viewer::togglePin(quint64 line, const QString& text)
{
	if (!_current)
		return;
	if (_current->togglePin(line, text))
		_current->sidePinned = true;
	updateSide();
	_source->refresh();
	_results->refresh();
}

void Viewer::updateSide()
{
	const size_t pins = _current ? _current->pinned.size() : 0, found = _current ? _current->secondary.size() : 0;
	if (pins + found == 0)
	{
		_sidePane->hide();
		return;
	}
	if (_current->sidePinned && pins == 0)
		_current->sidePinned = false;
	else if (!_current->sidePinned && found == 0)
		_current->sidePinned = true;
	const bool first = _sidePane->isHidden();
	const bool pinned = _current->sidePinned;
	_pinnedTab->setVisible(pins > 0);
	_secondaryTab->setVisible(found > 0);
	_pinnedTab->setText(L("固定 (%1)", "Pinned (%1)").arg(number(pins)));
	_secondaryTab->setText(L("二次搜索 (%1)", "Find (%1)").arg(number(found)));
	_secondaryTab->setToolTip(_current->secondaryQuery);
	_pinnedTab->setChecked(pinned);
	_secondaryTab->setChecked(!pinned);
	_sideClear->setToolTip(pinned ? L("清空所有固定行", "Clear all pinned lines") : L("清空二次搜索结果", "Clear secondary search results"));
	_side->header = pinned ? _pinnedTab->text() : _secondaryTab->text();
	_sidePane->show();
	if (first)
		_resultsSplit->setSizes({ 580, 420 });
	const bool was = std::exchange(_updating, true);
	_side->setTop(pinned ? _current->pinnedTop : _current->secondaryTop);
	_updating = was;
	_side->clearSelection();
}

void Viewer::placeFind()
{
	if (_findBar->isHidden())
		return;
	_findBar->adjustSize();
	_findBar->move(std::max(4, _results->viewport()->width() - _findBar->width() - 6), _results->fontMetrics().height() + 8);
	_findBar->raise();
}

void Viewer::openFind()
{
	if (!_current)
		return;
	_current->findOpen = true;
	_findBar->show();
	placeFind();
	_findInput->setFocus();
	_findInput->selectAll();
	runFind(false);
}

void Viewer::closeFind()
{
	_findDelay.stop();
	if (_current)
		_current->findOpen = false;
	_findBar->hide();
	_results->refresh();
	_results->setFocus();
}

void Viewer::runFind(bool toSource, int preferred, bool reveal)
{
	_findDelay.stop();
	if (_current && _current->updateFind(_findInput->text(), _findCase->isChecked(), preferred) > 0 && reveal)
		revealFind(toSource);
	_results->refresh();
	updateFindUi();
}

void Viewer::navigateFind(int delta)
{
	if (_findDelay.isActive())
		runFind(false);
	if (!_current || _current->findHits.empty())
		return;
	const int n = static_cast<int>(_current->findHits.size());
	_current->findCurrent = _current->findCurrent < 0 ? (delta >= 0 ? 0 : n - 1) : (_current->findCurrent + delta + n) % n;
	revealFind(true);
	updateFindUi();
}

void Viewer::revealFind(bool toSource)
{
	if (_current->findCurrent < 0 || static_cast<size_t>(_current->findCurrent) >= _current->findHits.size())
		return;
	const int i = _current->findHits[static_cast<size_t>(_current->findCurrent)];
	if (toSource)
		return showMatch(i);
	_selectedMatch = i;
	if (i < _results->top() || i >= _results->top() + _results->rows())
		_current->resultsTop = std::max(0, i - _results->rows() / 2);
	updatePages();
	_results->select(i);
}

void Viewer::findAll()
{
	if (_busy || !_current || _findInput->text().isEmpty())
		return;
	const SessionPtr s = _current;
	const auto collect = [this, s] {
		s->secondary.clear();
		for (int i : s->findHits)
			if (static_cast<size_t>(i) < s->matches.size())
				s->secondary.push_back({ s->matches[static_cast<size_t>(i)], s->resultText(static_cast<size_t>(i), kShown) });
		s->secondaryQuery = s->findText;
		s->secondaryTop = 0;
		if (!s->secondary.empty())
			s->sidePinned = false;
		updateSide();
	};
	if (s->remote && s->remote->hasMore())
	{
		loadMoreResults(true, [this, s, collect] {
			const int preferred = s->findCurrent >= 0 && static_cast<size_t>(s->findCurrent) < s->findHits.size() ? s->findHits[static_cast<size_t>(s->findCurrent)] : -1;
			runFind(false, preferred, false);
			collect();
		});
		return;
	}
	if (_findDelay.isActive())
		runFind(false);
	if (!s->findHits.empty())
		collect();
}

void Viewer::updateFindUi()
{
	const int n = _current ? static_cast<int>(_current->findHits.size()) : 0;
	const bool free = (!_busy || _background) && _current;
	const bool text = !_findInput->text().isEmpty();
	_findCount->setText(!text ? QString() : n == 0 ? L("无结果", "No results") : QStringLiteral("%1/%2").arg(number(static_cast<quint64>(_current->findCurrent + 1)), number(static_cast<quint64>(n))));
	_findInput->setReadOnly(!free);
	_findCase->setEnabled(free);
	_findPrev->setEnabled(free && n > 0);
	_findNext->setEnabled(free && n > 0);
	_findAll->setEnabled(free && text && (n > 0 || (_current->remote && _current->remote->hasMore())));
}
}
