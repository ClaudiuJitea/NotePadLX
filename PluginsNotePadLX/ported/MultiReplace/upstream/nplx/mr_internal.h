// This file is part of the NotePadLX port of MultiReplace (GPL-3.0-or-later).
// NPLX: shared by the sources of the Win32 layer (mr_win32.h); not for upstream's files.
#pragma once

#include "mr_win32.h"

#include <QColor>
#include <QFont>
#include <QHash>
#include <QPainter>
#include <QPointer>
#include <QString>
#include <QWidget>

#include <map>
#include <memory>
#include <vector>

namespace mrw
{
inline QString qs(const wchar_t* s) { return s ? QString::fromWCharArray(s) : QString(); }
inline QString qs(const std::wstring& s) { return QString::fromStdWString(s); }
inline std::wstring ws(const QString& s) { return s.toStdWString(); }
inline QRect qr(const RECT& r) { return QRect(r.left, r.top, r.right - r.left, r.bottom - r.top); }
inline RECT rc(const QRect& r) { return RECT{ r.left(), r.top(), r.left() + r.width(), r.top() + r.height() }; }
inline QColor qc(COLORREF c) { return QColor(GetRValue(c), GetGValue(c), GetBValue(c)); }
inline COLORREF cr(const QColor& c) { return RGB(c.red(), c.green(), c.blue()); }

// ---- drawing objects behind HFONT, HBRUSH, HRGN and HDC
struct Gdi
{
	enum Kind { Font, Brush, Region, Bitmap } kind = Font;
	bool stock = false;
	QFont font;
	QColor color;          // Brush; invalid: hollow
	bool dcBrush = false;
	QRect region;
	LOGFONTW lf{};
};

struct DcState
{
	QFont font;
	Gdi* fontObject = nullptr;
	COLORREF text = 0, back = 0xFFFFFF, dcBrush = 0xFFFFFF;
	int mode = OPAQUE;
};

struct Dc : DcState
{
	explicit Dc(QWidget* w, QPainter* p = nullptr);
	QPainter* painter = nullptr; // null: only measures
	std::unique_ptr<QPainter> own;
	std::vector<DcState> saved;
};
Gdi* gdi(HGDIOBJ o);
Gdi* defaultFont();

// ---- a window of this layer
class Wnd : public QObject
{
public:
	Wnd(QWidget* widget, const wchar_t* cls);
	~Wnd() override;

	QWidget* w;                  // null once it is gone
	QPointer<QWidget> inner;     // the viewport of a scroll area
	HWND h;
	std::wstring cls;
	int id = 0;
	DWORD style = 0, ex = 0;
	Wnd* parent = nullptr;       // for a child window
	HWND owner = nullptr;        // for a popup
	std::vector<Wnd*> kids;      // in the order they were made
	WNDPROC classProc = nullptr; // of a RegisterClass window
	WNDPROC userProc = nullptr;  // set by GWLP_WNDPROC
	DLGPROC dlgProc = nullptr;
	LONG_PTR userData = 0, msgResult = 0;
	HGDIOBJ font = nullptr;
	bool sizeMove = false;
	struct Sub { SUBCLASSPROC proc; UINT_PTR id; DWORD_PTR ref; };
	std::vector<Sub> subs;
	std::map<UINT_PTR, int> timers;

	LRESULT dispatch(UINT msg, WPARAM wp, LPARAM lp);
	LRESULT level(size_t n, UINT msg, WPARAM wp, LPARAM lp);
	LRESULT defDialog(UINT msg, WPARAM wp, LPARAM lp);
	virtual LRESULT native(UINT msg, WPARAM wp, LPARAM lp); // what the control itself does
	virtual void setText(const QString& s) { w->setWindowTitle(s); }
	virtual std::wstring text() const { return ws(w->windowTitle()); }
	virtual void applyFont(const QFont& f) { w->setFont(f); }
	virtual void restyled() {}                              // style changed
	virtual bool deliverInner(QEvent*) { return false; }    // the viewport's default handling, if it can be called

	LRESULT command(UINT code);              // WM_COMMAND to the parent
	LRESULT notify(NMHDR* hdr, UINT code);   // WM_NOTIFY to the parent
	LRESULT notify(UINT code);
	void sendSize();
	void updateLimits();                     // WM_GETMINMAXINFO
	void destroy();

protected:
	bool eventFilter(QObject* o, QEvent* e) override;
	void timerEvent(QTimerEvent* e) override;

private:
	bool fromQt(UINT msg, WPARAM wp, LPARAM lp, QEvent* e, bool isInner);
	QEvent* _ev = nullptr;
	UINT _evMsg = 0;
	bool _evInner = false, _evDone = false, _evLater = false;
	int _moveTimer = 0;
};

Wnd* find(HWND h);
QWidget* widget(HWND h);          // null for a handle that is no window (any more)
QWidget* client(HWND h);          // where its client coordinates start: the viewport of a view of NotePadLX
QWidget* mainWindow();
bool isHostView(HWND h);
Wnd* makeControl(const std::wstring& cls, DWORD ex, DWORD style, QWidget* parent, const QString& text); // null: unknown class
bool editMessage(QWidget* edit, UINT msg, WPARAM wp, LPARAM lp, LRESULT* result);
bool showTooltip(QWidget* over, const QPoint& local, const QPoint& global);
int vkOf(const QKeyEvent* e);
QKeyEvent* currentKey();
} // namespace mrw
