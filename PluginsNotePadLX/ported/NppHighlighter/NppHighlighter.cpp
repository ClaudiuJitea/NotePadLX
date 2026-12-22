// Npp-Highlighter 1.0.0.1 - change and highlight indicators beside the scrollbar
// Copyright (C) 2022 Michael Zhang, based on jN, Copyright (C) 2013 Eugen Kremer
// https://github.com/michaelxzhang/Npp-Highlighter
//
// This program is free software: you can redistribute it and/or modify it under the terms of the GNU General Public
// License as published by the Free Software Foundation, either version 3 of the License, or (at your option) any
// later version. See the LICENSE file for details.
//
// Features (upstream editor/view/IndicatorPanel.cpp, jN.cpp): a 14 pixel panel beside the vertical scrollbar of both
// views that shows
//  - the lines changed since the file was opened (orange), kept per buffer and moved when lines are added or deleted;
//  - the lines holding any Scintilla indicator (smart highlighting, Mark, Style tokens...), in the averaged colour of
//    their indicators, with "<language>    N lines highlighted" in the status bar;
//  - the caret line (blue).
// A double click on a word marks all its occurrences with the 5th style (Search > Style All Occurrences, Using 5th
// Style); moving the selection clears that style again. A double click on the panel scrolls the view to that place.
// The only menu item is About.
//
// NPLX: upstream takes the room from the Scintilla window's non-client area (WM_NCCALCSIZE/WM_NCPAINT); here the
//       panel is a child widget in a part of the right viewport margin (nplx::setViewportShare, shared with ScrollMarks
//       and Dual Scrollbars), so it sits between the text and the scrollbar.
// NPLX: upstream relies on a double click giving a selection update with SC_UPDATE_CONTENT, so that its "clear the 5th
//       style when the selection moves" does not undo the marks it has just made; here the selection update that
//       follows a double click is skipped explicitly.
// NPLX: the indicator lines are read range by range (SCI_INDICATOREND) rather than with SCI_INDICATORALLONFOR on every
//       position; the result is the same set of lines and masks.

#include "NplxPluginKit.h"

#include <QAbstractScrollArea>
#include <QEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPointer>
#include <QScrollBar>
#include <QStyle>
#include <QStyleOptionSlider>
#include <QTimer>
#include <QWidget>

#include <algorithm>
#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "menuCmdID.h"

using nplx::host;

namespace
{
	constexpr int kPanelWidth = 14;
	constexpr int kIndicatorWidth = 5;
	constexpr int kIndicatorHeight = 5;
	const QColor kColorChange(255, 128, 0);
	const QColor kColorCurrentLine(0, 0, 255);
	const char* kShareOwner = "NppHighlighter";

	FuncItem g_funcs[1];

	// changed document lines per buffer (upstream g_map_modified_linenum)
	std::map<UINT_PTR, std::set<long>> g_modified;
	bool g_fileOpening = false; // between NPPN_FILEBEFORELOAD and NPPN_BUFFERACTIVATED
	bool g_editorReady = false; // after the first selection update
	bool g_skipNextSelection = false;

	struct LineMask
	{
		long line; // display line
		uint32_t mask;
	};

	class Panel;

	class PanelWidget : public QWidget
	{
	public:
		PanelWidget(Panel* panel, QWidget* parent)
			: QWidget(parent)
			, m_panel(panel)
		{
			setObjectName(QStringLiteral("NppHighlighterPanel"));
			setAttribute(Qt::WA_OpaquePaintEvent);
		}

	protected:
		void paintEvent(QPaintEvent*) override;
		void mouseDoubleClickEvent(QMouseEvent* e) override;

	private:
		Panel* m_panel;
	};

	class Panel : public QObject
	{
	public:
		Panel(QAbstractScrollArea* view, int index)
			: m_view(view)
			, m_index(index)
		{
			m_widget = new PanelWidget(this, view);
			view->installEventFilter(this);
			view->verticalScrollBar()->installEventFilter(this);
			m_rescan.setSingleShot(true);
			m_rescan.setInterval(50);
			connect(&m_rescan, &QTimer::timeout, this, [this] {
				scanIndicators();
				m_widget->update();
			});
			place();
			m_rescan.start();
		}

		~Panel() override
		{
			if (m_view)
			{
				m_view->removeEventFilter(this);
				m_view->verticalScrollBar()->removeEventFilter(this);
				nplx::setViewportShare(m_view, kShareOwner, 0, 0);
			}
			delete m_widget;
		}

