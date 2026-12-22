// This file is part of the NotePadLX port of MultiReplace (GPL-3.0-or-later).
// NPLX: mr_win32.h, drawing with a QPainter behind the HDC, menus and the clipboard.
#include "mr_internal.h"

#include "NplxPluginKit.h"

#include <QActionGroup>
#include <QApplication>
#include <QClipboard>
#include <QFontDatabase>
#include <QFontInfo>
#include <QMenu>
#include <QMenuBar>
#include <QMimeData>
#include <QTimer>

#include <set>

using namespace mrw;

namespace mrw
{
Gdi* gdi(HGDIOBJ o) { return static_cast<Gdi*>(o); }

Gdi* defaultFont()
{
	static Gdi* f = [] {
		auto* g = new Gdi;
		g->stock = true;
		return g;
	}();
	f->font = QApplication::font();
	return f;
}

Dc::Dc(QWidget* w, QPainter* p) : painter(p)
{
	font = w ? w->font() : QApplication::font();
	const QPalette pal = w ? w->palette() : QApplication::palette();
	text = cr(pal.color(QPalette::WindowText));
	back = cr(pal.color(QPalette::Window));
	if (p)
		p->setFont(font);
}
} // namespace mrw

namespace
{
Dc* dcOf(HDC h) { return static_cast<Dc*>(h); }

Gdi* stockBrush(const QColor& c, bool dc = false)
{
	auto* g = new Gdi;
	g->kind = Gdi::Brush;
	g->stock = true;
	g->color = c;
	g->dcBrush = dc;
	return g;
}
} // namespace

HDC GetDC(HWND h) { return new Dc(widget(h)); }
int ReleaseDC(HWND, HDC dc)
{
	delete dcOf(dc);
	return 1;
}

HDC BeginPaint(HWND h, PAINTSTRUCT* ps)
{
	QWidget* q = widget(h);
	auto* dc = new Dc(q);
	if (q && q->testAttribute(Qt::WA_WState_InPaintEvent))
	{
		dc->own = std::make_unique<QPainter>(q);
		dc->painter = dc->own.get();
	}
	*ps = PAINTSTRUCT{};
	ps->hdc = dc;
	if (q)
		ps->rcPaint = rc(q->rect());
	return dc;
}

BOOL EndPaint(HWND, const PAINTSTRUCT* ps)
{
	delete dcOf(ps->hdc);
	return TRUE;
}

int SaveDC(HDC dc)
{
	Dc* d = dcOf(dc);
	d->saved.push_back(*d);
	return static_cast<int>(d->saved.size());
}

BOOL RestoreDC(HDC dc, int n)
{
	Dc* d = dcOf(dc);
	if (d->saved.empty())
		return FALSE;
	const size_t at = n > 0 ? static_cast<size_t>(n) - 1 : d->saved.size() + static_cast<size_t>(n);
	if (at >= d->saved.size())
		return FALSE;
	static_cast<DcState&>(*d) = d->saved[at];
	d->saved.resize(at);
	return TRUE;
}

HGDIOBJ SelectObject(HDC dc, HGDIOBJ o)
{
	Dc* d = dcOf(dc);
	if (!d || !o || gdi(o)->kind != Gdi::Font)
		return nullptr;
	Gdi* before = d->fontObject ? d->fontObject : defaultFont();
	d->fontObject = gdi(o);
	d->font = gdi(o)->font;
	return before;
}

BOOL DeleteObject(HGDIOBJ o)
{
	if (o && !gdi(o)->stock)
		delete gdi(o);
	return TRUE;
}

HGDIOBJ GetStockObject(int i)
{
	static Gdi* white = stockBrush(Qt::white);
	static Gdi* black = stockBrush(Qt::black);
	static Gdi* hollow = stockBrush(QColor());
	static Gdi* own = stockBrush(Qt::white, true);
	switch (i)
	{
	case WHITE_BRUSH: return white;
	case BLACK_BRUSH: return black;
	case DC_BRUSH: return own;
	case DEFAULT_GUI_FONT: return defaultFont();
	default: return hollow;
	}
}

