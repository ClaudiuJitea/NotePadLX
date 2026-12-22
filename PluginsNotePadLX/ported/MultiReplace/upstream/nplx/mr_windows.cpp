// This file is part of the NotePadLX port of MultiReplace (GPL-3.0-or-later).
// NPLX: mr_win32.h, windows: handles, messages, subclassing, hooks, geometry.
#include "mr_internal.h"

#include "NplxPluginKit.h"
#include "PluginInterface.h"

#include <QAbstractScrollArea>
#include <QApplication>
#include <QClipboard>
#include <QComboBox>
#include <QCursor>
#include <QContextMenuEvent>
#include <QDesktopServices>
#include <QFileInfo>
#include <QHeaderView>
#include <QHelpEvent>
#include <QKeyEvent>
#include <QLineEdit>
#include <QMessageBox>
#include <QMouseEvent>
#include <QProcess>
#include <QPushButton>
#include <QScreen>
#include <QScrollBar>
#include <QStyle>
#include <QTimer>
#include <QUrl>
#include <QWheelEvent>
#include <QWindow>

#include <algorithm>
#include <set>

using namespace mrw;

namespace
{
std::map<HWND, Wnd*>& windows()
{
	static std::map<HWND, Wnd*> m;
	return m;
}
std::set<HWND>& others() // widgets that aren't ours but were handed out as a HWND
{
	static std::set<HWND> s;
	return s;
}
struct ClassInfo { WNDPROC proc; };
std::map<std::wstring, ClassInfo>& classes()
{
	static std::map<std::wstring, ClassInfo> m;
	return m;
}
std::wstring lower(std::wstring s)
{
	for (wchar_t& c : s)
		c = static_cast<wchar_t>(std::towlower(static_cast<wint_t>(c)));
	return s;
}

struct Frame { Wnd* wnd; size_t level; };
std::vector<Frame> g_frames;

HWND g_capture = nullptr;

// ---- hooks and keys

struct Hook { int type; HOOKPROC proc; };
std::vector<Hook*> g_hooks;
QKeyEvent* g_key = nullptr;

bool hasHook(int type)
{
	return std::any_of(g_hooks.begin(), g_hooks.end(), [type](const Hook* h) { return h->type == type; });
}

// the latest hook first; true: the message goes no further
bool runHooks(int type, int code, WPARAM wp, LPARAM lp)
{
	for (size_t i = g_hooks.size(); i-- > 0;)
	{
		if (i >= g_hooks.size() || g_hooks[i]->type != type)
			continue;
		if (g_hooks[i]->proc(code, wp, lp) != 0)
			return true;
	}
	return false;
}

HWND focusHandle()
{
	QWidget* f = QApplication::focusWidget();
	if (!f)
		return nullptr;
	// the open list of a combo box takes Qt's focus; in Win32 it stays in the field
	if (f->window()->windowType() == Qt::Popup && f->window()->parentWidget())
		if (auto* combo = qobject_cast<QComboBox*>(f->window()->parentWidget()))
			f = combo;
	if (auto* combo = qobject_cast<QComboBox*>(f))
		if (combo->lineEdit())
			f = combo->lineEdit();
	if (find(f))
		return f;
	return nplxTrack(f);
}

class AppFilter : public QObject
{
public:
	bool eventFilter(QObject* o, QEvent* e) override
	{
		switch (e->type())
		{
		case QEvent::ToolTip:
			if (o->isWidgetType())
			{
				const auto* he = static_cast<QHelpEvent*>(e);
				if (showTooltip(static_cast<QWidget*>(o), he->pos(), he->globalPos()))
					return true;
			}
			break;
		case QEvent::ShortcutOverride:
			if (o->isWidgetType() && o == QApplication::focusWidget() && !g_hooks.empty())
			{
				_seen = static_cast<QKeyEvent*>(e)->key();
				_eat = key(static_cast<QKeyEvent*>(e), false);
				if (_eat)
				{
					e->accept(); // no shortcut of NotePadLX; the key press that follows is dropped
					return true;
				}
			}
			break;
		case QEvent::KeyPress:
			if (o->isWidgetType() && !g_hooks.empty() && (o == QApplication::focusWidget() || _eat))
			{
				const int k = static_cast<QKeyEvent*>(e)->key();
				const bool seen = _seen == k;
				const bool eat = seen ? _eat : key(static_cast<QKeyEvent*>(e), false);
				_seen = 0;
				_eat = false;
				if (eat)
				{
					e->accept();
					return true;
				}
			}
			break;
		case QEvent::KeyRelease:
			if (o->isWidgetType() && o == QApplication::focusWidget() && !g_hooks.empty() && key(static_cast<QKeyEvent*>(e), true))
				return true;
			break;
		case QEvent::MouseButtonPress:
			if (o->isWidgetType() && hasHook(WH_MOUSE))
			{
				const auto* me = static_cast<QMouseEvent*>(e);
				MOUSEHOOKSTRUCT mh{};
				mh.pt = POINT{ me->globalPosition().toPoint().x(), me->globalPosition().toPoint().y() };
				QWidget* x = static_cast<QWidget*>(o);
				while (x && !find(x) && !x->isWindow())
					x = x->parentWidget();
				mh.hwnd = nplxTrack(x);
				const UINT msg = me->button() == Qt::LeftButton ? WM_LBUTTONDOWN : me->button() == Qt::RightButton ? WM_RBUTTONDOWN : WM_MBUTTONDOWN;
				if (runHooks(WH_MOUSE, HC_ACTION, msg, reinterpret_cast<LPARAM>(&mh)))
					return true;
			}
			break;
		default: break;
		}
		return false;
	}

private:
	// WH_GETMESSAGE sees every key, WH_MSGFILTER those of our dialogs
	bool key(QKeyEvent* e, bool up)
	{
		const int vk = vkOf(e);
		if (!vk)
			return false;
		QKeyEvent* const before = g_key;
		g_key = e;
		const HWND focus = focusHandle();
		MSG m{};
		m.hwnd = focus;
		const bool sys = (e->modifiers() & Qt::AltModifier) && !(e->modifiers() & Qt::ControlModifier);
		const UINT id = up ? (sys ? WM_SYSKEYUP : WM_KEYUP) : (sys ? WM_SYSKEYDOWN : WM_KEYDOWN);
		m.message = id;
		m.wParam = static_cast<WPARAM>(vk);
		m.lParam = e->isAutoRepeat() ? 0x40000001 : 1;
		bool eaten = false;
		runHooks(WH_GETMESSAGE, HC_ACTION, PM_REMOVE, reinterpret_cast<LPARAM>(&m));
		if (m.message != id) // a hook put another message in its place
		{
			if (m.message != WM_NULL)
				PostMessage(m.hwnd, m.message, m.wParam, m.lParam);
			eaten = true;
		}
		else
		{
			QWidget* f = widget(focus);
			Wnd* top = f ? find(f->window()) : nullptr;
			if (top && top->dlgProc)
				eaten = runHooks(WH_MSGFILTER, MSGF_DIALOGBOX, 0, reinterpret_cast<LPARAM>(&m));
		}
		g_key = before;
		return eaten;
	}
	int _seen = 0;
	bool _eat = false;
};

void ensureFilter()
{
	static QPointer<AppFilter> filter;
	if (!filter && qApp)
	{
		filter = new AppFilter;
		filter->setParent(qApp);
		qApp->installEventFilter(filter);
	}
}

LRESULT nativeThunk(HWND h, UINT msg, WPARAM wp, LPARAM lp)
{
	Wnd* x = find(h);
	return x ? x->native(msg, wp, lp) : 0;
}

LRESULT unknownMessage(HWND h, UINT msg, WPARAM wp, LPARAM lp)
{
	QWidget* q = widget(h);
	const NppData& d = nplx::host().data();
	if (h == d._nppHandle)
	{
		if (msg == WM_SETREDRAW)
		{
			q->setUpdatesEnabled(wp != 0);
			return 0;
		}
		const LRESULT r = d._nppSend(h, msg, wp, lp);
		if (msg == NPPM_CREATESCINTILLAHANDLE)
			nplxTrack(reinterpret_cast<void*>(r));
		return r;
	}
	if (!q)
		return 0;
	if (msg == WM_SETREDRAW)
	{
		q->setUpdatesEnabled(wp != 0);
		if (auto* area = qobject_cast<QAbstractScrollArea*>(q))
			area->viewport()->setUpdatesEnabled(wp != 0);
		return 0;
	}
	if (auto* head = qobject_cast<QHeaderView*>(q))
	{
		if (msg == HDM_HITTEST)
		{
			auto* hit = reinterpret_cast<HDHITTESTINFO*>(lp);
			const QPoint p(hit->pt.x, hit->pt.y);
			hit->iItem = head->viewport()->rect().contains(p) ? head->logicalIndexAt(p.x()) : -1;
			return hit->iItem;
		}
		return 0;
	}
	LRESULT r = 0;
	if (editMessage(q, msg, wp, lp, &r))
		return r;
	if (msg == WM_CLOSE)
		return q->close();
	if (qobject_cast<QAbstractScrollArea*>(q) && msg >= 2000)
		return d._sciSend(h, msg, wp, lp);
	return 0;
}
} // namespace

