// Notepad++ Column Tools (https://github.com/vinsworldcom/nppColumnTools) by Vin's World, from the Notepad++ plugin
// template, Copyright (C)2003 Don HO. GNU General Public License version 2 or later (LICENSE); its ruler is
// NppHorizontalRuler, Copyright (c) 2012 freesftys, zlib/libpng License.
//
// NPLX: ColumnTools 1.4.5.1, rewritten for NotePadLX (Linux) on the plugin kit, with upstream's menu, settings
// (ColumnTools.ini: [ColumnHighlight] Enable, [HorizontalRuler] Visible and RulerStart, [BackspaceUnindent] Enable,
// [IndentGuidesLookForward] Enable) and behaviour: Column highlight puts the edge line on the caret's column (virtual
// space counted); the ruler above each view numbers the columns (from 0 or 1), marks the caret's column, and a click on
// it sets the edge line there (a second click on the same column removes it); turning both off restores the edge
// settings found at start. The ruler is a strip over the top of the Scintilla view (upstream: a window inserted
// between the tab bar and the view).

#include <QAbstractScrollArea>
#include <QApplication>
#include <QButtonGroup>
#include <QCheckBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QPointer>
#include <QRadioButton>
#include <QVBoxLayout>

#include <string>

#include "NplxPluginKit.h"

namespace
{
	enum Menu { MENU_ENABLE, MENU_SEPARATOR1, MENU_HIGHLIGHT, MENU_RULER, MENU_SEPARATOR2, MENU_SETTINGS, nbFunc };
	FuncItem funcItem[nbFunc];

	bool g_bIsActiveHi = false;
	bool g_rulerOn = false;
	bool g_bBsUnindent = false;
	bool g_bIndentGuideLF = false;
	int g_rulerStart = 0;
	int g_iEdgeModeOrig = EDGE_NONE;
	Sci_Position g_iEdgeColOrig = 0;

	nplx::Settings& ini()
	{
		static nplx::Settings s("ColumnTools.ini");
		return s;
	}

	void saveSettings()
	{
		nplx::Settings& s = ini();
		s.setInt("ColumnHighlight", "Enable", g_bIsActiveHi ? 1 : 0);
		s.setInt("ColumnHighlight", "Mode", g_iEdgeModeOrig);
		s.setInt("ColumnHighlight", "Column", static_cast<int>(g_iEdgeColOrig));
		s.setInt("HorizontalRuler", "Visible", g_rulerOn ? 1 : 0);
		s.setInt("HorizontalRuler", "RulerStart", g_rulerStart);
		s.setInt("BackspaceUnindent", "Enable", g_bBsUnindent ? 1 : 0);
		s.setInt("IndentGuidesLookForward", "Enable", g_bIndentGuideLF ? 1 : 0);
		s.save();
	}

	// ---- the ruler (upstream HorizontalRuler)
	class Ruler : public QWidget
	{
	public:
		explicit Ruler(QWidget* view) : QWidget(view), _view(view)
		{
			setObjectName(QStringLiteral("ColumnToolsRuler"));
			setCursor(Qt::PointingHandCursor);
			view->installEventFilter(this);
		}

		int rulerHeight() const { return fontMetrics().height() + 6; }

		void place()
		{
			setGeometry(0, 0, _view->width(), rulerHeight());
			raise();
			update();
		}

		// the x of a column's left side, and the column at an x
		int textLeft() const
		{
			const nplx::Host& h = nplx::host();
			int left = 0;
			for (int m = 0; m < 5; ++m)
				left += static_cast<int>(h.sciOn(_view, SCI_GETMARGINWIDTHN, static_cast<WPARAM>(m)));
			return left + static_cast<int>(h.sciOn(_view, SCI_GETMARGINLEFT)) - static_cast<int>(h.sciOn(_view, SCI_GETXOFFSET));
		}
		int charWidth() const { return std::max(1, static_cast<int>(nplx::host().sciOn(_view, SCI_TEXTWIDTH, STYLE_DEFAULT, reinterpret_cast<LPARAM>("P")))); }

	protected:
		bool eventFilter(QObject* o, QEvent* e) override
		{
			if (o == _view && (e->type() == QEvent::Resize || e->type() == QEvent::Show))
				place();
			return QWidget::eventFilter(o, e);
		}