		QAbstractScrollArea* view() const { return m_view; }
		NppHandle hwnd() const { return static_cast<NppHandle>(static_cast<QWidget*>(m_view)); }
		sptr_t sci(UINT msg, uptr_t w = 0, sptr_t l = 0) const { return host().sciOn(hwnd(), msg, w, l); }

		UINT_PTR bufferId() const
		{
			const int view = m_index == 0 ? MAIN_VIEW : SUB_VIEW;
			const LRESULT pos = host().npp(NPPM_GETCURRENTDOCINDEX, 0, view);
			if (pos < 0)
				return 0;
			return static_cast<UINT_PTR>(host().npp(NPPM_GETBUFFERIDFROMPOS, static_cast<WPARAM>(pos), view));
		}

		void rescanSoon() { m_rescan.start(); }
		void repaint() { m_widget->update(); }

		// the lines with indicators, in display lines (upstream GetIndicatorLines)
		void scanIndicators()
		{
			std::map<long, uint32_t> masks;
			const Sci_Position length = sci(SCI_GETLENGTH);
			for (int indicator = 0; indicator < 32; ++indicator)
			{
				Sci_Position pos = 0;
				while (pos < length)
				{
					const Sci_Position end = sci(SCI_INDICATOREND, indicator, pos);
					const bool on = sci(SCI_INDICATORVALUEAT, indicator, pos) != 0;
					const Sci_Position stop = end > pos ? std::min(end, length) : length;
					if (on)
					{
						const long first = static_cast<long>(sci(SCI_LINEFROMPOSITION, pos));
						const long last = static_cast<long>(sci(SCI_LINEFROMPOSITION, stop - 1));
						for (long line = first; line <= last; ++line)
							masks[static_cast<long>(sci(SCI_VISIBLEFROMDOCLINE, line))] |= 1u << indicator;
					}
					if (end <= pos)
						break;
					pos = stop;
				}
			}
			m_indicators.clear();
			for (const auto& [line, mask] : masks)
				m_indicators.push_back({line, mask});
		}

		const std::vector<LineMask>& indicators() const { return m_indicators; }

		// the vertical span the lines map onto: the scrollbar's track when it is shown (upstream: the panel height
		// without the scrollbar arrows)
		void drawSpan(int& top, int& height) const
		{
			top = 0;
			height = m_widget->height();
			QScrollBar* sb = m_view->verticalScrollBar();
			if (!sb || !sb->isVisible())
				return;
			QStyleOptionSlider opt;
			opt.initFrom(sb);
			opt.subControls = QStyle::SC_All;
			opt.orientation = sb->orientation();
			opt.minimum = sb->minimum();
			opt.maximum = sb->maximum();
			opt.sliderPosition = sb->sliderPosition();
			opt.sliderValue = sb->value();
			opt.pageStep = sb->pageStep();
			const QRect groove = sb->style()->subControlRect(QStyle::CC_ScrollBar, &opt, QStyle::SC_ScrollBarGroove, sb);
			const int grooveTop = sb->mapTo(m_view, groove.topLeft()).y() - m_widget->geometry().top();
			if (groove.height() > 0)
			{
				top = std::max(0, grooveTop);
				height = std::min(groove.height(), m_widget->height() - top);
			}
		}

		long virtualTotalLines() const
		{
			const long total = std::max<long>(1, static_cast<long>(sci(SCI_GETLINECOUNT)));
			const int lineHeight = static_cast<int>(sci(SCI_TEXTHEIGHT, 0));
			const long onPage = lineHeight > 0 ? m_widget->height() / lineHeight : 0;
			return std::max(total, onPage);
		}

		QColor colorForMask(uint32_t mask) const
		{
			int r = 0, g = 0, b = 0, n = 0;
			for (int indicator = 0; mask; ++indicator, mask >>= 1)
			{
				if (!(mask & 1u))
					continue;
				const long c = static_cast<long>(sci(SCI_INDICGETFORE, indicator));
				r += c & 0xff;
				g += (c >> 8) & 0xff;
				b += (c >> 16) & 0xff;
				++n;
			}
			return n ? QColor(r / n, g / n, b / n) : QColor(0, 0, 0);
		}

