// ScrollMarks - occurrence markers next to the Notepad++ scrollbar
// Copyright (C) 2026 Hong-Seungmin
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version. See the LICENSE file for details.
//
// NPLX: ScrollMarks 1.1.0 on NotePadLX. The occurrence search, the mark scan, the layers and colours, the settings
// file and the English and Korean strings are upstream's (upstream/). Rewritten in Qt from upstream's Plugin.cpp,
// MarkerBar.cpp, PreviewWindow.cpp and SettingsDialog.cpp, keeping their logic:
//  - the bar: upstream takes its width from the Scintilla window's client area (WM_NCCALCSIZE) so that it sits on
//    the right of the vertical scrollbar; Qt keeps the scroll area's own margins, so here the bar takes a part of
//    the right viewport margin (nplx::setViewportShare, shared with Dual Scrollbars) and sits left of the scrollbar. The track and thumb come from the Qt scrollbar (QStyle sub-controls).
//  - the timers are QTimers; the hover preview is a popup holding a Scintilla view (NPPM_CREATESCINTILLAHANDLE) with
//    the editor's styles, as upstream; the settings dialog has upstream's tabs and controls.

#include <QAbstractScrollArea>
#include <QApplication>
#include <QCheckBox>
#include <QColorDialog>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QEvent>
#include <QFormLayout>
#include <QFrame>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMouseEvent>
#include <QPainter>
#include <QPointer>
#include <QPushButton>
#include <QScreen>
#include <QScrollBar>
#include <QSpinBox>
#include <QStyle>
#include <QStyleHints>
#include <QStyleOptionSlider>
#include <QTabWidget>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <map>
#include <string>
#include <vector>

#include "upstream/Editor.h"
#include "upstream/MarkLayers.h"
#include "upstream/MarkScan.h"
#include "upstream/NppPreferences.h"
#include "upstream/OccurrenceSearch.h"
#include "upstream/Settings.h"
#include "upstream/Strings.h"
#include "upstream/Version.h"

namespace
{
	using nplx::host;
	QString qs(const wchar_t* w) { return QString::fromWCharArray(w); }
	QString qs(const std::wstring& w) { return QString::fromStdWString(w); }
	QColor qcolor(COLORREF c) { return QColor(GetRValue(c), GetGValue(c), GetBValue(c)); }
	COLORREF colorref(const QColor& c) { return RGB(c.red(), c.green(), c.blue()); }

	constexpr Sci_Position kMaximumTextBytes = 1024;
	constexpr int kSelectionDelay = 15; // coalesces bursts of selection changes
	constexpr int kEditDelay = 250;	   // waits for a pause in typing
	constexpr int kIndicatorDelay = 150; // indicators change in bursts too
	constexpr int kMarkerDelay = 100;
	constexpr int kSliceInterval = 1; // next slice as soon as the event queue is idle
	constexpr double kSliceBudget = 6.0; // milliseconds of work per slice
	constexpr int kLastIndicator = 35;

	std::wstring withSeparators(size_t value)
	{
		std::wstring digits = std::to_wstring(value);
		for (int i = static_cast<int>(digits.size()) - 3; i > 0; i -= 3)
			digits.insert(static_cast<size_t>(i), L",");
		return digits;
	}

	// Layers a click or hover can hit, from the top
	constexpr Layer kHitOrder[] = {
		LayerCurrent, LayerOccurrences, LayerFindMarks, LayerStyleTokens, LayerOtherIndicators, LayerBookmarks, LayerChangeHistory,
	};

	COLORREF blend(COLORREF from, COLORREF to, int percent)
	{
		auto mix = [percent](int a, int b) { return a + (b - a) * percent / 100; };
		return RGB(mix(GetRValue(from), GetRValue(to)), mix(GetGValue(from), GetGValue(to)), mix(GetBValue(from), GetBValue(to)));
	}

	class Plugin;
	Plugin& plugin();

	// ---------------------------------------------------------------------------
	// The hover preview (upstream PreviewWindow)

	class PreviewWindow
	{
	public:
		struct Request
		{
			Occurrence occurrence;			   // selected in the preview; empty for a whole line
			std::vector<Occurrence> highlights; // occurrences of the searched text near it
			std::wstring caption;			   // "Line 12    Bookmark  2 / 7"
			int contextLines = 3;
			int widthPercent = 60;
			QPoint anchor;					   // global point at the left edge of the marker bar
		};

		void create()
		{
			if (m_window)
				return;
			m_window = new QFrame(nullptr, Qt::ToolTip | Qt::FramelessWindowHint);
			m_window->setObjectName(QStringLiteral("ScrollMarksPreview"));
			m_window->setAttribute(Qt::WA_ShowWithoutActivating);
			m_window->setFrameShape(QFrame::Box);
			auto* layout = new QVBoxLayout(m_window);
			layout->setContentsMargins(1, 1, 1, 1);
			layout->setSpacing(0);
			m_caption = new QLabel;
			m_caption->setObjectName(QStringLiteral("ScrollMarksPreviewCaption"));
			m_caption->setContentsMargins(6, 3, 6, 3);
			m_caption->setAutoFillBackground(true);
			layout->addWidget(m_caption);
			const NppHandle view = reinterpret_cast<NppHandle>(host().npp(NPPM_CREATESCINTILLAHANDLE, 0, reinterpret_cast<LPARAM>(m_window.data())));
			if (!view)
				return;
			m_viewWidget = static_cast<QWidget*>(view);
			m_viewWidget->setAttribute(Qt::WA_TransparentForMouseEvents);
			layout->addWidget(m_viewWidget, 1);
			m_viewWidget->show();
			m_view.attach(view);
			m_view.call(SCI_SETVSCROLLBAR, 0);
			m_view.call(SCI_SETHSCROLLBAR, 0);
			m_view.call(SCI_SETCARETSTYLE, CARETSTYLE_INVISIBLE);
			m_view.call(SCI_SETCARETLINEVISIBLEALWAYS, 1);
			m_view.call(SCI_SETWRAPMODE, SC_WRAP_NONE);
			m_view.call(SCI_USEPOPUP, SC_POPUP_NEVER);
			m_view.call(SCI_SETMOUSEDWELLTIME, SC_TIME_FOREVER);
			m_view.call(SCI_SETENDATLASTLINE, 0);
			m_view.call(SCI_SETLAYOUTCACHE, SC_CACHE_PAGE);
			// Real line numbers are set as margin text, because the copy starts at line 1
			m_view.call(SCI_SETMARGINTYPEN, 0, SC_MARGIN_RTEXT);
			m_view.call(SCI_SETUNDOCOLLECTION, 0);
			m_view.call(SCI_SETEOLMODE, SC_EOL_LF);
			m_view.call(SCI_SETREADONLY, 1);
			for (int margin = 1; margin < 5; ++margin)
				m_view.call(SCI_SETMARGINWIDTHN, static_cast<uptr_t>(margin), 0);
		}

		void destroy()
		{
			hide();
			delete m_window;
			m_view.attach(nullptr);
		}

		void hide()
		{
			if (m_window && m_visible)
				m_window->hide();
			m_visible = false;
			m_contentValid = false; // the editor may change before the next show
			m_source = nullptr;
		}
		void hideFor(HWND source)
		{
			if (m_source == source)
				hide();
		}
		bool visibleFor(HWND source) const { return m_visible && m_source == source; }
		void invalidateAppearance() { m_appearanceValid = false; }

		void show(const Editor& source, const Request& request)
		{
			if (!m_window || !m_view.hwnd() || !source.hwnd())
				return;
			const sptr_t lexer = source.call(SCI_GETLEXER);
			if (!m_appearanceValid || m_source != source.hwnd() || lexer != m_lexer)
			{
				copyAppearance(source);
				m_lexer = lexer;
				m_appearanceValid = true;
			}
			m_source = source.hwnd();

			// Moving along the same marker only moves the window
			const sptr_t document = source.document();
			const bool sameContent = m_contentValid && document == m_document && request.occurrence.start == m_shown.start
				&& request.occurrence.end == m_shown.end && request.contextLines == m_shownContext;
			if (!sameContent)
				fillContent(source, request);

			// Size: the lines around the occurrence plus the caption
			const int lines = 2 * request.contextLines + 1;
			const int lineHeight = static_cast<int>(m_view.call(SCI_TEXTHEIGHT, 0));
			const QWidget* editorWidget = static_cast<QWidget*>(source.hwnd());
			m_caption->setText(qs(request.caption));
			const int captionHeight = m_caption->sizeHint().height();
			int width = std::max(320, static_cast<int>(editorWidget->width() * static_cast<long long>(request.widthPercent) / 100));
			const int height = lines * lineHeight + captionHeight + 2;

			// Left of the marker bar, centered on the mouse, inside the screen
			QScreen* screen = QGuiApplication::screenAt(request.anchor);
			const QRect work = screen ? screen->availableGeometry() : QRect(0, 0, 4096, 4096);
			width = std::min(width, work.width());
			const int gap = 6;
			int x = request.anchor.x() - width - gap;
			if (x < work.left())
				x = request.anchor.x() + gap;
			x = std::clamp(x, work.left(), std::max(work.left(), work.right() - width));
			int y = request.anchor.y() - height / 2;
			y = std::clamp(y, work.top(), std::max(work.top(), work.bottom() - height));
			m_window->setGeometry(x, y, width, height);

			if (!sameContent)
			{
				// The copy holds only the lines to show, so it starts at the top
				const Sci_Position start = std::max<Sci_Position>(0, toPreview(request.occurrence.start));
				const Sci_Position end = std::max(start, toPreview(request.occurrence.end));
				m_view.call(SCI_SETSEL, static_cast<uptr_t>(start), end);
				m_view.call(SCI_SETFIRSTVISIBLELINE, 0);
				m_view.call(SCI_SETXOFFSET, 0);
				const int textRight = width;
				const int matchRight = static_cast<int>(m_view.call(SCI_POINTXFROMPOSITION, 0, end));
				if (matchRight > textRight - 16)
				{
					const int matchLeft = static_cast<int>(m_view.call(SCI_POINTXFROMPOSITION, 0, start));
					m_view.call(SCI_SETXOFFSET, static_cast<uptr_t>(std::max(0, matchLeft - m_numberWidth - (textRight - m_numberWidth) / 3)));
				}
			}
			if (!m_visible)
			{
				m_window->show();
				m_visible = true;
			}
		}

		QWidget* window() const { return m_window; }

