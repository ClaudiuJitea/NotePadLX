// This file is part of the NotePadLX port of MultiReplace (GPL-3.0-or-later).
// NPLX: mr_win32.h, the controls: each is a Qt widget that answers the messages of its Win32 class.
#include "mr_internal.h"

#include "NplxPluginKit.h"
#include "NplxIcons.h"
#include "PluginInterface.h"

#include <QAbstractItemModel>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QGroupBox>
#include <QHeaderView>
#include <QHelpEvent>
#include <QItemSelectionModel>
#include <QKeyEvent>
#include <QLineEdit>
#include <QListWidget>
#include <QMouseEvent>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRadioButton>
#include <QRegularExpressionValidator>
#include <QScrollBar>
#include <QSignalBlocker>
#include <QSlider>
#include <QStyleOptionButton>
#include <QStyleOptionViewItem>
#include <QStyledItemDelegate>
#include <QToolTip>
#include <QTreeView>

#include <algorithm>

using namespace mrw;

namespace
{
// ---- buttons

class OwnerButton : public QAbstractButton
{
public:
	explicit OwnerButton(QWidget* p) : QAbstractButton(p) { setFocusPolicy(Qt::TabFocus); }
	void paintEvent(QPaintEvent*) override
	{
		Wnd* x = mrw::find(this);
		if (!x || !x->parent)
			return;
		QPainter p(this);
		Dc dc(this, &p);
		DRAWITEMSTRUCT d{};
		d.CtlType = ODT_BUTTON;
		d.CtlID = static_cast<UINT>(x->id);
		d.itemAction = ODA_DRAWENTIRE;
		d.itemState = (isEnabled() ? 0 : ODS_DISABLED) | (isDown() ? ODS_SELECTED : 0) | (hasFocus() ? ODS_FOCUS : 0);
		d.hwndItem = this;
		d.hDC = &dc;
		d.rcItem = rc(rect());
		x->parent->dispatch(WM_DRAWITEM, d.CtlID, reinterpret_cast<LPARAM>(&d));
	}
};

// The colored emoji upstream has as button faces, as line icons in the colors of the theme
QIcon faceIcon(const QString& text)
{
	return text == QStringLiteral("📂") ? nplx::icon(QStringLiteral("open")) : text == QStringLiteral("💾") ? nplx::icon(QStringLiteral("save"))
		: text == QStringLiteral("🖍") ? nplx::icon(QStringLiteral("marker")) : QIcon();
}

bool drawFaceIcon(QPainter& p, const QString& text, const QRect& room, bool enabled)
{
	const QIcon icon = faceIcon(text);
	if (icon.isNull())
		return false;
	const int side = qMin(18, qMin(room.width(), room.height() - 4));
	icon.paint(&p, QRect(room.center().x() - side / 2, room.center().y() - side / 2 + 1, side, side), Qt::AlignCenter, enabled ? QIcon::Normal : QIcon::Disabled);
	return true;
}

// The text over the whole face: the styles' padding leaves no room for it in the small buttons of the panel
class FaceButton : public QPushButton
{
public:
	explicit FaceButton(QWidget* p) : QPushButton(p) {}
	QSize minimumSizeHint() const override { return QSize(0, 0); }
	void paintEvent(QPaintEvent*) override
	{
		QPainter p(this);
		QStyleOptionButton o;
		initStyleOption(&o);
		const QString t = o.text;
		o.text.clear();
		style()->drawControl(QStyle::CE_PushButton, &o, &p, this);
		p.setFont(font());
		p.setPen(palette().color(isEnabled() ? QPalette::Active : QPalette::Disabled, QPalette::ButtonText));
		const QRect room = rect().adjusted(2, 0, -2, 0);
		if (!drawFaceIcon(p, t, room, isEnabled()))
			p.drawText(room, Qt::AlignCenter | Qt::TextShowMnemonic, t.size() <= 2 ? t : fontMetrics().elidedText(t, Qt::ElideRight, room.width(), Qt::TextShowMnemonic));
	}
};

class SplitButton : public QPushButton
{
public:
	explicit SplitButton(QWidget* p) : QPushButton(p) {}
	QRect arrow() const { return QRect(width() - part(), 0, part(), height()); }
	int part() const { return fontMetrics().height() + 4; }
	void paintEvent(QPaintEvent*) override
	{
		QPainter p(this);
		QStyleOptionButton o;
		initStyleOption(&o);
		const QString t = o.text;
		o.text.clear();
		style()->drawControl(QStyle::CE_PushButton, &o, &p, this);
		p.setFont(font());
		const QRect room(4, 0, width() - part() - 6, height());
		const QColor ink = palette().color(isEnabled() ? QPalette::Active : QPalette::Disabled, QPalette::ButtonText);
		p.setPen(ink);
		if (!drawFaceIcon(p, t, room, isEnabled()))
			p.drawText(room, Qt::AlignCenter | Qt::TextShowMnemonic, fontMetrics().elidedText(t, Qt::ElideRight, room.width(), Qt::TextShowMnemonic));
		QColor line = ink;
		line.setAlpha(90);
		p.setPen(line);
		p.drawLine(arrow().left(), 5, arrow().left(), height() - 6);
		p.setRenderHint(QPainter::Antialiasing);
		const QPointF c = QRectF(arrow()).center();
		QPolygonF tri;
		tri << c + QPointF(-3.5, -1.5) << c + QPointF(3.5, -1.5) << c + QPointF(0, 2.5);
		p.setPen(Qt::NoPen);
		p.setBrush(ink);
		p.drawPolygon(tri);
	}
	void mousePressEvent(QMouseEvent* e) override
	{
		if (e->button() == Qt::LeftButton && arrow().contains(e->position().toPoint()))
		{
			drop();
			return;
		}
		QPushButton::mousePressEvent(e);
	}
	void keyPressEvent(QKeyEvent* e) override
	{
		if (e->key() == Qt::Key_Down)
			drop();
		else
			QPushButton::keyPressEvent(e);
	}
	void drop()
	{
		NMBCDROPDOWN n{};
		n.rcButton = rc(rect());
		if (Wnd* x = mrw::find(this))
			x->notify(&n.hdr, BCN_DROPDOWN);
	}
};

class ButtonWnd : public Wnd
{
public:
	ButtonWnd(QWidget* q, DWORD s) : Wnd(q, WC_BUTTON), kind(s & BS_TYPEMASK)
	{
		if (auto* b = button())
			connect(b, &QAbstractButton::clicked, this, [this, b] {
				if (kind == BS_AUTORADIOBUTTON)
				{
					b->setChecked(true);
					others();
				}
				command(BN_CLICKED);
			});
	}
	QAbstractButton* button() const { return qobject_cast<QAbstractButton*>(w); }
	void setText(const QString& s) override
	{
		if (auto* b = button())
			b->setText(s);
		else if (auto* g = qobject_cast<QGroupBox*>(w))
			g->setTitle(s);
	}
	std::wstring text() const override
	{
		if (const auto* b = button())
			return ws(b->text());
		const auto* g = qobject_cast<const QGroupBox*>(w);
		return g ? ws(g->title()) : std::wstring();
	}
	// the other radio buttons between this one's WS_GROUP and the next, by control id
	void others() const
	{
		if (!parent)
			return;
		std::vector<Wnd*> radios;
		for (Wnd* k : parent->kids)
			if (k->cls == WC_BUTTON && (k->style & BS_TYPEMASK) == BS_AUTORADIOBUTTON)
				radios.push_back(k);
		std::sort(radios.begin(), radios.end(), [](const Wnd* a, const Wnd* b) { return a->id < b->id; });
		size_t a = 0, me = 0, b = radios.size();
		for (size_t i = 0; i < radios.size(); ++i)
			if (radios[i] == this)
				me = i;
		for (size_t i = 0; i <= me; ++i)
			if (radios[i]->style & WS_GROUP)
				a = i;
		for (size_t i = radios.size(); i-- > me + 1;)
			if (radios[i]->style & WS_GROUP)
				b = i;
		for (size_t i = a; i < b; ++i)
			if (i != me)
				static_cast<ButtonWnd*>(radios[i])->button()->setChecked(false);
	}
	LRESULT native(UINT msg, WPARAM wp, LPARAM lp) override
	{
		auto* b = button();
		switch (msg)
		{
		case BM_GETCHECK: return b && b->isCheckable() && b->isChecked() ? BST_CHECKED : BST_UNCHECKED;
		case BM_SETCHECK:
			if (b && b->isCheckable())
				b->setChecked(wp == BST_CHECKED);
			return 0;
		case BM_CLICK:
			if (b)
				b->click();
			return 0;
		default: return Wnd::native(msg, wp, lp);
		}
	}
	DWORD kind;
};

// ---- static text

class StaticText : public QWidget
{
public:
	explicit StaticText(QWidget* p) : QWidget(p) {}
	QString text;
	void paintEvent(QPaintEvent*) override
	{
		Wnd* x = mrw::find(this);
		if (!x)
			return;
		QPainter p(this);
		Dc dc(this, &p);
		if ((x->style & SS_TYPEMASK) == SS_OWNERDRAW)
		{
			if (!x->parent)
				return;
			DRAWITEMSTRUCT d{};
			d.CtlType = ODT_STATIC;
			d.CtlID = static_cast<UINT>(x->id);
			d.itemAction = ODA_DRAWENTIRE;
			d.itemState = isEnabled() ? 0 : ODS_DISABLED;
			d.hwndItem = this;
			d.hDC = &dc;
			d.rcItem = rc(rect());
			x->parent->dispatch(WM_DRAWITEM, d.CtlID, reinterpret_cast<LPARAM>(&d));
			return;
		}
		if (text.isEmpty())
			return;
		dc.text = cr(palette().color(isEnabled() ? QPalette::Active : QPalette::Disabled, QPalette::WindowText));
		if (x->parent)
			x->parent->dispatch(WM_CTLCOLORSTATIC, reinterpret_cast<WPARAM>(static_cast<HDC>(&dc)), reinterpret_cast<LPARAM>(static_cast<HWND>(this)));
		p.setPen(qc(dc.text));
		p.setFont(font());
		const DWORD type = x->style & SS_TYPEMASK;
		int flags = type == SS_CENTER ? Qt::AlignHCenter : type == SS_RIGHT ? Qt::AlignRight : Qt::AlignLeft;
		flags |= (x->style & SS_NOPREFIX) ? 0 : static_cast<int>(Qt::TextShowMnemonic);
		const bool one = height() < 2 * fontMetrics().lineSpacing();
		flags |= one ? static_cast<int>(Qt::AlignVCenter) : static_cast<int>(Qt::AlignTop) | static_cast<int>(Qt::TextWordWrap);
		const QString t = one && ((x->style & SS_ENDELLIPSIS) || !text.contains(QLatin1Char('\n')))
			? fontMetrics().elidedText(text, Qt::ElideRight, width(), flags & Qt::TextShowMnemonic) : text;
		p.drawText(rect(), flags, t);
	}
	void mousePressEvent(QMouseEvent* e) override
	{
		Wnd* x = mrw::find(this);
		if (x && (x->style & SS_NOTIFY) && e->button() == Qt::LeftButton)
			x->command(STN_CLICKED);
		else
			QWidget::mousePressEvent(e);
	}
	void mouseDoubleClickEvent(QMouseEvent* e) override
	{
		Wnd* x = mrw::find(this);
		if (x && (x->style & SS_NOTIFY) && e->button() == Qt::LeftButton)
			x->command(STN_DBLCLK);
		else
			QWidget::mouseDoubleClickEvent(e);
	}
};

class StaticWnd : public Wnd
{
public:
	explicit StaticWnd(StaticText* q) : Wnd(q, WC_STATIC) {}
	void setText(const QString& s) override
	{
		static_cast<StaticText*>(w)->text = s;
		w->update();
	}
	std::wstring text() const override { return ws(static_cast<StaticText*>(w)->text); }
};

// ---- edit

class PlainEdit : public QPlainTextEdit
{
public:
	explicit PlainEdit(QWidget* p) : QPlainTextEdit(p) {}
	bool viewport_(QEvent* e) { return viewportEvent(e); }
};

class EditWnd : public Wnd
{
public:
	explicit EditWnd(QWidget* q) : Wnd(q, WC_EDIT)
	{
		if (auto* e = line())
			connect(e, &QLineEdit::textChanged, this, [this] { command(EN_CHANGE); });
		else
			connect(plain(), &QPlainTextEdit::textChanged, this, [this] { command(EN_CHANGE); });
	}
	QLineEdit* line() const { return qobject_cast<QLineEdit*>(w); }
	PlainEdit* plain() const { return static_cast<PlainEdit*>(w); }
	void setText(const QString& s) override
	{
		if (auto* e = line())
			e->setText(s);
		else
		{
			_given = s;
			plain()->setPlainText(s);
			plain()->document()->setModified(false);
		}
	}
	// an untouched text comes back as it was given; a changed one has the line ends of the given text, else the ones of Linux
	std::wstring text() const override
	{
		if (const auto* e = line())
			return ws(e->text());
		if (!plain()->document()->isModified())
			return ws(_given);
		QString t = plain()->toPlainText();
		if (_given.contains(QStringLiteral("\r\n")))
			t.replace(QLatin1Char('\n'), QStringLiteral("\r\n"));
		return ws(t);
	}
	bool deliverInner(QEvent* e) override
	{
		if (line())
			return false;
		plain()->viewport_(e);
		return true;
	}
	void restyled() override
	{
		if (auto* e = line())
		{
			static const QRegularExpression digits(QStringLiteral("[0-9]*"));
			e->setValidator((style & ES_NUMBER) ? new QRegularExpressionValidator(digits, e) : nullptr);
			e->setAlignment((style & ES_CENTER) ? Qt::AlignCenter : Qt::AlignLeft | Qt::AlignVCenter);
			e->setReadOnly(style & ES_READONLY);
		}
	}
	LRESULT native(UINT msg, WPARAM wp, LPARAM lp) override
	{
		LRESULT r = 0;
		if (msg != WM_GETTEXT && msg != WM_GETTEXTLENGTH && editMessage(w, msg, wp, lp, &r))
			return r;
		return Wnd::native(msg, wp, lp);
	}

private:
	QString _given;
};

// ---- combo box

class ComboBox : public QComboBox
{
public:
	explicit ComboBox(QWidget* p) : QComboBox(p)
	{
		setStyleSheet(QStringLiteral("QComboBox{padding:0 4px;min-height:0}QComboBox QLineEdit{padding:0;min-height:0}"));
		closedHeight();
	}
	// the height given to a Win32 combo box is the one of the open list; the closed box follows the font
	void closedHeight() { setFixedHeight(fontMetrics().height() + 8); }
	void changeEvent(QEvent* e) override
	{
		QComboBox::changeEvent(e);
		if (e->type() == QEvent::FontChange)
			closedHeight();
	}
	void wheelEvent(QWheelEvent* e) override // only with the focus, as in Win32: the wheel must not change a value by the way
	{
		if (hasFocus())
			QComboBox::wheelEvent(e);
		else
			e->ignore();
	}
	QSize minimumSizeHint() const override { return QSize(0, 0); }
};

class OwnerRows : public QStyledItemDelegate
{
public:
	explicit OwnerRows(QComboBox* c) : QStyledItemDelegate(c), _combo(c) {}
	void paint(QPainter* p, const QStyleOptionViewItem& o, const QModelIndex& i) const override
	{
		Wnd* x = mrw::find(_combo);
		if (!x || !x->parent)
			return;
		Dc dc(_combo, p);
		dc.text = cr(o.palette.color(QPalette::Text));
		dc.back = cr(o.palette.color(QPalette::Base));
		DRAWITEMSTRUCT d{};
		d.CtlType = ODT_COMBOBOX;
		d.CtlID = static_cast<UINT>(x->id);
		d.itemID = static_cast<UINT>(i.row());
		d.itemAction = ODA_DRAWENTIRE;
		d.itemState = o.state & (QStyle::State_Selected | QStyle::State_MouseOver) ? ODS_SELECTED : 0;
		d.hwndItem = static_cast<HWND>(static_cast<QWidget*>(_combo));
		d.hDC = &dc;
		d.rcItem = rc(o.rect);
		p->save();
		x->parent->dispatch(WM_DRAWITEM, d.CtlID, reinterpret_cast<LPARAM>(&d));
		p->restore();
	}
	QSize sizeHint(const QStyleOptionViewItem& o, const QModelIndex& i) const override
	{
		const QSize s = QStyledItemDelegate::sizeHint(o, i);
		return QSize(s.width() + s.height(), s.height() + 2);
	}

private:
	QComboBox* _combo;
};

class ComboWnd : public Wnd
{
public:
	ComboWnd(ComboBox* q, DWORD s) : Wnd(q, WC_COMBOBOX)
	{
		if ((s & 3) != CBS_DROPDOWNLIST)
		{
			q->setEditable(true);
			q->setInsertPolicy(QComboBox::NoInsert);
			q->setCompleter(nullptr);
			connect(q->lineEdit(), &QLineEdit::textEdited, this, [this] { command(CBN_EDITCHANGE); });
		}
		if (s & CBS_OWNERDRAWFIXED)
			q->setItemDelegate(new OwnerRows(q));
		q->setMaxVisibleItems(20);
		connect(q, &QComboBox::activated, this, [this] { command(CBN_SELCHANGE); });
	}
	QComboBox* box() const { return static_cast<QComboBox*>(w); }
	void setText(const QString& s) override
	{
		if (box()->isEditable())
			box()->setEditText(s);
	}
	std::wstring text() const override { return ws(box()->currentText()); }
	LRESULT native(UINT msg, WPARAM wp, LPARAM lp) override
	{
		QComboBox* c = box();
		const int i = static_cast<int>(wp);
		switch (static_cast<int>(msg))
		{
		case CB_ADDSTRING:
		case CB_INSERTSTRING:
		{
			const QSignalBlocker quiet(c);
			const int at = static_cast<int>(msg) == CB_ADDSTRING || i < 0 ? c->count() : i;
			const int sel = c->currentIndex();
			const QString t = c->isEditable() ? c->currentText() : QString();
			c->insertItem(at, qs(reinterpret_cast<const wchar_t*>(lp)));
			c->setCurrentIndex(sel < 0 ? -1 : sel + (at <= sel ? 1 : 0)); // Qt selects the first item by itself
			if (c->isEditable())
				c->setEditText(t);
			return at;
		}
		case CB_DELETESTRING:
		{
			if (i < 0 || i >= c->count())
				return CB_ERR;
			const QSignalBlocker quiet(c);
			const int sel = c->currentIndex();
			const QString t = c->isEditable() ? c->currentText() : QString();
			c->removeItem(i);
			c->setCurrentIndex(sel == i ? -1 : sel > i ? sel - 1 : sel);
			if (c->isEditable())
				c->setEditText(t);
			return c->count();
		}
		case CB_RESETCONTENT:
		{
			const QSignalBlocker quiet(c);
			c->clear();
			return 0;
		}
		case CB_GETCOUNT: return c->count();
		case CB_GETCURSEL:
			// a typed text is no selection, even when Qt keeps the index
			return c->isEditable() && c->currentIndex() >= 0 && c->itemText(c->currentIndex()) != c->currentText() ? CB_ERR : c->currentIndex();
		case CB_SETCURSEL:
		{
			const QSignalBlocker quiet(c);
			c->setCurrentIndex(i >= 0 && i < c->count() ? i : -1);
			c->update();
			return c->currentIndex();
		}
		case CB_GETLBTEXTLEN: return i >= 0 && i < c->count() ? static_cast<LRESULT>(ws(c->itemText(i)).size()) : CB_ERR;
		case CB_GETLBTEXT:
		{
			if (i < 0 || i >= c->count())
				return CB_ERR;
			const std::wstring t = ws(c->itemText(i));
			std::wcscpy(reinterpret_cast<wchar_t*>(lp), t.c_str());
			return static_cast<LRESULT>(t.size());
		}
		case CB_FINDSTRINGEXACT: return c->findText(qs(reinterpret_cast<const wchar_t*>(lp)), Qt::MatchFixedString); // case ignored
		case CB_SHOWDROPDOWN:
			if (wp)
				c->showPopup();
			else
				c->hidePopup();
			return TRUE;
		case CB_GETDROPPEDSTATE: return c->view()->isVisible();
		case CB_GETITEMHEIGHT: return i == -1 ? c->height() - 6 : c->fontMetrics().height();
		case CB_SETITEMHEIGHT: return 0;
		case CB_LIMITTEXT:
			if (c->lineEdit())
				c->lineEdit()->setMaxLength(wp ? i : INT_MAX);
			return TRUE;
		case CB_SETEDITSEL:
			if (c->lineEdit())
				return SendMessage(nplxTrack(c->lineEdit()), EM_SETSEL, LOWORD(static_cast<uintptr_t>(lp)), HIWORD(static_cast<uintptr_t>(lp)) == 0xFFFF ? -1 : HIWORD(static_cast<uintptr_t>(lp)));
			return CB_ERR;
		default: break;
		}
		if (msg == EM_SETLIMITTEXT && c->lineEdit())
		{
			c->lineEdit()->setMaxLength(wp ? i : INT_MAX);
			return TRUE;
		}
		return Wnd::native(msg, wp, lp);
	}
};

// ---- list box and trackbar

class ListBoxWnd : public Wnd
{
public:
	explicit ListBoxWnd(QListWidget* q) : Wnd(q, WC_LISTBOX)
	{
		connect(q, &QListWidget::currentRowChanged, this, [this] { command(LBN_SELCHANGE); });
	}
	LRESULT native(UINT msg, WPARAM wp, LPARAM lp) override
	{
		auto* l = static_cast<QListWidget*>(w);
		switch (msg)
		{
		case LB_ADDSTRING:
		{
			const QSignalBlocker quiet(l);
			l->addItem(qs(reinterpret_cast<const wchar_t*>(lp)));
			return l->count() - 1;
		}
		case LB_RESETCONTENT:
		{
			const QSignalBlocker quiet(l);
			l->clear();
			return 0;
		}
		case LB_SETCURSEL:
		{
			const QSignalBlocker quiet(l);
			l->setCurrentRow(static_cast<int>(wp));
			return l->currentRow();
		}
		case LB_GETCURSEL: return l->currentRow();
		default: return Wnd::native(msg, wp, lp);
		}
	}
};

class TrackbarWnd : public Wnd
{
public:
	explicit TrackbarWnd(QSlider* q) : Wnd(q, TRACKBAR_CLASS)
	{
		connect(q, &QSlider::valueChanged, this, [this](int v) {
			if (parent)
				parent->dispatch(WM_HSCROLL, MAKEWPARAM(TB_THUMBPOSITION, v), reinterpret_cast<LPARAM>(h));
		});
	}
	LRESULT native(UINT msg, WPARAM wp, LPARAM lp) override
	{
		auto* s = static_cast<QSlider*>(w);
		switch (msg)
		{
		case TBM_GETPOS: return s->value();
		case TBM_SETPOS:
		{
			const QSignalBlocker quiet(s);
			s->setValue(static_cast<int>(lp));
			s->update();
			return 0;
		}
		case TBM_SETRANGE:
		{
			const QSignalBlocker quiet(s);
			s->setRange(GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
			return 0;
		}
		case TBM_SETPAGESIZE: s->setPageStep(static_cast<int>(lp)); return 0;
		case TBM_SETLINESIZE: s->setSingleStep(static_cast<int>(lp)); return 0;
		case TBM_SETTICFREQ: s->setTickInterval(static_cast<int>(wp)); return 0;
		default: return Wnd::native(msg, wp, lp);
		}
	}
};

// ---- list view

class ListModel : public QAbstractTableModel
{
public:
	struct Column { QString title; int fmt = 0; };
	std::vector<Column> columns;
	std::vector<std::vector<std::wstring>> stored; // without LVS_OWNERDATA
	int rows = 0;
	Wnd* wnd = nullptr;

