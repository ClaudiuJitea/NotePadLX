/*
 * This file is part of ComparePlus plugin for Notepad++
 * Copyright (C)2017-2025 Pavel Nedev (pg.nedev@gmail.com)
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public License
 * as published by the Free Software Foundation; either version 2
 * of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301, USA.
 */

// NPLX: Qt painting of upstream's navigation bar: per view a 1-pixel-wide image with a row per (reduced) line, scaled
// into the panel, with the visible part of the view drawn over it (inverse color, alpha 80 of 255). The panel is docked
// by NotePadLX; closing the dock toggles the bar off as upstream's DMN_CLOSE.

#include "NavDialog.h"

#include <algorithm>
#include <vector>

#include <QApplication>
#include <QDockWidget>
#include <QHideEvent>
#include <QImage>
#include <QMouseEvent>
#include <QPainter>
#include <QScrollBar>
#include <QWheelEvent>
#include <QWidget>

#include "NplxPluginKit.h"
#include "PluginDockingQt.h"
#include "NppHelpers.h"
#include "Strings.h"
#include "Tools.h"
#include "resource.h"


namespace
{

constexpr int cSpace			= 0;
constexpr int cScrollerWidth	= 20;


QColor fromColorRef(int c)
{
	return QColor(c & 0xFF, (c >> 8) & 0xFF, (c >> 16) & 0xFF);
}


struct NavView
{
	int			m_view {0};
	intptr_t	m_firstVisible {0};
	intptr_t	m_lines {0};

	std::vector<intptr_t>	m_lineMap;
	QImage					m_image;

	void reset()
	{
		m_lineMap.clear();
		m_image = QImage();
	}

	void updateFirstVisible()
	{
		m_firstVisible = CallScintilla(m_view, SCI_GETFIRSTVISIBLELINE, 0, 0);
	}

	int maxBmpLines() const
	{
		return static_cast<int>(m_lineMap.empty() ? m_lines : m_lineMap.size());
	}

	intptr_t bmpToDocLine(int bmpLine) const
	{
		if (bmpLine < 0)
			return 0;
		else if (m_lineMap.empty())
			return bmpLine;
		else if (bmpLine < static_cast<int>(m_lineMap.size()))
			return m_lineMap[bmpLine];

		return m_lineMap.back();
	}

	int docToBmpLine(intptr_t docLine) const
	{
		if (m_lineMap.empty())
			return static_cast<int>(docLine);

		const int max = static_cast<int>(m_lineMap.size());

		for (int i = 0; i < max; ++i)
		{
			if (docLine <= m_lineMap[i])
				return i + 1;
		}

		return max;
	}

	void paint(QPainter& p, int xPos, int yPos, int width, int height, int heightTotal, int hScale, int hOffset,
			bool shrinkLeftSideOfEmptyArea, const QColor& backColor, const QColor& selColor) const
	{
		const int usefulHeight = (maxBmpLines() - hOffset) * hScale;

		int h = (height - usefulHeight) > 0 ? usefulHeight : height;
		if (h <= 0 || m_image.isNull())
			return;

		const QPen border(QColor(128, 128, 128));

		// Draw view border
		p.setPen(border);
		p.setBrush(Qt::NoBrush);
		p.drawRect(xPos, yPos, width + 1, h + 1);

		if ((heightTotal - h) > 0)
		{
			const int left = shrinkLeftSideOfEmptyArea ? xPos + 1 : xPos;
			p.fillRect(QRect(QPoint(left, yPos + h + 2), QPoint(xPos + width + 1, yPos + heightTotal + 1)), backColor);
		}

		// Fill view
		p.drawImage(QRect(xPos + 1, yPos + 1, width, h), m_image, QRect(0, hOffset, 1, h / hScale));

		intptr_t firstVisible	= getDocLineFromVisible(m_view, m_firstVisible);
		intptr_t lastVisible	= m_firstVisible + CallScintilla(m_view, SCI_LINESONSCREEN, 0, 0);

		lastVisible = getDocLineFromVisible(m_view, lastVisible);

		if (firstVisible == lastVisible)
			++lastVisible;

		firstVisible	= docToBmpLine(firstVisible);
		lastVisible		= docToBmpLine(lastVisible);

		h /= hScale;

		// Selector is out of scope so don't draw it
		if (firstVisible > hOffset + h || lastVisible < hOffset)
			return;

		if (firstVisible < hOffset)
			firstVisible = hOffset;

		if (lastVisible > hOffset + h)
			lastVisible = hOffset + h;

		firstVisible	*= hScale;
		lastVisible		*= hScale;

		const int top		= static_cast<int>(firstVisible + yPos - hOffset);
		const int bottom	= static_cast<int>(lastVisible + yPos - hOffset + 2);

		p.setPen(border);
		p.drawRect(xPos, top, width + 1, bottom - top - 1);

		QColor sel = selColor;
		sel.setAlpha(80);
		p.fillRect(xPos + 1, top + 1, width, static_cast<int>(lastVisible - firstVisible), sel);
	}
};

} // anonymous namespace