	private:
		void copyAppearance(const Editor& source)
		{
			// Styles, zoom and indicators belong to the view, not to the document
			for (int style = 0; style <= STYLE_MAX; ++style)
			{
				const uptr_t s = static_cast<uptr_t>(style);
				m_view.call(SCI_STYLESETFORE, s, source.call(SCI_STYLEGETFORE, s));
				m_view.call(SCI_STYLESETBACK, s, source.call(SCI_STYLEGETBACK, s));
				m_view.call(SCI_STYLESETWEIGHT, s, source.call(SCI_STYLEGETWEIGHT, s));
				m_view.call(SCI_STYLESETITALIC, s, source.call(SCI_STYLEGETITALIC, s));
				m_view.call(SCI_STYLESETUNDERLINE, s, source.call(SCI_STYLEGETUNDERLINE, s));
				m_view.call(SCI_STYLESETSIZEFRACTIONAL, s, source.call(SCI_STYLEGETSIZEFRACTIONAL, s));
				m_view.call(SCI_STYLESETEOLFILLED, s, source.call(SCI_STYLEGETEOLFILLED, s));
				m_view.call(SCI_STYLESETCASE, s, source.call(SCI_STYLEGETCASE, s));
				m_view.call(SCI_STYLESETCHARACTERSET, s, source.call(SCI_STYLEGETCHARACTERSET, s));
				m_view.call(SCI_STYLESETVISIBLE, s, source.call(SCI_STYLEGETVISIBLE, s));
				char font[128] = {};
				if (source.call(SCI_STYLEGETFONT, s, font) > 0 && font[0])
					m_view.call(SCI_STYLESETFONT, s, font);
			}
			for (int indicator = 0; indicator <= kLastIndicator; ++indicator)
			{
				const uptr_t i = static_cast<uptr_t>(indicator);
				m_view.call(SCI_INDICSETSTYLE, i, source.call(SCI_INDICGETSTYLE, i));
				m_view.call(SCI_INDICSETFORE, i, source.call(SCI_INDICGETFORE, i));
				m_view.call(SCI_INDICSETALPHA, i, source.call(SCI_INDICGETALPHA, i));
				m_view.call(SCI_INDICSETOUTLINEALPHA, i, source.call(SCI_INDICGETOUTLINEALPHA, i));
				m_view.call(SCI_INDICSETUNDER, i, source.call(SCI_INDICGETUNDER, i));
			}
			m_view.call(SCI_SETZOOM, static_cast<uptr_t>(source.call(SCI_GETZOOM)));
			m_view.call(SCI_SETVIEWWS, static_cast<uptr_t>(source.call(SCI_GETVIEWWS)));
			m_view.call(SCI_SETINDENTATIONGUIDES, static_cast<uptr_t>(source.call(SCI_GETINDENTATIONGUIDES)));
			m_view.call(SCI_SETSELECTIONLAYER, static_cast<uptr_t>(source.call(SCI_GETSELECTIONLAYER)));
			m_view.call(SCI_SETCARETLINELAYER, static_cast<uptr_t>(source.call(SCI_GETCARETLINELAYER)));

			// The preview never has the focus, so show the selection with the editor's active colors.
			auto copyElement = [&](int from, int to) {
				if (source.call(SCI_GETELEMENTISSET, static_cast<uptr_t>(from)))
					m_view.call(SCI_SETELEMENTCOLOUR, static_cast<uptr_t>(to), source.call(SCI_GETELEMENTCOLOUR, static_cast<uptr_t>(from)));
				else
					m_view.call(SCI_RESETELEMENTCOLOUR, static_cast<uptr_t>(to));
			};
			copyElement(SC_ELEMENT_SELECTION_TEXT, SC_ELEMENT_SELECTION_TEXT);
			copyElement(SC_ELEMENT_SELECTION_BACK, SC_ELEMENT_SELECTION_BACK);
			copyElement(SC_ELEMENT_SELECTION_TEXT, SC_ELEMENT_SELECTION_INACTIVE_TEXT);
			copyElement(SC_ELEMENT_SELECTION_BACK, SC_ELEMENT_SELECTION_INACTIVE_BACK);
			copyElement(SC_ELEMENT_WHITE_SPACE, SC_ELEMENT_WHITE_SPACE);

			// Highlight the line of the occurrence, even when the editor does not highlight its current line.
			const COLORREF back = static_cast<COLORREF>(source.call(SCI_STYLEGETBACK, STYLE_DEFAULT));
			const COLORREF fore = static_cast<COLORREF>(source.call(SCI_STYLEGETFORE, STYLE_DEFAULT));
			if (source.call(SCI_GETELEMENTISSET, SC_ELEMENT_CARET_LINE_BACK))
				m_view.call(SCI_SETELEMENTCOLOUR, SC_ELEMENT_CARET_LINE_BACK, source.call(SCI_GETELEMENTCOLOUR, SC_ELEMENT_CARET_LINE_BACK));
			else
				m_view.call(SCI_SETELEMENTCOLOUR, SC_ELEMENT_CARET_LINE_BACK, static_cast<sptr_t>(blend(back, fore, 12)) | static_cast<sptr_t>(0xFF000000));
			QPalette pal = m_caption->palette();
			pal.setColor(QPalette::Window, qcolor(static_cast<COLORREF>(source.call(SCI_STYLEGETBACK, STYLE_LINENUMBER))));
			pal.setColor(QPalette::WindowText, qcolor(static_cast<COLORREF>(source.call(SCI_STYLEGETFORE, STYLE_LINENUMBER))));
			m_caption->setPalette(pal);
		}

		void fillContent(const Editor& source, const Request& request)
		{
			constexpr Sci_Position kMaximumLineBytes = 4096; // long lines are cut, the preview is narrow anyway
			const Occurrence& occurrence = request.occurrence;
			const Sci_Position lineCount = source.lineCount();
			const Sci_Position line = source.lineFromPosition(occurrence.start);
			const Sci_Position first = std::max<Sci_Position>(0, line - request.contextLines);
			// Keep the occurrence's line at the same height: blank lines above it at the top of the file
			const Sci_Position padding = request.contextLines - (line - first);
			const Sci_Position last = std::min<Sci_Position>(lineCount - 1, line + request.contextLines);
			const Sci_Position length = source.length();
			const Sci_Position rangeEnd = last + 1 < lineCount ? source.call(SCI_POSITIONFROMLINE, static_cast<uptr_t>(last + 1)) : length;

			// Lines that were never on screen may not be styled yet
			const Sci_Position styled = source.call(SCI_GETENDSTYLED);
			if (styled < rangeEnd)
				source.call(SCI_COLOURISE, static_cast<uptr_t>(styled), rangeEnd);

			std::string text;
			std::string styles;
			m_segments.clear();
			for (Sci_Position i = 0; i < padding; ++i)
			{
				text += '\n';
				styles += static_cast<char>(STYLE_DEFAULT);
			}
			for (Sci_Position l = first; l <= last; ++l)
			{
				const Sci_Position start = source.call(SCI_POSITIONFROMLINE, static_cast<uptr_t>(l));
				const Sci_Position lineEnd = source.call(SCI_GETLINEENDPOSITION, static_cast<uptr_t>(l));
				Sci_Position end = std::min(lineEnd, start + kMaximumLineBytes);
				if (l == line)
					end = std::min(lineEnd, std::max(end, occurrence.end + 1024));
				m_segments.push_back({ start, end, static_cast<Sci_Position>(text.size()) });
				text += source.text(start, end);
				for (Sci_Position p = start; p < end; ++p)
					styles += static_cast<char>(source.call(SCI_GETSTYLEAT, static_cast<uptr_t>(p)) & 0xFF);
				text += '\n';
				styles += static_cast<char>(lineEnd < length ? source.call(SCI_GETSTYLEAT, static_cast<uptr_t>(lineEnd)) & 0xFF : STYLE_DEFAULT);
			}

			// The preview's own document: same encoding and tabs, then text and styles
			m_view.call(SCI_SETREADONLY, 0);
			m_view.call(SCI_CLEARALL);
			m_view.call(SCI_SETCODEPAGE, static_cast<uptr_t>(source.call(SCI_GETCODEPAGE)));
			m_view.call(SCI_SETTABWIDTH, static_cast<uptr_t>(source.call(SCI_GETTABWIDTH)));
			m_view.call(SCI_ADDTEXT, text.size(), text.data());
			m_view.call(SCI_STARTSTYLING, 0, 0);
			m_view.call(SCI_SETSTYLINGEX, styles.size(), styles.data());

			// Indicators of those lines: find marks, style tokens, links, spelling...
			const Sci_Position copyStart = m_segments.empty() ? 0 : m_segments.front().sourceStart;
			for (int indicator = 0; indicator <= kLastIndicator; ++indicator)
			{
				const uptr_t number = static_cast<uptr_t>(indicator);
				Sci_Position position = copyStart;
				while (position < rangeEnd)
				{
					const Sci_Position runEnd = source.call(SCI_INDICATOREND, number, position);
					if (runEnd <= position)
						break;
					const int value = static_cast<int>(source.call(SCI_INDICATORVALUEAT, number, position));
					if (value)
						fillIndicator(indicator, value, position, std::min(runEnd, rangeEnd));
					position = runEnd;
				}
			}
			// ...and every occurrence of the searched text, drawn like smart highlighting
			for (const Occurrence& highlight : request.highlights)
				fillIndicator(kSmartHighlightIndicator, 1, highlight.start, highlight.end);
			m_view.call(SCI_SETREADONLY, 1);

			// The editor's line numbers in the margin
			std::string widest;
			for (size_t i = 0; i < m_segments.size(); ++i)
			{
				const uptr_t previewLine = static_cast<uptr_t>(padding) + i;
				const std::string number = std::to_string(static_cast<long long>(first) + static_cast<long long>(i) + 1) + " ";
				m_view.call(SCI_MARGINSETTEXT, previewLine, number.c_str());
				m_view.call(SCI_MARGINSETSTYLE, previewLine, STYLE_LINENUMBER);
				if (number.size() > widest.size())
					widest = number;
			}
			m_numberWidth = static_cast<int>(m_view.call(SCI_TEXTWIDTH, STYLE_LINENUMBER, ("_" + widest).c_str()));
			m_view.call(SCI_SETMARGINWIDTHN, 0, m_numberWidth);

			m_document = source.document();
			m_shown = occurrence;
			m_shownContext = request.contextLines;
			m_contentValid = true;
		}

		Sci_Position toPreview(Sci_Position position) const
		{
			for (const Segment& segment : m_segments)
				if (position >= segment.sourceStart && position <= segment.sourceEnd)
					return segment.previewStart + (position - segment.sourceStart);
			return -1;
		}

		void fillIndicator(int indicator, int value, Sci_Position start, Sci_Position end)
		{
			const Sci_Position from = toPreview(start);
			const Sci_Position to = toPreview(end);
			if (from < 0 || to <= from)
				return;
			m_view.call(SCI_SETINDICATORCURRENT, static_cast<uptr_t>(indicator));
			m_view.call(SCI_SETINDICATORVALUE, static_cast<uptr_t>(value));
			m_view.call(SCI_INDICATORFILLRANGE, static_cast<uptr_t>(from), to - from);
		}

		struct Segment
		{
			Sci_Position sourceStart;
			Sci_Position sourceEnd;
			Sci_Position previewStart;
		};

		QPointer<QFrame> m_window;
		QLabel* m_caption = nullptr;
		QPointer<QWidget> m_viewWidget;
		Editor m_view;
		HWND m_source = nullptr;
		sptr_t m_lexer = -1;
		bool m_appearanceValid = false;
		bool m_visible = false;
		bool m_contentValid = false;
		sptr_t m_document = 0;
		Occurrence m_shown;
		int m_shownContext = -1;
		std::vector<Segment> m_segments;
		int m_numberWidth = 0;
	};

	// ---------------------------------------------------------------------------
	// The marker bar of one view (upstream MarkerBar)

	class MarkerBar;

	class BarWidget : public QWidget
	{
	public:
		explicit BarWidget(MarkerBar* bar, QWidget* parent)
			: QWidget(parent)
			, m_bar(bar)
		{
			setObjectName(QStringLiteral("ScrollMarksBar"));
			setMouseTracking(true);
			setAttribute(Qt::WA_OpaquePaintEvent);
		}

	protected:
		void paintEvent(QPaintEvent*) override;
		void mouseMoveEvent(QMouseEvent* e) override;
		void mousePressEvent(QMouseEvent* e) override;
		void mouseDoubleClickEvent(QMouseEvent* e) override { mousePressEvent(e); }
		void leaveEvent(QEvent*) override;

	private:
		MarkerBar* m_bar;
	};

	class MarkerBar : public QObject
	{
	public:
		enum TimerKind
		{
			EvaluateTimer, SearchTimer, HoverTimer, ScanDelayTimer, ScanTimer, TimerCount
		};

		MarkerBar()
		{
			for (int k = 0; k < TimerCount; ++k)
			{
				m_timers[k].setSingleShot(true);
				connect(&m_timers[k], &QTimer::timeout, this, [this, k] { onTimer(static_cast<TimerKind>(k)); });
			}
		}

		void attach(HWND scintilla, int index);
		void detach();
		bool attached() const { return m_editor.hwnd() != nullptr; }
		HWND hwnd() const { return m_editor.hwnd(); }
		const Editor& editor() const { return m_editor; }

		void onSelectionChanged();
		void onTextChanged();
		void onIndicatorsChanged();
		void onMarkersChanged();
		void onSaved();
		void onDocumentMaybeSwitched();
		void onSettingsChanged();
		void onAppearanceChanged();
		bool jump(bool forward);

		// the widget's events
		void paint(QPainter& painter);
		void onMouseMove(QPoint local);
		void onMouseLeave();
		void onClick(QPoint local);