int GetObject(HGDIOBJ o, int size, void* out)
{
	if (!o || gdi(o)->kind != Gdi::Font || size < static_cast<int>(sizeof(LOGFONTW)))
		return 0;
	const Gdi* g = gdi(o);
	LOGFONTW lf = g->lf;
	if (lf.lfHeight == 0) // not made by CreateFont
	{
		lf.lfHeight = -QFontInfo(g->font).pixelSize();
		lf.lfWeight = g->font.weight();
		lstrcpynW(lf.lfFaceName, ws(g->font.family()).c_str(), static_cast<int>(_countof(lf.lfFaceName)));
	}
	*static_cast<LOGFONTW*>(out) = lf;
	return sizeof(LOGFONTW);
}

// The height of a cell (positive) or of the characters (negative). Windows' dialog and code fonts become the ones of
// the desktop
HFONT CreateFontIndirect(const LOGFONTW* lf)
{
	auto* g = new Gdi;
	g->lf = *lf;
	const QString face = qs(lf->lfFaceName);
	static const std::set<QString> fixed{ QStringLiteral("courier new"), QStringLiteral("consolas"), QStringLiteral("lucida console"), QStringLiteral("courier") };
	static const std::set<QString> dialog{ QStringLiteral("ms shell dlg 2"), QStringLiteral("ms shell dlg"), QStringLiteral("segoe ui"), QStringLiteral("tahoma"), QStringLiteral("segoe ui symbol"), QString() };
	if (fixed.count(face.toLower()))
		g->font = QFontDatabase::systemFont(QFontDatabase::FixedFont);
	else if (dialog.count(face.toLower()))
		g->font = QApplication::font();
	else
	{
		g->font = QApplication::font();
		g->font.setFamily(face);
	}
	const int px = lf->lfHeight < 0 ? -lf->lfHeight : (lf->lfHeight * 11 + 6) / 13;
	if (px > 0)
		g->font.setPixelSize(px);
	if (lf->lfWeight >= FW_SEMIBOLD)
		g->font.setBold(true);
	g->font.setItalic(lf->lfItalic);
	g->font.setUnderline(lf->lfUnderline);
	g->font.setStrikeOut(lf->lfStrikeOut);
	return g;
}

HFONT CreateFontW(int h, int, int, int, int weight, DWORD italic, DWORD underline, DWORD strike, DWORD, DWORD, DWORD, DWORD, DWORD, const wchar_t* face)
{
	LOGFONTW lf{};
	lf.lfHeight = h;
	lf.lfWeight = weight;
	lf.lfItalic = italic != 0;
	lf.lfUnderline = underline != 0;
	lf.lfStrikeOut = strike != 0;
	lstrcpynW(lf.lfFaceName, face, static_cast<int>(_countof(lf.lfFaceName)));
	return CreateFontIndirect(&lf);
}

HBRUSH CreateSolidBrush(COLORREF c)
{
	Gdi* g = stockBrush(qc(c));
	g->stock = false;
	return g;
}

HRGN CreateRectRgnIndirect(const RECT* r)
{
	auto* g = new Gdi;
	g->kind = Gdi::Region;
	g->region = qr(*r);
	return g;
}

COLORREF GetSysColor(int i)
{
	const QPalette p = QApplication::palette();
	switch (i)
	{
	case COLOR_WINDOW: return cr(p.color(QPalette::Base));
	case COLOR_WINDOWTEXT: return cr(p.color(QPalette::Text));
	case COLOR_HIGHLIGHT: return cr(p.color(QPalette::Highlight));
	case COLOR_HIGHLIGHTTEXT: return cr(p.color(QPalette::HighlightedText));
	case COLOR_GRAYTEXT: return cr(p.color(QPalette::Disabled, QPalette::Text));
	case COLOR_BTNTEXT: return cr(p.color(QPalette::ButtonText));
	case COLOR_HOTLIGHT: return cr(p.color(QPalette::Link));
	default: return cr(p.color(QPalette::Window));
	}
}