namespace mrw
{
Wnd* find(HWND h)
{
	const auto it = windows().find(h);
	return it == windows().end() ? nullptr : it->second;
}

QWidget* mainWindow() { return static_cast<QWidget*>(nplx::host().data()._nppHandle); }

bool isHostView(HWND h)
{
	const NppData& d = nplx::host().data();
	return h && (h == d._scintillaMainHandle || h == d._scintillaSecondHandle);
}

QWidget* widget(HWND h)
{
	if (!h)
		return nullptr;
	if (const Wnd* x = find(h))
		return x->w;
	if (h == nplx::host().data()._nppHandle || isHostView(h) || others().count(h))
		return static_cast<QWidget*>(h);
	return nullptr;
}

QWidget* client(HWND h)
{
	QWidget* q = widget(h);
	const Wnd* x = find(h);
	if (!x || x->cls == L"Scintilla")
		if (auto* area = qobject_cast<QAbstractScrollArea*>(q))
			return area->viewport();
	return q;
}

QKeyEvent* currentKey() { return g_key; }

int vkOf(const QKeyEvent* e)
{
	const int k = e->key();
	if ((k >= Qt::Key_A && k <= Qt::Key_Z) || (k >= Qt::Key_0 && k <= Qt::Key_9))
		return k;
	if (k >= Qt::Key_F1 && k <= Qt::Key_F24)
		return VK_F1 + (k - Qt::Key_F1);
	switch (k)
	{
	case Qt::Key_Return:
	case Qt::Key_Enter: return VK_RETURN;
	case Qt::Key_Escape: return VK_ESCAPE;
	case Qt::Key_Tab:
	case Qt::Key_Backtab: return VK_TAB;
	case Qt::Key_Backspace: return VK_BACK;
	case Qt::Key_Delete: return VK_DELETE;
	case Qt::Key_Insert: return VK_INSERT;
	case Qt::Key_Space: return VK_SPACE;
	case Qt::Key_Up: return VK_UP;
	case Qt::Key_Down: return VK_DOWN;
	case Qt::Key_Left: return VK_LEFT;
	case Qt::Key_Right: return VK_RIGHT;
	case Qt::Key_Home: return VK_HOME;
	case Qt::Key_End: return VK_END;
	case Qt::Key_PageUp: return VK_PRIOR;
	case Qt::Key_PageDown: return VK_NEXT;
	case Qt::Key_Shift: return VK_SHIFT;
	case Qt::Key_Control: return VK_CONTROL;
	case Qt::Key_Alt: return VK_MENU;
	default: return 0;
	}
}

// ---- Wnd

Wnd::Wnd(QWidget* widget, const wchar_t* c) : w(widget), h(widget), cls(c)
{
	ensureFilter();
	others().erase(h);
	windows()[h] = this;
	if (auto* area = qobject_cast<QAbstractScrollArea*>(widget))
	{
		inner = area->viewport();
		inner->installEventFilter(this);
	}
	widget->installEventFilter(this);
	connect(widget, &QObject::destroyed, this, [this] { // with its parent, not by DestroyWindow
		w = nullptr;
		delete this;
	});
}

Wnd::~Wnd()
{
	const auto it = windows().find(h);
	if (it != windows().end() && it->second == this)
		windows().erase(it);
	if (parent)
		parent->kids.erase(std::remove(parent->kids.begin(), parent->kids.end(), this), parent->kids.end());
	for (Wnd* k : kids)
		k->parent = nullptr;
	if (g_capture == h)
		g_capture = nullptr;
}

LRESULT Wnd::level(size_t n, UINT msg, WPARAM wp, LPARAM lp)
{
	n = std::min(n, subs.size());
	if (n > 0)
	{
		const Sub s = subs[n - 1];
		g_frames.push_back({ this, n - 1 });
		const LRESULT r = s.proc(h, msg, wp, lp, s.id, s.ref);
		g_frames.pop_back();
		return r;
	}
	if (userProc)
		return userProc(h, msg, wp, lp);
	if (dlgProc)
		return defDialog(msg, wp, lp);
	if (classProc)
		return classProc(h, msg, wp, lp);
	return native(msg, wp, lp);
}

LRESULT Wnd::dispatch(UINT msg, WPARAM wp, LPARAM lp) { return level(subs.size(), msg, wp, lp); }

LRESULT Wnd::defDialog(UINT msg, WPARAM wp, LPARAM lp)
{
	const QPointer<Wnd> alive(this);
	msgResult = 0;
	const INT_PTR r = dlgProc(h, msg, wp, lp);
	if (!alive)
		return 0;
	if (r)
		return msg == WM_CTLCOLOREDIT || msg == WM_CTLCOLORSTATIC || msg == WM_INITDIALOG ? r : msgResult;
	return native(msg, wp, lp);
}

LRESULT Wnd::native(UINT msg, WPARAM wp, LPARAM lp)
{
	if (_ev && msg == _evMsg)
	{
		if (_evDone)
			return 0;
		_evDone = true;
		if (_evInner)
			_evLater = !deliverInner(_ev);
		else
			static_cast<QObject*>(w)->event(_ev);
		return 0;
	}
	switch (msg)
	{
	case WM_SETREDRAW:
		w->setUpdatesEnabled(wp != 0);
		return 0;
	case WM_SETFONT:
		font = reinterpret_cast<HGDIOBJ>(wp);
		applyFont(font ? gdi(font)->font : defaultFont()->font);
		return 0;
	case WM_GETFONT: return reinterpret_cast<LRESULT>(font);
	case WM_SETTEXT:
		setText(qs(reinterpret_cast<const wchar_t*>(lp)));
		return TRUE;
	case WM_GETTEXTLENGTH: return static_cast<LRESULT>(text().size());
	case WM_GETTEXT:
	{
		if (!lp || wp == 0)
			return 0;
		const std::wstring t = text();
		lstrcpynW(reinterpret_cast<wchar_t*>(lp), t.c_str(), static_cast<int>(wp));
		return static_cast<LRESULT>(std::min<size_t>(t.size(), wp - 1));
	}
	case WM_SYSCOMMAND:
		switch (wp & 0xFFF0)
		{
		case SC_CLOSE: return dispatch(WM_CLOSE, 0, 0);
		case SC_MINIMIZE: w->showMinimized(); break;
		case SC_MAXIMIZE: w->showMaximized(); break;
		case SC_RESTORE: w->showNormal(); break;
		default: break;
		}
		return 0;
	case WM_CLOSE:
		if (dlgProc)
			dispatch(WM_COMMAND, IDCANCEL, 0);
		else
			DestroyWindow(h);
		return 0;
	case WM_NEXTDLGCTL:
		if (lp)
			SetFocus(reinterpret_cast<HWND>(wp));
		return 0;
	case WM_CONTEXTMENU: // DefWindowProc: up to the parent, with the window that was clicked
		return parent ? parent->dispatch(msg, wp, lp) : 0;
	default: return 0;
	}
}

LRESULT Wnd::command(UINT code)
{
	return parent ? parent->dispatch(WM_COMMAND, MAKEWPARAM(id, code), reinterpret_cast<LPARAM>(h)) : 0;
}

LRESULT Wnd::notify(NMHDR* hdr, UINT code)
{
	hdr->hwndFrom = h;
	hdr->idFrom = static_cast<UINT_PTR>(id);
	hdr->code = code;
	return parent ? parent->dispatch(WM_NOTIFY, static_cast<WPARAM>(id), reinterpret_cast<LPARAM>(hdr)) : 0;
}

LRESULT Wnd::notify(UINT code)
{
	NMHDR hdr{};
	return notify(&hdr, code);
}

void Wnd::sendSize()
{
	const QSize s = w->size();
	dispatch(WM_SIZE, w->isMaximized() ? SIZE_MAXIMIZED : w->isMinimized() ? SIZE_MINIMIZED : SIZE_RESTORED, MAKELPARAM(s.width(), s.height()));
}

void Wnd::updateLimits()
{
	if (parent || !(style & WS_THICKFRAME) || (!dlgProc && !classProc))
		return;
	MINMAXINFO mm{};
	mm.ptMaxTrackSize = POINT{ QWIDGETSIZE_MAX, QWIDGETSIZE_MAX };
	dispatch(WM_GETMINMAXINFO, 0, reinterpret_cast<LPARAM>(&mm));
	const QSize screen = w->screen()->availableSize(); // a window can't need more than the screen
	const QSize lo(std::clamp<int>(mm.ptMinTrackSize.x, 0, screen.width()), std::clamp<int>(mm.ptMinTrackSize.y, 0, screen.height()));
	const QSize hi(std::clamp<int>(mm.ptMaxTrackSize.x, std::max(lo.width(), 1), QWIDGETSIZE_MAX), std::clamp<int>(mm.ptMaxTrackSize.y, std::max(lo.height(), 1), QWIDGETSIZE_MAX));
	if (w->minimumSize() != lo)
		w->setMinimumSize(lo);
	if (w->maximumSize() != hi)
		w->setMaximumSize(hi);
}

void Wnd::destroy()
{
	const QPointer<Wnd> alive(this);
	dispatch(WM_DESTROY, 0, 0);
	if (!alive)
		return;
	for (const auto& k : std::vector<Wnd*>(kids))
		if (std::find(kids.begin(), kids.end(), k) != kids.end())
			k->destroy();
	// popups it owns: tooltips
	std::vector<Wnd*> owned;
	for (const auto& [handle, x] : windows())
		if (x->owner == h && !x->parent)
			owned.push_back(x);
	for (Wnd* x : owned)
		x->destroy();
	if (!alive)
		return;
	dispatch(WM_NCDESTROY, 0, 0);
	if (!alive)
		return;
	QWidget* q = w;
	windows().erase(h);
	disconnect(q, nullptr, this, nullptr);
	q->removeEventFilter(this);
	if (inner)
		inner->removeEventFilter(this);
	for (const auto& [timer, t] : timers)
		killTimer(t);
	timers.clear();
	if (parent)
	{
		parent->kids.erase(std::remove(parent->kids.begin(), parent->kids.end(), this), parent->kids.end());
		parent = nullptr;
	}
	q->hide();
	q->deleteLater(); // it may be in the middle of its own event
	deleteLater();
}

void Wnd::timerEvent(QTimerEvent* e)
{
	if (e->timerId() == _moveTimer)
	{
		if (QGuiApplication::mouseButtons() != Qt::NoButton)
			return;
		killTimer(_moveTimer);
		_moveTimer = 0;
		sizeMove = false;
		dispatch(WM_EXITSIZEMOVE, 0, 0);
		return;
	}
	for (const auto& [timer, t] : timers)
		if (t == e->timerId())
		{
			dispatch(WM_TIMER, timer, 0);
			return;
		}
}

bool Wnd::fromQt(UINT msg, WPARAM wp, LPARAM lp, QEvent* e, bool isInner)
{
	const auto saved = std::make_tuple(_ev, _evMsg, _evInner, _evDone, _evLater);
	_ev = e;
	_evMsg = msg;
	_evInner = isInner;
	_evDone = _evLater = false;
	const QPointer<Wnd> alive(this);
	dispatch(msg, wp, lp);
	if (!alive)
		return true;
	const bool later = _evLater;
	if (!_evDone)
		e->accept();
	std::tie(_ev, _evMsg, _evInner, _evDone, _evLater) = saved;
	return !later;
}

bool Wnd::eventFilter(QObject* o, QEvent* e)
{
	if (!w)
		return false;
	const bool in = o != w;
	const bool watched = !subs.empty() || classProc || userProc;
	const bool top = !parent && (dlgProc || classProc);
	auto place = [&](const QPoint& p) {
		const QPoint c = in && cls != L"Scintilla" ? inner->mapTo(w, p) : p;
		return MAKELPARAM(c.x(), c.y());
	};
	switch (e->type())
	{
	case QEvent::MouseButtonPress:
	case QEvent::MouseButtonRelease:
	case QEvent::MouseButtonDblClick:
	case QEvent::MouseMove:
	{
		if (!watched && cls != WC_TABCONTROL)
			return false;
		const auto* me = static_cast<QMouseEvent*>(e);
		UINT msg = WM_MOUSEMOVE;
		if (e->type() != QEvent::MouseMove)
		{
			const bool up = e->type() == QEvent::MouseButtonRelease, twice = e->type() == QEvent::MouseButtonDblClick;
			if (me->button() == Qt::LeftButton)
				msg = up ? WM_LBUTTONUP : twice ? WM_LBUTTONDBLCLK : WM_LBUTTONDOWN;
			else if (me->button() == Qt::RightButton)
				msg = up ? WM_RBUTTONUP : WM_RBUTTONDOWN;
			else if (me->button() == Qt::MiddleButton && !up)
				msg = WM_MBUTTONDOWN;
			else
				return false;
		}
		const WPARAM keys = (me->buttons() & Qt::LeftButton ? MK_LBUTTON : 0) | (me->buttons() & Qt::RightButton ? MK_RBUTTON : 0)
			| (me->modifiers() & Qt::ShiftModifier ? 4 : 0) | (me->modifiers() & Qt::ControlModifier ? 8 : 0);
		return fromQt(msg, keys, place(me->position().toPoint()), e, in);
	}
	case QEvent::Wheel:
		return watched && fromQt(WM_MOUSEWHEEL, static_cast<WPARAM>(static_cast<DWORD>(static_cast<QWheelEvent*>(e)->angleDelta().y()) << 16), 0, e, in);
	case QEvent::KeyPress:
	{
		if (in)
			return false;
		auto* ke = static_cast<QKeyEvent*>(e);
		if (dlgProc && !parent) // IsDialogMessage
		{
			if (ke->key() == Qt::Key_Escape)
			{
				dispatch(WM_COMMAND, IDCANCEL, 0);
				return true;
			}
			if (ke->key() == Qt::Key_Return || ke->key() == Qt::Key_Enter)
			{
				if (auto* b = qobject_cast<QPushButton*>(QApplication::focusWidget()); b && b->window() == w)
				{
					b->click();
					return true;
				}
				for (const Wnd* k : kids)
					if (k->cls == WC_BUTTON && ((k->style & BS_TYPEMASK) == BS_DEFPUSHBUTTON || (k->style & BS_TYPEMASK) == BS_DEFSPLITBUTTON) && k->w->isEnabled())
					{
						SendMessage(k->h, BM_CLICK, 0, 0);
						return true;
					}
				dispatch(WM_COMMAND, IDOK, 0);
				return true;
			}
			return false;
		}
		if (!watched && cls != WC_LISTVIEW)
			return false;
		const int vk = vkOf(ke);
		if (!vk)
			return false;
		QKeyEvent* const before = g_key;
		g_key = ke;
		const bool sys = (ke->modifiers() & Qt::AltModifier) && !(ke->modifiers() & Qt::ControlModifier);
		const bool r = fromQt(sys ? WM_SYSKEYDOWN : WM_KEYDOWN, static_cast<WPARAM>(vk), 1, e, false);
		g_key = before;
		return r;
	}
	case QEvent::ShortcutOverride:
		// the keys a subclassed control handles itself: Enter, Esc and Tab of the inline editors, Del, F4...
		if (!in && watched && !classProc)
		{
			const auto* ke = static_cast<QKeyEvent*>(e);
			if (cls == WC_LISTVIEW || (cls == WC_EDIT && (ke->key() == Qt::Key_Escape || ke->key() == Qt::Key_Return || ke->key() == Qt::Key_Tab)))
				e->accept();
			if (cls == L"Scintilla" && (ke->key() == Qt::Key_Escape || ke->key() == Qt::Key_Delete || ke->key() == Qt::Key_Return || ke->key() == Qt::Key_Space))
			{
				e->accept();
				return true;
			}
		}
		return false;
	case QEvent::FocusIn:
	case QEvent::FocusOut:
		if (in)
			return false;
		if (cls == WC_COMBOBOX)
			command(e->type() == QEvent::FocusIn ? CBN_SETFOCUS : CBN_KILLFOCUS);
		if (cls == WC_EDIT)
		{
			const QPointer<Wnd> alive(this);
			command(e->type() == QEvent::FocusIn ? EN_SETFOCUS : EN_KILLFOCUS);
			if (!alive)
				return true;
		}
		return watched && fromQt(e->type() == QEvent::FocusIn ? WM_SETFOCUS : WM_KILLFOCUS, 0, 0, e, false);
	case QEvent::ContextMenu:
	{
		const auto* ce = static_cast<QContextMenuEvent*>(e);
		if (cls == WC_EDIT || cls == WC_COMBOBOX) // their own menu
			return false;
		if (!watched && !top && !parent)
			return false;
		const LPARAM at = ce->reason() == QContextMenuEvent::Keyboard ? -1 : MAKELPARAM(ce->globalPos().x(), ce->globalPos().y());
		dispatch(WM_CONTEXTMENU, reinterpret_cast<WPARAM>(h), at);
		e->accept();
		return true;
	}
	case QEvent::EnabledChange:
		if (!in && watched)
			dispatch(WM_ENABLE, w->isEnabled(), 0);
		return false;
	case QEvent::Paint:
		if (!in && top)
			dispatch(WM_PAINT, 0, 0);
		return false;
	case QEvent::Resize:
		if (!in && (top || classProc || watched))
		{
			static_cast<QObject*>(w)->event(e);
			sendSize();
			if (top && e->spontaneous() && !sizeMove && QGuiApplication::mouseButtons() != Qt::NoButton)
			{
				sizeMove = true;
				dispatch(WM_ENTERSIZEMOVE, 0, 0);
			}
			if (sizeMove)
			{
				if (_moveTimer)
					killTimer(_moveTimer);
				_moveTimer = startTimer(250);
			}
			return true;
		}
		return false;
	case QEvent::Move:
		if (!in && top)
		{
			dispatch(WM_MOVE, 0, MAKELPARAM(w->x(), w->y()));
			if (e->spontaneous() && w->isActiveWindow())
			{
				if (!sizeMove)
				{
					sizeMove = true;
					dispatch(WM_ENTERSIZEMOVE, 0, 0);
				}
				if (_moveTimer)
					killTimer(_moveTimer);
				_moveTimer = startTimer(250); // the window manager doesn't say when the drag ends
			}
		}
		return false;
	case QEvent::Show:
	case QEvent::Hide:
		if (!in && top && !e->spontaneous())
		{
			if (e->type() == QEvent::Show)
				updateLimits();
			dispatch(WM_SHOWWINDOW, e->type() == QEvent::Show, 0);
		}
		return false;
	case QEvent::WindowActivate:
	case QEvent::WindowDeactivate:
		if (!in && top)
			dispatch(WM_ACTIVATE, e->type() == QEvent::WindowActivate ? WA_ACTIVE : WA_INACTIVE, 0);
		return false;
	case QEvent::Close:
		if (!in && top)
		{
			e->ignore();
			dispatch(WM_SYSCOMMAND, SC_CLOSE, 0);
			return true;
		}
		return false;
	default: return false;
	}
}
} // namespace mrw