		QWidget* barWidget() const { return m_widget; }

	protected:
		bool eventFilter(QObject* o, QEvent* e) override;

	private:
		struct Layout
		{
			QRect bar;			  // in the view's coordinates
			int trackTop = 0;	  // bar y of the first pixel of the scrollbar track
			int trackLength = 0;
			int thumbLength = 0; // 0 when the scrollbar cannot scroll
			int rangeMin = 0;
			int rangeMax = 0;
			int page = 0;
			bool operator==(const Layout& o) const
			{
				return bar == o.bar && trackTop == o.trackTop && trackLength == o.trackLength && thumbLength == o.thumbLength && rangeMin == o.rangeMin
					&& rangeMax == o.rangeMax && page == o.page;
			}
		};
		struct Hit
		{
			Layer layer = LayerCount;
			size_t index = 0;
			bool valid() const { return layer != LayerCount; }
			bool operator==(const Hit& o) const { return layer == o.layer && index == o.index; }
		};

		// one pending re-layout or repaint check at a time, whatever the number of events
		void queueRefresh()
		{
			if (m_refreshQueued)
				return;
			m_refreshQueued = true;
			QTimer::singleShot(0, this, [this] {
				m_refreshQueued = false;
				refreshFrame();
			});
		}
		void queuePainted()
		{
			if (m_paintedQueued)
				return;
			m_paintedQueued = true;
			QTimer::singleShot(0, this, [this] {
				m_paintedQueued = false;
				onPainted();
			});
		}
		QAbstractScrollArea* area() const { return qobject_cast<QAbstractScrollArea*>(static_cast<QWidget*>(hwnd())); }
		void setTimer(TimerKind kind, int ms) { m_timers[kind].start(ms); }
		void killTimer(TimerKind kind) { m_timers[kind].stop(); }
		void onTimer(TimerKind kind);
		bool shown() const;
		bool occurrencesActive() const;
		int barWidth() const;
		void refreshFrame();
		Layout computeLayout() const;
		void evaluateSelection();
		bool readSearchText(std::string& text, Sci_Position& start) const;
		void beginSearch(std::string text, int flags, Sci_Position currentStart);
		void continueSearch();
		void clearOccurrences();
		void setCurrent(Sci_Position start);
		void updateCurrentIndex();
		void updateCaretLine();
		void stopTimers();
		void scheduleScan(unsigned sources, int delay);
		void startScan();
		void continueScan();
		void onPainted();
		void updateOccurrenceLines();
		void updateMarkLines(Layer layer);
		void invalidateLines();
		void rebuildRows();
		void rebuildCaretRow();
		void fillRows(Layer layer, Sci_Position displayLine, int height, unsigned char value);
		double pixelsPerLine() const;
		int markerHeight() const;
		void paintNow();
		Hit hitAt(QPoint local) const;
		long long nearest(const std::vector<Sci_Position>& lines, double y, double tolerance) const;
		Mark markOf(const Hit& hit) const;
		std::wstring captionOf(const Hit& hit, Sci_Position line) const;
		void goTo(const Hit& hit);
		void scrollToLine(Sci_Position docLine, bool center);
		void scrollTo(int localY);
		void showPreview();

		Editor m_editor;
		int m_index = 0;
		sptr_t m_document = 0;
		QPointer<BarWidget> m_widget;
		QTimer m_timers[TimerCount];
		bool m_placing = false;
		bool m_refreshQueued = false;
		bool m_paintedQueued = false;
		QRect m_placed;

		OccurrenceSearch m_search;
		std::vector<Sci_Position> m_lines; // display line of every occurrence
		Sci_Position m_lastDocLine = -1;
		Sci_Position m_lastDisplayLine = 0;
		long long m_current = -1;
		Sci_Position m_currentStart = -1;
		Sci_Position m_selectionStart = -1;
		Sci_Position m_selectionEnd = -1;
		Sci_Position m_caret = -1;
		Sci_Position m_caretDocLine = -1;
		bool m_textChanged = false;
		bool m_editPending = false;

		MarkScan m_scan;
		unsigned m_pendingScan = 0;
		std::vector<int> m_otherIndicators;
		std::vector<Sci_Position> m_markLines[LayerCount];
		bool m_markLinesValid[LayerCount] = {};

		Layout m_layout;
		bool m_layoutValid = false;
		double m_scale = 0;
		LayerRows m_rows;
		Hit m_hover;
		QPoint m_hoverPoint;
	};

	// ---------------------------------------------------------------------------
	// The plugin (upstream Plugin)

	enum Command
	{
		CommandToggle, CommandSettings, CommandSeparator1, CommandNext, CommandPrevious, CommandSeparator2, CommandAbout, CommandCount
	};

	class Plugin
	{
	public:
		FuncItem m_commands[CommandCount];

		const Settings& settings() const { return m_settings; }
		const NppPreferences& preferences() const { return m_preferences; }
		PreviewWindow& preview() { return m_preview; }
		int bookmarkMarker() const { return m_bookmarkMarker; }

		void loadSettings()
		{
			if (m_settingsLoaded)
				return;
			m_settingsFile = QString::fromStdString(host().pluginsConfigDir()).toStdWString() + L"/ScrollMarks.ini";
			m_settings.load(m_settingsFile);
			m_settingsLoaded = true;
		}

		void applyLanguage()
		{
			const bool korean = m_settings.language == Language::Korean
				|| (m_settings.language == Language::FollowNotepad && Strings::notepadIsKorean(host().data()._nppHandle));
			Strings::setKorean(korean);
		}

		void notify(const SCNotification* n)
		{
			const unsigned code = n->nmhdr.code;
			const void* from = n->nmhdr.hwndFrom;
			if (from == host().data()._nppHandle)
			{
				switch (code)
				{
					case NPPN_READY: start(); break;
					case NPPN_SHUTDOWN: stop(); break;
					case NPPN_BUFFERACTIVATED:
						if (m_started)
						{
							m_preview.hide();
							for (MarkerBar& bar : m_bars)
								bar.onDocumentMaybeSwitched();
						}
						break;
					case NPPN_FILESAVED:
						if (m_started)
							for (MarkerBar& bar : m_bars)
								bar.onSaved();
						break;
					case NPPN_FILEBEFORECLOSE: m_preview.hide(); break;
					case NPPN_LANGCHANGED:
					case NPPN_WORDSTYLESUPDATED:
					case NPPN_DARKMODECHANGED:
						if (m_started)
						{
							m_preview.hide();
							m_preview.invalidateAppearance();
							for (MarkerBar& bar : m_bars)
								bar.onAppearanceChanged();
						}
						break;
					default: break;
				}
				return;
			}
			if (!m_started)
				return;
			MarkerBar* bar = barFor(const_cast<void*>(from));
			if (!bar)
				return;
			switch (code)
			{
				case SCN_UPDATEUI:
					if (n->updated & (SC_UPDATE_SELECTION | SC_UPDATE_CONTENT))
						bar->onSelectionChanged();
					break;
				case SCN_MODIFIED:
				{
					const int type = n->modificationType;
					if (type & (SC_MOD_INSERTTEXT | SC_MOD_DELETETEXT))
						bar->onTextChanged();
					if (m_changingFlash)
						break;
					if (type & SC_MOD_CHANGEINDICATOR)
						bar->onIndicatorsChanged();
					if (type & SC_MOD_CHANGEMARKER)
						bar->onMarkersChanged();
					break;
				}
				default: break;
			}
		}

		MarkerBar* barFor(HWND hwnd)
		{
			for (MarkerBar& bar : m_bars)
				if (bar.attached() && bar.hwnd() == hwnd)
					return &bar;
			return nullptr;
		}

		void start()
		{
			if (m_started)
				return;
			loadSettings();
			m_preferences = NppPreferences::load(host().data()._nppHandle);
			applyLanguage();
			const int bookmark = static_cast<int>(host().npp(NPPM_GETBOOKMARKID, 0, 0));
			if (bookmark > 0)
				m_bookmarkMarker = bookmark;
			int marker = 0;
			if (host().npp(NPPM_ALLOCATEMARKER, 1, reinterpret_cast<LPARAM>(&marker)) && marker > 0)
				m_flashMarker = marker;
			m_flashTimer.setSingleShot(true);
			QObject::connect(&m_flashTimer, &QTimer::timeout, [this] { clearFlash(); });

			m_preview.create();
			m_bars[0].attach(host().data()._scintillaMainHandle, 0);
			m_bars[1].attach(host().data()._scintillaSecondHandle, 1);
			if (m_flashMarker >= 0)
				for (MarkerBar& bar : m_bars)
					if (bar.attached())
						prepareFlashMarker(bar.editor());
			m_started = true;
			requestMarkerNotifications();
			updateMenu();
			for (MarkerBar& bar : m_bars)
				bar.onSettingsChanged();
		}

		void stop()
		{
			if (!m_started)
				return;
			m_started = false;
			clearFlash();
			for (MarkerBar& bar : m_bars)
				bar.detach();
			m_preview.destroy();
		}

		void requestMarkerNotifications()
		{
			if (m_markerNotifications || !m_settings.enabled || !m_settings.bookmarks.enabled)
				return;
			host().npp(NPPM_ADDSCNMODIFIEDFLAGS, 0, SC_MOD_CHANGEMARKER);
			m_markerNotifications = true;
		}

		void updateMenu()
		{
			host().setMenuCheck(m_commands[CommandToggle], m_settings.enabled);
		}

		int searchFlags() const
		{
			const bool matchCase = resolve(m_settings.matchCase, m_preferences.matchCase);
			const bool wholeWord = resolve(m_settings.wholeWord, m_preferences.wholeWord);
			return (matchCase ? SCFIND_MATCHCASE : 0) | (wholeWord ? SCFIND_WHOLEWORD : 0);
		}

		Palette palette(const Editor& editor, const Settings& settings) const { return automaticPalette(host().data()._nppHandle, editor, settings.otherIndicatorNumbers()); }
		BarStyle barStyle(const Editor& editor) const { return resolveBarStyle(m_settings, palette(editor, m_settings)); }

		int previewDelay() const
		{
			if (!m_settings.previewDelay.automatic)
				return m_settings.previewDelay.value;
			return 400; // NPLX: upstream used the Windows mouse hover time (400 ms by default)
		}

		Editor currentEditor() const { return Editor(host().currentView()); }

		// Flash: a translucent line background for a moment after a click
		void prepareFlashMarker(const Editor& editor) const
		{
			if (m_flashMarker < 0)
				return;
			const uptr_t marker = static_cast<uptr_t>(m_flashMarker);
			editor.call(SCI_MARKERDEFINE, marker, SC_MARK_BACKGROUND);
			editor.call(SCI_MARKERSETLAYER, marker, SC_LAYER_BASE);
		}

		void flashLine(const Editor& editor, Sci_Position line)
		{
			if (m_flashMarker < 0 || !m_settings.flashLine)
				return;
			clearFlash();
			const uptr_t marker = static_cast<uptr_t>(m_flashMarker);
			const COLORREF color = m_settings.flashColor.automatic ? palette(editor, m_settings).flash : m_settings.flashColor.color;
			prepareFlashMarker(editor);
			const COLORREF back = static_cast<COLORREF>(editor.call(SCI_STYLEGETBACK, STYLE_DEFAULT));
			editor.call(SCI_MARKERSETBACK, marker, static_cast<sptr_t>(blend(back, color, 35)));
			m_changingFlash = true;
			m_flashHandle = static_cast<int>(editor.call(SCI_MARKERADD, static_cast<uptr_t>(line), m_flashMarker));
			m_changingFlash = false;
			if (m_flashHandle < 0)
				return;
			// Keep the document alive until the marker is removed again
			m_flashDocument = editor.document();
			editor.call(SCI_ADDREFDOCUMENT, 0, m_flashDocument);
			m_flashEditor = editor.hwnd();
			m_flashTimer.start(m_settings.flashDuration);
		}

