// This file is part of BetterMultiSelection, ported to NotePadLX (Linux).
//
// Copyright (C)2017 Justin Dailey <dail8859@yahoo.com>
//
// BetterMultiSelection is free software; you can redistribute it and/or
// modify it under the terms of the GNU General Public License
// as published by the Free Software Foundation; either
// version 2 of the License, or (at your option) any later version.
//
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
// GNU General Public License for more details.
//
// NPLX: the editing logic (EditSelections, uniquify, the multi-cursor copy and paste) is upstream's. The Win32
// keyboard hook (SetWindowsHookEx) became an application event filter that sees the key before NotePadLX's
// shortcuts (ShortcutOverride) and the editor; the Win32 clipboard became QClipboard with the same
// "MSDEVColumnSelect" / "BMSMultiSelect" formats Scintilla uses; the About dialog is a message box.

#include <QApplication>
#include <QClipboard>
#include <QKeyEvent>
#include <QMimeData>
#include <QWidget>

#include <algorithm>
#include <sstream>
#include <string>
#include <vector>

#include "NplxPluginKit.h"

#define VERSION_TEXT "1.5"

namespace
{
	bool enabled = false;
	bool hasFocus = true;
	NppHandle view = nullptr; // the Scintilla view that has the focus

	const QString cfColumnSelect = QStringLiteral("MSDEVColumnSelect");
	const QString cfMultiSelect = QStringLiteral("BMSMultiSelect");

	sptr_t call(unsigned int message, uptr_t w = 0, sptr_t l = 0)
	{
		return nplx::host().sciOn(view, message, w, l);
	}

	struct Selection
	{
		Sci_Position caret;
		Sci_Position anchor;

		Selection(Sci_Position caret, Sci_Position anchor) : caret(caret), anchor(anchor) {}

		Sci_Position start() const { return std::min(caret, anchor); }
		Sci_Position end() const { return std::max(caret, anchor); }
		Sci_Position length() const { return end() - start(); }
		void set(Sci_Position pos) { anchor = caret = pos; }
		void offset(Sci_Position offset) { anchor += offset; caret += offset; }
	};

	std::vector<Selection> GetSelections()
	{
		std::vector<Selection> selections;
		const int num = static_cast<int>(call(SCI_GETSELECTIONS));
		for (int i = 0; i < num; ++i)
			selections.emplace_back(call(SCI_GETSELECTIONNCARET, i), call(SCI_GETSELECTIONNANCHOR, i));
		return selections;
	}

	void SetSelections(const std::vector<Selection>& selections)
	{
		for (size_t i = 0; i < selections.size(); ++i)
		{
			if (i == 0)
				call(SCI_SETSELECTION, selections[i].caret, selections[i].anchor);
			else
				call(SCI_ADDSELECTION, selections[i].caret, selections[i].anchor);
		}
	}

	template<typename It>
	It uniquify(It begin, It const end)
	{
		std::vector<It> v;
		v.reserve(static_cast<size_t>(std::distance(begin, end)));

		for (It i = begin; i != end; ++i)
			v.push_back(i);

		std::sort(v.begin(), v.end(), [](const auto& lhs, const auto& rhs) {
			return (*lhs).start() < (*rhs).start() || (!((*rhs).start() < (*lhs).start()) && (*lhs).end() < (*rhs).end());
		});

		v.erase(std::unique(v.begin(), v.end(), [](const auto& lhs, const auto& rhs) {
			return (*lhs).start() == (*rhs).start() && (*lhs).end() == (*rhs).end();
		}), v.end());

		std::sort(v.begin(), v.end());

		size_t j = 0;
		for (It i = begin; i != end && j != v.size(); ++i)
		{
			if (i == v[j])
			{
				using std::iter_swap;
				iter_swap(i, begin);
				++j;
				++begin;
			}
		}
		return begin;
	}

	// Create a closure that simply calls a SCI_XXX message
	auto SimpleEdit(unsigned int message)
	{
		return [message](Selection& selection) {
			call(SCI_SETSELECTION, selection.caret, selection.anchor);
			call(message);

			selection.caret = call(SCI_GETSELECTIONNCARET, 0);
			selection.anchor = call(SCI_GETSELECTIONNANCHOR, 0);
		};
	}