// ---- windows

HWND nplxTrack(void* q)
{
	if (!q)
		return nullptr;
	if (!find(q) && others().insert(q).second)
	{
		ensureFilter();
		QObject::connect(static_cast<QWidget*>(q), &QObject::destroyed, qApp, [q] { others().erase(q); });
	}
	return q;
}

ATOM RegisterClass(const WNDCLASS* wc)
{
	classes()[lower(wc->lpszClassName)] = ClassInfo{ wc->lpfnWndProc };
	return 1;
}

HWND CreateWindowExW(DWORD ex, const wchar_t* cls, const wchar_t* text, DWORD style, int x, int y, int cx, int cy, HWND parent, HMENU id, HINSTANCE, void* param)
{
	QWidget* pw = widget(parent);
	const std::wstring name = lower(cls);
	const auto known = classes().find(name);
	Wnd* n = nullptr;
	const bool child = (style & WS_CHILD) != 0;
	if (known != classes().end())
	{
		auto* q = new QWidget(pw, child ? Qt::Widget : Qt::Dialog | Qt::WindowTitleHint | Qt::WindowSystemMenuHint | Qt::WindowCloseButtonHint | Qt::WindowMinMaxButtonsHint);
		n = new Wnd(q, cls);
		n->classProc = known->second.proc;
	}
	else
		n = makeControl(name, ex, style, pw, qs(text));
	if (!n)
	{
		SetLastError(ERROR_INVALID_PARAMETER);
		return nullptr;
	}
	n->style = style & ~static_cast<DWORD>(WS_VISIBLE);
	n->ex = ex;
	if (child)
	{
		n->id = static_cast<int>(reinterpret_cast<intptr_t>(id));
		if ((n->parent = find(parent)))
			n->parent->kids.push_back(n);
	}
	else
		n->owner = parent;
	n->w->setObjectName(child ? QStringLiteral("mr%1").arg(n->id) : QStringLiteral("MultiReplace%1").arg(qs(cls)));
	if (known != classes().end())
		n->setText(qs(text));
	const HWND h = n->h;
	if (known != classes().end())
	{
		CREATESTRUCT cs{};
		cs.lpCreateParams = param;
		cs.hwndParent = parent;
		cs.x = x; cs.y = y; cs.cx = cx; cs.cy = cy;
		cs.lpszName = text;
		cs.lpszClass = cls;
		cs.style = static_cast<LONG>(style);
		cs.dwExStyle = ex;
		if (n->dispatch(WM_CREATE, 0, reinterpret_cast<LPARAM>(&cs)) == -1)
		{
			DestroyWindow(h);
			return nullptr;
		}
	}
	if (x != CW_USEDEFAULT && (cx > 0 || cy > 0 || x || y))
		MoveWindow(h, x, y, cx, cy, FALSE);
	if ((style & WS_VISIBLE) && n->cls != TOOLTIPS_CLASS)
		n->w->show();
	else if (child)
		n->w->hide(); // explicitly, or it would show with its parent
	return h;
}