		void clearFlash()
		{
			m_flashTimer.stop();
			if (!m_flashDocument)
				return;
			m_changingFlash = true;
			bool removed = false;
			for (MarkerBar& bar : m_bars)
				if (bar.attached() && bar.editor().document() == m_flashDocument)
				{
					bar.editor().call(SCI_MARKERDELETEHANDLE, static_cast<uptr_t>(m_flashHandle));
					removed = true;
					break;
				}
			if (!removed)
			{
				// The document is not shown any more: open it in a hidden view to clean up
				if (!m_flashHelper.hwnd())
					m_flashHelper.attach(reinterpret_cast<NppHandle>(host().npp(NPPM_CREATESCINTILLAHANDLE, 0, 0)));
				if (m_flashHelper.hwnd())
				{
					m_flashHelper.call(SCI_SETDOCPOINTER, 0, m_flashDocument);
					m_flashHelper.call(SCI_MARKERDELETEHANDLE, static_cast<uptr_t>(m_flashHandle));
					m_flashHelper.call(SCI_SETDOCPOINTER, 0, 0);
				}
			}
			m_changingFlash = false;
			Editor(m_flashHelper.hwnd() ? m_flashHelper.hwnd() : host().data()._scintillaMainHandle).call(SCI_RELEASEDOCUMENT, 0, m_flashDocument);
			m_flashDocument = 0;
			m_flashHandle = -1;
		}

		void applySettings(const Settings& settings)
		{
			m_settings = settings;
			m_settings.clamp();
			m_settings.save(m_settingsFile);
			applyLanguage();
			m_preview.hide();
			clearFlash();
			requestMarkerNotifications();
			updateMenu();
			for (MarkerBar& bar : m_bars)
				bar.onSettingsChanged();
		}

		void toggleMarkers()
		{
			Settings settings = m_settings;
			settings.enabled = !settings.enabled;
			applySettings(settings);
		}

		void openSettings();

		void jump(bool forward)
		{
			if (!m_started)
				return;
			if (MarkerBar* bar = barFor(currentEditor().hwnd()))
				if (!bar->jump(forward))
					QApplication::beep();
		}

		void showAbout()
		{
			nplx::showAbout(NPLX_PORT_INFO, (qs(::tr(Text::AboutBody)) + QStringLiteral("\n\nGNU General Public License v3")).toStdString());
		}

		bool started() const { return m_started; }
		bool changingFlash() const { return m_changingFlash; }
		void flashLineFor(const Editor& editor, Sci_Position line) { flashLine(editor, line); }

	private:
		Settings m_settings;
		std::wstring m_settingsFile;
		bool m_settingsLoaded = false;
		NppPreferences m_preferences;
		PreviewWindow m_preview;
		MarkerBar m_bars[2];
		bool m_started = false;
		bool m_markerNotifications = false;
		int m_bookmarkMarker = 20;
		int m_flashMarker = -1;
		int m_flashHandle = -1;
		sptr_t m_flashDocument = 0;
		HWND m_flashEditor = nullptr;
		Editor m_flashHelper;
		QTimer m_flashTimer;
		bool m_changingFlash = false;
	};

	Plugin& plugin()
	{
		static Plugin* p = new Plugin; // NPLX: not destroyed at exit (its widgets belong to the application)
		return *p;
	}

	// ---------------------------------------------------------------------------
	// MarkerBar

	void BarWidget::paintEvent(QPaintEvent*)
	{
		QPainter painter(this);
		m_bar->paint(painter);
	}
	void BarWidget::mouseMoveEvent(QMouseEvent* e) { m_bar->onMouseMove(e->position().toPoint()); }
	void BarWidget::mousePressEvent(QMouseEvent* e)
	{
		if (e->button() == Qt::LeftButton)
			m_bar->onClick(e->position().toPoint());
	}
	void BarWidget::leaveEvent(QEvent*) { m_bar->onMouseLeave(); }

	void MarkerBar::attach(HWND scintilla, int index)
	{
		if (!scintilla || !qobject_cast<QAbstractScrollArea*>(static_cast<QWidget*>(scintilla)))
			return;
		m_index = index;
		m_editor.attach(scintilla);
		m_document = m_editor.document();
		QAbstractScrollArea* view = area();
		m_widget = new BarWidget(this, view);
		view->installEventFilter(this);
		view->viewport()->installEventFilter(this);
		view->verticalScrollBar()->installEventFilter(this);
		connect(view->verticalScrollBar(), &QScrollBar::rangeChanged, this, [this] { queuePainted(); });
		refreshFrame();
	}

	void MarkerBar::detach()
	{
		if (!attached())
			return;
		stopTimers();
		plugin().preview().hideFor(hwnd());
		if (QAbstractScrollArea* view = area())
		{
			view->removeEventFilter(this);
			view->viewport()->removeEventFilter(this);
			view->verticalScrollBar()->removeEventFilter(this);
			disconnect(view->verticalScrollBar(), nullptr, this, nullptr);
			nplx::setViewportShare(view, "ScrollMarks", 0, 0);
		}
		delete m_widget;
		m_editor.attach(nullptr);
		m_search.reset();
		m_scan.clear();
		m_lines.clear();
		for (auto& rows : m_rows)
			rows.clear();
		m_layoutValid = false;
	}

	bool MarkerBar::eventFilter(QObject* o, QEvent* e)
	{
		QAbstractScrollArea* view = area();
		if (!view)
			return false;
		if (o == view && (e->type() == QEvent::Resize || e->type() == QEvent::StyleChange || e->type() == QEvent::LayoutRequest))
			queueRefresh();
		else if (o == view->viewport() && e->type() == QEvent::Paint)
			queuePainted();
		else if (o == view->verticalScrollBar() && (e->type() == QEvent::Show || e->type() == QEvent::Hide || e->type() == QEvent::Resize))
			queueRefresh();
		return false;
	}

	bool MarkerBar::shown() const { return attached() && plugin().settings().enabled; }

	bool MarkerBar::occurrencesActive() const
	{
		const Settings& settings = plugin().settings();
		const NppPreferences& preferences = plugin().preferences();
		if (!settings.enabled || !settings.occurrences.enabled)
			return false;
		if (settings.followSmartHighlighting && !preferences.smartHighlighting)
			return false;
		if (!settings.markLargeFiles && preferences.largeFileRestriction && !preferences.largeFileAllowsSmartHighlighting && m_editor.length() >= preferences.largeFileBytes)
			return false;
		return true;
	}

	int MarkerBar::barWidth() const
	{
		const NumberChoice& width = plugin().settings().barWidth;
		const int extent = area() ? area()->style()->pixelMetric(QStyle::PM_ScrollBarExtent, nullptr, area()) : 14;
		const int pixels = width.automatic ? extent : width.value;
		return std::clamp(pixels, 2, 64);
	}

	void MarkerBar::stopTimers()
	{
		for (QTimer& t : m_timers)
			t.stop();
		m_editPending = false;
	}

	// The bar beside the vertical scrollbar: a part of the right viewport margin makes the room (upstream:
	// WM_NCCALCSIZE takes it from the client area, right of the scrollbar)
	void MarkerBar::refreshFrame()
	{
		QAbstractScrollArea* view = area();
		if (!view || !m_widget || m_placing)
			return;
		m_placing = true;
		const int width = shown() ? barWidth() : 0;
		bool changed = false;
		const bool place = width > 0 && view->width() > 4 * width;
		// NPLX: a part of the right viewport margin, shared with the other plugins beside the text (Dual Scrollbars):
		// the bar ends up between the text and the scrollbar
		const QRect before = view->viewport()->geometry();
		nplx::setViewportShare(view, "ScrollMarks", 0, place ? width : 0);
		changed = view->viewport()->geometry() != before;
		if (place)
		{
			const QRect vp = view->viewport()->geometry();
			const QRect where(vp.right() + 1 + nplx::viewportShareBefore(view, "ScrollMarks", true), vp.top(), width, vp.height());
			if (m_widget->geometry() != where || m_widget->isHidden())
			{
				m_widget->setGeometry(where);
				m_widget->show();
				m_widget->raise();
				changed = true;
			}
		}
		else if (!m_widget->isHidden())
		{
			m_widget->hide();
			changed = true;
		}
		m_placing = false;
		if (changed)
			m_layoutValid = false;
		if (changed && shown())
		{
			rebuildRows();
			paintNow();
		}
	}

	MarkerBar::Layout MarkerBar::computeLayout() const
	{
		Layout layout;
		QAbstractScrollArea* view = area();
		if (!view || !m_widget)
			return layout;
		layout.bar = m_widget->geometry();
		QScrollBar* sb = view->verticalScrollBar();
		const bool hasScrollbar = sb && sb->isVisible();
		if (hasScrollbar)
		{
			// The track is the scrollbar without its arrow buttons
			QStyleOptionSlider opt;
			opt.initFrom(sb);
			opt.subControls = QStyle::SC_All;
			opt.orientation = sb->orientation();
			opt.minimum = sb->minimum();
			opt.maximum = sb->maximum();
			opt.sliderPosition = sb->sliderPosition();
			opt.sliderValue = sb->value();
			opt.singleStep = sb->singleStep();
			opt.pageStep = sb->pageStep();
			opt.upsideDown = sb->invertedAppearance();
			const QRect groove = sb->style()->subControlRect(QStyle::CC_ScrollBar, &opt, QStyle::SC_ScrollBarGroove, sb);
			const QRect slider = sb->style()->subControlRect(QStyle::CC_ScrollBar, &opt, QStyle::SC_ScrollBarSlider, sb);
			layout.trackTop = sb->mapTo(view, groove.topLeft()).y() - layout.bar.top();
			layout.trackLength = groove.height();
			if (sb->maximum() > sb->minimum())
				layout.thumbLength = slider.height();
			// Qt's maximum leaves out the page; upstream's (Win32) nMax includes it
			layout.rangeMin = sb->minimum();
			layout.rangeMax = sb->maximum() + sb->pageStep() - 1;
			layout.page = sb->pageStep();
		}
		else
		{
			layout.trackTop = 0;
			layout.trackLength = layout.bar.height();
			// Same numbers Scintilla gives the scrollbar
			const Sci_Position lines = m_editor.lineCount();
			const Sci_Position onScreen = m_editor.call(SCI_LINESONSCREEN);
			Sci_Position displayed = lines > 0 ? m_editor.displayLineFromDocLine(lines - 1) + m_editor.call(SCI_WRAPCOUNT, lines - 1) : 1;
			if (!m_editor.call(SCI_GETENDATLASTLINE))
				displayed += onScreen - 1;
			layout.rangeMin = 0;
			layout.rangeMax = static_cast<int>(std::max<Sci_Position>(displayed, onScreen) - 1);
			layout.page = static_cast<int>(onScreen);
		}
		layout.trackLength = std::max(layout.trackLength, 0);
		return layout;
	}

	double MarkerBar::pixelsPerLine() const
	{
		const Layout& layout = m_layout;
		const double count = static_cast<double>(layout.rangeMax) - layout.rangeMin + 1;
		const double page = std::max(1, layout.page);
		if (layout.trackLength <= 0 || count <= 0)
			return 0;
		if (layout.thumbLength > 0 && count > page)
			return (layout.trackLength - layout.thumbLength) / (count - page);
		return layout.trackLength / std::max(count, page);
	}

	int MarkerBar::markerHeight() const { return std::max(plugin().settings().minimumMarkerHeight, static_cast<int>(std::lround(m_scale))); }

	void MarkerBar::onSelectionChanged()
	{
		if (!shown())
			return;
		updateCaretLine();
		if (m_editPending)
			return;
		const Sci_Position start = m_editor.call(SCI_GETSELECTIONSTART);
		const Sci_Position end = m_editor.call(SCI_GETSELECTIONEND);
		const Sci_Position caret = m_editor.call(SCI_GETCURRENTPOS);
		const bool caretMatters = start == end && plugin().settings().useWordAtCaret;
		if (start == m_selectionStart && end == m_selectionEnd && (!caretMatters || caret == m_caret) && !m_textChanged)
			return;
		setTimer(EvaluateTimer, kSelectionDelay);
	}