	int rowCount(const QModelIndex& p = {}) const override { return p.isValid() ? 0 : rows; }
	int columnCount(const QModelIndex& p = {}) const override { return p.isValid() ? 0 : static_cast<int>(columns.size()); }
	std::wstring cell(int row, int col) const
	{
		if (!wnd || row < 0 || row >= rows || col < 0 || col >= columnCount())
			return {};
		if (!(wnd->style & LVS_OWNERDATA))
		{
			const auto& r = stored[static_cast<size_t>(row)];
			return static_cast<size_t>(col) < r.size() ? r[static_cast<size_t>(col)] : std::wstring();
		}
		static std::vector<wchar_t> buf(4096);
		buf[0] = L'\0';
		NMLVDISPINFO d{};
		d.item.mask = LVIF_TEXT;
		d.item.iItem = row;
		d.item.iSubItem = col;
		d.item.pszText = buf.data();
		d.item.cchTextMax = static_cast<int>(buf.size());
		wnd->notify(&d.hdr, LVN_GETDISPINFO);
		return d.item.pszText ? d.item.pszText : L"";
	}
	QVariant data(const QModelIndex& i, int role) const override
	{
		if (role == Qt::DisplayRole)
			return qs(cell(i.row(), i.column()));
		return {};
	}
	QVariant headerData(int s, Qt::Orientation o, int role) const override
	{
		if (o != Qt::Horizontal || s < 0 || s >= columnCount())
			return {};
		if (role == Qt::DisplayRole)
			return columns[static_cast<size_t>(s)].title;
		if (role == Qt::TextAlignmentRole)
			return static_cast<int>(align(s));
		return {};
	}
	Qt::Alignment align(int s) const
	{
		const int f = columns[static_cast<size_t>(s)].fmt & 3;
		return Qt::AlignVCenter | (f == LVCFMT_CENTER ? Qt::AlignHCenter : f == LVCFMT_RIGHT ? Qt::AlignRight : Qt::AlignLeft);
	}
	void setRows(int n)
	{
		n = std::max(n, 0);
		if (n > rows)
		{
			beginInsertRows({}, rows, n - 1);
			rows = n;
			stored.resize(wnd->style & LVS_OWNERDATA ? 0 : static_cast<size_t>(n));
			endInsertRows();
		}
		else if (n < rows)
		{
			beginRemoveRows({}, n, rows - 1);
			rows = n;
			stored.resize(wnd->style & LVS_OWNERDATA ? 0 : static_cast<size_t>(n));
			endRemoveRows();
		}
	}
	void addColumn(int at, Column c)
	{
		beginInsertColumns({}, at, at);
		columns.insert(columns.begin() + at, std::move(c));
		endInsertColumns();
	}
	void dropColumn(int at)
	{
		beginRemoveColumns({}, at, at);
		columns.erase(columns.begin() + at);
		endRemoveColumns();
	}
	void changed(int s) { emit headerDataChanged(Qt::Horizontal, s, s); }
};

class ListTree : public QTreeView
{
public:
	explicit ListTree(QWidget* p) : QTreeView(p)
	{
		setModel(&m);
		setRootIsDecorated(false);
		setItemsExpandable(false);
		setUniformRowHeights(true);
		setAllColumnsShowFocus(true);
		setSelectionBehavior(SelectRows);
		setEditTriggers(NoEditTriggers);
		setVerticalScrollMode(ScrollPerPixel);
		setHorizontalScrollMode(ScrollPerPixel);
		setMouseTracking(true);
		viewport()->setMouseTracking(true);
		header()->setStretchLastSection(false);
		header()->setMinimumSectionSize(0);
		header()->setSectionsClickable(true);
		header()->setHighlightSections(false);
		header()->setContextMenuPolicy(Qt::NoContextMenu);
	}
	~ListTree() override { setModel(nullptr); }
	bool viewport_(QEvent* e) { return viewportEvent(e); }
	ListModel m;
	DWORD exStyle = 0;