		void paint(QPainter& p)
		{
			const QRect rect = m_widget->rect();
			p.fillRect(rect, m_widget->palette().color(QPalette::Button));
			int top = 0, height = 0;
			drawSpan(top, height);
			const long total = virtualTotalLines();
			auto yOf = [&](long line) {
				long y = line * height / total + top;
				return static_cast<int>(std::clamp<long>(y, 0, rect.bottom()));
			};

			// the highlighted lines (upstream updateSelectedIndicator)
			if (!m_indicators.empty() && static_cast<void*>(m_view) == static_cast<void*>(host().currentView()))
			{
				int lang = 0;
				host().npp(NPPM_GETCURRENTLANGTYPE, 0, reinterpret_cast<LPARAM>(&lang));
				char desc[300] = {};
				host().npp(NPPM_GETLANGUAGEDESC_UTF8, static_cast<WPARAM>(lang), reinterpret_cast<LPARAM>(desc));
				host().setStatus(std::string(desc) + "    " + std::to_string(m_indicators.size()) + " lines highlighted");
			}
			for (const LineMask& lm : m_indicators)
				p.fillRect(QRect(kIndicatorWidth + 4, yOf(lm.line), kIndicatorWidth, kIndicatorHeight), colorForMask(lm.mask));

			// the changed lines (upstream updateChangedIndicator)
			const auto it = g_modified.find(bufferId());
			if (it != g_modified.end())
				for (long line : it->second)
					p.fillRect(QRect(2, yOf(line), kIndicatorWidth, kIndicatorHeight), kColorChange);

			// the caret line
			const long caretLine = static_cast<long>(sci(SCI_LINEFROMPOSITION, sci(SCI_GETCURRENTPOS)));
			p.fillRect(QRect(2, yOf(caretLine), kPanelWidth, 2), kColorCurrentLine);
		}

		// upstream movescrollbarto
		void scrollTo(int y)
		{
			int top = 0, height = 0;
			drawSpan(top, height);
			if (height <= 0)
				return;
			const long total = static_cast<long>(sci(SCI_GETLINECOUNT));
			const int ypos = std::clamp(y - top, 0, height);
			const long line = total * ypos / height;
			const long onScreen = static_cast<long>(sci(SCI_LINESONSCREEN));
			long first = line - onScreen / 2;
			if (first <= 0)
				first = 0;
			else if (first >= total)
				first = total - onScreen;
			sci(SCI_SETFIRSTVISIBLELINE, static_cast<uptr_t>(std::max<long>(0, first)));
		}

		void place()
		{
			if (!m_view || m_placing)
				return;
			m_placing = true;
			const bool fits = m_view->width() > 4 * kPanelWidth;
			nplx::setViewportShare(m_view, kShareOwner, 0, fits ? kPanelWidth : 0);
			if (fits)
			{
				const QRect vp = m_view->viewport()->geometry();
				const QRect where(vp.right() + 1 + nplx::viewportShareBefore(m_view, kShareOwner, true), vp.top(), kPanelWidth, vp.height());
				if (m_widget->geometry() != where)
					m_widget->setGeometry(where);
				m_widget->show();
				m_widget->raise();
			}
			else
				m_widget->hide();
			m_placing = false;
		}

	protected:
		bool eventFilter(QObject* o, QEvent* e) override
		{
			const QEvent::Type t = e->type();
			if ((o == m_view && (t == QEvent::Resize || t == QEvent::LayoutRequest || t == QEvent::StyleChange))
				|| (o == m_view->verticalScrollBar() && (t == QEvent::Show || t == QEvent::Hide || t == QEvent::Resize)))
				QTimer::singleShot(0, this, [this] {
					place();
					m_widget->update();
				});
			return false;
		}

	private:
		QPointer<QAbstractScrollArea> m_view;
		int m_index;
		PanelWidget* m_widget = nullptr;
		QTimer m_rescan;
		std::vector<LineMask> m_indicators;
		bool m_placing = false;
	};

	void PanelWidget::paintEvent(QPaintEvent*)
	{
		QPainter p(this);
		m_panel->paint(p);
	}

	void PanelWidget::mouseDoubleClickEvent(QMouseEvent* e)
	{
		if (e->button() == Qt::LeftButton)
			m_panel->scrollTo(static_cast<int>(e->position().y()));
	}

	QPointer<Panel> g_panels[2];

	Panel* panelFor(void* hwnd)
	{
		for (auto& p : g_panels)
			if (p && static_cast<void*>(p->hwnd()) == hwnd)
				return p;
		return nullptr;
	}

	void repaintAll()
	{
		for (auto& p : g_panels)
			if (p)
				p->repaint();
	}

	// upstream fileModified / fileLinesAddedDeleted: record the changed line and move the later ones
	void lineChanged(Panel* panel, Sci_Position pos, Sci_Position linesAdded)
	{
		std::set<long>& lines = g_modified[panel->bufferId()];
		const long line = static_cast<long>(panel->sci(SCI_LINEFROMPOSITION, pos));
		if (linesAdded != 0)
		{
			std::set<long> moved;
			for (long l : lines)
			{
				if (l <= line)
					moved.insert(l);
				else if (linesAdded < 0 && l <= line - linesAdded)
					continue; // a deleted line
				else
					moved.insert(l + static_cast<long>(linesAdded));
			}
			lines.swap(moved);
			if (linesAdded > 0)
				for (long l = line; l <= line + linesAdded; ++l)
					lines.insert(l);
			else
				lines.insert(line);
		}
		else
			lines.insert(line);
		panel->repaint();
	}