	void MarkerBar::onTextChanged()
	{
		plugin().preview().hideFor(hwnd());
		if (!shown())
			return;
		scheduleScan(MarkScan::All, kEditDelay);
		if (m_search.empty())
			return;
		m_textChanged = true;
		m_editPending = true;
		setTimer(EvaluateTimer, kEditDelay);
	}

	void MarkerBar::onIndicatorsChanged()
	{
		const Settings& settings = plugin().settings();
		if (shown() && (settings.findMarks.enabled || settings.styleTokens.enabled || settings.otherIndicators.enabled))
			scheduleScan(MarkScan::Indicators, kIndicatorDelay);
	}

	void MarkerBar::onMarkersChanged()
	{
		if (shown() && plugin().settings().bookmarks.enabled)
			scheduleScan(MarkScan::Bookmarks, kMarkerDelay);
	}

	void MarkerBar::onSaved()
	{
		if (shown() && plugin().settings().changeHistory.enabled)
			scheduleScan(MarkScan::History, kMarkerDelay);
	}

	void MarkerBar::onDocumentMaybeSwitched()
	{
		if (!attached())
			return;
		const sptr_t document = m_editor.document();
		if (document == m_document)
			return;
		m_document = document;
		m_textChanged = false;
		m_editPending = false;
		m_selectionStart = m_selectionEnd = m_caret = m_caretDocLine = -1;
		m_scan.clear();
		invalidateLines();
		clearOccurrences();
		if (!shown())
			return;
		m_pendingScan = MarkScan::All;
		startScan();
		updateCaretLine();
		evaluateSelection();
	}

	void MarkerBar::onSettingsChanged()
	{
		if (!attached())
			return;
		stopTimers();
		refreshFrame();
		m_scan.clear();
		invalidateLines();
		clearOccurrences();
		m_selectionStart = m_selectionEnd = m_caret = m_caretDocLine = -1;
		if (!shown())
			return;
		m_pendingScan = MarkScan::All;
		startScan();
		updateCaretLine();
		evaluateSelection();
		rebuildRows();
		paintNow();
	}

	void MarkerBar::onAppearanceChanged()
	{
		if (shown())
			paintNow();
	}

	void MarkerBar::onTimer(TimerKind kind)
	{
		switch (kind)
		{
			case EvaluateTimer:
				m_editPending = false;
				evaluateSelection();
				break;
			case SearchTimer: continueSearch(); break;
			case HoverTimer:
				if (m_hover.valid())
					showPreview();
				break;
			case ScanDelayTimer: startScan(); break;
			case ScanTimer: continueScan(); break;
			default: break;
		}
	}

	void MarkerBar::evaluateSelection()
	{
		if (!shown())
			return;
		m_selectionStart = m_editor.call(SCI_GETSELECTIONSTART);
		m_selectionEnd = m_editor.call(SCI_GETSELECTIONEND);
		m_caret = m_editor.call(SCI_GETCURRENTPOS);
		std::string text;
		Sci_Position start = 0;
		if (!occurrencesActive() || !readSearchText(text, start))
		{
			clearOccurrences();
			m_textChanged = false;
			return;
		}
		const int flags = plugin().searchFlags();
		if (!m_textChanged && text == m_search.text() && flags == m_search.flags())
		{
			setCurrent(start);
			return;
		}
		beginSearch(std::move(text), flags, start);
	}

	bool MarkerBar::readSearchText(std::string& text, Sci_Position& start) const
	{
		const Settings& settings = plugin().settings();
		if (m_editor.call(SCI_GETSELECTIONS) > 1)
			return false;
		Sci_Position from = m_selectionStart;
		Sci_Position to = m_selectionEnd;
		if (from == to)
		{
			if (!settings.useWordAtCaret)
				return false;
			from = m_editor.call(SCI_WORDSTARTPOSITION, static_cast<uptr_t>(m_caret), 1);
			to = m_editor.call(SCI_WORDENDPOSITION, static_cast<uptr_t>(m_caret), 1);
			if (from == to)
				return false;
		}
		if (to - from > kMaximumTextBytes)
			return false;
		if (m_editor.lineFromPosition(from) != m_editor.lineFromPosition(to))
			return false;
		if (plugin().searchFlags() & SCFIND_WHOLEWORD)
		{
			// Like Notepad++, whole word matching only marks a selection that is one word
			if (!m_editor.call(SCI_ISRANGEWORD, static_cast<uptr_t>(from), to))
				return false;
			if (m_editor.call(SCI_WORDENDPOSITION, static_cast<uptr_t>(from), 1) != to)
				return false;
		}
		if (m_editor.call(SCI_COUNTCHARACTERS, static_cast<uptr_t>(from), to) < settings.minimumLength)
			return false;
		text = m_editor.text(from, to);
		start = from;
		return !text.empty();
	}

	void MarkerBar::beginSearch(std::string text, int flags, Sci_Position currentStart)
	{
		m_textChanged = false;
		plugin().preview().hideFor(hwnd());
		m_search.begin(std::move(text), flags, static_cast<size_t>(plugin().settings().maximumMarkers), m_editor.length());
		m_lines.clear();
		m_lastDocLine = -1;
		m_current = -1;
		m_currentStart = currentStart;
		m_hover = Hit();
		continueSearch();
	}

	void MarkerBar::continueSearch()
	{
		const bool finished = m_search.resume(m_editor, kSliceBudget);
		updateCurrentIndex();
		rebuildRows();
		paintNow();
		if (finished)
			killTimer(SearchTimer);
		else
			setTimer(SearchTimer, kSliceInterval);
	}

	void MarkerBar::clearOccurrences()
	{
		killTimer(SearchTimer);
		killTimer(HoverTimer);
		plugin().preview().hideFor(hwnd());
		const bool hadMarkers = !m_search.empty() || !m_lines.empty();
		m_search.reset();
		m_lines.clear();
		m_lastDocLine = -1;
		m_current = -1;
		m_currentStart = -1;
		m_hover = Hit();
		if (hadMarkers)
		{
			rebuildRows();
			paintNow();
		}
	}

	void MarkerBar::setCurrent(Sci_Position start)
	{
		const long long previous = m_current;
		m_currentStart = start;
		updateCurrentIndex();
		if (m_current != previous)
		{
			rebuildRows();
			paintNow();
		}
	}

	void MarkerBar::updateCurrentIndex()
	{
		const auto& occurrences = m_search.occurrences();
		const auto it = std::lower_bound(occurrences.begin(), occurrences.end(), m_currentStart,
			[](const Occurrence& occurrence, Sci_Position position) { return occurrence.start < position; });
		m_current = (it != occurrences.end() && it->start == m_currentStart) ? static_cast<long long>(it - occurrences.begin()) : -1;
	}

	void MarkerBar::updateCaretLine()
	{
		if (!plugin().settings().caretLine.enabled)
			return;
		const Sci_Position line = m_editor.lineFromPosition(m_editor.call(SCI_GETCURRENTPOS));
		if (line == m_caretDocLine)
			return;
		m_caretDocLine = line;
		if (!m_layoutValid)
			return;
		rebuildCaretRow();
		paintNow();
	}

	void MarkerBar::scheduleScan(unsigned sources, int delay)
	{
		m_pendingScan |= sources;
		setTimer(ScanDelayTimer, delay);
	}

	void MarkerBar::startScan()
	{
		if (!shown() || !m_pendingScan)
			return;
		const Settings& settings = plugin().settings();
		MarkScan::Request request;
		request.history = settings.changeHistory.enabled;
		request.bookmarks = settings.bookmarks.enabled;
		request.bookmarkMarker = plugin().bookmarkMarker();
		request.findMarks = settings.findMarks.enabled;
		request.styleTokens = settings.styleTokens.enabled;
		if (settings.otherIndicators.enabled)
			request.otherIndicators = settings.otherIndicatorNumbers();
		m_otherIndicators = request.otherIndicators;
		m_scan.begin(m_pendingScan, request, m_editor);
		m_pendingScan = 0;
		continueScan();
	}

	void MarkerBar::continueScan()
	{
		if (m_scan.resume(m_editor, kSliceBudget))
		{
			killTimer(ScanTimer);
			for (bool& valid : m_markLinesValid)
				valid = false;
			rebuildRows();
			paintNow();
		}
		else
			setTimer(ScanTimer, kSliceInterval);
	}

	void MarkerBar::onPainted()
	{
		if (!shown())
			return;
		onDocumentMaybeSwitched();
		// Folding, wrapping, zooming and resizing all change the scrollbar. Scrolling only moves the thumb.
		const Layout layout = computeLayout();
		if (m_layoutValid && layout == m_layout)
			return;
		const bool linesMoved = !m_layoutValid || layout.rangeMin != m_layout.rangeMin || layout.rangeMax != m_layout.rangeMax;
		m_layout = layout;
		m_layoutValid = true;
		if (linesMoved)
			invalidateLines();
		rebuildRows();
		paintNow();
	}

	void MarkerBar::invalidateLines()
	{
		m_lines.clear();
		m_lastDocLine = -1;
		for (bool& valid : m_markLinesValid)
			valid = false;
	}

	void MarkerBar::updateOccurrenceLines()
	{
		const auto& occurrences = m_search.occurrences();
		if (m_lines.size() > occurrences.size())
		{
			m_lines.clear();
			m_lastDocLine = -1;
		}
		m_lines.reserve(occurrences.size());
		for (size_t i = m_lines.size(); i < occurrences.size(); ++i)
		{
			const Sci_Position line = m_editor.lineFromPosition(occurrences[i].start);
			if (line != m_lastDocLine)
			{
				m_lastDocLine = line;
				m_lastDisplayLine = m_editor.displayLineFromDocLine(line);
			}
			m_lines.push_back(m_lastDisplayLine);
		}
	}

	void MarkerBar::updateMarkLines(Layer layer)
	{
		const std::vector<Mark>& marks = m_scan.marks(layer);
		std::vector<Sci_Position>& lines = m_markLines[layer];
		if (m_markLinesValid[layer] && lines.size() == marks.size())
			return;
		lines.clear();
		lines.reserve(marks.size());
		Sci_Position lastLine = -1;
		Sci_Position lastDisplay = 0;
		for (const Mark& mark : marks)
		{
			if (mark.line != lastLine)
			{
				lastLine = mark.line;
				lastDisplay = m_editor.displayLineFromDocLine(mark.line);
			}
			lines.push_back(lastDisplay);
		}
		m_markLinesValid[layer] = true;
	}

	void MarkerBar::fillRows(Layer layer, Sci_Position displayLine, int height, unsigned char value)
	{
		std::vector<unsigned char>& rows = m_rows[static_cast<size_t>(layer)];
		const int length = static_cast<int>(rows.size());
		const int top = static_cast<int>(std::lround(static_cast<double>(displayLine) * m_scale));
		const int bottom = std::min(length, top + height);
		for (int y = std::max(0, top); y < bottom; ++y)
		{
			unsigned char& row = rows[static_cast<size_t>(y)];
			if (row == 0)
				row = value;
		}
	}

	void MarkerBar::rebuildRows()
	{
		if (!m_layoutValid)
		{
			m_layout = computeLayout();
			m_layoutValid = true;
		}
		m_scale = pixelsPerLine();
		const size_t length = static_cast<size_t>(m_layout.trackLength);
		for (auto& rows : m_rows)
			rows.assign(length, 0);
		if (length == 0 || m_scale <= 0)
			return;
		const int height = markerHeight();
		if (!m_search.occurrences().empty())
		{
			updateOccurrenceLines();
			for (Sci_Position line : m_lines)
				fillRows(LayerOccurrences, line, height, 1);
			if (m_current >= 0 && static_cast<size_t>(m_current) < m_lines.size())
				fillRows(LayerCurrent, m_lines[static_cast<size_t>(m_current)], height, 1);
		}
		for (Layer layer : { LayerChangeHistory, LayerBookmarks, LayerOtherIndicators, LayerStyleTokens, LayerFindMarks })
		{
			const std::vector<Mark>& marks = m_scan.marks(layer);
			if (marks.empty())
				continue;
			updateMarkLines(layer);
			const std::vector<Sci_Position>& lines = m_markLines[layer];
			for (size_t i = 0; i < marks.size(); ++i)
				fillRows(layer, lines[i], height, marks[i].value);
		}
		rebuildCaretRow();
	}