HWND nplxCreateDialog(HWND owner, const char* objectName, const wchar_t* title, int cx, int cy, bool resizable, DLGPROC proc, LPARAM param)
{
	Qt::WindowFlags flags = Qt::Dialog | Qt::WindowTitleHint | Qt::WindowSystemMenuHint | Qt::WindowCloseButtonHint;
	auto* q = new QWidget(widget(owner), flags);
	q->setObjectName(QString::fromUtf8(objectName));
	q->setWindowTitle(qs(title));
	auto* n = new Wnd(q, L"#32770");
	n->style = WS_CAPTION | WS_SYSMENU | (resizable ? WS_THICKFRAME : 0);
	n->owner = owner;
	n->dlgProc = proc;
	q->resize(cx, cy);
	const HWND h = n->h;
	n->dispatch(WM_INITDIALOG, 0, param);
	return h;
}

void nplxDockContent(HWND h)
{
	if (Wnd* x = find(h))
		x->owner = nullptr;
}

BOOL DestroyWindow(HWND h)
{
	Wnd* x = find(h);
	if (!x || !x->w)
		return FALSE;
	x->destroy();
	return TRUE;
}

HWND GetDlgItem(HWND dlg, int id)
{
	if (const Wnd* d = find(dlg))
		for (const Wnd* k : d->kids)
			if (k->id == id)
				return k->h;
	return nullptr;
}