	void drawBranches(QPainter*, const QRect&, const QModelIndex&) const override {}

	// a row the way NM_CUSTOMDRAW of comctl32 paints it
	void drawRow(QPainter* p, const QStyleOptionViewItem& option, const QModelIndex& index) const override
	{
		Wnd* x = m.wnd;
		if (!x)
			return;
		const int row = index.row();
		const bool selected = selectionModel()->isRowSelected(row, QModelIndex());
		QStyleOptionViewItem o = option;
		const bool active = hasFocus();
		const QPalette::ColorGroup g = !isEnabled() ? QPalette::Disabled : active ? QPalette::Active : QPalette::Inactive;
		COLORREF fore = cr(palette().color(QPalette::Active, QPalette::Text)), back = cr(palette().color(QPalette::Active, QPalette::Base));
		const COLORREF base = back;
		if (selected && isEnabled())
		{
			fore = cr(palette().color(g, QPalette::HighlightedText));
			back = cr(palette().color(g, QPalette::Highlight));
			if (back == base) // a theme without its own colour for a list that lost the focus
				back = cr(palette().color(QPalette::Active, QPalette::Highlight));
		}
		p->save();
		p->fillRect(option.rect, qc(back));
		Dc dc(const_cast<ListTree*>(this), p);
		NMLVCUSTOMDRAW d{};
		d.nmcd.dwDrawStage = CDDS_ITEMPREPAINT;
		d.nmcd.hdc = &dc;
		d.nmcd.rc = rc(option.rect);
		d.nmcd.dwItemSpec = static_cast<DWORD_PTR>(row);
		d.nmcd.uItemState = (selected ? CDIS_SELECTED : 0) | (active && currentIndex().row() == row ? CDIS_FOCUS : 0);
		d.clrText = fore;
		d.clrTextBk = back;
		const LRESULT flags = x->notify(&d.nmcd.hdr, NM_CUSTOMDRAW);
		if (d.clrTextBk != back && !selected)
			p->fillRect(option.rect, qc(d.clrTextBk));
		const COLORREF rowText = d.clrText, rowBack = d.clrTextBk;
		QColor grid = palette().color(QPalette::Active, QPalette::Text);
		grid.setAlpha(40);
		const QFontMetrics fm(font());
		for (int v = 0; v < header()->count(); ++v)
		{
			const int c = header()->logicalIndex(v);
			const int width = header()->sectionSize(c);
			if (width <= 0)
				continue;
			const QRect cell(header()->sectionViewportPosition(c), option.rect.y(), width, option.rect.height());
			if (cell.right() < 0 || cell.left() > viewport()->width())
				continue;
			d.clrText = rowText;
			d.clrTextBk = rowBack;
			if (flags & CDRF_NOTIFYSUBITEMDRAW)
			{
				d.nmcd.dwDrawStage = CDDS_ITEMPREPAINT | CDDS_SUBITEM;
				d.nmcd.rc = rc(cell);
				d.iSubItem = c;
				x->notify(&d.nmcd.hdr, NM_CUSTOMDRAW);
			}
			std::wstring t = m.cell(row, c);
			for (wchar_t& ch : t) // one line: breaks and tabs show as the control's blanks
				if (ch < L' ')
					ch = L' ';
			p->setFont(font());
			p->setPen(qc(d.clrText));
			const QRect room = cell.adjusted(4, 0, -4, 0);
			p->drawText(room, static_cast<int>(m.align(c)) | Qt::TextSingleLine, fm.elidedText(qs(t).left(2000), Qt::ElideRight, room.width() + 2));
			if (exStyle & LVS_EX_GRIDLINES)
			{
				p->setPen(grid);
				p->drawLine(cell.right(), cell.top(), cell.right(), cell.bottom());
			}
		}
		if (exStyle & LVS_EX_GRIDLINES)
		{
			p->setPen(grid);
			p->drawLine(option.rect.left(), option.rect.bottom(), option.rect.right(), option.rect.bottom());
		}
		if (flags & CDRF_NOTIFYPOSTPAINT)
		{
			d.nmcd.dwDrawStage = CDDS_ITEMPOSTPAINT;
			d.nmcd.rc = rc(option.rect);
			x->notify(&d.nmcd.hdr, NM_CUSTOMDRAW);
		}
		if (active && currentIndex().row() == row)
		{
			QColor edge = qc(rowText);
			edge.setAlpha(110);
			p->setPen(QPen(edge, 1, Qt::DotLine));
			p->drawRect(QRect(0, option.rect.y(), viewport()->width() - 1, option.rect.height() - 1));
		}
		p->restore();
	}
	int rowPixels() const { return m.rows > 0 ? rowHeight(m.index(0, 0)) : fontMetrics().height() + 6; }
	int sizeHintForRow(int) const override { return fontMetrics().height() + 6; }
	QModelIndex moveCursor(CursorAction a, Qt::KeyboardModifiers k) override // left and right scroll, the row stays
	{
		if (a == MoveLeft || a == MoveRight)
		{
			horizontalScrollBar()->setValue(horizontalScrollBar()->value() + (a == MoveLeft ? -20 : 20));
			return currentIndex();
		}
		return QTreeView::moveCursor(a, k);
	}
};

class RowHeight : public QStyledItemDelegate
{
public:
	using QStyledItemDelegate::QStyledItemDelegate;
	QSize sizeHint(const QStyleOptionViewItem& o, const QModelIndex&) const override { return QSize(10, o.fontMetrics.height() + 6); }
};

class ListWnd : public Wnd, public NplxList
{
public:
	explicit ListWnd(ListTree* q) : Wnd(q, WC_LISTVIEW), t(q)
	{
		q->m.wnd = this;
		q->setItemDelegate(new RowHeight(q));
		QHeaderView* hd = q->header();
		nplxTrack(hd);
		hd->viewport()->installEventFilter(this);
		connect(q->selectionModel(), &QItemSelectionModel::selectionChanged, this, [this] { _sorted = false; });
		connect(&q->m, &QAbstractItemModel::rowsRemoved, this, [this] { _sorted = false; });
		connect(hd, &QHeaderView::sectionResized, this, [this](int c) { headerNote(HDN_ITEMCHANGED, c); });
		connect(hd, &QHeaderView::sectionMoved, this, [this](int c) { headerNote(HDN_ENDDRAG, c); });
		connect(hd, &QHeaderView::sectionPressed, this, [this](int c) { headerNote(HDN_BEGINDRAG, c); });
		connect(hd, &QHeaderView::sectionHandleDoubleClicked, this, [this](int c) { headerNote(HDN_DIVIDERDBLCLICKW, c); });
		connect(hd, &QHeaderView::sectionClicked, this, [this](int c) {
			headerNote(HDN_ITEMCLICKW, c);
			NMLISTVIEW n{};
			n.iItem = -1;
			n.iSubItem = c;
			notify(&n.hdr, LVN_COLUMNCLICK);
		});
	}
	ListTree* t;