	void MarkerBar::rebuildCaretRow()
	{
		std::vector<unsigned char>& rows = m_rows[LayerCaretLine];
		std::fill(rows.begin(), rows.end(), static_cast<unsigned char>(0));
		if (!plugin().settings().caretLine.enabled || rows.empty() || m_scale <= 0)
			return;
		if (m_caretDocLine < 0)
			m_caretDocLine = m_editor.lineFromPosition(m_editor.call(SCI_GETCURRENTPOS));
		const auto& occurrences = m_search.occurrences();
		if (m_current >= 0 && static_cast<size_t>(m_current) < occurrences.size()
			&& m_editor.lineFromPosition(occurrences[static_cast<size_t>(m_current)].start) == m_caretDocLine)
			return;
		const int thickness = plugin().settings().caretLineThickness;
		const Sci_Position display = m_editor.displayLineFromDocLine(m_caretDocLine);
		const int top = static_cast<int>(std::lround(static_cast<double>(display) * m_scale)) + (markerHeight() - thickness) / 2;
		const int length = static_cast<int>(rows.size());
		for (int y = std::max(0, top); y < std::min(length, top + thickness); ++y)
			rows[static_cast<size_t>(y)] = 1;
	}

	void MarkerBar::paintNow()
	{
		if (!shown() || !m_widget)
			return;
		if (!m_layoutValid)
			rebuildRows();
		m_widget->update();
	}

	void MarkerBar::paint(QPainter& painter)
	{
		if (!shown())
			return;
		const BarStyle style = plugin().barStyle(m_editor);
		paintBar(painter, 0, 0, m_widget->width(), m_widget->height(), style, m_rows, m_layout.trackTop);
	}

	long long MarkerBar::nearest(const std::vector<Sci_Position>& lines, double y, double tolerance) const
	{
		if (lines.empty())
			return -1;
		const double height = markerHeight();
		const double line = (y - height / 2) / m_scale;
		const auto target = static_cast<Sci_Position>(std::ceil(line));
		const auto after = std::lower_bound(lines.begin(), lines.end(), target);
		long long best = -1;
		double bestDistance = tolerance;
		auto consider = [&](std::vector<Sci_Position>::const_iterator candidate) {
			const auto first = std::lower_bound(lines.begin(), candidate + 1, *candidate);
			const double center = std::lround(static_cast<double>(*first) * m_scale) + height / 2;
			const double distance = std::fabs(center - y);
			if (distance <= bestDistance)
			{
				bestDistance = distance;
				best = first - lines.begin();
			}
		};
		if (after != lines.end())
			consider(after);
		if (after != lines.begin())
			consider(after - 1);
		return best;
	}

	MarkerBar::Hit MarkerBar::hitAt(QPoint local) const
	{
		if (!m_layoutValid || m_scale <= 0 || !m_widget)
			return Hit();
		const double y = static_cast<double>(local.y() - m_layout.trackTop);
		const int x = local.x();
		const int width = m_widget->width();
		const double tolerance = markerHeight() / 2.0 + 3;
		const BarStyle style = plugin().barStyle(m_editor);
		// First the layers under the mouse horizontally, then any layer
		for (int pass = 0; pass < 2; ++pass)
		{
			for (Layer layer : kHitOrder)
			{
				const LayerStyle& layerStyle = style.layers[layer];
				if (!layerStyle.enabled)
					continue;
				if (pass == 0)
				{
					int left = 0;
					int right = 0;
					layerSpan(layerStyle, width, left, right);
					if (x < left - 1 || x > right)
						continue;
				}
				if (layer == LayerCurrent)
				{
					if (m_current < 0 || static_cast<size_t>(m_current) >= m_lines.size())
						continue;
					const std::vector<Sci_Position> single{ m_lines[static_cast<size_t>(m_current)] };
					if (nearest(single, y, tolerance) >= 0)
						return Hit{ LayerCurrent, static_cast<size_t>(m_current) };
					continue;
				}
				const std::vector<Sci_Position>& lines = layer == LayerOccurrences ? m_lines : m_markLines[layer];
				const long long index = nearest(lines, y, tolerance);
				if (index >= 0)
					return Hit{ layer, static_cast<size_t>(index) };
			}
		}
		return Hit();
	}

	Mark MarkerBar::markOf(const Hit& hit) const
	{
		if (hit.layer == LayerOccurrences || hit.layer == LayerCurrent)
		{
			const Occurrence& occurrence = m_search.occurrences()[hit.index];
			return Mark{ occurrence.start, occurrence.end, m_editor.lineFromPosition(occurrence.start), 1 };
		}
		return m_scan.marks(hit.layer)[hit.index];
	}

	std::wstring MarkerBar::captionOf(const Hit& hit, Sci_Position line) const
	{
		std::wstring kind;
		size_t total = 0;
		bool limited = false;
		switch (hit.layer)
		{
			case LayerOccurrences:
			case LayerCurrent:
				kind = ::tr(Text::KindOccurrence);
				total = m_search.occurrences().size();
				limited = m_search.truncated();
				break;
			case LayerBookmarks: kind = ::tr(Text::KindBookmark); break;
			case LayerFindMarks: kind = ::tr(Text::KindFindMark); break;
			case LayerChangeHistory:
			{
				static const Text states[kHistoryStates] = { Text::HistoryModified, Text::HistorySaved, Text::HistoryReverted, Text::HistoryRevertedModified };
				const int value = std::clamp<int>(m_scan.marks(hit.layer)[hit.index].value, 1, kHistoryStates);
				kind = ::tr(states[value - 1]);
				break;
			}
			case LayerStyleTokens: kind = std::wstring(::tr(Text::KindStyleToken)) + L" " + std::to_wstring(m_scan.marks(hit.layer)[hit.index].value); break;
			case LayerOtherIndicators:
			{
				const size_t value = m_scan.marks(hit.layer)[hit.index].value;
				kind = ::tr(Text::KindIndicator);
				if (value >= 1 && value <= m_otherIndicators.size())
					kind += L" " + std::to_wstring(m_otherIndicators[value - 1]);
				break;
			}
			default: break;
		}
		if (total == 0)
			total = m_scan.marks(hit.layer).size();
		return std::wstring(::tr(Text::CaptionLine)) + L" " + withSeparators(static_cast<size_t>(line) + 1) + L"    " + kind + L"  " + withSeparators(hit.index + 1)
			+ L" / " + withSeparators(total) + (limited ? L"+" : L"");
	}

	void MarkerBar::onMouseMove(QPoint local)
	{
		m_hoverPoint = local;
		const Hit hit = hitAt(local);
		m_widget->setCursor(hit.valid() ? Qt::PointingHandCursor : Qt::ArrowCursor);
		PreviewWindow& preview = plugin().preview();
		if (hit == m_hover)
		{
			if (hit.valid() && preview.visibleFor(hwnd()))
				showPreview(); // follow the mouse vertically
			return;
		}
		m_hover = hit;
		if (!hit.valid() || !plugin().settings().previewEnabled)
		{
			killTimer(HoverTimer);
			preview.hideFor(hwnd());
		}
		else if (preview.visibleFor(hwnd()))
			showPreview();
		else
			setTimer(HoverTimer, plugin().previewDelay());
	}

	void MarkerBar::onMouseLeave()
	{
		if (!m_hover.valid() && !plugin().preview().visibleFor(hwnd()))
			return;
		m_hover = Hit();
		killTimer(HoverTimer);
		plugin().preview().hideFor(hwnd());
	}

	void MarkerBar::onClick(QPoint local)
	{
		killTimer(HoverTimer);
		plugin().preview().hideFor(hwnd());
		m_hover = Hit();
		const Hit hit = hitAt(local);
		if (hit.valid())
			goTo(hit);
		else if (plugin().settings().scrollOnEmptyClick)
			scrollTo(local.y());
		static_cast<QWidget*>(hwnd())->setFocus();
	}

	void MarkerBar::scrollToLine(Sci_Position docLine, bool center)
	{
		const Sci_Position display = m_editor.displayLineFromDocLine(docLine);
		const Sci_Position onScreen = m_editor.call(SCI_LINESONSCREEN);
		const Sci_Position first = m_editor.call(SCI_GETFIRSTVISIBLELINE);
		Sci_Position target = first;
		if (center)
			target = display - onScreen / 2;
		else if (display < first)
			target = display;
		else if (display >= first + onScreen)
			target = display - onScreen + 1;
		m_editor.call(SCI_SETFIRSTVISIBLELINE, static_cast<uptr_t>(std::max<Sci_Position>(0, target)));
	}

	void MarkerBar::goTo(const Hit& hit)
	{
		const bool occurrence = hit.layer == LayerOccurrences || hit.layer == LayerCurrent;
		if (occurrence && m_textChanged)
			return;
		const Mark mark = markOf(hit);
		if (mark.end > m_editor.length() || mark.line >= m_editor.lineCount())
			return;
		const Settings& settings = plugin().settings();
		m_editor.call(SCI_ENSUREVISIBLE, static_cast<uptr_t>(mark.line));
		if (settings.moveCaretOnClick)
		{
			if (mark.end > mark.start)
				m_editor.call(SCI_SETSEL, static_cast<uptr_t>(mark.start), mark.end);
			else
				m_editor.call(SCI_SETEMPTYSELECTION, static_cast<uptr_t>(mark.start));
		}
		scrollToLine(mark.line, settings.centerOnClick);
		if (settings.flashLine)
			plugin().flashLineFor(m_editor, mark.line);
	}

	void MarkerBar::scrollTo(int localY)
	{
		if (!m_layoutValid || m_scale <= 0)
			return;
		const double y = static_cast<double>(localY - m_layout.trackTop);
		const auto displayLine = static_cast<Sci_Position>(y / m_scale);
		const Sci_Position onScreen = m_editor.call(SCI_LINESONSCREEN);
		m_editor.call(SCI_SETFIRSTVISIBLELINE, static_cast<uptr_t>(std::max<Sci_Position>(0, displayLine - onScreen / 2)));
	}

	void MarkerBar::showPreview()
	{
		if (!m_hover.valid() || !m_widget)
			return;
		const bool occurrence = m_hover.layer == LayerOccurrences || m_hover.layer == LayerCurrent;
		if (occurrence && m_textChanged)
			return;
		const size_t count = occurrence ? m_search.occurrences().size() : m_scan.marks(m_hover.layer).size();
		if (m_hover.index >= count)
			return;
		const Settings& settings = plugin().settings();
		const Mark mark = markOf(m_hover);
		PreviewWindow::Request request;
		request.occurrence = Occurrence{ mark.start, mark.end };
		request.caption = captionOf(m_hover, mark.line);
		const auto& occurrences = m_search.occurrences();
		if (!occurrences.empty() && !m_textChanged)
		{
			const Sci_Position lines = m_editor.lineCount();
			const Sci_Position firstLine = std::max<Sci_Position>(0, mark.line - settings.previewContextLines);
			const Sci_Position lastLine = std::min<Sci_Position>(lines - 1, mark.line + settings.previewContextLines);
			const Sci_Position from = m_editor.call(SCI_POSITIONFROMLINE, static_cast<uptr_t>(firstLine));
			const Sci_Position to = m_editor.call(SCI_GETLINEENDPOSITION, static_cast<uptr_t>(lastLine));
			auto it = std::lower_bound(occurrences.begin(), occurrences.end(), from,
				[](const Occurrence& occurrence, Sci_Position position) { return occurrence.start < position; });
			for (; it != occurrences.end() && it->start < to && request.highlights.size() < 1000; ++it)
				request.highlights.push_back(*it);
		}
		request.contextLines = settings.previewContextLines;
		request.widthPercent = settings.previewWidthPercent;
		request.anchor = m_widget->mapToGlobal(QPoint(0, m_hoverPoint.y()));
		plugin().preview().show(m_editor, request);
	}

