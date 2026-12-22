// Dual Scrollbars for NotePadLX (Linux): an independent implementation of the Notepad++ plugin "Dual Scrollbars" by
// SaiyajinK (https://github.com/SaiyajinK/Dual-Scrollbars-for-Notepad-Plus-Plus), whose source has no license. No
// upstream code is used.
//
// Copyright (C) 2026 the NotePadLX authors. GNU General Public License version 3 or later (LICENSE).
//
// As the original: with "Displays a double scrollbar" checked (the default; DualScrollbars.ini [Settings] Enable), each
// view gets a second vertical scrollbar on its left, kept in step with the native one on the right, and, beside the
// native scrollbar, a strip mirroring the left margins: line numbers, bookmarks and other markers, fold marks and
// change history. Both sides take the mouse: the scrollbars scroll, the wheel scrolls, a click on a number selects the
// line, a click on a fold mark folds or unfolds, a click beside a number toggles a bookmark; split views included.

#include <QAbstractScrollArea>
#include <QApplication>
#include <QMouseEvent>
#include <QPainter>
#include <QPointer>
#include <QScrollBar>
#include <QWheelEvent>

#include "NplxPluginKit.h"

namespace
{
	FuncItem funcItem[1];
	bool g_enabled = true;
	constexpr int markBookmark = 20; // NotePadLX's bookmark marker (MARK_BOOKMARK)
	constexpr int historyMask = (1 << SC_MARKNUM_HISTORY_REVERTED_TO_ORIGIN) | (1 << SC_MARKNUM_HISTORY_SAVED)
		| (1 << SC_MARKNUM_HISTORY_MODIFIED) | (1 << SC_MARKNUM_HISTORY_REVERTED_TO_MODIFIED);

	nplx::Settings& ini()
	{
		static nplx::Settings s("DualScrollbars.ini");
		return s;
	}

	QColor colour(LRESULT bgr) { return QColor(static_cast<int>(bgr & 0xff), static_cast<int>((bgr >> 8) & 0xff), static_cast<int>((bgr >> 16) & 0xff)); }

	// Scintilla has no getter for marker colours: the change history in its default colours
	QColor historyColour(int num)
	{
		switch (num)
		{
			case SC_MARKNUM_HISTORY_MODIFIED: return QColor(0xff, 0x80, 0x00);
			case SC_MARKNUM_HISTORY_SAVED: return QColor(0x00, 0xa0, 0x00);
			case SC_MARKNUM_HISTORY_REVERTED_TO_MODIFIED: return QColor(0xa0, 0xc0, 0x00);
			default: return QColor(0x40, 0xa0, 0xbf);
		}
	}

	class MirrorStrip;

	// the parts added to one view
	class Rails : public QObject
	{
	public:
		Rails(QAbstractScrollArea* view);
		~Rails() override;
		void layout();
		void refresh();
		QAbstractScrollArea* view() const { return _view.data(); }
		LRESULT sci(UINT msg, WPARAM w = 0, LPARAM l = 0) const { return nplx::host().sciOn(_view, msg, w, l); }

	protected:
		bool eventFilter(QObject* o, QEvent* e) override;

	private:
		void syncFromNative();
		QPointer<QAbstractScrollArea> _view; // not the parent: this object outlives the view at exit
		QPointer<QScrollBar> _left;
		QPointer<MirrorStrip> _strip;
		bool _syncing = false;
		bool _layingOut = false;
		friend class MirrorStrip;
	};

	// the mirrored margins, on the right of the text
	class MirrorStrip : public QWidget
	{
	public:
		explicit MirrorStrip(Rails* rails) : QWidget(rails->view()), _rails(rails)
		{
			setObjectName(QStringLiteral("DualScrollbarsMirror"));
			setMouseTracking(true);
		}

		int markerWidth() const { return 14; }
		int foldWidth() const { return 12; }
		int numbersWidth() const
		{
			const Sci_Position lines = std::max<Sci_Position>(_rails->sci(SCI_GETLINECOUNT), 1);
			const int digits = std::max(3, static_cast<int>(QString::number(lines).size()));
			const int cw = static_cast<int>(_rails->sci(SCI_TEXTWIDTH, STYLE_LINENUMBER, reinterpret_cast<LPARAM>("9")));
			return digits * std::max(cw, 1) + 8;
		}
		int stripWidth() const { return 3 + foldWidth() + numbersWidth() + markerWidth(); }