class NavWidget : public QWidget
{
public:
	explicit NavWidget(NavDialog& dlg) : _dlg(dlg)
	{
		setObjectName(QStringLiteral("ComparePlusNavBar"));
		setFocusPolicy(Qt::NoFocus);
		setMinimumSize(30, 60);

		_scroll = new QScrollBar(Qt::Vertical, this);
		_scroll->setObjectName(QStringLiteral("navScroll"));
		_scroll->setFocusPolicy(Qt::NoFocus);
		_scroll->hide();
		connect(_scroll, &QScrollBar::valueChanged, this, [this] { update(); });

		m_view[0].m_view = dlg.m_viewIds[0];
		m_view[1].m_view = dlg.m_viewIds[1];
	}

	void rebuild()
	{
		m_view[0].reset();
		m_view[1].reset();

		m_view[0].m_lines = getLinesCount(m_view[0].m_view);
		m_view[1].m_lines = getLinesCount(m_view[1].m_view);

		createBitmaps();
	}

	void refresh()
	{
		// Bitmap needs to be recreated
		if ((m_view[0].m_lines != getLinesCount(m_view[0].m_view)) ||
			(m_view[1].m_lines != getLinesCount(m_view[1].m_view)))
		{
			rebuild();
		}
		else
		{
			m_view[0].updateFirstVisible();
			m_view[1].updateFirstVisible();

			updateScroll();
			update();
		}
	}

protected:
	void paintEvent(QPaintEvent*) override
	{
		QPainter p(this);
		p.fillRect(rect(), fromColorRef(_dlg.m_clr._default));

		// If side bar is too small, don't draw anything
		if ((m_navViewWidth1 < 5) || (m_navHeight < 5))
			return;

		const int scrollOffset = _scroll->isVisible() ? _scroll->value() : 0;

		const QColor back = fromColorRef(_dlg.m_clr._default);
		const QColor sel = fromColorRef(_dlg.m_clr._default ^ 0xFFFFFF);

		const int maxBmpLines0 = m_view[0].maxBmpLines();
		const int maxBmpLines1 = m_view[1].maxBmpLines();

		if (maxBmpLines0 > scrollOffset)
			m_view[0].paint(p, cSpace, cSpace, m_navViewWidth1, m_navHeight, m_navHeightTotal,
					m_pixelsPerLine, scrollOffset, false, back, sel);

		if (maxBmpLines1 > scrollOffset)
			m_view[1].paint(p, m_navViewWidth1 + cSpace + 1, cSpace, m_navViewWidth2, m_navHeight, m_navHeightTotal,
					m_pixelsPerLine, scrollOffset, maxBmpLines0 > maxBmpLines1, back, sel);
	}

	void resizeEvent(QResizeEvent* e) override
	{
		QWidget::resizeEvent(e);

		if (isVisible())
			setScalingFactor();
	}