	template<typename T>
	void EditSelections(T edit)
	{
		auto selections = GetSelections();

		call(SCI_CLEARSELECTIONS);

		std::sort(selections.begin(), selections.end(), [](const auto& lhs, const auto& rhs) {
			return lhs.start() < rhs.start() || (!(rhs.start() < lhs.start()) && lhs.end() < rhs.end());
		});

		call(SCI_BEGINUNDOACTION);

		Sci_Position totalOffset = 0;
		for (auto& selection : selections)
		{
			selection.offset(totalOffset);
			const Sci_Position length = call(SCI_GETLENGTH);

			edit(selection);

			totalOffset += call(SCI_GETLENGTH) - length;
		}

		call(SCI_ENDUNDOACTION);

		selections.erase(uniquify(selections.begin(), selections.end()), selections.end());

		SetSelections(selections);
	}

	std::string TransformLineEnds(const std::string& s, int eolModeWanted)
	{
		std::string dest;
		const size_t len = s.size();
		for (size_t i = 0; i < len; i++)
		{
			if (s[i] == '\n' || s[i] == '\r')
			{
				if (eolModeWanted == SC_EOL_CR)
					dest.push_back('\r');
				else if (eolModeWanted == SC_EOL_LF)
					dest.push_back('\n');
				else
				{ // eolModeWanted == SC_EOL_CRLF
					dest.push_back('\r');
					dest.push_back('\n');
				}
				if ((s[i] == '\r') && (i + 1 < len) && (s[i + 1] == '\n'))
					i++;
			}
			else
				dest.push_back(s[i]);
		}
		return dest;
	}

	const char* StringFromEOLMode(int eolMode)
	{
		if (eolMode == SC_EOL_CRLF)
			return "\r\n";
		else if (eolMode == SC_EOL_CR)
			return "\r";
		return "\n";
	}

	std::vector<std::string> split(const std::string& str, const std::string& delim)
	{
		size_t start;
		size_t end = 0;
		std::vector<std::string> out;

		while ((start = str.find_first_not_of(delim, end)) != std::string::npos)
		{
			end = str.find(delim, start);
			out.push_back(str.substr(start, end - start));
		}
		return out;
	}

	std::string targetText()
	{
		const Sci_Position start = call(SCI_GETTARGETSTART);
		const Sci_Position end = call(SCI_GETTARGETEND);
		std::string s(static_cast<size_t>(end - start) + 1, '\0');
		call(SCI_GETTARGETTEXT, 0, reinterpret_cast<sptr_t>(s.data()));
		s.resize(static_cast<size_t>(end - start));
		return s;
	}

	// NPLX: QClipboard; the text is UTF-8 in a UTF-8 document, else the document's 8-bit text as Latin-1
	QString toQString(const std::string& s)
	{
		return call(SCI_GETCODEPAGE) == SC_CP_UTF8 ? QString::fromStdString(s) : QString::fromLatin1(s.data(), static_cast<qsizetype>(s.size()));
	}

	std::string fromQString(const QString& s)
	{
		if (call(SCI_GETCODEPAGE) == SC_CP_UTF8)
			return s.toStdString();
		const QByteArray latin1 = s.toLatin1();
		return std::string(latin1.constData(), static_cast<size_t>(latin1.size()));
	}

	// This is a modified version of ScintillaWin::CopyToClipboard()
	// Multiple selects can be treated like rectangular and concat'ed together by newlines
	bool CopyToClipboard()
	{
		std::string selectedText;

		EditSelections([&selectedText](Selection& selection) {
			call(SCI_SETTARGETRANGE, selection.start(), selection.end());
			selectedText.append(targetText());
			selectedText.append(StringFromEOLMode(static_cast<int>(call(SCI_GETEOLMODE))));
		});

		auto* mime = new QMimeData;
		mime->setText(toQString(selectedText));
		mime->setData(cfColumnSelect, QByteArray());
		mime->setData(cfMultiSelect, QByteArray());
		QApplication::clipboard()->setMimeData(mime);
		return true;
	}

	bool InsertMultiCursorPaste(const std::string& text)
	{
		const int eolMode = static_cast<int>(call(SCI_GETEOLMODE));
		const std::string st = call(SCI_GETPASTECONVERTENDINGS) ? TransformLineEnds(text, eolMode) : text;

		auto lines = split(st, std::string(StringFromEOLMode(eolMode)));
		if (lines.size() == static_cast<size_t>(call(SCI_GETSELECTIONS)))
		{
			EditSelections([&lines](Selection& selection) {
				if (selection.caret < selection.anchor)
					call(SCI_SETTARGETRANGE, selection.caret, selection.anchor);
				else
					call(SCI_SETTARGETRANGE, selection.anchor, selection.caret);

				call(SCI_REPLACETARGET, lines[0].size(), reinterpret_cast<sptr_t>(lines[0].c_str()));

				selection.caret = call(SCI_GETTARGETEND);
				selection.anchor = call(SCI_GETTARGETEND);

				// pop front
				lines.erase(lines.cbegin());
			});
			return true;
		}
		return false;
	}