int GetDlgCtrlID(HWND h)
{
	const Wnd* x = find(h);
	return x ? x->id : 0;
}

LRESULT SendMessageW(HWND h, UINT msg, WPARAM w, LPARAM l)
{
	if (Wnd* x = find(h))
		return x->w ? x->dispatch(msg, w, l) : 0;
	return unknownMessage(h, msg, w, l);
}

BOOL PostMessage(HWND h, UINT msg, WPARAM w, LPARAM l)
{
	if (!IsWindow(h))
		return FALSE;
	QTimer::singleShot(0, qApp, [h, msg, w, l] {
		if (IsWindow(h))
			SendMessageW(h, msg, w, l);
	});
	return TRUE;
}

// Qt dispatches: a message loop with it runs the events that wait, and gets nothing to dispatch itself
BOOL PeekMessage(MSG*, HWND, UINT lo, UINT hi, UINT)
{
	if (lo == 0 && hi == 0)
		QCoreApplication::processEvents();
	return FALSE;
}

BOOL WaitMessage()
{
	QCoreApplication::processEvents(QEventLoop::WaitForMoreEvents);
	return TRUE;
}

UINT RegisterWindowMessageW(const wchar_t* name)
{
	static std::map<std::wstring, UINT> ids;
	return ids.try_emplace(name, 0xC000 + static_cast<UINT>(ids.size())).first->second;
}

LRESULT DefWindowProc(HWND h, UINT msg, WPARAM w, LPARAM l) { return nativeThunk(h, msg, w, l); }
LRESULT CallWindowProc(WNDPROC p, HWND h, UINT msg, WPARAM w, LPARAM l) { return p ? p(h, msg, w, l) : nativeThunk(h, msg, w, l); }

BOOL SetWindowSubclass(HWND h, SUBCLASSPROC p, UINT_PTR id, DWORD_PTR ref)
{
	Wnd* x = find(h);
	if (!x)
		return FALSE;
	for (auto& s : x->subs)
		if (s.proc == p && s.id == id)
		{
			s.ref = ref;
			return TRUE;
		}
	x->subs.push_back({ p, id, ref });
	return TRUE;
}

BOOL RemoveWindowSubclass(HWND h, SUBCLASSPROC p, UINT_PTR id)
{
	Wnd* x = find(h);
	if (!x)
		return FALSE;
	const auto it = std::find_if(x->subs.begin(), x->subs.end(), [&](const Wnd::Sub& s) { return s.proc == p && s.id == id; });
	if (it == x->subs.end())
		return FALSE;
	x->subs.erase(it);
	return TRUE;
}

LRESULT DefSubclassProc(HWND h, UINT msg, WPARAM w, LPARAM l)
{
	Wnd* x = find(h);
	if (!x)
		return 0;
	for (size_t i = g_frames.size(); i-- > 0;)
		if (g_frames[i].wnd == x)
		{
			// the frame stays while deeper procedures run: each pushes its own
			return x->level(g_frames[i].level, msg, w, l);
		}
	return x->native(msg, w, l);
}

HHOOK SetWindowsHookEx(int type, HOOKPROC p, HINSTANCE, DWORD)
{
	if (type == WH_KEYBOARD_LL) // keys of the desktop (Win+arrows) aren't ours to take on Linux
		return nullptr;
	ensureFilter();
	g_hooks.push_back(new Hook{ type, p });
	return g_hooks.back();
}

BOOL UnhookWindowsHookEx(HHOOK h)
{
	const auto it = std::find(g_hooks.begin(), g_hooks.end(), static_cast<Hook*>(h));
	if (it == g_hooks.end())
		return FALSE;
	delete *it;
	g_hooks.erase(it);
	return TRUE;
}

UINT_PTR SetTimer(HWND h, UINT_PTR id, UINT ms, TIMERPROC)
{
	Wnd* x = find(h);
	if (!x)
		return 0;
	KillTimer(h, id);
	x->timers[id] = x->startTimer(static_cast<int>(ms));
	return id;
}

BOOL KillTimer(HWND h, UINT_PTR id)
{
	Wnd* x = find(h);
	if (!x)
		return FALSE;
	const auto it = x->timers.find(id);
	if (it == x->timers.end())
		return FALSE;
	x->killTimer(it->second);
	x->timers.erase(it);
	return TRUE;
}

LONG_PTR SetWindowLongPtr(HWND h, int index, LONG_PTR v)
{
	Wnd* x = find(h);
	if (!x)
		return 0;
	LONG_PTR old = GetWindowLongPtr(h, index);
	switch (index)
	{
	case GWLP_USERDATA: x->userData = v; break;
	case DWLP_MSGRESULT: x->msgResult = v; break;
	case GWLP_WNDPROC: x->userProc = reinterpret_cast<WNDPROC>(v) == nativeThunk ? nullptr : reinterpret_cast<WNDPROC>(v); break;
	case GWL_STYLE:
		x->style = static_cast<DWORD>(v) & ~static_cast<DWORD>(WS_VISIBLE);
		x->restyled();
		break;
	case GWL_EXSTYLE: x->ex = static_cast<DWORD>(v); break;
	case GWLP_HWNDPARENT: x->owner = reinterpret_cast<HWND>(v); break;
	case GWLP_ID: x->id = static_cast<int>(v); break;
	default: break;
	}
	return old;
}