		// the document line at a y, or -1
		Sci_Position lineAt(int y) const
		{
			const int lh = std::max(1, static_cast<int>(_rails->sci(SCI_TEXTHEIGHT, 0)));
			const Sci_Position visible = _rails->sci(SCI_GETFIRSTVISIBLELINE) + y / lh;
			const Sci_Position line = _rails->sci(SCI_DOCLINEFROMVISIBLE, static_cast<WPARAM>(visible));
			return line < _rails->sci(SCI_GETLINECOUNT) ? line : -1;
		}

	protected:
		void paintEvent(QPaintEvent*) override
		{
			QPainter p(this);
			const QColor back = colour(_rails->sci(SCI_STYLEGETBACK, STYLE_LINENUMBER));
			const QColor fore = colour(_rails->sci(SCI_STYLEGETFORE, STYLE_LINENUMBER));
			p.fillRect(rect(), back);
			QFont f(QString::fromStdString(styleFont()));
			f.setPointSizeF(std::max<LRESULT>(_rails->sci(SCI_STYLEGETSIZE, STYLE_LINENUMBER) + _rails->sci(SCI_GETZOOM), 4));
			p.setFont(f);
			const int lh = std::max(1, static_cast<int>(_rails->sci(SCI_TEXTHEIGHT, 0)));
			const Sci_Position first = _rails->sci(SCI_GETFIRSTVISIBLELINE);
			const Sci_Position lines = _rails->sci(SCI_GETLINECOUNT);
			const int x0 = 3; // change history, then fold marks, numbers, markers
			const int xFold = x0 + 2, xNum = xFold + foldWidth(), xMark = xNum + numbersWidth();
			for (int row = 0; row * lh < height(); ++row)
			{
				const Sci_Position line = _rails->sci(SCI_DOCLINEFROMVISIBLE, static_cast<WPARAM>(first + row));
				if (line >= lines)
					break;
				const int y = row * lh;
				// a wrapped line: the number on its first row only
				const bool firstRow = _rails->sci(SCI_VISIBLEFROMDOCLINE, static_cast<WPARAM>(line)) == first + row;
				const int markers = static_cast<int>(_rails->sci(SCI_MARKERGET, static_cast<WPARAM>(line)));
				if (markers & historyMask)
				{
					const int num = (markers & (1 << SC_MARKNUM_HISTORY_MODIFIED)) ? SC_MARKNUM_HISTORY_MODIFIED
						: (markers & (1 << SC_MARKNUM_HISTORY_SAVED)) ? SC_MARKNUM_HISTORY_SAVED
						: (markers & (1 << SC_MARKNUM_HISTORY_REVERTED_TO_MODIFIED)) ? SC_MARKNUM_HISTORY_REVERTED_TO_MODIFIED
						: SC_MARKNUM_HISTORY_REVERTED_TO_ORIGIN;
					p.fillRect(0, y, x0, lh, historyColour(num));
				}
				if (!firstRow)
					continue;
				const int level = static_cast<int>(_rails->sci(SCI_GETFOLDLEVEL, static_cast<WPARAM>(line)));
				if (level & SC_FOLDLEVELHEADERFLAG)
				{
					const QRect box(xFold, y + (lh - 9) / 2, 9, 9);
					p.setPen(fore);
					p.drawRect(box);
					p.drawLine(box.left() + 2, box.center().y(), box.right() - 2, box.center().y());
					if (!_rails->sci(SCI_GETFOLDEXPANDED, static_cast<WPARAM>(line)))
						p.drawLine(box.center().x(), box.top() + 2, box.center().x(), box.bottom() - 2);
				}
				p.setPen(fore);
				p.drawText(xNum, y, numbersWidth() - 4, lh, Qt::AlignRight | Qt::AlignVCenter, QString::number(line + 1));
				const int symbolMask = static_cast<int>(_rails->sci(SCI_GETMARGINMASKN, 1));
				const int shown = markers & symbolMask & ~historyMask & ~SC_MASK_FOLDERS;
				if (shown)
				{
					int num = (shown & (1 << markBookmark)) ? markBookmark : 0;
					while (!num && !(shown & (1 << num)))
						++num;
					p.setRenderHint(QPainter::Antialiasing);
					p.setPen(Qt::NoPen);
					p.setBrush(num == markBookmark ? QColor(0x3d, 0x7e, 0xd9) : fore);
					const int d = std::min(lh - 4, markerWidth() - 4);
					p.drawEllipse(xMark + (markerWidth() - d) / 2, y + (lh - d) / 2, d, d);
					p.setRenderHint(QPainter::Antialiasing, false);
				}
			}
		}