HBRUSH GetSysColorBrush(int i)
{
	static std::map<int, Gdi*> all;
	Gdi*& g = all[i];
	if (!g)
		g = stockBrush(QColor());
	g->color = qc(GetSysColor(i));
	return g;
}

int FillRect(HDC dc, const RECT* r, HBRUSH b)
{
	Dc* d = dcOf(dc);
	if (!d || !d->painter || !b)
		return 0;
	const QColor c = gdi(b)->dcBrush ? qc(d->dcBrush) : gdi(b)->color;
	if (c.isValid())
		d->painter->fillRect(qr(*r), c);
	return 1;
}

int FrameRect(HDC dc, const RECT* r, HBRUSH b)
{
	Dc* d = dcOf(dc);
	if (!d || !d->painter || !b)
		return 0;
	d->painter->setPen(gdi(b)->color);
	d->painter->setBrush(Qt::NoBrush);
	d->painter->drawRect(qr(*r).adjusted(0, 0, -1, -1));
	return 1;
}

BOOL DrawFocusRect(HDC dc, const RECT* r)
{
	Dc* d = dcOf(dc);
	if (!d || !d->painter)
		return FALSE;
	QColor c = qc(d->text);
	c.setAlpha(120);
	d->painter->setPen(QPen(c, 1, Qt::DotLine));
	d->painter->setBrush(Qt::NoBrush);
	d->painter->drawRect(qr(*r).adjusted(0, 0, -1, -1));
	return TRUE;
}

int DrawTextW(HDC dc, const wchar_t* s, int n, RECT* r, UINT fmt)
{
	Dc* d = dcOf(dc);
	if (!d || !s)
		return 0;
	QString t = n < 0 ? QString::fromWCharArray(s) : QString::fromWCharArray(s, n);
	const QFontMetrics fm(d->font);
	int flags = (fmt & DT_CENTER) ? Qt::AlignHCenter : (fmt & DT_RIGHT) ? Qt::AlignRight : Qt::AlignLeft;
	flags |= (fmt & DT_VCENTER) ? Qt::AlignVCenter : (fmt & DT_BOTTOM) ? Qt::AlignBottom : Qt::AlignTop;
	if (fmt & DT_SINGLELINE)
		flags |= Qt::TextSingleLine;
	if (fmt & DT_WORDBREAK)
		flags |= Qt::TextWordWrap;
	if (!(fmt & DT_NOPREFIX))
		flags |= Qt::TextShowMnemonic;
	if (fmt & DT_CALCRECT)
	{
		const QRect box = fm.boundingRect(QRect(0, 0, (fmt & DT_WORDBREAK) ? r->right - r->left : QWIDGETSIZE_MAX, QWIDGETSIZE_MAX), flags & ~(Qt::AlignHCenter | Qt::AlignRight | Qt::AlignVCenter), t);
		r->right = r->left + std::max(box.width(), fm.horizontalAdvance((fmt & DT_SINGLELINE) ? t : QString()));
		r->bottom = r->top + box.height();
		return box.height();
	}
	if (!d->painter)
		return fm.height();
	const QRect q = qr(*r);
	if (fmt & DT_END_ELLIPSIS)
		t = fm.elidedText(t, Qt::ElideRight, q.width(), flags & Qt::TextShowMnemonic);
	d->painter->setFont(d->font);
	d->painter->setPen(qc(d->text));
	if (d->mode == OPAQUE && fmt == 0)
		d->painter->fillRect(q, qc(d->back));
	d->painter->drawText(q, flags, t);
	return fm.height();
}