	LRESULT headerNote(int code, int col)
	{
		NMHEADER n{};
		n.hdr.hwndFrom = header();
		n.hdr.code = static_cast<UINT>(code);
		n.iItem = col;
		return dispatch(WM_NOTIFY, 0, reinterpret_cast<LPARAM>(&n));
	}

	bool eventFilter(QObject* o, QEvent* e) override
	{
		if (w && o == t->header()->viewport())
		{
			if (e->type() == QEvent::MouseButtonPress && static_cast<QMouseEvent*>(e)->button() == Qt::RightButton)
			{
				headerNote(static_cast<int>(NM_RCLICK), -1);
				return true;
			}
			return e->type() == QEvent::ContextMenu;
		}
		return Wnd::eventFilter(o, e);
	}

	bool deliverInner(QEvent* e) override
	{
		t->viewport_(e);
		return true;
	}

	LRESULT native(UINT msg, WPARAM wp, LPARAM lp) override
	{
		switch (msg)
		{
		case WM_KEYDOWN:
		{
			NMLVKEYDOWN n{};
			n.wVKey = static_cast<WORD>(wp);
			const QPointer<Wnd> alive(this);
			if (notify(&n.hdr, LVN_KEYDOWN) || !alive)
				return 0;
			break;
		}
		case WM_LBUTTONDOWN:
		case WM_LBUTTONDBLCLK:
		case WM_RBUTTONDOWN:
		{
			const QPointer<Wnd> alive(this);
			Wnd::native(msg, wp, lp); // selects
			if (!alive)
				return 0;
			NMITEMACTIVATE n{};
			LVHITTESTINFO hit{};
			hit.pt = POINT{ GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
			hitTest(&hit);
			n.iItem = hit.iItem;
			n.iSubItem = hit.iSubItem;
			n.ptAction = hit.pt;
			notify(&n.hdr, msg == WM_LBUTTONDOWN ? NM_CLICK : msg == WM_LBUTTONDBLCLK ? NM_DBLCLK : NM_RCLICK);
			return 0;
		}
		case LVM_GETITEMTEXTW:
		{
			auto* it = reinterpret_cast<LVITEM*>(lp);
			const std::wstring s = t->m.cell(static_cast<int>(wp), it->iSubItem);
			lstrcpynW(it->pszText, s.c_str(), it->cchTextMax);
			return static_cast<LRESULT>(std::min<size_t>(s.size(), static_cast<size_t>(std::max(it->cchTextMax - 1, 0))));
		}
		default: break;
		}
		return Wnd::native(msg, wp, lp);
	}

	int count() const override { return t->m.rows; }
	void setCount(int n) override
	{
		t->m.setRows(n);
		t->viewport()->update();
	}
	int columnCount() const override { return t->m.columnCount(); }
	int insertColumn(int at, const LVCOLUMN& c) override
	{
		at = std::clamp(at, 0, columnCount());
		const QSignalBlocker quiet(t->header());
		t->m.addColumn(at, { (c.mask & LVCF_TEXT) ? qs(c.pszText) : QString(), (c.mask & LVCF_FMT) ? c.fmt : 0 });
		if (c.mask & LVCF_WIDTH)
			t->header()->resizeSection(at, c.cx);
		t->header()->setSectionResizeMode(at, (c.mask & LVCF_FMT) && (c.fmt & LVCFMT_FIXED_WIDTH) ? QHeaderView::Fixed : QHeaderView::Interactive);
		t->viewport()->update();
		return at;
	}
	void setColumn(int at, const LVCOLUMN& c) override
	{
		if (at < 0 || at >= columnCount())
			return;
		auto& col = t->m.columns[static_cast<size_t>(at)];
		if (c.mask & LVCF_TEXT)
			col.title = qs(c.pszText);
		if (c.mask & LVCF_FMT)
			col.fmt = c.fmt;
		if (c.mask & LVCF_WIDTH)
			setColumnWidth(at, c.cx);
		t->m.changed(at);
	}
	void deleteColumn(int at) override
	{
		if (at >= 0 && at < columnCount())
		{
			const QSignalBlocker quiet(t->header());
			t->m.dropColumn(at);
		}
	}
	int columnWidth(int c) const override { return c >= 0 && c < columnCount() ? t->header()->sectionSize(c) : 0; }
	void setColumnWidth(int c, int width) override
	{
		if (c < 0 || c >= columnCount())
			return;
		if (width == LVSCW_AUTOSIZE || width == LVSCW_AUTOSIZE_USEHEADER)
		{
			const QFontMetrics fm = t->fontMetrics();
			width = width == LVSCW_AUTOSIZE_USEHEADER ? fm.horizontalAdvance(t->m.columns[static_cast<size_t>(c)].title) : 0;
			for (int r = 0; r < std::min(count(), 1000); ++r)
				width = std::max(width, fm.horizontalAdvance(qs(t->m.cell(r, c))));
			width += 14;
		}
		t->header()->resizeSection(c, std::max(width, 0));
	}
	void order(int n, int* out) const override
	{
		for (int v = 0; v < n; ++v)
			out[v] = v < columnCount() ? t->header()->logicalIndex(v) : -1;
	}
	void clear() override { setCount(0); }
	int insertItem(const LVITEM& it) override
	{
		const int at = std::clamp(it.iItem, 0, count());
		t->m.setRows(count() + 1);
		auto& rows = t->m.stored;
		if (!rows.empty())
		{
			std::rotate(rows.begin() + at, rows.end() - 1, rows.end());
			rows[static_cast<size_t>(at)].clear();
		}
		if ((it.mask & LVIF_TEXT) && it.pszText)
			setItemText(at, it.iSubItem, it.pszText);
		return at;
	}
	void setItemText(int row, int col, const wchar_t* s) override
	{
		if (row >= 0 && static_cast<size_t>(row) < t->m.stored.size() && col >= 0)
		{
			auto& r = t->m.stored[static_cast<size_t>(row)];
			if (r.size() <= static_cast<size_t>(col))
				r.resize(static_cast<size_t>(col) + 1);
			r[static_cast<size_t>(col)] = s ? s : L"";
		}
		redraw(row, row);
	}
	std::wstring itemText(int row, int col) const override { return t->m.cell(row, col); }
	void setState(int row, UINT state, UINT mask) override
	{
		QItemSelectionModel* sel = t->selectionModel();
		if (columnCount() == 0 || count() == 0)
			return;
		if (mask & LVIS_SELECTED)
		{
			const bool on = state & LVIS_SELECTED;
			if (row < 0)
			{
				if (on)
					sel->select(QItemSelection(t->m.index(0, 0), t->m.index(count() - 1, columnCount() - 1)), QItemSelectionModel::ClearAndSelect);
				else
					sel->clearSelection();
			}
			else if (row < count())
				sel->select(t->m.index(row, 0), (on ? ((style & LVS_SINGLESEL) ? QItemSelectionModel::ClearAndSelect : QItemSelectionModel::Select) : QItemSelectionModel::Deselect) | QItemSelectionModel::Rows);
		}
		if (mask & LVIS_FOCUSED)
		{
			if ((state & LVIS_FOCUSED) && row >= 0 && row < count())
				sel->setCurrentIndex(t->m.index(row, 0), QItemSelectionModel::NoUpdate);
			else if (!(state & LVIS_FOCUSED) && (row < 0 || row == t->currentIndex().row()))
				sel->setCurrentIndex(QModelIndex(), QItemSelectionModel::NoUpdate);
		}
	}
	UINT state(int row, UINT mask) const override
	{
		UINT s = 0;
		if (row >= 0 && row < count())
		{
			if (t->selectionModel()->isRowSelected(row, QModelIndex()))
				s |= LVIS_SELECTED;
			if (t->currentIndex().row() == row)
				s |= LVIS_FOCUSED;
		}
		return s & mask;
	}
	const std::vector<int>& selected() const
	{
		if (!_sorted)
		{
			_rows.clear();
			for (const QItemSelectionRange& r : t->selectionModel()->selection())
				for (int i = r.top(); i <= r.bottom(); ++i)
					_rows.push_back(i);
			std::sort(_rows.begin(), _rows.end());
			_rows.erase(std::unique(_rows.begin(), _rows.end()), _rows.end());
			_sorted = true;
		}
		return _rows;
	}
	int next(int from, UINT flags) const override
	{
		if (flags & LVNI_FOCUSED)
		{
			const int c = t->currentIndex().row();
			return c > from && (!(flags & LVNI_SELECTED) || state(c, LVIS_SELECTED)) ? c : -1;
		}
		if (flags & LVNI_SELECTED)
		{
			const auto& r = selected();
			const auto it = std::upper_bound(r.begin(), r.end(), from);
			return it == r.end() ? -1 : *it;
		}
		return from + 1 < count() ? from + 1 : -1;
	}
	int selectedCount() const override { return static_cast<int>(selected().size()); }
	void ensureVisible(int row, bool) override
	{
		if (row < 0 || row >= count() || columnCount() == 0)
			return;
		const int x = t->horizontalScrollBar()->value();
		t->scrollTo(t->m.index(row, 0));
		t->horizontalScrollBar()->setValue(x);
	}
	void scrollBy(int dy) override { t->verticalScrollBar()->setValue(t->verticalScrollBar()->value() + dy); }
	int topIndex() const override
	{
		const QModelIndex i = t->indexAt(QPoint(2, 0));
		return i.isValid() ? i.row() : 0;
	}
	int rowHeight() const override { return t->rowPixels(); }
	int top() const { return t->viewport()->mapTo(t, QPoint(0, 0)).y(); }
	int left() const { return t->viewport()->mapTo(t, QPoint(0, 0)).x(); }
	bool itemRect(int row, RECT* r) const override
	{
		*r = RECT{};
		if (row < 0 || row >= count() || columnCount() == 0)
			return false;
		const int y = t->visualRect(t->m.index(row, t->header()->logicalIndex(0))).y() + yFix(row);
		const int x = -t->header()->offset();
		*r = rc(QRect(x + left(), y + top(), t->header()->length(), rowHeight()));
		// inside a paint event the caller draws in the viewport's coordinates
		if (t->viewport()->testAttribute(Qt::WA_WState_InPaintEvent))
			OffsetRect(r, -left(), -top());
		return true;
	}
	int yFix(int) const { return 0; }
	bool subItemRect(int row, int col, RECT* r) const override
	{
		if (!itemRect(row, r) || col < 0 || col >= columnCount())
			return false;
		r->left = t->header()->sectionViewportPosition(col) + left();
		r->right = r->left + t->header()->sectionSize(col);
		return true;
	}
	int hitTest(LVHITTESTINFO* i) const override
	{
		const QPoint p = t->viewport()->mapFrom(t, QPoint(i->pt.x, i->pt.y));
		i->iItem = i->iSubItem = -1;
		i->flags = LVHT_NOWHERE;
		if (!t->viewport()->rect().contains(p))
			return -1;
		const int c = t->header()->logicalIndexAt(p.x());
		const int row = (p.y() + t->verticalScrollBar()->value()) / std::max(rowHeight(), 1);
		if (c < 0 || row < 0 || row >= count())
			return -1;
		i->iItem = row;
		i->iSubItem = c;
		i->flags = LVHT_ONITEM;
		return row;
	}
	void redraw(int, int) override { t->viewport()->update(); }
	HWND header() const override { return t->header(); }
	DWORD exStyle() const override { return t->exStyle; }
	void setExStyle(DWORD x) override
	{
		if (x == t->exStyle)
			return;
		const DWORD changed = x ^ t->exStyle;
		t->exStyle = x;
		t->header()->setSectionsMovable(x & LVS_EX_HEADERDRAGDROP);
		t->header()->setFirstSectionMovable(x & LVS_EX_HEADERDRAGDROP);
		if (changed & LVS_EX_GRIDLINES)
			t->viewport()->update();
	}
	COLORREF textColor() const override { return cr(t->palette().color(QPalette::Active, QPalette::Text)); }
	COLORREF backColor() const override { return cr(t->palette().color(QPalette::Active, QPalette::Base)); }

private:
	mutable std::vector<int> _rows;
	mutable bool _sorted = false;
};

struct NoList : NplxList
{
	int count() const override { return 0; }
	void setCount(int) override {}
	int columnCount() const override { return 0; }
	int insertColumn(int, const LVCOLUMN&) override { return -1; }
	void setColumn(int, const LVCOLUMN&) override {}
	void deleteColumn(int) override {}
	int columnWidth(int) const override { return 0; }
	void setColumnWidth(int, int) override {}
	void order(int n, int* out) const override { std::fill_n(out, n, -1); }
	void clear() override {}
	int insertItem(const LVITEM&) override { return -1; }
	void setItemText(int, int, const wchar_t*) override {}
	std::wstring itemText(int, int) const override { return {}; }
	void setState(int, UINT, UINT) override {}
	UINT state(int, UINT) const override { return 0; }
	int next(int, UINT) const override { return -1; }
	int selectedCount() const override { return 0; }
	void ensureVisible(int, bool) override {}
	void scrollBy(int) override {}
	int topIndex() const override { return 0; }
	int rowHeight() const override { return 0; }
	bool itemRect(int, RECT* r) const override { *r = RECT{}; return false; }
	bool subItemRect(int, int, RECT* r) const override { *r = RECT{}; return false; }
	int hitTest(LVHITTESTINFO* i) const override { i->iItem = i->iSubItem = -1; return -1; }
	void redraw(int, int) override {}
	HWND header() const override { return nullptr; }
	DWORD exStyle() const override { return 0; }
	void setExStyle(DWORD) override {}
	COLORREF textColor() const override { return 0; }
	COLORREF backColor() const override { return 0xFFFFFF; }
};

// ---- tab control: tabs at the bottom edge of what is above them

class TabStrip : public QWidget
{
public:
	explicit TabStrip(QWidget* p) : QWidget(p) { setMouseTracking(true); }
	std::vector<QString> tabs;
	int current = -1, padX = 6, padY = 3, minWidth = 40, hover = -1;
	QRect tab(int i) const
	{
		int x = 0;
		const QFontMetrics fm(font());
		for (int k = 0;; ++k)
		{
			const int width = std::max(fm.horizontalAdvance(tabs[static_cast<size_t>(k)]) + 2 * padX + 2, minWidth);
			if (k == i)
				return QRect(x, 0, width, std::min(height(), fm.height() + 2 * padY + 2));
			x += width;
		}
	}
	int at(const QPoint& p) const
	{
		for (int i = 0; i < static_cast<int>(tabs.size()); ++i)
			if (tab(i).contains(p))
				return i;
		return -1;
	}
	void paintEvent(QPaintEvent*) override
	{
		QPainter p(this);
		const QPalette::ColorGroup g = isEnabled() ? QPalette::Active : QPalette::Disabled;
		const QColor ink = palette().color(g, QPalette::WindowText);
		QColor edge = ink;
		edge.setAlpha(60);
		for (int i = 0; i < static_cast<int>(tabs.size()); ++i)
		{
			const QRect r = tab(i);
			const bool on = i == current;
			if (on)
				p.fillRect(r, palette().color(QPalette::Base));
			else if (i == hover)
			{
				QColor h = ink;
				h.setAlpha(24);
				p.fillRect(r, h);
			}
			p.setPen(edge);
			p.drawLine(r.right(), r.top() + (on ? 0 : 3), r.right(), r.bottom() - (on ? 0 : 3));
			if (on)
			{
				if (i > 0)
					p.drawLine(r.left(), r.top(), r.left(), r.bottom());
				p.fillRect(QRect(r.left(), r.bottom() - 1, r.width(), 2), palette().color(g, QPalette::Highlight));
			}
			QColor text = ink;
			if (!on)
				text.setAlphaF(text.alphaF() * 0.75F);
			p.setPen(text);
			p.setFont(font());
			p.drawText(r, Qt::AlignCenter | Qt::TextSingleLine, tabs[static_cast<size_t>(i)]);
		}
	}
	void mouseMoveEvent(QMouseEvent* e) override
	{
		const int i = at(e->position().toPoint());
		if (i != hover)
		{
			hover = i;
			update();
		}
	}
	void leaveEvent(QEvent*) override
	{
		hover = -1;
		update();
	}
	void mousePressEvent(QMouseEvent*) override {} // the drag goes on here
};

class TabWnd : public Wnd, public NplxTabs
{
public:
	explicit TabWnd(TabStrip* q) : Wnd(q, WC_TABCONTROL), t(q) {}
	TabStrip* t;
	LRESULT native(UINT msg, WPARAM wp, LPARAM lp) override
	{
		if (msg == WM_LBUTTONDOWN)
		{
			const QPointer<Wnd> alive(this);
			Wnd::native(msg, wp, lp);
			const int i = t->at(QPoint(GET_X_LPARAM(lp), GET_Y_LPARAM(lp)));
			if (i >= 0 && i != t->current)
			{
				t->current = i;
				t->update();
				notify(TCN_SELCHANGE);
			}
			return 0;
		}
		if (msg == WM_RBUTTONUP)
		{
			const QPointer<Wnd> alive(this);
			Wnd::native(msg, wp, lp);
			if (alive)
				notify(NM_RCLICK);
			return 0;
		}
		if (msg == WM_CONTEXTMENU) // NM_RCLICK shows the menu
			return 0;
		return Wnd::native(msg, wp, lp);
	}
	int count() const override { return static_cast<int>(t->tabs.size()); }
	int current() const override { return t->current; }
	void setCurrent(int i) override
	{
		t->current = i >= 0 && i < count() ? i : -1;
		t->update();
	}
	int insert(int at, const std::wstring& text) override
	{
		at = std::clamp(at, 0, count());
		t->tabs.insert(t->tabs.begin() + at, qs(text));
		if (t->current < 0)
			t->current = 0;
		else if (at <= t->current)
			++t->current;
		t->update();
		return at;
	}
	void setText(int i, const std::wstring& text) override
	{
		if (i >= 0 && i < count())
			t->tabs[static_cast<size_t>(i)] = qs(text);
		t->update();
	}
	void setText(const QString&) override {}
	void clear() override
	{
		t->tabs.clear();
		t->current = -1;
		t->update();
	}
	bool rect(int i, RECT* r) const override
	{
		if (i < 0 || i >= count())
			return false;
		*r = rc(t->tab(i));
		return true;
	}
	int hit(POINT p) const override { return t->at(QPoint(p.x, p.y)); }
	void setPadding(int x, int y) override
	{
		t->padX = x;
		t->padY = y;
	}
	int setMinWidth(int width) override { return std::exchange(t->minWidth, width); }
};

struct NoTabs : NplxTabs
{
	int count() const override { return 0; }
	int current() const override { return -1; }
	void setCurrent(int) override {}
	int insert(int, const std::wstring&) override { return -1; }
	void setText(int, const std::wstring&) override {}
	void clear() override {}
	bool rect(int, RECT* r) const override { *r = RECT{}; return false; }
	int hit(POINT) const override { return -1; }
	void setPadding(int, int) override {}
	int setMinWidth(int) override { return 0; }
};

// ---- a Scintilla of our own: made by NotePadLX, its messages go there too

class SciWnd : public Wnd
{
public:
	explicit SciWnd(QWidget* q) : Wnd(q, L"Scintilla") {}
	LRESULT native(UINT msg, WPARAM wp, LPARAM lp) override
	{
		if (msg >= 2000 && msg < 0x8000)
			return nplx::host().data()._sciSend(h, msg, wp, lp);
		return Wnd::native(msg, wp, lp);
	}
};

// ---- tooltips: a hidden window that holds the tools; Qt shows them

struct Tool { UINT flags; HWND hwnd; UINT_PTR id; RECT rect; bool ask; std::wstring text; LPARAM param; };

class TipWnd;
std::vector<TipWnd*> g_tips;

class TipWnd : public Wnd
{
public:
	explicit TipWnd(QWidget* q) : Wnd(q, TOOLTIPS_CLASS) { g_tips.push_back(this); }
	~TipWnd() override { g_tips.erase(std::remove(g_tips.begin(), g_tips.end(), this), g_tips.end()); }
	std::vector<Tool> tools;
	bool on = true;
	int width = 0;
	std::vector<Tool>::iterator tool(const TOOLINFO* t)
	{
		return std::find_if(tools.begin(), tools.end(), [t](const Tool& x) { return x.hwnd == t->hwnd && x.id == t->uId; });
	}
	LRESULT native(UINT msg, WPARAM wp, LPARAM lp) override
	{
		auto* ti = reinterpret_cast<TOOLINFO*>(lp);
		switch (msg)
		{
		case TTM_ACTIVATE: on = wp != 0; return 0;
		case TTM_SETMAXTIPWIDTH: width = static_cast<int>(lp); return 0;
		case TTM_GETTOOLCOUNT: return static_cast<LRESULT>(tools.size());
		case TTM_ADDTOOL:
		{
			const bool ask = ti->lpszText == LPSTR_TEXTCALLBACK;
			tools.push_back({ ti->uFlags, ti->hwnd, ti->uId, ti->rect, ask, ask || !ti->lpszText ? L"" : ti->lpszText, ti->lParam });
			return TRUE;
		}
		case TTM_DELTOOL:
			if (const auto it = tool(ti); it != tools.end())
				tools.erase(it);
			return 0;
		case TTM_UPDATETIPTEXT:
			if (const auto it = tool(ti); it != tools.end())
			{
				it->ask = ti->lpszText == LPSTR_TEXTCALLBACK;
				it->text = it->ask || !ti->lpszText ? L"" : ti->lpszText;
			}
			return 0;
		case TTM_ENUMTOOLS:
		{
			if (wp >= tools.size())
				return FALSE;
			const Tool& x = tools[wp];
			ti->uFlags = x.flags;
			ti->hwnd = x.hwnd;
			ti->uId = x.id;
			ti->rect = x.rect;
			ti->lParam = x.param;
			return TRUE;
		}
		default: return Wnd::native(msg, wp, lp);
		}
	}
};
} // namespace

namespace mrw
{
bool editMessage(QWidget* q, UINT msg, WPARAM wp, LPARAM lp, LRESULT* result)
{
	auto* e = qobject_cast<QLineEdit*>(q);
	auto* p = qobject_cast<QPlainTextEdit*>(q);
	if (!e && !p)
		return false;
	*result = 0;
	switch (msg)
	{
	case EM_SETSEL:
	{
		int a = static_cast<int>(wp), b = static_cast<int>(lp);
		const int size = static_cast<int>(e ? e->text().size() : p->toPlainText().size());
		if (a < 0)
			a = b = e ? e->cursorPosition() : p->textCursor().position();
		if (b < 0 || b > size)
			b = size;
		a = std::min(a, size);
		if (e)
		{
			if (a == b)
			{
				e->deselect();
				e->setCursorPosition(b);
			}
			else
				e->setSelection(a, b - a);
		}
		else
		{
			QTextCursor c = p->textCursor();
			c.setPosition(a);
			c.setPosition(b, QTextCursor::KeepAnchor);
			p->setTextCursor(c);
		}
		return true;
	}
	case EM_GETSEL:
	{
		int a = 0, b = 0;
		if (e)
		{
			a = e->hasSelectedText() ? e->selectionStart() : e->cursorPosition();
			b = e->hasSelectedText() ? e->selectionEnd() : a;
		}
		else
		{
			a = p->textCursor().selectionStart();
			b = p->textCursor().selectionEnd();
		}
		if (wp)
			*reinterpret_cast<DWORD*>(wp) = static_cast<DWORD>(a);
		if (lp)
			*reinterpret_cast<DWORD*>(lp) = static_cast<DWORD>(b);
		*result = static_cast<LRESULT>(MAKELONG(static_cast<WORD>(a), static_cast<WORD>(b)));
		return true;
	}
	case EM_SETLIMITTEXT:
		if (e)
			e->setMaxLength(wp ? static_cast<int>(wp) : INT_MAX);
		return true;
	case EM_REPLACESEL:
		if (e)
			e->insert(qs(reinterpret_cast<const wchar_t*>(lp)));
		else
			p->insertPlainText(qs(reinterpret_cast<const wchar_t*>(lp)));
		return true;
	case WM_GETTEXTLENGTH:
		*result = static_cast<LRESULT>(ws(e ? e->text() : p->toPlainText()).size());
		return true;
	case WM_GETTEXT:
	{
		const std::wstring t = ws(e ? e->text() : p->toPlainText());
		if (lp && wp)
		{
			lstrcpynW(reinterpret_cast<wchar_t*>(lp), t.c_str(), static_cast<int>(wp));
			*result = static_cast<LRESULT>(std::min<size_t>(t.size(), wp - 1));
		}
		return true;
	}
	default: return false;
	}
}

bool showTooltip(QWidget* over, const QPoint& local, const QPoint& global)
{
	// a cell that doesn't fit (LVS_EX_INFOTIP)
	QWidget* host = over;
	if (!mrw::find(host) && host->parentWidget() && qobject_cast<QAbstractScrollArea*>(host->parentWidget()))
		host = host->parentWidget();
	for (TipWnd* tip : std::vector<TipWnd*>(g_tips))
	{
		if (!tip->on)
			continue;
		for (const Tool& x : tip->tools)
		{
			bool hit = false;
			if (x.flags & TTF_IDISHWND)
				hit = reinterpret_cast<HWND>(x.id) == static_cast<HWND>(host);
			else
				hit = x.hwnd == static_cast<HWND>(host) && qr(x.rect).contains(local);
			if (!hit)
				continue;
			std::wstring text = x.text;
			if (x.ask)
			{
				NMTTDISPINFOW d{};
				d.hdr.hwndFrom = tip->h;
				d.hdr.idFrom = x.id;
				d.hdr.code = TTN_GETDISPINFOW;
				d.lpszText = d.szText;
				d.lParam = x.param;
				d.uFlags = x.flags;
				SendMessageW(x.hwnd, WM_NOTIFY, x.id, reinterpret_cast<LPARAM>(&d));
				text = d.lpszText ? d.lpszText : L"";
			}
			if (text.empty())
				return false;
			QString html = qs(text).toHtmlEscaped();
			html.remove(QLatin1Char('\r'));
			html.replace(QLatin1Char('\n'), QStringLiteral("<br>"));
			QToolTip::showText(global, QStringLiteral("<span>%1</span>").arg(html), over);
			return true;
		}
	}
	if (auto* list = dynamic_cast<ListWnd*>(mrw::find(host)); list && over == list->t->viewport() && (list->t->exStyle & LVS_EX_INFOTIP))
	{
		LVHITTESTINFO hit{};
		const QPoint p = over->mapTo(host, local);
		hit.pt = POINT{ p.x(), p.y() };
		if (list->hitTest(&hit) >= 0)
		{
			const QString text = qs(list->itemText(hit.iItem, hit.iSubItem));
			const bool cut = text.contains(QLatin1Char('\n')) || list->t->fontMetrics().horizontalAdvance(text) > list->columnWidth(hit.iSubItem) - 8;
			if (cut)
			{
				QString html = text.left(1500).toHtmlEscaped();
				html.remove(QLatin1Char('\r'));
				html.replace(QLatin1Char('\n'), QStringLiteral("<br>"));
				QToolTip::showText(global, QStringLiteral("<span>%1</span>").arg(html), over);
				return true;
			}
		}
		QToolTip::hideText();
		return true;
	}
	return false;
}

Wnd* makeControl(const std::wstring& cls, DWORD ex, DWORD style, QWidget* parent, const QString& text)
{
	Wnd* n = nullptr;
	if (cls == L"button")
	{
		QWidget* q = nullptr;
		switch (style & BS_TYPEMASK)
		{
		case BS_CHECKBOX:
		case BS_AUTOCHECKBOX: q = new QCheckBox(parent); q->setMinimumHeight(18); break;
		case BS_RADIOBUTTON:
		case BS_AUTORADIOBUTTON:
		{
			auto* r = new QRadioButton(parent);
			r->setMinimumHeight(18);
			r->setAutoExclusive(false); // the groups go by WS_GROUP
			q = r;
			break;
		}
		case BS_GROUPBOX:
		{
			auto* g = new QGroupBox(parent);
			g->setAttribute(Qt::WA_TransparentForMouseEvents);
			g->lower(); // the controls in it are its siblings
			q = g;
			break;
		}
		case BS_OWNERDRAW: q = new OwnerButton(parent); break;
		case BS_SPLITBUTTON:
		case BS_DEFSPLITBUTTON: q = new SplitButton(parent); break;
		default:
		{
			auto* b = new FaceButton(parent);
			b->setAutoDefault(false);
			q = b;
			break;
		}
		}
		n = new ButtonWnd(q, style);
	}
	else if (cls == L"static")
		n = new StaticWnd(new StaticText(parent));
	else if (cls == L"edit")
	{
		if (style & ES_MULTILINE)
		{
			auto* e = new PlainEdit(parent);
			e->setLineWrapMode(QPlainTextEdit::NoWrap);
			e->setTabChangesFocus(!(style & ES_WANTRETURN));
			e->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
			e->document()->setDocumentMargin(1);
			n = new EditWnd(e);
		}
		else
		{
			auto* e = new QLineEdit(parent);
			e->setStyleSheet(QStringLiteral("QLineEdit{padding:0 2px;min-height:0}")); // some hold one character
			n = new EditWnd(e);
		}
	}
	else if (cls == L"combobox")
		n = new ComboWnd(new ComboBox(parent), style);
	else if (cls == L"listbox")
		n = new ListBoxWnd(new QListWidget(parent));
	else if (cls == L"msctls_trackbar32")
		n = new TrackbarWnd(new QSlider(Qt::Horizontal, parent));
	else if (cls == L"syslistview32")
	{
		auto* t = new ListTree(parent);
		t->setSelectionMode((style & LVS_SINGLESEL) ? QAbstractItemView::SingleSelection : QAbstractItemView::ExtendedSelection);
		n = new ListWnd(t);
	}
	else if (cls == L"systabcontrol32")
		n = new TabWnd(new TabStrip(parent));
	else if (cls == L"tooltips_class32")
		n = new TipWnd(new QWidget(parent));
	else if (cls == L"scintilla")
	{
		const NppData& d = nplx::host().data();
		auto* q = reinterpret_cast<QWidget*>(d._nppSend(d._nppHandle, NPPM_CREATESCINTILLAHANDLE, 0, reinterpret_cast<LPARAM>(parent)));
		if (!q)
			return nullptr;
		n = new SciWnd(q);
	}
	if (!n)
		return nullptr;
	n->style = style;
	n->ex = ex;
	if (!text.isEmpty() && cls != L"tooltips_class32" && cls != L"scintilla")
		n->setText(text);
	n->restyled();
	if ((cls == L"button" || cls == L"static" || cls == L"edit") && !(style & WS_TABSTOP) && (style & BS_TYPEMASK) != BS_PUSHBUTTON)
		n->w->setFocusPolicy(cls == L"static" ? Qt::NoFocus : Qt::ClickFocus);
	return n;
}
} // namespace mrw

NplxList* nplxList(HWND h)
{
	static NoList none;
	auto* l = dynamic_cast<ListWnd*>(mrw::find(h));
	return l ? static_cast<NplxList*>(l) : &none;
}

NplxTabs* nplxTabs(HWND h)
{
	static NoTabs none;
	auto* t = dynamic_cast<TabWnd*>(mrw::find(h));
	return t ? static_cast<NplxTabs*>(t) : &none;
}

int Header_GetItemCount(HWND header)
{
	const auto* h = qobject_cast<QHeaderView*>(widget(header));
	return h ? h->count() : 0;
}

BOOL Header_GetItemRect(HWND header, int i, RECT* r)
{
	const auto* h = qobject_cast<QHeaderView*>(widget(header));
	*r = RECT{};
	if (!h || i < 0 || i >= h->count())
		return FALSE;
	*r = rc(QRect(h->sectionViewportPosition(i), 0, h->sectionSize(i), h->height()));
	return TRUE;
}
