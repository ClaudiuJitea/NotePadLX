// Location Navigate for NotePadLX: a Qt rewrite of the Notepad++ plugin "Location Navigate" 0.4.8.1 by Austin Young
// (https://sourceforge.net/projects/locationnav/).
//
// Copyright (C) 2026 the NotePadLX authors; the original is Copyright Austin Young <pattazl@gmail.com>.
//
// This program is free software; you can redistribute it and/or modify it under the terms of the GNU General Public
// License as published by the Free Software Foundation; either version 2 of the License, or (at your option) any later
// version.
//
// This program is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied
// warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the GNU General Public License for more details.
//
// You should have received a copy of the GNU General Public License along with this program; if not, write to the Free
// Software Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
//
// What it does, as the original:
//  - the caret position is recorded when it moves further than Offset characters from the last record, or to another
//    file; at most Limit records are kept (the oldest go first). Jumping back (Ctrl+-) and forward (Ctrl+Shift+-) goes
//    through them, opening a closed file again; a new record after jumping back drops the records after it, unless
//    "Always record" is on;
//  - records follow the text as it changes; a record whose text is deleted goes; the record where text was changed is
//    marked '!' and Ctrl+Alt+Z / Ctrl+Alt+Y jump between those only; "In Current File" keeps jumps in the current file;
//  - "Mark Changed Line" marks each line changed since opening with the mark colour, and with the save colour once saved;
//  - the panel (Show List and Option) lists the records, as "!|=,position,file", and holds the options;
//  - "Save record when App exit" keeps the records for the next session.
// The original's worker thread is not needed here: everything runs on the GUI thread.

#include <QCheckBox>
#include <QColorDialog>
#include <QComboBox>
#include <QCoreApplication>
#include <QFile>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QListWidget>
#include <QPointer>
#include <QPushButton>
#include <QSpinBox>
#include <QTextStream>
#include <QTimer>
#include <QVBoxLayout>
#include <QWidget>

#include <cstdlib>
#include <deque>
#include <string>

#include "NplxPluginKit.h"
#include "PluginDockingQt.h"

namespace
{
	using nplx::host;
	using Pos = Sci_Position;

	const char* const TITLE = "Location Navigate";
	const char* const SECTION = "Setting";
	constexpr int DefaultColor = 0x86c2ff, DefaultSaveColor = 0xb5ffb5; // BGR

	enum MarkType
	{
		MarkHighLight, MarkUnderLine, MarkRect, MarkRoundrect, MarkCircle, MarkTriangle, MarkArrow, MarkBookmark, MarkArrows, MarkTypeCount
	};
	const char* const markTypeNames[MarkTypeCount] = { "highlight", "underline", "rect", "roundrect", "circle", "triangle", "arrow", "bookmark", "arrows" };
	const int markSymbols[MarkTypeCount] = { SC_MARK_BACKGROUND, SC_MARK_UNDERLINE, SC_MARK_LEFTRECT, SC_MARK_ROUNDRECT, SC_MARK_CIRCLE,
		SC_MARK_SHORTARROW, SC_MARK_ARROW, SC_MARK_BOOKMARK, SC_MARK_ARROWS };

	struct Location
	{
		Pos position = 0;
		UINT_PTR bufferId = 0; // 0: not open (a record of the last session, or of a closed file)
		std::string path;
		bool changed = false;
	};

	// options
	int maxOffset = 100, maxList = 50, markType = MarkRect, markColor = DefaultColor, saveColor = DefaultSaveColor;
	bool autoClean = false, alwaysRecord = false, saveRecord = false, inCurr = false, autoRecord = true, needMark = true;

	// state
	std::deque<Location> g_list;
	long g_index = -1;      // the current record
	Pos g_prevPos = -1;     // the caret at the last check; -1: check a new file
	bool g_jumping = false; // a jump moves the caret: not a new record
	bool g_pageActive = false;
	bool g_deleted = false; // a record went with deleted text: the next record is a changed one
	bool g_opening = false;
	bool g_ready = false;
	UINT_PTR g_buffer = 0;
	std::string g_path;
	int g_markChanged = -1, g_markSaved = -1; // markers from the host

	nplx::Settings& ini()
	{
		static nplx::Settings s("LocationNavigate.ini");
		return s;
	}

	std::string recordsPath() { return host().pluginsConfigDir() + "/LocationNavigate.records"; }