	void showEvent(QShowEvent* e) override
	{
		QWidget::showEvent(e);
		setScalingFactor();
	}

	void mousePressEvent(QMouseEvent* e) override
	{
		if (e->button() == Qt::LeftButton)
			setPos(e->position().toPoint());
	}

	void mouseMoveEvent(QMouseEvent* e) override
	{
		if (e->buttons() & Qt::LeftButton)
			setPos(e->position().toPoint());
	}

	void wheelEvent(QWheelEvent* e) override
	{
		const int rolls = e->angleDelta().y() / 120;
		if (rolls)
			onMouseWheel(rolls);
		e->accept();
	}

	// upstream DMN_CLOSE: the user closed the dock
	void hideEvent(QHideEvent* e) override
	{
		QWidget::hideEvent(e);

		if (e->spontaneous() || _dlg.m_hiding)
			return;

		// a closed dock is hidden (Qt marks it before its children get the hide event); one behind another dock tab
		// or in a minimized window is only not visible
		QDockWidget* dock = nullptr;
		for (QWidget* w = parentWidget(); w && !dock; w = w->parentWidget())
			dock = qobject_cast<QDockWidget*>(w);

		if (Settings.ShowNavBar && (dock ? dock->isHidden() : isHidden()))
		{
			ToggleNavigationBar();
			setViewFocus(getCurrentView());
		}
	}

private:
	static void setViewFocus(NppHandle view)
	{
		if (auto* w = static_cast<QWidget*>(view))
			w->setFocus();
	}

	void createBitmaps()
	{
		const intptr_t maxLines	= std::max(m_view[0].m_lines, m_view[1].m_lines);
		const int maxHeight		= std::max(height() - 2 * cSpace - 2, 1);

		intptr_t reductionRatio = maxLines / maxHeight;

		if (reductionRatio && (maxLines % maxHeight))
			++reductionRatio;

		const ColorSettings& clr = _dlg.m_clr;

		for (int viewId = 0; viewId < 2; ++viewId)
		{
			NavView& v = m_view[viewId];

			v.m_lineMap.clear();

			std::vector<int> pixels;
			pixels.reserve(static_cast<size_t>(reductionRatio ? maxHeight : v.m_lines));

			intptr_t skipLine	= reductionRatio;
			int prevMarker		= clr._default;

			for (intptr_t i = 0; i < v.m_lines; ++i)
			{
				int marker = static_cast<int>(CallScintilla(v.m_view, SCI_MARKERGET, i, 0));

				if (marker & MARKER_MASK_ADDED)			marker = clr.added;
				else if (marker & MARKER_MASK_REMOVED)	marker = clr.removed;
				else if (marker & MARKER_MASK_MOVED)	marker = clr.moved;
				else if (marker & MARKER_MASK_CHANGED)	marker = clr.changed;
				else									marker = clr._default;

				if (reductionRatio)
				{
					if (prevMarker == marker)
						--skipLine;

					if (prevMarker != marker || !skipLine)
					{
						skipLine = reductionRatio;
						prevMarker = marker;

						v.m_lineMap.push_back(i);
						pixels.push_back(marker);
					}
				}
				else
				{
					pixels.push_back(marker);
				}
			}

			v.m_image = QImage(1, std::max<int>(static_cast<int>(pixels.size()), 1), QImage::Format_RGB32);
			v.m_image.fill(fromColorRef(clr._default));

			for (size_t i = 0; i < pixels.size(); ++i)
				v.m_image.setPixelColor(0, static_cast<int>(i), fromColorRef(pixels[i]));
		}

		setScalingFactor();
	}