		void mousePressEvent(QMouseEvent* e) override
		{
			const Sci_Position line = lineAt(static_cast<int>(e->position().y()));
			if (line < 0)
				return;
			const int x = static_cast<int>(e->position().x());
			const int xFold = 5, xNum = xFold + foldWidth(), xMark = xNum + numbersWidth();
			if (x >= xMark)
			{
				// as the bookmark margin: toggle a bookmark
				if (_rails->sci(SCI_MARKERGET, static_cast<WPARAM>(line)) & (1 << markBookmark))
					_rails->sci(SCI_MARKERDELETE, static_cast<WPARAM>(line), markBookmark);
				else
					_rails->sci(SCI_MARKERADD, static_cast<WPARAM>(line), markBookmark);
			}
			else if (x < xNum && (_rails->sci(SCI_GETFOLDLEVEL, static_cast<WPARAM>(line)) & SC_FOLDLEVELHEADERFLAG))
				_rails->sci(SCI_TOGGLEFOLD, static_cast<WPARAM>(line));
			else
			{
				// as the line number margin: select the line (Shift: extend)
				const Sci_Position start = _rails->sci(SCI_POSITIONFROMLINE, static_cast<WPARAM>(line));
				const Sci_Position next = _rails->sci(SCI_POSITIONFROMLINE, static_cast<WPARAM>(line + 1));
				const Sci_Position end = next >= 0 && line + 1 < _rails->sci(SCI_GETLINECOUNT) ? next : _rails->sci(SCI_GETLINEENDPOSITION, static_cast<WPARAM>(line));
				if (e->modifiers() & Qt::ShiftModifier)
					_rails->sci(SCI_SETSEL, static_cast<WPARAM>(_rails->sci(SCI_GETANCHOR)), end);
				else
					_rails->sci(SCI_SETSEL, static_cast<WPARAM>(start), end);
				_dragFrom = line;
				_rails->view()->setFocus();
			}
			update();
		}

		void mouseMoveEvent(QMouseEvent* e) override
		{
			if (_dragFrom < 0 || !(e->buttons() & Qt::LeftButton))
				return;
			const Sci_Position line = lineAt(static_cast<int>(e->position().y()));
			if (line < 0)
				return;
			const Sci_Position a = std::min(line, _dragFrom), b = std::max(line, _dragFrom);
			_rails->sci(SCI_SETSEL, static_cast<WPARAM>(_rails->sci(SCI_POSITIONFROMLINE, static_cast<WPARAM>(a))),
				_rails->sci(SCI_POSITIONFROMLINE, static_cast<WPARAM>(b + 1)) >= 0 ? _rails->sci(SCI_POSITIONFROMLINE, static_cast<WPARAM>(b + 1)) : _rails->sci(SCI_GETLENGTH));
		}

		void mouseReleaseEvent(QMouseEvent*) override { _dragFrom = -1; }

		void wheelEvent(QWheelEvent* e) override { QApplication::sendEvent(_rails->view()->viewport(), e); }

	private:
		std::string styleFont() const
		{
			char name[128] = {};
			_rails->sci(SCI_STYLEGETFONT, STYLE_LINENUMBER, reinterpret_cast<LPARAM>(name));
			return name;
		}
		Rails* _rails;
		Sci_Position _dragFrom = -1;
	};

	Rails::Rails(QAbstractScrollArea* view) : _view(view)
	{
		setObjectName(QStringLiteral("DualScrollbars"));
		_left = new QScrollBar(Qt::Vertical, view);
		_left->setObjectName(QStringLiteral("DualScrollbarsLeft"));
		_strip = new MirrorStrip(this);
		QScrollBar* native = view->verticalScrollBar();
		connect(native, &QScrollBar::rangeChanged, this, [this] { syncFromNative(); });
		connect(native, &QScrollBar::valueChanged, this, [this] { syncFromNative(); });
		connect(_left, &QScrollBar::valueChanged, this, [this](int v) {
			if (!_syncing)
				_view->verticalScrollBar()->setValue(v);
		});
		view->installEventFilter(this);
		view->viewport()->installEventFilter(this);
		_left->installEventFilter(this);
		layout();
		syncFromNative();
		_left->show();
		_strip->show();
	}