COLORREF SetTextColor(HDC dc, COLORREF c) { return std::exchange(dcOf(dc)->text, c); }
COLORREF GetTextColor(HDC dc) { return dcOf(dc)->text; }
COLORREF SetBkColor(HDC dc, COLORREF c) { return std::exchange(dcOf(dc)->back, c); }
COLORREF GetBkColor(HDC dc) { return dcOf(dc)->back; }
int SetBkMode(HDC dc, int m) { return std::exchange(dcOf(dc)->mode, m); }
COLORREF SetDCBrushColor(HDC dc, COLORREF c) { return std::exchange(dcOf(dc)->dcBrush, c); }

BOOL GetTextExtentPoint32W(HDC dc, const wchar_t* s, int n, SIZE* sz)
{
	const QFontMetrics fm(dcOf(dc)->font);
	*sz = SIZE{ fm.horizontalAdvance(QString::fromWCharArray(s, n)), fm.height() };
	return TRUE;
}

BOOL GetTextMetricsW(HDC dc, TEXTMETRICW* tm)
{
	const QFontMetrics fm(dcOf(dc)->font);
	*tm = TEXTMETRICW{ fm.height(), fm.ascent(), fm.descent(), std::max(fm.height() - fm.ascent() - fm.descent(), 0), fm.leading(), fm.averageCharWidth(), fm.maxWidth(), dcOf(dc)->font.weight() };
	return TRUE;
}

int GetDeviceCaps(HDC, int) { return 96; } // Qt's pixels are independent of the screen's; see DPIManager

// ---- menus

namespace
{
QAction* findAction(const QList<QAction*>& all, UINT id, int depth = 0)
{
	for (QAction* a : all)
	{
		if (a->isSeparator())
			continue;
		if (a->menu())
		{
			if (depth < 6)
				if (QAction* f = findAction(a->menu()->actions(), id, depth + 1))
					return f;
		}
		else if (a->data().isValid() && a->data().toUInt() == id)
			return a;
	}
	return nullptr;
}

QList<QAction*> actionsOf(HMENU m) { return m ? static_cast<QWidget*>(m)->actions() : QList<QAction*>(); }

QAction* item(HMENU m, UINT id, UINT flags)
{
	const auto all = actionsOf(m);
	if (flags & MF_BYPOSITION)
		return id < static_cast<UINT>(all.size()) ? all[id] : nullptr;
	return findAction(all, id);
}

// "Name<tab>Ctrl+X" shows the shortcut at the right, without making it one
QAction* newItem(QMenu* menu, UINT flags, UINT_PTR id, const wchar_t* text)
{
	if (flags & MF_POPUP)
	{
		auto* sub = static_cast<QMenu*>(reinterpret_cast<HMENU>(id));
		sub->setParent(menu, sub->windowFlags());
		sub->setTitle(qs(text));
		sub->menuAction()->setEnabled(!(flags & (MF_GRAYED | MF_DISABLED)));
		return sub->menuAction();
	}
	auto* a = new QAction(qs(text), menu);
	if (flags & MF_SEPARATOR)
		a->setSeparator(true);
	else
		a->setData(static_cast<uint>(id));
	if (flags & MF_CHECKED)
	{
		a->setCheckable(true);
		a->setChecked(true);
	}
	a->setEnabled(!(flags & (MF_GRAYED | MF_DISABLED)));
	return a;
}
} // namespace

HMENU CreatePopupMenu()
{
	auto* m = new QMenu(QApplication::activeWindow());
	m->setObjectName(QStringLiteral("MultiReplaceMenu"));
	return static_cast<QWidget*>(m);
}

BOOL DestroyMenu(HMENU m)
{
	if (auto* q = static_cast<QWidget*>(m))
		q->deleteLater();
	return TRUE;
}

BOOL AppendMenuW(HMENU m, UINT flags, UINT_PTR id, const wchar_t* text)
{
	auto* menu = qobject_cast<QMenu*>(static_cast<QWidget*>(m));
	if (!menu)
		return FALSE;
	menu->addAction(newItem(menu, flags, id, text));
	return TRUE;
}