	bool Paste()
	{
		const QMimeData* mime = QApplication::clipboard()->mimeData();
		if (!mime || (!mime->hasFormat(cfColumnSelect) && !mime->hasFormat(cfMultiSelect)
			&& !mime->hasFormat(QStringLiteral("application/x-qt-windows-mime;value=\"MSDEVColumnSelect\""))))
			return false;
		return InsertMultiCursorPaste(fromQString(mime->text()));
	}

	// upstream KeyboardProc; true: the key was handled
	bool handleKey(int key, Qt::KeyboardModifiers mods)
	{
		const bool shift = mods & Qt::ShiftModifier;
		const bool ctrl = mods & Qt::ControlModifier;
		if (mods & (Qt::AltModifier | Qt::MetaModifier))
			return false;
		if (!hasFocus || !view || call(SCI_GETSELECTIONS) <= 1)
			return false;

		if (ctrl)
		{
			if (key == Qt::Key_Left)
			{
				EditSelections(SimpleEdit(shift ? SCI_WORDLEFTEXTEND : SCI_WORDLEFT));
				return true;
			}
			if (key == Qt::Key_Right)
			{
				EditSelections(SimpleEdit(shift ? SCI_WORDRIGHTENDEXTEND : SCI_WORDRIGHT));
				return true;
			}
			if (!shift) // Handle CTRL+{} only, allow CTRL+SHIFT+{} to be used elsewhere
			{
				if (key == Qt::Key_Backspace)
				{
					EditSelections(SimpleEdit(SCI_DELWORDLEFT));
					return true;
				}
				if (key == Qt::Key_Delete)
				{
					EditSelections(SimpleEdit(SCI_DELWORDRIGHT));
					return true;
				}
				if (key == Qt::Key_X || key == Qt::Key_C)
				{
					if (CopyToClipboard())
					{
						if (key == Qt::Key_X)
							EditSelections(SimpleEdit(SCI_DELETEBACK));
						return true;
					}
				}
				else if (key == Qt::Key_V)
					return Paste();
			}
			return false;
		}

		const bool autoC = call(SCI_AUTOCACTIVE) != 0;
		switch (key)
		{
			case Qt::Key_Escape:
			{
				const Sci_Position caret = call(SCI_GETSELECTIONNCARET, call(SCI_GETMAINSELECTION));
				call(SCI_SETSELECTION, caret, caret);
				return true;
			}
			case Qt::Key_Left:
				EditSelections(SimpleEdit(shift ? SCI_CHARLEFTEXTEND : SCI_CHARLEFT));
				return true;
			case Qt::Key_Right:
				EditSelections(SimpleEdit(shift ? SCI_CHARRIGHTEXTEND : SCI_CHARRIGHT));
				return true;
			case Qt::Key_Home:
				EditSelections(SimpleEdit(shift ? SCI_VCHOMEWRAPEXTEND : SCI_VCHOMEWRAP));
				return true;
			case Qt::Key_End:
				EditSelections(SimpleEdit(shift ? SCI_LINEENDWRAPEXTEND : SCI_LINEENDWRAP));
				return true;
			case Qt::Key_Backspace:
				EditSelections(SimpleEdit(SCI_DELETEBACK));
				return true;
			case Qt::Key_Delete:
				EditSelections(SimpleEdit(SCI_CLEAR));
				return true;
			case Qt::Key_Return:
			case Qt::Key_Enter:
				if (autoC)
					return false; // let Scintilla insert the autocompletion
				EditSelections(SimpleEdit(SCI_NEWLINE));
				return true;
			case Qt::Key_Up:
				if (autoC)
					return false;
				EditSelections(SimpleEdit(shift ? SCI_LINEUPEXTEND : SCI_LINEUP));
				return true;
			case Qt::Key_Down:
				if (autoC)
					return false;
				EditSelections(SimpleEdit(shift ? SCI_LINEDOWNEXTEND : SCI_LINEDOWN));
				return true;
			default:
				return false;
		}
	}