	void setScalingFactor()
	{
		if (height() == 0 || m_view[0].m_image.isNull())
			return;

		m_view[0].m_lines = getLinesCount(m_view[0].m_view);
		m_view[1].m_lines = getLinesCount(m_view[1].m_view);

		m_view[0].updateFirstVisible();
		m_view[1].updateFirstVisible();

		m_maxBmpLines = std::max({ m_view[0].maxBmpLines(), m_view[1].maxBmpLines(), 1 });
		m_syncView = (m_maxBmpLines == m_view[0].maxBmpLines()) ? &m_view[0] : &m_view[1];

		m_navViewWidth1		= (width() - 2 * cSpace - 3) / 2;
		m_navViewWidth2		= width() - 2 * cSpace - 3 - m_navViewWidth1;
		m_navHeightTotal	= height() - 2 * cSpace - 2;
		m_navHeight			= m_navHeightTotal;

		m_pixelsPerLine = m_navHeight / m_maxBmpLines;

		if (m_pixelsPerLine == 0)
		{
			m_pixelsPerLine = 1;

			_scroll->setGeometry(width() - cSpace - cScrollerWidth, cSpace, cScrollerWidth, m_navHeight);
			_scroll->setRange(0, std::max(m_maxBmpLines * m_pixelsPerLine - m_navHeight, 0));
			_scroll->setPageStep(m_navHeight);
			_scroll->setSingleStep(1);
			_scroll->show();

			m_navViewWidth1 = (width() - 3 * cSpace - cScrollerWidth - 3) / 2;
			m_navViewWidth2 = width() - 3 * cSpace - cScrollerWidth - 3 - m_navViewWidth1;
		}
		else
		{
			if (m_pixelsPerLine > 5)
				m_pixelsPerLine = 5;

			m_navHeight = m_pixelsPerLine * m_maxBmpLines;

			_scroll->hide();
		}

		updateScroll();
		update();
	}

	void updateScroll()
	{
		if (!_scroll->isVisible())
			return;

		const intptr_t firstVisible1 = getDocLineFromVisible(m_view[0].m_view, m_view[0].m_firstVisible);
		const intptr_t firstVisible2 = getDocLineFromVisible(m_view[1].m_view, m_view[1].m_firstVisible);

		intptr_t lastVisible1 = m_view[0].m_firstVisible + CallScintilla(m_view[0].m_view, SCI_LINESONSCREEN, 0, 0);
		intptr_t lastVisible2 = m_view[1].m_firstVisible + CallScintilla(m_view[1].m_view, SCI_LINESONSCREEN, 0, 0);

		lastVisible1 = getDocLineFromVisible(m_view[0].m_view, lastVisible1);
		lastVisible2 = getDocLineFromVisible(m_view[1].m_view, lastVisible2);

		const intptr_t firstVisible	= std::min(firstVisible1, firstVisible2);
		const intptr_t lastVisible	= std::max(lastVisible1, lastVisible2);

		const NavView* const firstVisibleSyncView	= (firstVisible == firstVisible1) ? &m_view[0] : &m_view[1];
		const NavView* const lastVisibleSyncView	= (lastVisible == lastVisible1) ? &m_view[0] : &m_view[1];

		const int currentScroll = _scroll->value();

		if (firstVisibleSyncView->bmpToDocLine(currentScroll) > firstVisible)
			_scroll->setValue(firstVisibleSyncView->docToBmpLine(firstVisible));
		else if (lastVisibleSyncView->bmpToDocLine(currentScroll + m_navHeight - 1) < lastVisible)
			_scroll->setValue(lastVisibleSyncView->docToBmpLine(lastVisible) - m_navHeight);
	}