	bool MarkerBar::jump(bool forward)
	{
		if (!attached())
			return false;
		Sci_Position from = m_editor.call(SCI_GETSELECTIONSTART);
		Sci_Position to = m_editor.call(SCI_GETSELECTIONEND);
		if (m_editor.call(SCI_GETSELECTIONS) > 1)
			return false;
		if (from == to)
		{
			const Sci_Position caret = m_editor.call(SCI_GETCURRENTPOS);
			from = m_editor.call(SCI_WORDSTARTPOSITION, static_cast<uptr_t>(caret), 1);
			to = m_editor.call(SCI_WORDENDPOSITION, static_cast<uptr_t>(caret), 1);
		}
		if (from == to || to - from > kMaximumTextBytes || m_editor.lineFromPosition(from) != m_editor.lineFromPosition(to))
			return false;
		const std::string text = m_editor.text(from, to);
		int flags = plugin().searchFlags();
		const bool oneWord = m_editor.call(SCI_ISRANGEWORD, static_cast<uptr_t>(from), to) && m_editor.call(SCI_WORDENDPOSITION, static_cast<uptr_t>(from), 1) == to;
		if (!oneWord)
			flags &= ~SCFIND_WHOLEWORD;
		// The target and the search flags are shared with Notepad++: restore them
		const sptr_t savedStart = m_editor.call(SCI_GETTARGETSTART);
		const sptr_t savedEnd = m_editor.call(SCI_GETTARGETEND);
		const sptr_t savedFlags = m_editor.call(SCI_GETSEARCHFLAGS);
		m_editor.call(SCI_SETSEARCHFLAGS, static_cast<uptr_t>(flags));
		const Sci_Position length = m_editor.length();
		auto search = [&](Sci_Position start, Sci_Position end) {
			m_editor.call(SCI_SETTARGETRANGE, static_cast<uptr_t>(start), end);
			return m_editor.call(SCI_SEARCHINTARGET, text.size(), text.c_str());
		};
		Sci_Position found = forward ? search(to, length) : search(from, 0);
		if (found < 0 && plugin().settings().wrapAround)
			found = forward ? search(0, from) : search(length, to);
		const Sci_Position foundEnd = found >= 0 ? m_editor.call(SCI_GETTARGETEND) : -1;
		m_editor.call(SCI_SETSEARCHFLAGS, static_cast<uptr_t>(savedFlags));
		m_editor.call(SCI_SETTARGETRANGE, static_cast<uptr_t>(savedStart), savedEnd);
		if (found < 0)
			return false;
		const Sci_Position line = m_editor.lineFromPosition(found);
		m_editor.call(SCI_ENSUREVISIBLE, static_cast<uptr_t>(line));
		m_editor.call(SCI_SETSEL, static_cast<uptr_t>(found), foundEnd);
		if (plugin().settings().centerOnJump)
			scrollToLine(line, true);
		else
			m_editor.call(SCI_SCROLLRANGE, static_cast<uptr_t>(foundEnd), found);
		return true;
	}

	// ---------------------------------------------------------------------------
	// The settings dialog (upstream SettingsDialog: the same tabs and settings)

	class ColorButton : public QWidget
	{
	public:
		explicit ColorButton(bool withAutomatic = true)
		{
			auto* l = new QHBoxLayout(this);
			l->setContentsMargins(0, 0, 0, 0);
			m_auto = new QCheckBox(qs(::tr(Text::Automatic)));
			m_button = new QPushButton;
			m_button->setFixedWidth(48);
			l->addWidget(m_auto);
			l->addWidget(m_button);
			l->addStretch();
			m_auto->setVisible(withAutomatic);
			connect(m_auto, &QCheckBox::toggled, this, [this](bool on) { m_button->setEnabled(!on); });
			connect(m_button, &QPushButton::clicked, this, [this] {
				const QColor c = QColorDialog::getColor(qcolor(m_value.color), this);
				if (c.isValid())
				{
					m_value.color = colorref(c);
					paint();
				}
			});
		}
		void set(const ColorChoice& v)
		{
			m_value = v;
			m_auto->setChecked(v.automatic);
			m_button->setEnabled(!v.automatic);
			paint();
		}
		ColorChoice get() const
		{
			ColorChoice v = m_value;
			v.automatic = m_auto->isChecked();
			return v;
		}

	private:
		void paint() { m_button->setStyleSheet(QStringLiteral("background-color: %1;").arg(qcolor(m_value.color).name())); }
		QCheckBox* m_auto;
		QPushButton* m_button;
		ColorChoice m_value;
	};

	class LayerRow
	{
	public:
		LayerRow(QGridLayout* grid, int row, const QString& label, bool withColor = true)
		{
			enabled = new QCheckBox(label);
			position = new QComboBox;
			position->addItems({ qs(::tr(Text::Left)), qs(::tr(Text::Center)), qs(::tr(Text::Right)) });
			width = new QSpinBox;
			width->setRange(5, 100);
			width->setSuffix(QStringLiteral(" %"));
			grid->addWidget(enabled, row, 0);
			grid->addWidget(position, row, 1);
			grid->addWidget(width, row, 2);
			if (withColor)
			{
				color = new ColorButton;
				grid->addWidget(color, row, 3);
			}
		}
		void set(const LayerSettings& s)
		{
			enabled->setChecked(s.enabled);
			position->setCurrentIndex(static_cast<int>(s.position));
			width->setValue(s.widthPercent);
			if (color)
				color->set(s.color);
		}
		void get(LayerSettings& s) const
		{
			s.enabled = enabled->isChecked();
			s.position = static_cast<Position>(position->currentIndex());
			s.widthPercent = width->value();
			if (color)
				s.color = color->get();
		}
		QCheckBox* enabled;
		QComboBox* position;
		QSpinBox* width;
		ColorButton* color = nullptr;
	};

	class SettingsDialog : public QDialog
	{
	public:
		explicit SettingsDialog(const Settings& settings)
			: QDialog(QApplication::activeWindow())
			, m_settings(settings)
		{
			setObjectName(QStringLiteral("ScrollMarksSettings"));
			setWindowTitle(qs(::tr(Text::DialogTitle)));
			auto* layout = new QVBoxLayout(this);
			auto* tabs = new QTabWidget;
			layout->addWidget(tabs);

			// General
			{
				auto* page = new QWidget;
				auto* f = new QFormLayout(page);
				m_enabled = new QCheckBox(qs(::tr(Text::ShowMarkers)));
				f->addRow(m_enabled);
				m_language = new QComboBox;
				m_language->addItems({ qs(::tr(Text::LanguageAuto)), QStringLiteral("English"), QStringLiteral("한국어") });
				f->addRow(qs(::tr(Text::Language)), m_language);
				auto* widthRow = new QHBoxLayout;
				m_barAuto = new QCheckBox(qs(::tr(Text::Automatic)));
				m_barWidth = new QSpinBox;
				m_barWidth->setRange(2, 64);
				m_barWidth->setSuffix(QStringLiteral(" px"));
				widthRow->addWidget(m_barAuto);
				widthRow->addWidget(m_barWidth);
				widthRow->addStretch();
				f->addRow(qs(::tr(Text::BarWidth)), widthRow);
				connect(m_barAuto, &QCheckBox::toggled, m_barWidth, [this](bool on) { m_barWidth->setEnabled(!on); });
				m_minHeight = new QSpinBox;
				m_minHeight->setRange(1, 32);
				m_minHeight->setSuffix(QStringLiteral(" px"));
				f->addRow(qs(::tr(Text::MinimumMarkerHeight)), m_minHeight);
				m_background = new ColorButton;
				f->addRow(qs(::tr(Text::Background)), m_background);
				auto* note = new QLabel(qs(::tr(Text::PriorityNote)));
				note->setWordWrap(true);
				f->addRow(note);
				tabs->addTab(page, qs(::tr(Text::TabGeneral)));
			}
			// Occurrences
			{
				auto* page = new QWidget;
				auto* v = new QVBoxLayout(page);
				auto* f = new QFormLayout;
				m_followSmart = new QCheckBox(qs(::tr(Text::FollowSmartHighlighting)));
				f->addRow(m_followSmart);
				m_matchCase = choiceCombo(m_settingsNpp().matchCase);
				m_wholeWord = choiceCombo(m_settingsNpp().wholeWord);
				f->addRow(qs(::tr(Text::MatchCase)), m_matchCase);
				f->addRow(qs(::tr(Text::WholeWord)), m_wholeWord);
				m_minLength = new QSpinBox;
				m_minLength->setRange(1, 1000);
				m_minLength->setSuffix(QLatin1Char(' ') + qs(::tr(Text::Characters)));
				f->addRow(qs(::tr(Text::MinimumLength)), m_minLength);
				m_maxMarkers = new QSpinBox;
				m_maxMarkers->setRange(0, 10000000);
				m_maxMarkers->setToolTip(qs(::tr(Text::NoLimit)));
				f->addRow(qs(::tr(Text::MaximumMarkers)), m_maxMarkers);
				m_wordAtCaret = new QCheckBox(qs(::tr(Text::WordAtCaret)));
				m_largeFiles = new QCheckBox(qs(::tr(Text::LargeFiles)));
				f->addRow(m_wordAtCaret);
				f->addRow(m_largeFiles);
				v->addLayout(f);
				auto* grid = new QGridLayout;
				header(grid);
				m_occurrences = new LayerRow(grid, 1, qs(::tr(Text::OccurrencesRow)));
				m_current = new LayerRow(grid, 2, qs(::tr(Text::CurrentRow)));
				v->addLayout(grid);
				v->addStretch();
				tabs->addTab(page, qs(::tr(Text::TabOccurrences)));
			}
			// Other marks
			{
				auto* page = new QWidget;
				auto* v = new QVBoxLayout(page);
				auto* grid = new QGridLayout;
				header(grid);
				m_history = new LayerRow(grid, 1, qs(::tr(Text::ChangeHistory)), false);
				m_bookmarks = new LayerRow(grid, 2, qs(::tr(Text::Bookmarks)));
				m_findMarks = new LayerRow(grid, 3, qs(::tr(Text::FindMarks)));
				m_tokens = new LayerRow(grid, 4, qs(::tr(Text::StyleTokens)), false);
				m_other = new LayerRow(grid, 5, qs(::tr(Text::OtherIndicators)));
				v->addLayout(grid);
				auto* colors = new QFormLayout;
				const Text historyNames[kHistoryStates] = { Text::HistoryModified, Text::HistorySaved, Text::HistoryReverted, Text::HistoryRevertedModified };
				for (int i = 0; i < kHistoryStates; ++i)
				{
					m_historyColors[i] = new ColorButton;
					colors->addRow(qs(::tr(Text::ChangeHistory)) + QStringLiteral(" - ") + qs(::tr(historyNames[i])), m_historyColors[i]);
				}
				for (int i = 0; i < kStyleTokens; ++i)
				{
					m_tokenColors[i] = new ColorButton;
					colors->addRow(qs(::tr(Text::StyleTokens)) + QStringLiteral(" %1").arg(i + 1), m_tokenColors[i]);
				}
				m_indicatorNumbers = new QLineEdit;
				m_indicatorNumbers->setPlaceholderText(qs(::tr(Text::IndicatorNumbersHint)));
				colors->addRow(qs(::tr(Text::IndicatorNumbers)), m_indicatorNumbers);
				v->addLayout(colors);
				v->addStretch();
				tabs->addTab(page, qs(::tr(Text::TabOtherMarks)));
			}
			// Caret line
			{
				auto* page = new QWidget;
				auto* v = new QVBoxLayout(page);
				auto* grid = new QGridLayout;
				header(grid);
				m_caret = new LayerRow(grid, 1, qs(::tr(Text::ShowCaretLine)));
				v->addLayout(grid);
				auto* f = new QFormLayout;
				m_thickness = new QSpinBox;
				m_thickness->setRange(1, 16);
				m_thickness->setSuffix(QStringLiteral(" px"));
				f->addRow(qs(::tr(Text::Thickness)), m_thickness);
				v->addLayout(f);
				v->addStretch();
				tabs->addTab(page, qs(::tr(Text::TabCaretLine)));
			}
			// Click and keys, hover
			{
				auto* page = new QWidget;
				auto* v = new QVBoxLayout(page);
				auto* f = new QFormLayout;
				m_moveCaret = new QCheckBox(qs(::tr(Text::MoveCaretOnClick)));
				m_centerClick = new QCheckBox(qs(::tr(Text::CenterOnClick)));
				m_flash = new QCheckBox(qs(::tr(Text::FlashLine)));
				m_flashDuration = new QSpinBox;
				m_flashDuration->setRange(100, 5000);
				m_flashDuration->setSuffix(QLatin1Char(' ') + qs(::tr(Text::Milliseconds)));
				m_flashColor = new ColorButton;
				m_scrollEmpty = new QCheckBox(qs(::tr(Text::ScrollOnEmptyClick)));
				f->addRow(m_moveCaret);
				f->addRow(m_centerClick);
				f->addRow(m_flash);
				f->addRow(qs(::tr(Text::Duration)), m_flashDuration);
				f->addRow(qs(::tr(Text::Color)), m_flashColor);
				f->addRow(m_scrollEmpty);
				v->addLayout(f);
				auto* jumpBox = new QGroupBox(qs(::tr(Text::JumpGroup)));
				auto* jl = new QVBoxLayout(jumpBox);
				m_wrap = new QCheckBox(qs(::tr(Text::WrapAround)));
				m_centerJump = new QCheckBox(qs(::tr(Text::CenterOnJump)));
				auto* shortcut = new QLabel(qs(::tr(Text::ShortcutNote)));
				shortcut->setWordWrap(true);
				jl->addWidget(m_wrap);
				jl->addWidget(m_centerJump);
				jl->addWidget(shortcut);
				v->addWidget(jumpBox);
				auto* hoverBox = new QGroupBox(qs(::tr(Text::HoverGroup)));
				auto* hf = new QFormLayout(hoverBox);
				m_preview = new QCheckBox(qs(::tr(Text::ShowPreview)));
				m_context = new QSpinBox;
				m_context->setRange(0, 20);
				m_context->setSuffix(QLatin1Char(' ') + qs(::tr(Text::AboveAndBelow)));
				auto* delayRow = new QHBoxLayout;
				m_delayAuto = new QCheckBox(qs(::tr(Text::Automatic)));
				m_delay = new QSpinBox;
				m_delay->setRange(0, 5000);
				m_delay->setSuffix(QLatin1Char(' ') + qs(::tr(Text::Milliseconds)));
				delayRow->addWidget(m_delayAuto);
				delayRow->addWidget(m_delay);
				delayRow->addStretch();
				connect(m_delayAuto, &QCheckBox::toggled, m_delay, [this](bool on) { m_delay->setEnabled(!on); });
				m_previewWidth = new QSpinBox;
				m_previewWidth->setRange(20, 100);
				m_previewWidth->setSuffix(QLatin1Char(' ') + qs(::tr(Text::PercentOfEditor)));
				hf->addRow(m_preview);
				hf->addRow(qs(::tr(Text::ContextLines)), m_context);
				hf->addRow(qs(::tr(Text::HoverDelay)), delayRow);
				hf->addRow(qs(::tr(Text::PreviewWidth)), m_previewWidth);
				v->addWidget(hoverBox);
				v->addStretch();
				tabs->addTab(page, qs(::tr(Text::TabNavigation)));
			}

			auto* buttons = new QDialogButtonBox;
			QPushButton* reset = buttons->addButton(qs(::tr(Text::ResetDefaults)), QDialogButtonBox::ResetRole);
			buttons->addButton(qs(::tr(Text::Ok)), QDialogButtonBox::AcceptRole);
			buttons->addButton(qs(::tr(Text::Cancel)), QDialogButtonBox::RejectRole);
			layout->addWidget(buttons);
			connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
			connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
			connect(reset, &QPushButton::clicked, this, [this] {
				Settings defaults;
				defaults.enabled = m_enabled->isChecked();
				toUi(defaults);
			});
			toUi(m_settings);
		}