	Rails::~Rails()
	{
		delete _left;
		delete _strip;
		if (_view)
			nplx::setViewportShare(_view.data(), "DualScrollbars", 0, 0);
	}

	void Rails::syncFromNative()
	{
		if (!_left || !_view)
			return;
		QScrollBar* native = _view->verticalScrollBar();
		_syncing = true;
		_left->setRange(native->minimum(), native->maximum());
		_left->setPageStep(native->pageStep());
		_left->setSingleStep(native->singleStep());
		_left->setValue(native->value());
		_syncing = false;
		if (_strip)
			_strip->update();
	}

	void Rails::layout()
	{
		if (!_left || !_strip || !_view || _layingOut)
			return;
		_layingOut = true;
		const int sw = _left->sizeHint().width();
		const int stripW = _strip->stripWidth();
		nplx::setViewportShare(_view.data(), "DualScrollbars", sw, stripW); // shared with other plugins beside the text
		const QRect vp = _view->viewport()->geometry();
		const int leftBefore = nplx::viewportShareBefore(_view.data(), "DualScrollbars", false);
		const int rightBefore = nplx::viewportShareBefore(_view.data(), "DualScrollbars", true);
		_left->setGeometry(vp.left() - leftBefore - sw, vp.top(), sw, vp.height());
		_strip->setGeometry(vp.right() + 1 + rightBefore, vp.top(), stripW, vp.height());
		_left->raise();
		_strip->raise();
		_layingOut = false;
	}

	void Rails::refresh()
	{
		if (_strip && _strip->stripWidth() != _strip->width())
			layout();
		syncFromNative();
	}

	bool Rails::eventFilter(QObject* o, QEvent* e)
	{
		if (_view && (o == _view || o == _view->viewport()) && (e->type() == QEvent::Resize || e->type() == QEvent::Move || e->type() == QEvent::Show || e->type() == QEvent::LayoutRequest))
			layout();
		else if (o == _left && e->type() == QEvent::Wheel)
		{
			QApplication::sendEvent(_view->viewport(), e);
			return true;
		}
		return QObject::eventFilter(o, e);
	}

	QPointer<Rails> g_rails[2];

	QAbstractScrollArea* viewAt(int i)
	{
		const NppData& d = nplx::host().data();
		return qobject_cast<QAbstractScrollArea*>(static_cast<QWidget*>(i == 0 ? d._scintillaMainHandle : d._scintillaSecondHandle));
	}

	void apply()
	{
		for (int i = 0; i < 2; ++i)
		{
			QAbstractScrollArea* view = viewAt(i);
			if (!view)
				continue;
			if (g_enabled && !g_rails[i])
				g_rails[i] = new Rails(view);
			else if (!g_enabled && g_rails[i])
				delete g_rails[i];
		}
	}

	void toggle()
	{
		g_enabled = !g_enabled;
		apply();
		nplx::host().setMenuCheck(funcItem[0], g_enabled);
		ini().setInt("Settings", "Enable", g_enabled ? 1 : 0);
		ini().save();
	}

	struct Init
	{
		Init()
		{
			nplx::setItemName(funcItem[0], "Displays a double scrollbar");
			funcItem[0]._pFunc = toggle;
			funcItem[0]._init2Check = true;
		}
	} init;

	void notify(SCNotification* n)
	{
		switch (n->nmhdr.code)
		{
			case NPPN_READY:
				ini().load();
				g_enabled = ini().getInt("Settings", "Enable", 1) != 0;
				nplx::host().setMenuCheck(funcItem[0], g_enabled);
				apply();
				break;
			case SCN_UPDATEUI:
			case SCN_MODIFIED:
			case SCN_ZOOM:
			case SCN_PAINTED:
				for (auto& r : g_rails)
					if (r && static_cast<void*>(r->view()) == n->nmhdr.hwndFrom)
						r->refresh();
				break;
			case NPPN_BUFFERACTIVATED:
			case NPPN_WORDSTYLESUPDATED:
				for (auto& r : g_rails)
					if (r)
						r->refresh();
				break;
			case NPPN_SHUTDOWN:
				for (auto& r : g_rails)
					delete r;
				break;
			default:
				break;
		}
	}

	LRESULT message(UINT, WPARAM, LPARAM) { return TRUE; }
}

NPLX_PLUGIN_ENTRY_POINTS("Dual Scrollbars", funcItem, 1, notify, message)