	void refreshPanel();

	// ---- recording
	void addData(Location loc)
	{
		if (g_index != static_cast<long>(g_list.size()) - 1 && !alwaysRecord && !g_pageActive)
			while (static_cast<long>(g_list.size()) - 1 > g_index && !g_list.empty())
				g_list.pop_back(); // a new way from an earlier record: the records after it go
		g_pageActive = false;
		if (!g_list.empty() && g_list.back().bufferId == loc.bufferId && std::llabs(g_list.back().position - loc.position) < maxOffset)
			return;
		g_list.push_back(std::move(loc));
		while (static_cast<int>(g_list.size()) > maxList)
			g_list.pop_front();
		g_index = static_cast<long>(g_list.size()) - 1;
	}

	void record(bool manual = false)
	{
		if (!autoRecord && !manual)
			return;
		const Pos pos = host().sci(SCI_GETCURRENTPOS);
		if (pos == g_prevPos && !manual)
			return;
		if (g_jumping && !manual)
			return; // the caret is at the record jumped to
		Pos last = g_prevPos;
		if (!g_list.empty() && g_index >= 0 && g_index < static_cast<long>(g_list.size()) && g_list[g_index].bufferId == g_buffer)
			last = g_list[g_index].position;
		if (manual || std::llabs(last - pos) > maxOffset || g_prevPos == -1)
		{
			addData({ pos, g_buffer, g_path, g_deleted });
			g_deleted = false;
			refreshPanel();
		}
		g_prevPos = pos;
	}

	// text inserted (length > 0) or deleted (length < 0) at pos of the current file
	void modified(Pos pos, Pos length)
	{
		bool removed = false;
		for (auto it = g_list.begin(); it != g_list.end();)
		{
			if (it->bufferId == g_buffer)
			{
				if (length > 0)
				{
					if (it->position > pos)
						it->position += length;
				}
				else
				{
					const Pos end = pos - length;
					if (it->position > pos && it->position < end)
					{
						const long i = static_cast<long>(it - g_list.begin());
						it = g_list.erase(it);
						if (g_index >= i)
							g_index = std::max(0L, g_index - 1);
						removed = true;
						continue;
					}
					if (it->position >= end)
						it->position += length;
				}
			}
			++it;
		}
		if (g_list.empty())
			g_index = -1;
		if (removed)
			g_deleted = true;
		else if (!g_list.empty())
			g_list.back().changed = true;
		refreshPanel();
	}

	// ---- jumping
	void jumpTo(long index)
	{
		if (index < 0 || index >= static_cast<long>(g_list.size()))
			return;
		g_index = index;
		const Location loc = g_list[index];
		g_jumping = true;
		bool there = loc.bufferId == g_buffer;
		if (!there)
		{
			if (loc.bufferId && host().npp(NPPM_GETPOSFROMBUFFERID, loc.bufferId, 0) != -1)
				there = host().npp(NPPM_SWITCHTOFILE_UTF8, 0, reinterpret_cast<LPARAM>(loc.path.c_str())) != 0;
			if (!there)
				there = host().npp(NPPM_DOOPEN_UTF8, 0, reinterpret_cast<LPARAM>(loc.path.c_str())) != 0;
		}
		if (there)
		{
			// in the middle of the screen when it was off it
			const Pos first = host().sci(SCI_GETFIRSTVISIBLELINE);
			const Pos target = host().sci(SCI_VISIBLEFROMDOCLINE, host().sci(SCI_LINEFROMPOSITION, loc.position));
			const Pos screen = host().sci(SCI_LINESONSCREEN);
			Pos scroll = 0;
			if (target < first)
				scroll = -screen / 2;
			else if (target > first + screen)
				scroll = screen / 2;
			host().sci(SCI_GOTOPOS, loc.position);
			host().sci(SCI_LINESCROLL, 0, scroll);
			host().sci(SCI_SCROLLCARET);
		}
		// once the moves are through: the caret is the record's
		QTimer::singleShot(0, qApp, [] {
			g_jumping = false;
			g_prevPos = host().sci(SCI_GETCURRENTPOS);
		});
		refreshPanel();
	}

	bool sameFileOtherPlace(long i)
	{
		return g_list[i].path == g_path && (g_index < 0 || g_index >= static_cast<long>(g_list.size()) || g_list[i].position != g_list[g_index].position);
	}