	void about()
	{
		nplx::showAbout(NPLX_PORT_INFO, "Highlights the text with colors.\n\xC2\xA9 Michael Zhang");
	}

	struct Init
	{
		Init()
		{
			nplx::setItemName(g_funcs[0], "About");
			g_funcs[0]._pFunc = about;
		}
	} g_init;

	void start()
	{
		const NppData& d = host().data();
		void* handles[2] = {d._scintillaMainHandle, d._scintillaSecondHandle};
		for (int i = 0; i < 2; ++i)
			if (auto* view = qobject_cast<QAbstractScrollArea*>(static_cast<QWidget*>(handles[i])); view && !g_panels[i])
				g_panels[i] = new Panel(view, i);
	}

	void notify(SCNotification* n)
	{
		switch (n->nmhdr.code)
		{
			case NPPN_READY:
				start();
				break;
			case NPPN_SHUTDOWN:
				for (auto& p : g_panels)
					delete p;
				break;
			case NPPN_FILEBEFORELOAD:
				g_fileOpening = true;
				break;
			case NPPN_BUFFERACTIVATED:
				g_fileOpening = false;
				for (auto& p : g_panels)
					if (p)
						p->rescanSoon();
				repaintAll();
				break;
			case NPPN_FILEBEFORECLOSE:
				g_modified.erase(static_cast<UINT_PTR>(n->nmhdr.idFrom));
				break;
			case SCN_MODIFIED:
			{
				Panel* panel = panelFor(n->nmhdr.hwndFrom);
				if (!panel)
					break;
				const int type = n->modificationType;
				if (!g_fileOpening && g_editorReady)
				{
					if (n->linesAdded != 0)
						lineChanged(panel, n->position, n->linesAdded);
					else if (type & (SC_MOD_INSERTTEXT | SC_MOD_DELETETEXT))
						lineChanged(panel, n->position, 0);
				}
				if (type & (SC_MOD_INSERTTEXT | SC_MOD_DELETETEXT | SC_MOD_CHANGEINDICATOR))
					panel->rescanSoon();
				break;
			}
			case SCN_UPDATEUI:
				if (n->updated != (SC_UPDATE_CONTENT | SC_UPDATE_SELECTION) && (n->updated & SC_UPDATE_SELECTION))
				{
					g_editorReady = true;
					if (g_skipNextSelection)
						g_skipNextSelection = false;
					else
						host().npp(NPPM_MENUCOMMAND, 0, IDM_SEARCH_UNMARKALLEXT5); // upstream fileSingleClicked
				}
				if (Panel* panel = panelFor(n->nmhdr.hwndFrom))
					panel->repaint();
				break;
			case SCN_DOUBLECLICK:
				// upstream fileDoubleClicked
				host().npp(NPPM_MENUCOMMAND, 0, IDM_SEARCH_UNMARKALLEXT5);
				host().npp(NPPM_MENUCOMMAND, 0, IDM_SEARCH_MARKALLEXT5);
				g_skipNextSelection = true;
				break;
			case SCN_ZOOM:
			case SCN_MARGINCLICK:
				if (Panel* panel = panelFor(n->nmhdr.hwndFrom))
				{
					panel->rescanSoon();
					panel->repaint();
				}
				break;
			default:
				break;
		}
	}

	LRESULT message(UINT, WPARAM, LPARAM) { return TRUE; }
}

// test hooks
NPLX_PLUGIN_EXPORT int nplxHighlighterChangedLines(int* out, int max)
{
	Panel* panel = panelFor(host().currentView());
	if (!panel)
		return -1;
	const auto it = g_modified.find(panel->bufferId());
	int n = 0;
	if (it != g_modified.end())
		for (long l : it->second)
		{
			if (n < max)
				out[n] = static_cast<int>(l);
			++n;
		}
	return n;
}

NPLX_PLUGIN_EXPORT int nplxHighlighterIndicatorLines(int* out, int max)
{
	Panel* panel = panelFor(host().currentView());
	if (!panel)
		return -1;
	panel->scanIndicators();
	int n = 0;
	for (const LineMask& lm : panel->indicators())
	{
		if (n < max)
			out[n] = static_cast<int>(lm.line);
		++n;
	}
	return n;
}

NPLX_PLUGIN_ENTRY_POINTS("Npp-Highlighter", g_funcs, 1, notify, message)