	// NPLX: in place of the WH_KEYBOARD hook
	class KeyFilter : public QObject
	{
	public:
		bool eventFilter(QObject* watched, QEvent* event) override
		{
			const QEvent::Type t = event->type();
			if ((t != QEvent::ShortcutOverride && t != QEvent::KeyPress) || watched != QApplication::focusWidget())
				return false;
			auto* ke = static_cast<QKeyEvent*>(event);
			if (t == QEvent::ShortcutOverride)
			{
				// keep Ctrl+C / Ctrl+V / ... from NotePadLX's menu shortcuts when we will handle the key press
				if (wouldHandle(ke->key(), ke->modifiers()))
				{
					event->accept();
					return true;
				}
				return false;
			}
			return handleKey(ke->key(), ke->modifiers());
		}

	private:
		static bool wouldHandle(int key, Qt::KeyboardModifiers mods)
		{
			if (!hasFocus || !view || (mods & (Qt::AltModifier | Qt::MetaModifier)) || call(SCI_GETSELECTIONS) <= 1)
				return false;
			if (!(mods & Qt::ControlModifier))
				return false; // plain keys are not shortcuts
			if (key == Qt::Key_Left || key == Qt::Key_Right)
				return true;
			if (mods & Qt::ShiftModifier)
				return false;
			if (key == Qt::Key_V)
			{
				const QMimeData* mime = QApplication::clipboard()->mimeData();
				return mime && (mime->hasFormat(cfColumnSelect) || mime->hasFormat(cfMultiSelect));
			}
			return key == Qt::Key_Backspace || key == Qt::Key_Delete || key == Qt::Key_X || key == Qt::Key_C;
		}
	};

	KeyFilter* keyFilter = nullptr;
	FuncItem funcItem[3];

	// NPLX: the filter lives in this library: never leave it installed when the library is unloaded
	struct UnloadGuard
	{
		~UnloadGuard()
		{
			if (keyFilter && QCoreApplication::instance())
				QCoreApplication::instance()->removeEventFilter(keyFilter);
		}
	} unloadGuard;

	nplx::Settings& settings()
	{
		static nplx::Settings s("BetterMultiSelection");
		return s;
	}

	void enableBetterMultiSelection()
	{
		if (enabled)
		{
			if (keyFilter)
				qApp->removeEventFilter(keyFilter);
			enabled = false;
		}
		else
		{
			if (!keyFilter)
				keyFilter = new KeyFilter;
			qApp->installEventFilter(keyFilter);
			enabled = true;
			call(SCI_AUTOCSETMULTI, SC_MULTIAUTOC_EACH);
		}
		nplx::host().setMenuCheck(funcItem[0], enabled);
	}

	void showAbout()
	{
		nplx::messageBox("BetterMultiSelection",
			"BetterMultiSelection " VERSION_TEXT "\n\n"
			"Provides better cursor movements when using multiple selections.\n\n"
			"Copyright (C) 2017 Justin Dailey, GPL v2 or later.\n"
			"https://github.com/dail8859/BetterMultiSelection\n\n"
			"Ported to NotePadLX.");
	}

	struct Init
	{
		Init()
		{
			nplx::setItemName(funcItem[0], "Enable");
			funcItem[0]._pFunc = enableBetterMultiSelection;
			nplx::setItemName(funcItem[2], "About...");
			funcItem[2]._pFunc = showAbout;
		}
	} init;

	void notify(SCNotification* notifyCode)
	{
		switch (notifyCode->nmhdr.code)
		{
			case SCN_FOCUSIN:
				hasFocus = true;
				view = notifyCode->nmhdr.hwndFrom;
				break;
			case SCN_FOCUSOUT:
				hasFocus = false;
				break;
			case NPPN_READY:
				view = nplx::host().currentView();
				if (settings().getInt("BetterMultiSelection", "enabled", 1) == 1)
					enableBetterMultiSelection();
				break;
			case NPPN_SHUTDOWN:
				settings().setInt("BetterMultiSelection", "enabled", enabled ? 1 : 0);
				settings().save();
				if (keyFilter)
				{
					qApp->removeEventFilter(keyFilter);
					delete keyFilter;
					keyFilter = nullptr;
				}
				break;
			case NPPN_BUFFERACTIVATED:
				view = nplx::host().currentView();
				call(SCI_AUTOCSETMULTI, SC_MULTIAUTOC_EACH);
				break;
			default:
				break;
		}
	}

	LRESULT message(UINT, WPARAM, LPARAM)
	{
		return TRUE;
	}
}

NPLX_PLUGIN_ENTRY_POINTS("BetterMultiSelection", funcItem, 3, notify, message)