BOOL InsertMenuW(HMENU m, UINT pos, UINT flags, UINT_PTR id, const wchar_t* text)
{
	auto* menu = qobject_cast<QMenu*>(static_cast<QWidget*>(m));
	if (!menu)
		return FALSE;
	menu->insertAction(item(m, pos, flags & MF_BYPOSITION), newItem(menu, flags, id, text));
	return TRUE;
}

BOOL TrackPopupMenu(HMENU m, UINT flags, int x, int y, int, HWND owner, const RECT*)
{
	auto* menu = qobject_cast<QMenu*>(static_cast<QWidget*>(m));
	if (!menu)
		return FALSE;
	const QAction* a = menu->exec(QPoint(x, y));
	const UINT id = a && a->data().isValid() ? a->data().toUInt() : 0;
	if (flags & TPM_RETURNCMD)
		return static_cast<BOOL>(id);
	if (id && IsWindow(owner))
		PostMessage(owner, WM_COMMAND, id, 0);
	return TRUE;
}

DWORD CheckMenuItem(HMENU m, UINT id, UINT flags)
{
	QAction* a = item(m, id, flags);
	if (!a)
		return static_cast<DWORD>(-1);
	const DWORD before = a->isChecked() ? MF_CHECKED : MF_UNCHECKED;
	if (flags & MF_CHECKED)
		a->setCheckable(true);
	if (a->isCheckable())
		a->setChecked(flags & MF_CHECKED);
	return before;
}

BOOL CheckMenuRadioItem(HMENU m, UINT first, UINT last, UINT check, UINT flags)
{
	auto* group = new QActionGroup(static_cast<QWidget*>(m)); // shows bullets
	for (UINT i = first; i <= last; ++i)
		if (QAction* a = item(m, i, flags))
		{
			a->setCheckable(true);
			group->addAction(a);
			a->setChecked(i == check);
		}
	return TRUE;
}

BOOL EnableMenuItem(HMENU m, UINT id, UINT flags)
{
	QAction* a = item(m, id, flags);
	if (!a)
		return -1;
	a->setEnabled(!(flags & (MF_GRAYED | MF_DISABLED)));
	return TRUE;
}

UINT GetMenuState(HMENU m, UINT id, UINT flags)
{
	const QAction* a = item(m, id, flags);
	if (!a)
		return static_cast<UINT>(-1);
	return (a->isEnabled() ? MF_ENABLED : MF_GRAYED) | (a->isChecked() ? MF_CHECKED : 0) | (a->isSeparator() ? MF_SEPARATOR : 0);
}

int GetMenuStringW(HMENU m, UINT id, wchar_t* out, int n, UINT flags)
{
	const QAction* a = item(m, id, flags);
	if (!a)
		return 0;
	lstrcpynW(out, ws(a->text()).c_str(), n);
	return static_cast<int>(std::wcslen(out));
}

BOOL nplxSetMenuText(HMENU m, UINT id, const wchar_t* text)
{
	QAction* a = item(m, id, MF_BYCOMMAND);
	if (!a)
		return FALSE;
	a->setText(qs(text));
	return TRUE;
}

// ---- clipboard

namespace
{
struct Memory { std::vector<char> bytes; };

std::map<UINT, std::wstring>& formats()
{
	static std::map<UINT, std::wstring> m;
	return m;
}
std::unique_ptr<QMimeData> g_put; // from EmptyClipboard to CloseClipboard
Memory g_got;
DWORD g_sequence = 1;
bool g_ours = false;              // the clipboard holds what this plugin put there
std::set<HWND> g_listeners;

void watch()
{
	static bool on = false;
	if (on)
		return;
	on = true;
	QObject::connect(QApplication::clipboard(), &QClipboard::dataChanged, qApp, [] {
		++g_sequence;
		for (const HWND h : std::set<HWND>(g_listeners))
			PostMessage(h, WM_CLIPBOARDUPDATE, 0, 0);
	});
}

// the names ScintillaQt uses on Linux
QStringList mimeOf(UINT f)
{
	const auto it = formats().find(f);
	if (it == formats().end())
		return {};
	if (it->second == L"MSDEVColumnSelect" || it->second == L"Borland IDE Block Type")
		return { QStringLiteral("text/x-rectangular-marker"), qs(it->second), QStringLiteral("application/x-qt-windows-mime;value=\"%1\"").arg(qs(it->second)) };
	return { qs(it->second), QStringLiteral("application/x-qt-windows-mime;value=\"%1\"").arg(qs(it->second)) };
}
} // namespace