	void previousLocation()
	{
		if (g_index <= 0)
			return;
		long i = g_index - 1;
		if (inCurr)
			for (i = g_index - 1; i >= 0 && !sameFileOtherPlace(i); --i)
				;
		if (i >= 0)
			jumpTo(i);
	}

	void nextLocation()
	{
		const long last = static_cast<long>(g_list.size()) - 1;
		if (g_index >= last)
			return;
		long i = g_index + 1;
		if (inCurr)
			for (i = g_index + 1; i <= last && !sameFileOtherPlace(i); ++i)
				;
		if (i <= last)
			jumpTo(i);
	}

	void changedLocation(int step)
	{
		const long last = static_cast<long>(g_list.size()) - 1;
		for (long i = std::min(g_index, last) + step; i >= 0 && i <= last; i += step)
			if (g_list[i].changed && (!inCurr || sameFileOtherPlace(i)))
			{
				jumpTo(i);
				return;
			}
	}
	void previousChanged() { changedLocation(-1); }
	void nextChanged() { changedLocation(1); }

	void clearAll()
	{
		g_list.clear();
		g_index = -1;
		g_prevPos = -1;
		refreshPanel();
	}

	// ---- marks

	void initMarks()
	{
		if (g_markChanged < 0)
		{
			int first = -1;
			if (host().npp(NPPM_ALLOCATEMARKER, 2, reinterpret_cast<LPARAM>(&first)) && first >= 0)
			{
				g_markChanged = first;
				g_markSaved = first + 1;
			}
		}
		if (g_markChanged < 0)
			return;
		const int symbol = markSymbols[std::clamp(markType, 0, MarkTypeCount - 1)];
		for (NppHandle v : { host().data()._scintillaMainHandle, host().data()._scintillaSecondHandle })
		{
			for (int m : { g_markChanged, g_markSaved })
			{
				host().sciOn(v, SCI_MARKERDEFINE, m, needMark ? symbol : SC_MARK_EMPTY);
				const int colour = m == g_markChanged ? markColor : saveColor;
				host().sciOn(v, SCI_MARKERSETBACK, m, colour);
				host().sciOn(v, SCI_MARKERSETFORE, m, colour);
			}
			// the symbol margin shows them
			const LRESULT mask = host().sciOn(v, SCI_GETMARGINMASKN, 1);
			host().sciOn(v, SCI_SETMARGINMASKN, 1, mask | (1 << g_markChanged) | (1 << g_markSaved));
		}
	}

	void markLines(Pos fromLine, Pos lines)
	{
		if (!needMark || g_markChanged < 0)
			return;
		for (Pos line = fromLine; line <= fromLine + lines; ++line)
		{
			const int state = static_cast<int>(host().sci(SCI_MARKERGET, line));
			if (state & (1 << g_markChanged))
				continue;
			host().sci(SCI_MARKERDELETE, line, g_markSaved);
			host().sci(SCI_MARKERADD, line, g_markChanged);
		}
	}

	// saved: the changed lines show the save colour
	void markSaved()
	{
		if (g_markChanged < 0)
			return;
		Pos line = -1;
		while ((line = host().sci(SCI_MARKERNEXT, line + 1, 1 << g_markChanged)) >= 0)
		{
			host().sci(SCI_MARKERDELETE, line, g_markChanged);
			host().sci(SCI_MARKERADD, line, g_markSaved);
		}
	}

	// ---- settings
	void loadSettings()
	{
		ini().load();
		maxOffset = std::clamp(ini().getInt(SECTION, "MaxOffset", 100), 2, 5000);
		maxList = std::clamp(ini().getInt(SECTION, "MaxList", 50), 5, 300);
		autoClean = ini().getBool(SECTION, "AutoClean", false);
		alwaysRecord = ini().getBool(SECTION, "AlwaysRecord", false);
		saveRecord = ini().getBool(SECTION, "SaveRecord", false);
		inCurr = ini().getBool(SECTION, "InCurr", false);
		autoRecord = ini().getBool(SECTION, "AutoRecord", true);
		needMark = ini().getBool(SECTION, "NeedMark", true);
		markType = std::clamp(ini().getInt(SECTION, "ByBookMark", MarkRect), 0, MarkTypeCount - 1);
		markColor = ini().getInt(SECTION, "MarkColor", DefaultColor);
		saveColor = ini().getInt(SECTION, "SaveColor", DefaultSaveColor);
	}