		Settings settings() const
		{
			Settings s = m_settings;
			s.enabled = m_enabled->isChecked();
			s.language = static_cast<Language>(m_language->currentIndex());
			s.barWidth = { m_barAuto->isChecked(), m_barWidth->value() };
			s.minimumMarkerHeight = m_minHeight->value();
			s.backgroundColor = m_background->get();
			s.followSmartHighlighting = m_followSmart->isChecked();
			s.matchCase = static_cast<Choice>(m_matchCase->currentIndex());
			s.wholeWord = static_cast<Choice>(m_wholeWord->currentIndex());
			s.minimumLength = m_minLength->value();
			s.maximumMarkers = m_maxMarkers->value();
			s.useWordAtCaret = m_wordAtCaret->isChecked();
			s.markLargeFiles = m_largeFiles->isChecked();
			m_occurrences->get(s.occurrences);
			m_current->get(s.current);
			m_history->get(s.changeHistory);
			m_bookmarks->get(s.bookmarks);
			m_findMarks->get(s.findMarks);
			m_tokens->get(s.styleTokens);
			m_other->get(s.otherIndicators);
			for (int i = 0; i < kHistoryStates; ++i)
				s.historyColors[i] = m_historyColors[i]->get();
			for (int i = 0; i < kStyleTokens; ++i)
				s.tokenColors[i] = m_tokenColors[i]->get();
			s.otherIndicatorList = m_indicatorNumbers->text().toStdWString();
			m_caret->get(s.caretLine);
			s.caretLineThickness = m_thickness->value();
			s.moveCaretOnClick = m_moveCaret->isChecked();
			s.centerOnClick = m_centerClick->isChecked();
			s.flashLine = m_flash->isChecked();
			s.flashDuration = m_flashDuration->value();
			s.flashColor = m_flashColor->get();
			s.scrollOnEmptyClick = m_scrollEmpty->isChecked();
			s.wrapAround = m_wrap->isChecked();
			s.centerOnJump = m_centerJump->isChecked();
			s.previewEnabled = m_preview->isChecked();
			s.previewContextLines = m_context->value();
			s.previewDelay = { m_delayAuto->isChecked(), m_delay->value() };
			s.previewWidthPercent = m_previewWidth->value();
			s.clamp();
			return s;
		}

	private:
		const NppPreferences& m_settingsNpp() const { return plugin().preferences(); }

		QComboBox* choiceCombo(bool notepadValue)
		{
			auto* c = new QComboBox;
			c->addItems({ qs(::tr(notepadValue ? Text::LikeNotepadOn : Text::LikeNotepadOff)), qs(::tr(Text::On)), qs(::tr(Text::Off)) });
			return c;
		}

		void header(QGridLayout* grid)
		{
			grid->addWidget(new QLabel(qs(::tr(Text::ColumnPosition))), 0, 1);
			grid->addWidget(new QLabel(qs(::tr(Text::ColumnWidth))), 0, 2);
			grid->addWidget(new QLabel(qs(::tr(Text::ColumnColor))), 0, 3);
		}

		void toUi(const Settings& s)
		{
			m_enabled->setChecked(s.enabled);
			m_language->setCurrentIndex(static_cast<int>(s.language));
			m_barAuto->setChecked(s.barWidth.automatic);
			m_barWidth->setValue(s.barWidth.automatic ? 14 : s.barWidth.value);
			m_barWidth->setEnabled(!s.barWidth.automatic);
			m_minHeight->setValue(s.minimumMarkerHeight);
			m_background->set(s.backgroundColor);
			m_followSmart->setChecked(s.followSmartHighlighting);
			m_matchCase->setCurrentIndex(static_cast<int>(s.matchCase));
			m_wholeWord->setCurrentIndex(static_cast<int>(s.wholeWord));
			m_minLength->setValue(s.minimumLength);
			m_maxMarkers->setValue(s.maximumMarkers);
			m_wordAtCaret->setChecked(s.useWordAtCaret);
			m_largeFiles->setChecked(s.markLargeFiles);
			m_occurrences->set(s.occurrences);
			m_current->set(s.current);
			m_history->set(s.changeHistory);
			m_bookmarks->set(s.bookmarks);
			m_findMarks->set(s.findMarks);
			m_tokens->set(s.styleTokens);
			m_other->set(s.otherIndicators);
			for (int i = 0; i < kHistoryStates; ++i)
				m_historyColors[i]->set(s.historyColors[i]);
			for (int i = 0; i < kStyleTokens; ++i)
				m_tokenColors[i]->set(s.tokenColors[i]);
			m_indicatorNumbers->setText(qs(s.otherIndicatorList));
			m_caret->set(s.caretLine);
			m_thickness->setValue(s.caretLineThickness);
			m_moveCaret->setChecked(s.moveCaretOnClick);
			m_centerClick->setChecked(s.centerOnClick);
			m_flash->setChecked(s.flashLine);
			m_flashDuration->setValue(s.flashDuration);
			m_flashColor->set(s.flashColor);
			m_scrollEmpty->setChecked(s.scrollOnEmptyClick);
			m_wrap->setChecked(s.wrapAround);
			m_centerJump->setChecked(s.centerOnJump);
			m_preview->setChecked(s.previewEnabled);
			m_context->setValue(s.previewContextLines);
			m_delayAuto->setChecked(s.previewDelay.automatic);
			m_delay->setValue(s.previewDelay.automatic ? 400 : s.previewDelay.value);
			m_delay->setEnabled(!s.previewDelay.automatic);
			m_previewWidth->setValue(s.previewWidthPercent);
		}

		Settings m_settings;
		QCheckBox *m_enabled, *m_barAuto, *m_followSmart, *m_wordAtCaret, *m_largeFiles, *m_moveCaret, *m_centerClick, *m_flash, *m_scrollEmpty, *m_wrap, *m_centerJump,
			*m_preview, *m_delayAuto;
		QComboBox *m_language, *m_matchCase, *m_wholeWord;
		QSpinBox *m_barWidth, *m_minHeight, *m_minLength, *m_maxMarkers, *m_thickness, *m_flashDuration, *m_context, *m_delay, *m_previewWidth;
		ColorButton *m_background, *m_flashColor;
		ColorButton* m_historyColors[kHistoryStates];
		ColorButton* m_tokenColors[kStyleTokens];
		QLineEdit* m_indicatorNumbers;
		LayerRow *m_occurrences, *m_current, *m_history, *m_bookmarks, *m_findMarks, *m_tokens, *m_other, *m_caret;
	};

	void Plugin::openSettings()
	{
		if (!m_started)
			return;
		m_preferences = NppPreferences::load(host().data()._nppHandle); // pick up saved Notepad++ changes
		SettingsDialog dialog(m_settings);
		if (dialog.exec() == QDialog::Accepted)
			applySettings(dialog.settings());
		else
			applyLanguage();
	}

	// ---------------------------------------------------------------------------
	// The menu

	struct Init
	{
		Init()
		{
			Plugin& p = plugin();
			// Notepad++ asks for the menu before NPPN_READY: English names here, as the language is not known yet
			const struct
			{
				Command command;
				Text text;
				PFUNCPLUGINCMD function;
			} items[] = {
				{ CommandToggle, Text::MenuShowMarkers, [] { plugin().toggleMarkers(); } },
				{ CommandSettings, Text::MenuSettings, [] { plugin().openSettings(); } },
				{ CommandSeparator1, Text::Count, nullptr },
				{ CommandNext, Text::MenuNext, [] { plugin().jump(true); } },
				{ CommandPrevious, Text::MenuPrevious, [] { plugin().jump(false); } },
				{ CommandSeparator2, Text::Count, nullptr },
				{ CommandAbout, Text::MenuAbout, [] { plugin().showAbout(); } },
			};
			for (const auto& item : items)
			{
				FuncItem& target = p.m_commands[item.command];
				nplx::setItemName(target, item.function ? qs(::tr(item.text)).toStdString().c_str() : "");
				target._pFunc = item.function;
				target._pShKey = nullptr;
			}
			p.m_commands[CommandToggle]._init2Check = true;
		}
	} init;

	void notify(SCNotification* n) { plugin().notify(n); }
	LRESULT message(UINT, WPARAM, LPARAM) { return TRUE; }
}

NPLX_PLUGIN_ENTRY_POINTS("ScrollMarks", plugin().m_commands, CommandCount, notify, message)