LONG_PTR GetWindowLongPtr(HWND h, int index)
{
	const Wnd* x = find(h);
	if (!x)
		return 0;
	switch (index)
	{
	case GWLP_USERDATA: return x->userData;
	case DWLP_MSGRESULT: return x->msgResult;
	case GWLP_WNDPROC: return reinterpret_cast<LONG_PTR>(x->userProc ? x->userProc : nativeThunk);
	case GWL_STYLE: return static_cast<LONG_PTR>(x->style | (x->w->isHidden() ? 0 : WS_VISIBLE));
	case GWL_EXSTYLE: return static_cast<LONG_PTR>(x->ex);
	case GWLP_HWNDPARENT: return reinterpret_cast<LONG_PTR>(x->owner);
	case GWLP_ID: return x->id;
	default: return 0;
	}
}

BOOL IsWindow(HWND h) { return widget(h) != nullptr; }
BOOL IsWindowVisible(HWND h) { const QWidget* q = widget(h); return q && q->isVisible(); }
BOOL IsWindowEnabled(HWND h) { const QWidget* q = widget(h); return q && !q->testAttribute(Qt::WA_ForceDisabled) && (q->isEnabled() || !q->isWindow()); }
BOOL IsChild(HWND parent, HWND h)
{
	const QWidget* p = widget(parent);
	const QWidget* q = widget(h);
	return p && q && p != q && p->isAncestorOf(q);
}
BOOL IsIconic(HWND h) { const QWidget* q = widget(h); return q && q->window()->isMinimized(); }
BOOL IsZoomed(HWND h) { const QWidget* q = widget(h); return q && (q->isMaximized() || q->isFullScreen()); }

BOOL EnableWindow(HWND h, BOOL on)
{
	QWidget* q = widget(h);
	if (!q)
		return FALSE;
	const bool was = IsWindowEnabled(h);
	if (was != (on != FALSE))
		q->setEnabled(on != FALSE);
	return !was;
}

BOOL ShowWindow(HWND h, int cmd)
{
	QWidget* q = widget(h);
	if (!q)
		return FALSE;
	const bool was = !q->isHidden();
	switch (cmd)
	{
	case SW_HIDE: q->hide(); break;
	case SW_MAXIMIZE: q->showMaximized(); break;
	case SW_SHOWMINIMIZED: q->showMinimized(); break;
	case SW_RESTORE: q->showNormal(); break;
	default:
		if (q->isWindow())
		{
			const bool active = cmd == SW_SHOW || cmd == SW_SHOWNORMAL;
			q->setAttribute(Qt::WA_ShowWithoutActivating, !active);
			q->show();
			if (active)
			{
				q->raise();
				q->activateWindow();
			}
		}
		else
			q->show();
		break;
	}
	return was;
}

HWND GetParent(HWND h)
{
	if (const Wnd* x = find(h))
		return x->parent ? x->parent->h : x->owner ? x->owner : nplxTrack(x->w->parentWidget());
	QWidget* q = widget(h);
	if (!q || !q->parentWidget())
		return nullptr;
	return nplxTrack(q->parentWidget());
}

HWND SetParent(HWND, HWND) { return nullptr; }

HWND GetWindow(HWND h, UINT what)
{
	const Wnd* x = find(h);
	if (!x)
		return nullptr;
	if (what == GW_CHILD)
		return x->kids.empty() ? nullptr : x->kids.front()->h;
	if (what == GW_OWNER)
		return x->owner;
	if (!x->parent)
		return nullptr;
	const auto& all = x->parent->kids;
	const auto it = std::find(all.begin(), all.end(), x);
	if (what == GW_HWNDNEXT)
		return it == all.end() || it + 1 == all.end() ? nullptr : (*(it + 1))->h;
	if (what == GW_HWNDPREV)
		return it == all.end() || it == all.begin() ? nullptr : (*(it - 1))->h;
	return all.front()->h;
}

HWND FindWindowExW(HWND parent, HWND after, const wchar_t* cls, const wchar_t* text)
{
	const Wnd* p = find(parent);
	if (!p)
		return nullptr;
	bool from = !after;
	for (const Wnd* k : p->kids)
	{
		if (from && (!cls || lower(cls) == lower(k->cls)) && (!text || k->text() == text))
			return k->h;
		from = from || k->h == after;
	}
	return nullptr;
}

int GetClassNameW(HWND h, wchar_t* out, int n)
{
	const Wnd* x = find(h);
	lstrcpynW(out, x ? x->cls.c_str() : isHostView(h) ? L"Scintilla" : L"", n);
	return static_cast<int>(std::wcslen(out));
}

BOOL EnumThreadWindows(DWORD, WNDENUMPROC p, LPARAM l)
{
	std::vector<HWND> all;
	for (const auto& [h, x] : windows())
		if (!x->parent)
			all.push_back(h);
	for (const HWND h : all)
		if (IsWindow(h) && !p(h, l))
			return FALSE;
	return TRUE;
}

HWND SetFocus(HWND h)
{
	const HWND before = GetFocus();
	if (QWidget* q = widget(h))
		q->setFocus(Qt::OtherFocusReason);
	return before;
}

HWND GetFocus() { return focusHandle(); }
HWND GetActiveWindow() { return nplxTrack(QApplication::activeWindow()); }
HWND GetForegroundWindow() { return GetActiveWindow(); }

BOOL SetForegroundWindow(HWND h)
{
	QWidget* q = widget(h);
	if (!q)
		return FALSE;
	q->window()->raise();
	q->window()->activateWindow();
	return TRUE;
}
BOOL BringWindowToTop(HWND h) { return SetForegroundWindow(h); }

// Qt sends the moves of a drag to the widget that was pressed anyway
HWND SetCapture(HWND h) { return std::exchange(g_capture, h); }
HWND GetCapture() { return g_capture; }
BOOL ReleaseCapture()
{
	if (const HWND h = std::exchange(g_capture, nullptr))
		SendMessageW(h, WM_CAPTURECHANGED, 0, 0);
	return TRUE;
}

BOOL SetWindowTextW(HWND h, const wchar_t* s)
{
	if (Wnd* x = find(h))
	{
		x->dispatch(WM_SETTEXT, 0, reinterpret_cast<LPARAM>(s ? s : L""));
		return TRUE;
	}
	if (auto* e = qobject_cast<QLineEdit*>(widget(h)))
	{
		e->setText(qs(s));
		return TRUE;
	}
	return FALSE;
}

int GetWindowTextW(HWND h, wchar_t* out, int n)
{
	if (!out || n <= 0)
		return 0;
	out[0] = L'\0';
	return static_cast<int>(SendMessageW(h, WM_GETTEXT, static_cast<WPARAM>(n), reinterpret_cast<LPARAM>(out)));
}

int GetWindowTextLengthW(HWND h) { return static_cast<int>(SendMessageW(h, WM_GETTEXTLENGTH, 0, 0)); }
UINT GetDlgItemTextW(HWND d, int id, wchar_t* out, int n) { return static_cast<UINT>(GetWindowTextW(GetDlgItem(d, id), out, n)); }

BOOL CheckDlgButton(HWND d, int id, UINT state) { SendMessageW(GetDlgItem(d, id), BM_SETCHECK, state, 0); return TRUE; }
UINT IsDlgButtonChecked(HWND d, int id) { return static_cast<UINT>(SendMessageW(GetDlgItem(d, id), BM_GETCHECK, 0, 0)); }
BOOL CheckRadioButton(HWND d, int first, int last, int id)
{
	const Wnd* x = find(d);
	if (!x)
		return FALSE;
	for (const Wnd* k : std::vector<Wnd*>(x->kids))
		if (k->id >= first && k->id <= last)
			SendMessageW(k->h, BM_SETCHECK, k->id == id ? BST_CHECKED : BST_UNCHECKED, 0);
	return TRUE;
}