	void saveSettings()
	{
		ini().setInt(SECTION, "MaxOffset", maxOffset);
		ini().setInt(SECTION, "MaxList", maxList);
		ini().setBool(SECTION, "AutoClean", autoClean);
		ini().setBool(SECTION, "AlwaysRecord", alwaysRecord);
		ini().setBool(SECTION, "SaveRecord", saveRecord);
		ini().setBool(SECTION, "InCurr", inCurr);
		ini().setBool(SECTION, "AutoRecord", autoRecord);
		ini().setBool(SECTION, "NeedMark", needMark);
		ini().setInt(SECTION, "ByBookMark", markType);
		ini().setInt(SECTION, "MarkColor", markColor);
		ini().setInt(SECTION, "SaveColor", saveColor);
		ini().save();
	}

	void loadRecords()
	{
		QFile f(QString::fromStdString(recordsPath()));
		if (!saveRecord || !f.open(QIODevice::ReadOnly | QIODevice::Text))
			return;
		QTextStream in(&f);
		while (!in.atEnd())
		{
			const QString line = in.readLine();
			const QStringList parts = line.split(QLatin1Char(','));
			if (parts.size() < 3)
				continue;
			Location loc;
			loc.changed = parts[0] == QLatin1String("!");
			loc.position = parts[1].toLongLong();
			loc.path = line.section(QLatin1Char(','), 2).toStdString();
			g_list.push_back(loc);
		}
		g_index = static_cast<long>(g_list.size()) - 1;
	}

	void saveRecords()
	{
		QFile f(QString::fromStdString(recordsPath()));
		if (!saveRecord)
		{
			f.remove();
			return;
		}
		if (!f.open(QIODevice::WriteOnly | QIODevice::Text | QIODevice::Truncate))
			return;
		QTextStream out(&f);
		for (const Location& loc : g_list)
			if (loc.path.find('/') != std::string::npos) // a file that can open again
				out << (loc.changed ? "!" : "=") << ',' << loc.position << ',' << QString::fromStdString(loc.path) << '\n';
	}

	// ---- the menu
	enum
	{
		CmdPrevious, CmdNext, CmdPrevChanged, CmdNextChanged, CmdShow, CmdSep0, CmdAuto, CmdManual, CmdClear, CmdInCurr, CmdMark, CmdSep1, CmdUpdate,
		CmdAbout, CmdCount
	};
	FuncItem funcItem[CmdCount];

	void syncMenu()
	{
		host().setMenuCheck(funcItem[CmdAuto], autoRecord);
		host().setMenuCheck(funcItem[CmdInCurr], inCurr);
		host().setMenuCheck(funcItem[CmdMark], needMark);
	}