	void setPos(QPoint pos)
	{
		const int x = pos.x();
		const int y = pos.y() - (cSpace + 1);

		if (y < 0 || x < (cSpace + 1) || x > (m_navViewWidth1 + m_navViewWidth2 + cSpace + 2) || m_pixelsPerLine <= 0)
			return;

		const int scrollOffset = _scroll->isVisible() ? _scroll->value() : 0;

		NavView* currentView;

		if (x < m_navViewWidth1 + cSpace + 1)
		{
			if (y > std::min((m_view[0].maxBmpLines() - scrollOffset) * m_pixelsPerLine, m_navHeight))
				return;
			currentView = &m_view[0];
		}
		else
		{
			if (y > std::min((m_view[1].maxBmpLines() - scrollOffset) * m_pixelsPerLine, m_navHeight))
				return;
			currentView = &m_view[1];
		}

		const intptr_t currentLine = currentView->bmpToDocLine((y + scrollOffset) / m_pixelsPerLine);

		centerAt(currentView->m_view, currentLine);

		if (Settings.FollowingCaret)
		{
			setViewFocus(getView(currentView->m_view));

			if (Settings.HideMatches || Settings.HideNewLines || Settings.HideChangedLines || Settings.HideMovedLines ||
					Settings.ShowOnlySelections)
				gotoClosestUnhiddenLine(currentView->m_view, currentLine);
			else
				CallScintilla(currentView->m_view, SCI_SETEMPTYSELECTION,
						getLineStart(currentView->m_view, currentLine), 0);
		}
		else
		{
			setViewFocus(getCurrentView());
		}
	}

	void onMouseWheel(int rolls)
	{
		if (!m_syncView)
			return;

		const intptr_t linesOnScreen	= CallScintilla(m_syncView->m_view, SCI_LINESONSCREEN, 0, 0);
		const intptr_t lastVisible		= getVisibleFromDocLine(m_syncView->m_view, m_syncView->m_lines);

		intptr_t firstVisible = m_syncView->m_firstVisible - rolls * linesOnScreen;

		if (firstVisible > lastVisible - linesOnScreen)
			firstVisible = lastVisible - linesOnScreen;
		if (firstVisible < 0)
			firstVisible = 0;

		CallScintilla(m_syncView->m_view, SCI_SETFIRSTVISIBLELINE, firstVisible, 0);
	}

	NavDialog&	_dlg;
	QScrollBar*	_scroll;

	int			m_navViewWidth1 {0};
	int			m_navViewWidth2 {0};
	int			m_navHeight {0};
	int			m_navHeightTotal {0};

	int			m_pixelsPerLine {1};
	int			m_maxBmpLines {1};

	NavView		m_view[2];
	NavView*	m_syncView {nullptr};
};


void NavDialog::init()
{
	m_viewIds[0] = MAIN_VIEW;
	m_viewIds[1] = SUB_VIEW;

	if (isRTLwindow())
		std::swap(m_viewIds[0], m_viewIds[1]);
}


bool NavDialog::isVisible() const
{
	return m_widget && m_widget->isVisible();
}


void NavDialog::doDialog()
{
	if (m_widget)
		return;

	static std::string header;
	static std::string iconFile;
	static DockedWidgetData data;

	header		= WCtoMB(Strings::get()["HDR_NAV_BAR"].c_str());
	iconFile	= WCtoMB(getPluginDir().c_str()) + "/icons/Standard/CompareDocking.ico";

	m_widget = new NavWidget(*this);

	// define the default docking behaviour
	data.hClient		= m_widget;
	data.uMask			= DWS_DF_CONT_RIGHT | DWS_ICONTAB;
	data.pszName		= header.c_str();
	data.pszIconTab		= iconFile.c_str();
	data.pszModuleName	= "ComparePlus.so";
	data.dlgID			= CMD_NAV_BAR;

	nplx::host().npp(NPPM_DMMREGASDCKDLG, 0, reinterpret_cast<LPARAM>(&data));
}


void NavDialog::Update()
{
	if (isVisible())
		m_widget->refresh();
}


void NavDialog::Show()
{
	QWidget* focus = QApplication::focusWidget();

	doDialog();

	m_hiding = false;

	nplx::host().npp(NPPM_DMMSHOW, 0, reinterpret_cast<LPARAM>(m_widget));

	m_widget->rebuild();

	if (focus)
		focus->setFocus();
}


void NavDialog::Hide()
{
	if (!m_widget)
		return;

	m_hiding = true;

	nplx::host().npp(NPPM_DMMHIDE, 0, reinterpret_cast<LPARAM>(m_widget));

	nplx::post([this] { m_hiding = false; });

	if (auto* view = static_cast<QWidget*>(getCurrentView()))
		view->setFocus();
}