		void paintEvent(QPaintEvent*) override
		{
			const nplx::Host& h = nplx::host();
			QPainter p(this);
			const QColor back(static_cast<QRgb>(0xff000000 | swapRB(h.sciOn(_view, SCI_STYLEGETBACK, STYLE_LINENUMBER))));
			const QColor fore(static_cast<QRgb>(0xff000000 | swapRB(h.sciOn(_view, SCI_STYLEGETFORE, STYLE_LINENUMBER))));
			p.fillRect(rect(), back);
			p.setPen(fore);
			const int left = textLeft();
			const int cw = charWidth();
			const int bottom = height() - 1;
			const int first = std::max(0, (-left) / cw);
			const int last = first + width() / cw + 2;
			// the caret's column, marked
			const Sci_Position caret = h.sciOn(_view, SCI_GETCURRENTPOS);
			const int caretCol = static_cast<int>(h.sciOn(_view, SCI_GETCOLUMN, static_cast<WPARAM>(caret))
				+ h.sciOn(_view, SCI_GETSELECTIONNCARETVIRTUALSPACE, static_cast<WPARAM>(h.sciOn(_view, SCI_GETMAINSELECTION))));
			const int cx = left + caretCol * cw;
			if (cx + cw > 0 && cx < width())
				p.fillRect(cx, 0, cw, height(), fore.lighter(160).isValid() ? QColor(fore.red(), fore.green(), fore.blue(), 60) : fore);
			for (int col = first; col <= last; ++col)
			{
				const int x = left + col * cw;
				if (x < 0)
					continue;
				const int n = col + g_rulerStart;
				const int tick = n % 10 == 0 ? height() / 2 : (n % 5 == 0 ? height() / 3 : height() / 5);
				p.drawLine(x, bottom - tick, x, bottom);
				if (n % 10 == 0)
					p.drawText(x + 2, 0, cw * 9, height() - 2, Qt::AlignLeft | Qt::AlignTop, QString::number(n));
			}
			p.drawLine(0, bottom, width(), bottom);
			// left of the text: the margins, plain
			const int margins = textLeft() + static_cast<int>(h.sciOn(_view, SCI_GETXOFFSET));
			p.fillRect(0, 0, margins, height(), back);
		}

		void mousePressEvent(QMouseEvent* e) override
		{
			const nplx::Host& h = nplx::host();
			const int col = (static_cast<int>(e->position().x()) - textLeft()) / charWidth();
			if (col < 0)
				return;
			if (h.sciOn(_view, SCI_GETEDGECOLUMN) != col || h.sciOn(_view, SCI_GETEDGEMODE) == EDGE_NONE)
			{
				h.sciOn(_view, SCI_SETEDGECOLUMN, static_cast<WPARAM>(col));
				h.sciOn(_view, SCI_SETEDGEMODE, EDGE_LINE);
			}
			else
				h.sciOn(_view, SCI_SETEDGEMODE, EDGE_NONE);
		}

	private:
		static unsigned swapRB(LRESULT c) { return static_cast<unsigned>(((c & 0xff) << 16) | (c & 0xff00) | ((c >> 16) & 0xff)); }
		QWidget* _view;
	};

	QPointer<Ruler> g_rulers[2];

	// the view's text below the strip: the scroll area's viewport margins (protected, reached as a derived class may)
	struct ViewportAccess : QAbstractScrollArea
	{
		static void setTop(QWidget* view, int top)
		{
			if (auto* area = qobject_cast<QAbstractScrollArea*>(view))
			{
				// the top only: other plugins (Dual Scrollbars) set the sides
				QMargins (QAbstractScrollArea::*get)() const = &ViewportAccess::viewportMargins;
				QMargins m = (area->*get)();
				m.setTop(top);
				void (QAbstractScrollArea::*set)(const QMargins&) = &ViewportAccess::setViewportMargins;
				(area->*set)(m);
			}
		}
	};

	void ruler(bool enable)
	{
		g_rulerOn = enable;
		const nplx::Host& h = nplx::host();
		NppHandle views[2] = { h.data()._scintillaMainHandle, h.data()._scintillaSecondHandle };
		for (int i = 0; i < 2; ++i)
		{
			auto* view = static_cast<QWidget*>(views[i]);
			if (!view)
				continue;
			if (enable)
			{
				if (!g_rulers[i])
					g_rulers[i] = new Ruler(view);
				ViewportAccess::setTop(view, g_rulers[i]->rulerHeight());
				g_rulers[i]->place();
				g_rulers[i]->show();
			}
			else if (g_rulers[i])
			{
				ViewportAccess::setTop(view, 0);
				g_rulers[i]->hide();
			}
		}
	}