// ---- geometry. The rectangle of a top-level window is its position and its size without the title bar and borders
// of the window manager: those are known only once it is shown, and positions would drift between sessions.

BOOL SetWindowPos(HWND h, HWND after, int x, int y, int cx, int cy, UINT flags)
{
	QWidget* q = widget(h);
	if (!q)
		return FALSE;
	Wnd* n = find(h);
	const QSize before = q->size();
	if (n && q->isWindow())
		n->updateLimits();
	if (!(flags & SWP_NOMOVE))
		q->move(x, y);
	if (!(flags & SWP_NOSIZE))
		q->resize(std::max(cx, 0), std::max(cy, 0));
	if (n && q->size() != before && !q->isVisible() && (n->dlgProc || n->classProc)) // Qt tells a hidden widget later
		n->sendSize();
	if (!(flags & SWP_NOZORDER) && after == HWND_TOP && (!q->isWindow() || !(flags & SWP_NOACTIVATE)))
		q->raise();
	if (flags & SWP_SHOWWINDOW)
		ShowWindow(h, (flags & SWP_NOACTIVATE) ? SW_SHOWNA : SW_SHOW);
	if (flags & SWP_HIDEWINDOW)
		q->hide();
	return TRUE;
}

BOOL MoveWindow(HWND h, int x, int y, int cx, int cy, BOOL) { return SetWindowPos(h, nullptr, x, y, cx, cy, SWP_NOZORDER | SWP_NOACTIVATE); }
HDWP BeginDeferWindowPos(int) { return reinterpret_cast<HDWP>(static_cast<intptr_t>(1)); }
HDWP DeferWindowPos(HDWP d, HWND h, HWND after, int x, int y, int cx, int cy, UINT flags)
{
	SetWindowPos(h, after, x, y, cx, cy, flags);
	return d;
}
BOOL EndDeferWindowPos(HDWP) { return TRUE; }

BOOL GetWindowRect(HWND h, RECT* r)
{
	QWidget* q = widget(h);
	if (!q)
		return FALSE;
	const QPoint at = q->isWindow() ? q->pos() : q->mapToGlobal(QPoint(0, 0));
	*r = rc(QRect(at, q->size()));
	return TRUE;
}

BOOL GetClientRect(HWND h, RECT* r)
{
	const QWidget* q = client(h);
	if (!q)
		return FALSE;
	*r = RECT{ 0, 0, q->width(), q->height() };
	return TRUE;
}

BOOL ClientToScreen(HWND h, POINT* p)
{
	const QWidget* q = client(h);
	if (!q)
		return FALSE;
	const QPoint g = q->mapToGlobal(QPoint(p->x, p->y));
	*p = POINT{ g.x(), g.y() };
	return TRUE;
}

BOOL ScreenToClient(HWND h, POINT* p)
{
	const QWidget* q = client(h);
	if (!q)
		return FALSE;
	const QPoint g = q->mapFromGlobal(QPoint(p->x, p->y));
	*p = POINT{ g.x(), g.y() };
	return TRUE;
}

int MapWindowPoints(HWND from, HWND to, POINT* p, UINT n)
{
	for (UINT i = 0; i < n; ++i)
	{
		if (from)
			ClientToScreen(from, p + i);
		if (to)
			ScreenToClient(to, p + i);
	}
	return 1;
}

BOOL InvalidateRect(HWND h, const RECT* r, BOOL)
{
	QWidget* q = client(h);
	if (!q)
		return FALSE;
	if (const Wnd* x = find(h); x && x->inner && x->inner != q)
		x->inner->update();
	if (r)
		q->update(qr(*r));
	else
		q->update();
	return TRUE;
}

BOOL RedrawWindow(HWND h, const RECT* r, HRGN, UINT flags)
{
	if (!(flags & (RDW_INVALIDATE | RDW_ERASE)))
		return TRUE;
	InvalidateRect(h, r, TRUE);
	if (flags & RDW_ALLCHILDREN)
		if (const Wnd* x = find(h))
			for (const Wnd* k : x->kids)
				InvalidateRect(k->h, nullptr, TRUE);
	return TRUE;
}

BOOL UpdateWindow(HWND) { return TRUE; } // Qt paints on return to the event loop

BOOL SetLayeredWindowAttributes(HWND h, COLORREF, BYTE alpha, DWORD)
{
	if (QWidget* q = widget(h))
		q->setWindowOpacity(alpha / 255.0);
	return TRUE;
}

int SetWindowRgn(HWND h, HRGN rgn, BOOL)
{
	QWidget* q = widget(h);
	if (!q)
		return 0;
	if (rgn)
	{
		q->setMask(QRegion(gdi(rgn)->region));
		DeleteObject(rgn);
	}
	else
		q->clearMask();
	return 1;
}

int GetWindowRgnBox(HWND h, RECT* r)
{
	const QWidget* q = widget(h);
	if (!q || q->mask().isEmpty())
		return ERROR;
	*r = rc(q->mask().boundingRect());
	return 2; // SIMPLEREGION
}

BOOL AdjustWindowRectEx(RECT* r, DWORD, BOOL, DWORD)
{
	OffsetRect(r, 0, 0);
	return TRUE;
}

BOOL GetComboBoxInfo(HWND h, COMBOBOXINFO* info)
{
	auto* c = qobject_cast<QComboBox*>(widget(h));
	if (!c)
		return FALSE;
	const DWORD size = info->cbSize;
	*info = COMBOBOXINFO{};
	info->cbSize = size;
	info->hwndCombo = h;
	info->hwndItem = c->lineEdit() ? nplxTrack(c->lineEdit()) : h;
	info->rcItem = rc(c->rect()); // the closed box: its height is what the callers want
	return TRUE;
}

BOOL FlashWindowEx(const FLASHWINFO* i)
{
	if (QWidget* q = widget(i->hwnd))
		QApplication::alert(q->window(), i->dwFlags == FLASHW_STOP ? 1 : 0);
	return TRUE;
}

HMONITOR MonitorFromPoint(POINT p, DWORD flags)
{
	QScreen* s = QGuiApplication::screenAt(QPoint(p.x, p.y));
	if (s || flags == MONITOR_DEFAULTTONULL)
		return s;
	int best = INT_MAX;
	for (QScreen* x : QGuiApplication::screens())
	{
		const QRect g = x->geometry();
		const int dx = std::max({ g.left() - p.x, p.x - g.right(), 0 }), dy = std::max({ g.top() - p.y, p.y - g.bottom(), 0 });
		if (dx + dy < best)
		{
			best = dx + dy;
			s = x;
		}
	}
	return s;
}

HMONITOR MonitorFromRect(const RECT* r, DWORD flags)
{
	QScreen* most = nullptr;
	int area = 0;
	for (QScreen* x : QGuiApplication::screens())
	{
		const QRect i = x->geometry().intersected(qr(*r));
		if (i.width() * i.height() > area && !i.isEmpty())
		{
			area = i.width() * i.height();
			most = x;
		}
	}
	return most ? most : MonitorFromPoint(POINT{ (r->left + r->right) / 2, (r->top + r->bottom) / 2 }, flags);
}

HMONITOR MonitorFromWindow(HWND h, DWORD flags)
{
	if (const QWidget* q = widget(h))
		return q->screen();
	return flags == MONITOR_DEFAULTTONULL ? nullptr : QGuiApplication::primaryScreen();
}