BOOL OpenClipboard(HWND)
{
	watch();
	g_put.reset();
	return TRUE;
}

BOOL EmptyClipboard()
{
	g_put = std::make_unique<QMimeData>();
	return TRUE;
}

BOOL CloseClipboard()
{
	if (g_put)
	{
		g_ours = true;
		QApplication::clipboard()->setMimeData(g_put.release());
	}
	return TRUE;
}

HANDLE GetClipboardData(UINT f)
{
	const QMimeData* d = QApplication::clipboard()->mimeData();
	if (f != CF_UNICODETEXT || !d || !d->hasText())
		return nullptr;
	const std::wstring t = ws(d->text());
	g_got.bytes.assign(reinterpret_cast<const char*>(t.c_str()), reinterpret_cast<const char*>(t.c_str() + t.size() + 1));
	return &g_got;
}

HANDLE SetClipboardData(UINT f, HANDLE mem)
{
	if (!g_put || !mem)
		return nullptr;
	const std::unique_ptr<Memory> m(static_cast<Memory*>(mem)); // the clipboard owns it now
	if (f == CF_UNICODETEXT)
	{
		const auto* t = reinterpret_cast<const wchar_t*>(m->bytes.data());
		g_put->setText(QString::fromWCharArray(t, static_cast<qsizetype>(::wcsnlen(t, m->bytes.size() / sizeof(wchar_t)))));
	}
	else
		for (const QString& name : mimeOf(f))
			g_put->setData(name, QByteArray(m->bytes.data(), static_cast<qsizetype>(m->bytes.size())));
	return mem;
}

BOOL IsClipboardFormatAvailable(UINT f)
{
	const QMimeData* d = QApplication::clipboard()->mimeData();
	if (!d)
		return FALSE;
	if (f == CF_UNICODETEXT || f == CF_TEXT)
		return d->hasText();
	for (const QString& name : mimeOf(f))
		if (d->hasFormat(name))
			return TRUE;
	return FALSE;
}

UINT RegisterClipboardFormatW(const wchar_t* name)
{
	for (const auto& [id, n] : formats())
		if (n == name)
			return id;
	const UINT id = 0xC000 + static_cast<UINT>(formats().size());
	formats()[id] = name;
	return id;
}

// The editor view the text was copied in: Qt knows only that it was this program
HWND GetClipboardOwner()
{
	if (g_ours || !QApplication::clipboard()->ownsClipboard())
	{
		g_ours = false;
		return nullptr;
	}
	const HWND f = GetFocus();
	return isHostView(f) ? f : nullptr;
}

DWORD GetClipboardSequenceNumber() { return g_sequence; }

BOOL AddClipboardFormatListener(HWND h)
{
	watch();
	g_listeners.insert(h);
	return TRUE;
}

BOOL RemoveClipboardFormatListener(HWND h)
{
	g_listeners.erase(h);
	return TRUE;
}

HGLOBAL GlobalAlloc(UINT, size_t n) { return new Memory{ std::vector<char>(n) }; }
void* GlobalLock(HGLOBAL m) { return m ? static_cast<Memory*>(m)->bytes.data() : nullptr; }
BOOL GlobalUnlock(HGLOBAL) { return TRUE; }
HGLOBAL GlobalFree(HGLOBAL m)
{
	if (m != &g_got)
		delete static_cast<Memory*>(m);
	return nullptr;
}
size_t GlobalSize(HGLOBAL m) { return m ? static_cast<Memory*>(m)->bytes.size() : 0; }