	void resetEdge()
	{
		const nplx::Host& h = nplx::host();
		for (NppHandle v : { h.data()._scintillaMainHandle, h.data()._scintillaSecondHandle })
		{
			h.sciOn(v, SCI_SETEDGEMODE, static_cast<WPARAM>(g_iEdgeModeOrig));
			h.sciOn(v, SCI_SETEDGECOLUMN, static_cast<WPARAM>(g_iEdgeColOrig));
		}
	}

	void setColHi(NppHandle sci)
	{
		const nplx::Host& h = nplx::host();
		Sci_Position vsp = 0;
		if (h.sciOn(sci, SCI_SELECTIONISRECTANGLE))
			vsp = h.sciOn(sci, SCI_GETRECTANGULARSELECTIONCARETVIRTUALSPACE);
		else
			vsp = h.sciOn(sci, SCI_GETSELECTIONNCARETVIRTUALSPACE, static_cast<WPARAM>(h.sciOn(sci, SCI_GETMAINSELECTION)));
		const Sci_Position caretPos = h.sciOn(sci, SCI_GETCOLUMN, static_cast<WPARAM>(h.sciOn(sci, SCI_GETCURRENTPOS))) + vsp;
		h.sciOn(sci, SCI_SETEDGEMODE, EDGE_LINE);
		h.sciOn(sci, SCI_SETEDGECOLUMN, static_cast<WPARAM>(caretPos));
	}

	void syncEnable() { nplx::host().setMenuCheck(funcItem[MENU_ENABLE], g_bIsActiveHi && g_rulerOn); }

	void colHi(bool enable)
	{
		g_bIsActiveHi = enable;
		if (enable)
			setColHi(nplx::host().currentView());
		else if (!g_rulerOn)
			resetEdge();
		else
			resetEdge();
	}

	void colHiToggle()
	{
		colHi(!g_bIsActiveHi);
		nplx::host().setMenuCheck(funcItem[MENU_HIGHLIGHT], g_bIsActiveHi);
		syncEnable();
		saveSettings();
	}

	void rulToggle()
	{
		ruler(!g_rulerOn);
		nplx::host().setMenuCheck(funcItem[MENU_RULER], g_rulerOn);
		if (!g_rulerOn && !g_bIsActiveHi)
			resetEdge();
		syncEnable();
		saveSettings();
	}

	void enableAll()
	{
		const bool on = !(g_bIsActiveHi && g_rulerOn);
		colHi(on);
		ruler(on);
		const nplx::Host& h = nplx::host();
		h.setMenuCheck(funcItem[MENU_ENABLE], on);
		h.setMenuCheck(funcItem[MENU_HIGHLIGHT], on);
		h.setMenuCheck(funcItem[MENU_RULER], on);
		saveSettings();
	}

	void doBufferSets()
	{
		const nplx::Host& h = nplx::host();
		h.sci(SCI_SETBACKSPACEUNINDENTS, g_bBsUnindent);
		if (g_bIndentGuideLF)
			h.sci(SCI_SETINDENTATIONGUIDES, SC_IV_LOOKFORWARD);
	}