BOOL GetMonitorInfo(HMONITOR m, MONITORINFO* info)
{
	auto* s = static_cast<QScreen*>(m);
	if (!s || !QGuiApplication::screens().contains(s))
		return FALSE;
	info->rcMonitor = rc(s->geometry());
	info->rcWork = rc(s->availableGeometry());
	info->dwFlags = s == QGuiApplication::primaryScreen();
	return TRUE;
}

BOOL EnumDisplayMonitors(HDC, const RECT*, MONITORENUMPROC p, LPARAM l)
{
	for (QScreen* s : QGuiApplication::screens())
	{
		RECT r = rc(s->geometry());
		if (!p(s, nullptr, &r, l))
			break;
	}
	return TRUE;
}

int GetSystemMetrics(int i)
{
	const QScreen* s = QGuiApplication::primaryScreen();
	const QRect all = s ? s->virtualGeometry() : QRect(0, 0, 1024, 768);
	const QStyle* st = QApplication::style();
	switch (i)
	{
	case SM_CXSCREEN: return s ? s->geometry().width() : all.width();
	case SM_CYSCREEN: return s ? s->geometry().height() : all.height();
	case SM_CXVSCROLL:
	case SM_CYHSCROLL: return st->pixelMetric(QStyle::PM_ScrollBarExtent);
	case SM_CYCAPTION:
	case SM_CYSMCAPTION: return st->pixelMetric(QStyle::PM_TitleBarHeight);
	case SM_CXBORDER:
	case SM_CYBORDER: return 1;
	case SM_CXDRAG:
	case SM_CYDRAG: return QApplication::startDragDistance();
	case SM_CXMENUCHECK:
	case SM_CYMENUCHECK: return st->pixelMetric(QStyle::PM_SmallIconSize);
	case SM_XVIRTUALSCREEN: return all.x();
	case SM_YVIRTUALSCREEN: return all.y();
	case SM_CXVIRTUALSCREEN: return all.width();
	case SM_CYVIRTUALSCREEN: return all.height();
	default: return 0;
	}
}

BOOL GetCursorPos(POINT* p)
{
	const QPoint g = QCursor::pos();
	*p = POINT{ g.x(), g.y() };
	return TRUE;
}

HCURSOR LoadCursor(HINSTANCE, const wchar_t* id) { return const_cast<wchar_t*>(id); }

// only the waiting cursor covers all windows; the others belong to the widget under the mouse
HCURSOR SetCursor(HCURSOR c)
{
	static HCURSOR now = nullptr;
	const HCURSOR wait = const_cast<wchar_t*>(IDC_WAIT);
	if (c == wait && now != wait)
		QApplication::setOverrideCursor(Qt::WaitCursor);
	else if (c != wait && now == wait)
		QApplication::restoreOverrideCursor();
	return std::exchange(now, c);
}

SHORT GetKeyState(int vk)
{
	const Qt::KeyboardModifiers m = g_key && g_key->type() != QEvent::KeyRelease ? g_key->modifiers() : QGuiApplication::keyboardModifiers();
	bool down = false;
	switch (vk)
	{
	case VK_CONTROL: down = m & Qt::ControlModifier; break;
	case VK_SHIFT: down = m & Qt::ShiftModifier; break;
	case VK_MENU: down = m & Qt::AltModifier; break;
	case VK_LWIN:
	case VK_RWIN: down = m & Qt::MetaModifier; break;
	case VK_LBUTTON: down = QGuiApplication::mouseButtons() & Qt::LeftButton; break;
	case VK_RBUTTON: down = QGuiApplication::mouseButtons() & Qt::RightButton; break;
	default: break;
	}
	return down ? static_cast<SHORT>(0x8000) : 0;
}

BOOL MessageBeep(UINT)
{
	QApplication::beep();
	return TRUE;
}

int MessageBoxW(HWND owner, const wchar_t* text, const wchar_t* caption, UINT type)
{
	QWidget* p = widget(owner);
	QWidget* active = QApplication::activeWindow();
	QMessageBox box(active && active->isVisible() ? active : p ? p->window() : nullptr);
	box.setObjectName(QStringLiteral("MultiReplaceMessage"));
	box.setWindowTitle(qs(caption));
	box.setTextFormat(Qt::PlainText);
	box.setText(qs(text).remove(QLatin1Char('\r')));
	switch (type & 0xF0)
	{
	case MB_ICONHAND: box.setIcon(QMessageBox::Critical); break;
	case MB_ICONQUESTION: box.setIcon(QMessageBox::Question); break;
	case MB_ICONEXCLAMATION: box.setIcon(QMessageBox::Warning); break;
	case MB_ICONASTERISK: box.setIcon(QMessageBox::Information); break;
	default: break;
	}
	switch (type & 0x0F)
	{
	case MB_OKCANCEL: box.setStandardButtons(QMessageBox::Ok | QMessageBox::Cancel); break;
	case MB_YESNO: box.setStandardButtons(QMessageBox::Yes | QMessageBox::No); break;
	case MB_YESNOCANCEL: box.setStandardButtons(QMessageBox::Yes | QMessageBox::No | QMessageBox::Cancel); break;
	default: box.setStandardButtons(QMessageBox::Ok); break;
	}
	switch (box.exec())
	{
	case QMessageBox::Ok: return IDOK;
	case QMessageBox::Yes: return IDYES;
	case QMessageBox::No: return IDNO;
	default: return (type & 0x0F) == MB_OK ? IDOK : (type & 0x0F) == MB_YESNO ? IDNO : IDCANCEL;
	}
}

HRESULT TaskDialogIndirect(const TASKDIALOGCONFIG* c, int* button, int*, BOOL* verified)
{
	QWidget* active = QApplication::activeWindow();
	QMessageBox box(active && active->isVisible() ? active : widget(c->hwndParent));
	box.setObjectName(QStringLiteral("MultiReplaceMessage"));
	box.setWindowTitle(qs(c->pszWindowTitle));
	box.setTextFormat(Qt::PlainText);
	const bool head = c->pszMainInstruction && *c->pszMainInstruction;
	box.setText(qs(head ? c->pszMainInstruction : c->pszContent));
	if (head)
		box.setInformativeText(qs(c->pszContent));
	box.setIcon(c->pszMainIcon == TD_ERROR_ICON ? QMessageBox::Critical : c->pszMainIcon == TD_INFORMATION_ICON ? QMessageBox::Information
		: c->pszMainIcon ? QMessageBox::Warning : QMessageBox::NoIcon);
	std::vector<std::pair<QAbstractButton*, int>> ids;
	for (UINT i = 0; i < c->cButtons; ++i)
	{
		auto* b = box.addButton(qs(c->pButtons[i].pszButtonText), QMessageBox::ActionRole);
		ids.emplace_back(b, c->pButtons[i].nButtonID);
		if (c->pButtons[i].nButtonID == c->nDefaultButton)
		{
			box.setDefaultButton(b);
			box.setEscapeButton(b); // the callers treat closing as this choice
		}
	}
	box.exec();
	if (button)
	{
		*button = IDCANCEL;
		for (const auto& [b, id] : ids)
			if (b == box.clickedButton())
				*button = id;
	}
	if (verified)
		*verified = FALSE;
	return S_OK;
}

HINSTANCE ShellExecuteW(HWND, const wchar_t*, const wchar_t* file, const wchar_t*, const wchar_t*, int)
{
	const QString f = qs(file);
	const bool ok = QDesktopServices::openUrl(f.contains(QStringLiteral("://")) ? QUrl(f) : QUrl::fromLocalFile(f));
	return reinterpret_cast<HINSTANCE>(static_cast<intptr_t>(ok ? 42 : 2));
}