	// ---- the panel
	class Panel : public QWidget
	{
	public:
		Panel()
		{
			setObjectName(QStringLiteral("LocationNavigate"));
			auto* layout = new QVBoxLayout(this);
			_list = new QListWidget;
			_list->setObjectName(QStringLiteral("locations"));
			layout->addWidget(_list, 1);
			connect(_list, &QListWidget::itemDoubleClicked, this, [this] { jumpTo(_list->currentRow()); });

			auto* grid = new QGridLayout;
			layout->addLayout(grid);
			auto* go = new QPushButton(QStringLiteral("&Go"));
			go->setObjectName(QStringLiteral("go"));
			connect(go, &QPushButton::clicked, this, [this] { jumpTo(_list->currentRow()); });
			_mark = toggle(QStringLiteral("&Mark"), QStringLiteral("mark"), &needMark, true);
			_inCurr = toggle(QStringLiteral("&In Curr"), QStringLiteral("inCurr"), &inCurr, true);
			grid->addWidget(go, 0, 0);
			grid->addWidget(_mark, 1, 0);
			grid->addWidget(_inCurr, 2, 0);

			_offset = spin(2, 5000, &maxOffset, QStringLiteral("offset"));
			_limit = spin(5, 300, &maxList, QStringLiteral("limit"));
			grid->addWidget(new QLabel(QStringLiteral("Offset (2-5000)")), 0, 1);
			grid->addWidget(_offset, 0, 2);
			grid->addWidget(new QLabel(QStringLiteral("Limit (5-300)")), 1, 1);
			grid->addWidget(_limit, 1, 2);

			_saveRecord = toggle(QStringLiteral("Save record when App exit"), QStringLiteral("saveRecord"), &saveRecord, false);
			_autoClean = toggle(QStringLiteral("Auto clear when close"), QStringLiteral("autoClean"), &autoClean, false);
			_always = toggle(QStringLiteral("Always record"), QStringLiteral("alwaysRecord"), &alwaysRecord, false);
			grid->addWidget(_saveRecord, 2, 1, 1, 2);
			grid->addWidget(_autoClean, 3, 1, 1, 2);
			grid->addWidget(_always, 4, 1, 1, 2);

			_type = new QComboBox;
			_type->setObjectName(QStringLiteral("markType"));
			for (const char* name : markTypeNames)
				_type->addItem(QString::fromLatin1(name));
			connect(_type, &QComboBox::activated, this, [](int i) {
				markType = i;
				changed();
			});
			_markColor = colourButton(QStringLiteral("Mark Color"), &markColor);
			_saveColor = colourButton(QStringLiteral("Save Color"), &saveColor);
			grid->addWidget(_type, 0, 3);
			grid->addWidget(_markColor, 1, 3);
			grid->addWidget(_saveColor, 2, 3);
			auto* clear = new QPushButton(QStringLiteral("ClearAll"));
			clear->setObjectName(QStringLiteral("clearAll"));
			connect(clear, &QPushButton::clicked, this, clearAll);
			grid->addWidget(clear, 4, 3);
			auto* hint = new QLabel(QStringLiteral("If the position changes more than Offset, it is recorded.\nPast Limit records, the oldest goes."));
			hint->setWordWrap(true);
			layout->addWidget(hint);
			refreshOptions();
		}

		void refreshList()
		{
			QSignalBlocker block(_list);
			_list->clear();
			for (const Location& loc : g_list)
				_list->addItem(QStringLiteral("%1,%2,%3").arg(loc.changed ? QLatin1Char('!') : QLatin1Char('=')).arg(loc.position + 1).arg(QString::fromStdString(loc.path)));
			if (g_index >= 0 && g_index < _list->count())
				_list->setCurrentRow(static_cast<int>(g_index));
		}

		void refreshOptions()
		{
			QSignalBlocker b1(_offset), b2(_limit);
			_offset->setValue(maxOffset);
			_limit->setValue(maxList);
			for (auto [box, value] : { std::pair{ _mark, needMark }, { _inCurr, inCurr }, { _saveRecord, saveRecord }, { _autoClean, autoClean }, { _always, alwaysRecord } })
			{
				QSignalBlocker b(box);
				box->setChecked(value);
			}
			_type->setCurrentIndex(markType);
			paint(_markColor, markColor);
			paint(_saveColor, saveColor);
		}

	private:
		static void changed()
		{
			saveSettings();
			initMarks();
			syncMenu();
		}

		QAbstractButton* toggle(const QString& text, const QString& name, bool* value, bool pushLike)
		{
			QAbstractButton* b = pushLike ? static_cast<QAbstractButton*>(new QPushButton(text)) : new QCheckBox(text);
			b->setObjectName(name);
			b->setCheckable(true);
			connect(b, &QAbstractButton::toggled, this, [value](bool on) {
				*value = on;
				changed();
				refreshPanel();
			});
			return b;
		}

		QSpinBox* spin(int lo, int hi, int* value, const QString& name)
		{
			auto* s = new QSpinBox;
			s->setObjectName(name);
			s->setRange(lo, hi);
			connect(s, &QSpinBox::valueChanged, this, [value](int v) {
				*value = v;
				saveSettings();
			});
			return s;
		}

		QPushButton* colourButton(const QString& text, int* value)
		{
			auto* b = new QPushButton(text);
			connect(b, &QPushButton::clicked, this, [this, b, value] {
				const QColor c = QColorDialog::getColor(QColor(*value & 0xff, (*value >> 8) & 0xff, (*value >> 16) & 0xff), this, b->text());
				if (!c.isValid())
					return;
				*value = c.red() | (c.green() << 8) | (c.blue() << 16);
				paint(b, *value);
				changed();
			});
			return b;
		}