	void doSettings()
	{
		QDialog dlg(static_cast<QWidget*>(nplx::host().data()._nppHandle));
		dlg.setObjectName(QStringLiteral("ColumnToolsSettings"));
		dlg.setWindowTitle(QStringLiteral("Column Tools Settings"));
		auto* layout = new QVBoxLayout(&dlg);
		auto* bsu = new QCheckBox(QStringLiteral("&Backspace Unindents"), &dlg);
		bsu->setObjectName(QStringLiteral("bsUnindent"));
		bsu->setChecked(g_bBsUnindent);
		auto* iglf = new QCheckBox(QStringLiteral("&Indent Guides LookForward"), &dlg);
		iglf->setObjectName(QStringLiteral("indentGuides"));
		iglf->setChecked(g_bIndentGuideLF);
		auto* group = new QGroupBox(QStringLiteral("Start Ruler at:"), &dlg);
		auto* gl = new QHBoxLayout(group);
		auto* r0 = new QRadioButton(QStringLiteral("&0"), group);
		auto* r1 = new QRadioButton(QStringLiteral("&1"), group);
		r0->setObjectName(QStringLiteral("start0"));
		r1->setObjectName(QStringLiteral("start1"));
		(g_rulerStart == 1 ? r1 : r0)->setChecked(true);
		gl->addWidget(r0);
		gl->addWidget(r1);
		layout->addWidget(bsu);
		layout->addWidget(iglf);
		layout->addWidget(group);
		auto* link = new QLabel(QStringLiteral("Version 1.4.5.1 &mdash; <a href=\"https://github.com/VinsWorldcom/nppColumnTools\">github.com/VinsWorldcom/nppColumnTools</a>"), &dlg);
		link->setOpenExternalLinks(true);
		layout->addWidget(link);
		auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
		layout->addWidget(buttons);
		QObject::connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
		QObject::connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
		if (dlg.exec() != QDialog::Accepted)
			return;
		g_bBsUnindent = bsu->isChecked();
		const bool wasLF = g_bIndentGuideLF;
		g_bIndentGuideLF = iglf->isChecked();
		g_rulerStart = r1->isChecked() ? 1 : 0;
		if (wasLF && !g_bIndentGuideLF)
			nplx::host().sci(SCI_SETINDENTATIONGUIDES, SC_IV_LOOKBOTH);
		doBufferSets();
		for (auto& r : g_rulers)
			if (r)
				r->update();
		saveSettings();
	}

	struct Init
	{
		Init()
		{
			const char* names[nbFunc] = { "&Enable all", "", "Column &highlight", "&Ruler", "", "&Settings" };
			PFUNCPLUGINCMD actions[nbFunc] = { enableAll, nullptr, colHiToggle, rulToggle, nullptr, doSettings };
			for (int i = 0; i < nbFunc; i++)
			{
				nplx::setItemName(funcItem[i], names[i]);
				funcItem[i]._pFunc = actions[i];
			}
		}
	} init;

	void notify(SCNotification* n)
	{
		const nplx::Host& h = nplx::host();
		switch (n->nmhdr.code)
		{
			case SCN_UPDATEUI:
				for (auto& r : g_rulers)
					if (r && r->isVisible() && r->parentWidget() == static_cast<QWidget*>(n->nmhdr.hwndFrom))
						r->update();
				if (g_bIsActiveHi && (n->nmhdr.hwndFrom == h.data()._scintillaMainHandle || n->nmhdr.hwndFrom == h.data()._scintillaSecondHandle))
					setColHi(n->nmhdr.hwndFrom);
				break;
			case SCN_ZOOM:
			case NPPN_WORDSTYLESUPDATED:
				for (auto& r : g_rulers)
					if (r && r->isVisible())
					{
						ViewportAccess::setTop(r->parentWidget(), r->rulerHeight());
						r->place();
					}
				break;
			case NPPN_READY:
			{
				nplx::Settings& s = ini();
				s.load();
				g_iEdgeModeOrig = static_cast<int>(h.sci(SCI_GETEDGEMODE));
				g_iEdgeColOrig = h.sci(SCI_GETEDGECOLUMN);
				g_bIsActiveHi = s.getInt("ColumnHighlight", "Enable", 0) != 0;
				g_bBsUnindent = s.getInt("BackspaceUnindent", "Enable", 0) != 0;
				g_bIndentGuideLF = s.getInt("IndentGuidesLookForward", "Enable", 0) != 0;
				g_rulerStart = s.getInt("HorizontalRuler", "RulerStart", 0) == 1 ? 1 : 0;
				if (s.getInt("HorizontalRuler", "Visible", 0) != 0)
					ruler(true);
				if (g_bIsActiveHi)
					colHi(true);
				h.setMenuCheck(funcItem[MENU_HIGHLIGHT], g_bIsActiveHi);
				h.setMenuCheck(funcItem[MENU_RULER], g_rulerOn);
				syncEnable();
				doBufferSets();
				break;
			}
			case NPPN_FILEOPENED:
			case NPPN_FILECLOSED:
			case NPPN_BUFFERACTIVATED:
				doBufferSets();
				break;
			case NPPN_SHUTDOWN:
				saveSettings();
				break;
			default:
				break;
		}
	}

	LRESULT message(UINT, WPARAM, LPARAM) { return TRUE; }
}

NPLX_PLUGIN_ENTRY_POINTS("Column Tools", funcItem, nbFunc, notify, message)