		static void paint(QPushButton* b, int bgr)
		{
			b->setStyleSheet(QStringLiteral("background-color: rgb(%1,%2,%3); color: black;").arg(bgr & 0xff).arg((bgr >> 8) & 0xff).arg((bgr >> 16) & 0xff));
		}

		QListWidget* _list;
		QAbstractButton *_mark, *_inCurr, *_saveRecord, *_autoClean, *_always;
		QSpinBox *_offset, *_limit;
		QComboBox* _type;
		QPushButton *_markColor, *_saveColor;
	};

	QPointer<Panel> g_panel;

	void refreshPanel()
	{
		if (g_panel)
			g_panel->refreshList();
	}

	void showPanel()
	{
		if (!g_panel)
		{
			g_panel = new Panel;
			static DockedWidgetData data;
			data.hClient = g_panel;
			data.pszName = TITLE;
			data.dlgID = CmdShow;
			data.uMask = DWS_DF_CONT_BOTTOM;
			data.pszModuleName = "LocationNavigate.so";
			host().npp(NPPM_DMMREGASDCKDLG, 0, reinterpret_cast<LPARAM>(&data));
		}
		host().npp(NPPM_DMMSHOW, 0, reinterpret_cast<LPARAM>(g_panel.data()));
		g_panel->refreshList();
	}

	void refreshAll()
	{
		saveSettings();
		syncMenu();
		if (g_panel)
			g_panel->refreshOptions();
	}

	void toggleAuto()
	{
		autoRecord = !autoRecord;
		refreshAll();
	}
	void manualRecord() { record(true); }
	void toggleInCurr()
	{
		inCurr = !inCurr;
		refreshAll();
	}
	void toggleMark()
	{
		needMark = !needMark;
		initMarks();
		refreshAll();
	}
	void checkUpdate() { nplx::openUrl("https://sourceforge.net/projects/locationnav/files"); }
	void about()
	{
		nplx::showAbout(NPLX_PORT_INFO, "You can use Ctrl+ - jump to previous cursor position\nYou can use Ctrl+Shift+ - jump to next cursor position\nYou can use Ctrl+Alt+ Z jump to previous changed position\nYou can use Ctrl+Alt+ Y jump to next changed position\n'Auto clear when close'- Will remove the file's record when file closed.\n'Always record'- Will always record the position even after you jumped.\n'Save record when App exit'- Record data when application exit and it will be loaded in next run\n'In Curr'- If checked, navigate only in current file\n'Mark'- If checked, modified line will be marked by bookmark or color\n'Mark Color/Save Color'- you could mark with different symbol.\nVersion: 0.4.8.1   Author: Austin Young<pattazl@gmail.com>\n.: a Qt rewrite.");
	}

	ShortcutKey skPrev{ true, false, false, VK_OEM_MINUS }, skNext{ true, false, true, VK_OEM_MINUS }, skPrevChg{ true, true, false, 'Z' },
		skNextChg{ true, true, false, 'Y' }, skShow{ true, true, true, VK_OEM_MINUS }, skAuto{ true, true, false, VK_F9 }, skManual{ false, false, false, VK_F9 },
		skClear{ true, true, true, VK_F9 }, skInCurr{ false, true, false, VK_OEM_MINUS }, skMark{ true, true, false, 'M' };

	struct Init
	{
		Init()
		{
			struct Item
			{
				const char* name;
				PFUNCPLUGINCMD fn;
				ShortcutKey* key;
			};
			const Item items[CmdCount] = { { "Previous Location", previousLocation, &skPrev }, { "Next Location", nextLocation, &skNext },
				{ "Previous Changed", previousChanged, &skPrevChg }, { "Next Changed", nextChanged, &skNextChg }, { "Show List and Option", showPanel, &skShow },
				{ "-SEPARATOR-", nullptr, nullptr }, { "Auto Record", toggleAuto, &skAuto }, { "Manual Record", manualRecord, &skManual },
				{ "Clear All Records", clearAll, &skClear }, { "In Current File", toggleInCurr, &skInCurr }, { "Mark Changed Line", toggleMark, &skMark },
				{ "-SEPARATOR-", nullptr, nullptr }, { "Check for update", checkUpdate, nullptr }, { "About Location Navigate", about, nullptr } };
			for (int i = 0; i < CmdCount; ++i)
			{
				nplx::setItemName(funcItem[i], items[i].fn ? items[i].name : "");
				funcItem[i]._pFunc = items[i].fn;
				funcItem[i]._pShKey = items[i].key;
			}
		}
	} init;

	bool fromCurrentView(const SCNotification* n) { return n->nmhdr.hwndFrom == static_cast<void*>(host().currentView()); }

	void activated(UINT_PTR buffer)
	{
		g_buffer = buffer;
		g_path = host().pathOfBuffer(buffer);
		for (Location& loc : g_list)
			if (loc.bufferId == 0 && loc.path == g_path)
				loc.bufferId = buffer;
		if (!g_ready)
			return;
		if (!g_jumping)
		{
			g_pageActive = true;
			g_prevPos = -1;
			record();
		}
		else
			g_pageActive = false;
	}

	void closed(UINT_PTR buffer)
	{
		const std::string path = host().pathOfBuffer(buffer);
		const bool untitled = path.find('/') == std::string::npos;
		for (auto it = g_list.begin(); it != g_list.end();)
		{
			if (it->bufferId == buffer)
			{
				if (autoClean || untitled)
				{
					const long i = static_cast<long>(it - g_list.begin());
					it = g_list.erase(it);
					if (g_index >= i)
						g_index = std::max(0L, g_index - 1);
					continue;
				}
				it->bufferId = 0; // opened again by its path
			}
			++it;
		}
		if (g_list.empty())
			g_index = -1;
		refreshPanel();
	}

	void notify(SCNotification* n)
	{
		switch (n->nmhdr.code)
		{
			case NPPN_READY:
				loadSettings();
				loadRecords();
				syncMenu();
				initMarks();
				g_ready = true;
				activated(static_cast<UINT_PTR>(host().npp(NPPM_GETCURRENTBUFFERID)));
				break;
			case NPPN_SHUTDOWN:
				saveRecords();
				break;
			case NPPN_FILEBEFOREOPEN:
			case NPPN_FILEBEFORELOAD:
				g_opening = true;
				break;
			case NPPN_FILEOPENED:
				g_opening = false;
				break;
			case NPPN_FILEBEFORECLOSE:
				closed(n->nmhdr.idFrom);
				break;
			case NPPN_FILESAVED:
				if (n->nmhdr.idFrom == g_buffer)
				{
					const std::string path = host().pathOfBuffer(g_buffer);
					for (Location& loc : g_list)
						if (loc.bufferId == g_buffer)
							loc.path = path; // saved under a new name
					g_path = path;
					refreshPanel();
				}
				break;
			case NPPN_BUFFERACTIVATED:
				activated(n->nmhdr.idFrom);
				break;
			case SCN_UPDATEUI:
				if (g_ready && (n->updated & SC_UPDATE_SELECTION) && fromCurrentView(n))
					record();
				break;
			case SCN_MODIFIED:
			{
				if (!g_ready || g_opening || !fromCurrentView(n) || !(n->modificationType & (SC_MOD_INSERTTEXT | SC_MOD_DELETETEXT)))
					break;
				const bool insert = n->modificationType & SC_MOD_INSERTTEXT;
				if (!g_list.empty())
					modified(n->position, insert ? n->length : -n->length);
				// changes the user makes (not a reload, or a plugin working without undo)
				if (needMark && host().sci(SCI_GETUNDOCOLLECTION))
				{
					if (n->modificationType & SC_PERFORMED_UNDO)
					{
						// back where it was opened or saved: nothing is changed
						if ((n->modificationType & SC_LASTSTEPINUNDOREDO) && !host().sci(SCI_GETMODIFY) && g_markChanged >= 0)
							host().sci(SCI_MARKERDELETEALL, g_markChanged);
					}
					else
						markLines(host().sci(SCI_LINEFROMPOSITION, n->position), insert ? n->linesAdded : 0);
				}
				break;
			}
			case SCN_SAVEPOINTREACHED:
				if (needMark && !g_opening && fromCurrentView(n))
					markSaved();
				break;
			default:
				break;
		}
	}

	LRESULT message(UINT, WPARAM, LPARAM) { return TRUE; }
}

// for the tests: the markers in use
NPLX_PLUGIN_EXPORT int nplxLocationNavigateMarker(int saved) { return saved ? g_markSaved : g_markChanged; }

NPLX_PLUGIN_ENTRY_POINTS(TITLE, funcItem, CmdCount, notify, message)
