// This file is part of SurroundSelection.
//
// Copyright (C)2017 Justin Dailey <dail8859@yahoo.com>
//
// SurroundSelection is free software; you can redistribute it and/or
// modify it under the terms of the GNU General Public License
// as published by the Free Software Foundation; either
// version 2 of the License, or (at your option) any later version.
//
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
// GNU General Public License for more details.
//
// NPLX: ported to NotePadLX (Linux). The Win32 keyboard hook and its VK/keyboard-layout mapping are an application
// event filter that looks at the character a key press types (QKeyEvent::text), so every layout works as it is;
// the INI is nplx::Settings (<plugins config>/SurroundSelection.ini, same section and keys).

#include <QApplication>
#include <QKeyEvent>
#include <QWidget>

#include <algorithm>
#include <string>
#include <utility>
#include <vector>

#include "NplxPluginKit.h"

#define VERSION_TEXT "1.4.1"

namespace
{
	bool hasFocus = true;
	bool enabled = false;
	NppHandle view = nullptr;
	bool processChars[256] = {};
	FuncItem funcItem[3];

	LRESULT call(UINT msg, WPARAM w = 0, LPARAM l = 0) { return nplx::host().sciOn(view, msg, w, l); }

	nplx::Settings& settings()
	{
		static nplx::Settings s("SurroundSelection");
		return s;
	}

	void prepareKeyboardChars()
	{
		std::fill(std::begin(processChars), std::end(processChars), false);

		// Default characters
		for (const char* c = "\"'(){}[]<>`"; *c; ++c)
			processChars[static_cast<unsigned char>(*c)] = true;

		// Add user defined
		for (unsigned char c : settings().get("SurroundSelection", "AdditionalChars"))
			processChars[c] = true;

		// Disable ignored
		for (unsigned char c : settings().get("SurroundSelection", "IgnoreChars"))
			processChars[c] = false;
	}

	std::pair<char, char> pairFor(char ch)
	{
		switch (ch)
		{
			case '(': case ')': return { '(', ')' };
			case '[': case ']': return { '[', ']' };
			case '{': case '}': return { '{', '}' };
			case '<': case '>': return { '<', '>' };
			default: return { ch, ch };
		}
	}

	void SurroundSelectionsWith(char ch1, char ch2)
	{
		std::vector<std::pair<Sci_Position, Sci_Position>> selections;

		const int num = static_cast<int>(call(SCI_GETSELECTIONS));
		for (int i = 0; i < num; ++i)
		{
			const Sci_Position start = call(SCI_GETSELECTIONNSTART, i);
			const Sci_Position end = call(SCI_GETSELECTIONNEND, i);
			if (start != end)
				selections.emplace_back(start, end);
		}

		// Sort so they are replaced top to bottom
		std::sort(selections.begin(), selections.end());

		call(SCI_BEGINUNDOACTION);
		call(SCI_CLEARSELECTIONS);

		Sci_Position offset = 0;
		for (size_t i = 0; i < selections.size(); ++i)
		{
			const auto& selection = selections[i];
			call(SCI_SETTARGETRANGE, selection.first + offset, selection.second + offset);

			std::string target(static_cast<size_t>(selection.second - selection.first), '\0');
			call(SCI_GETTARGETTEXT, 0, reinterpret_cast<LPARAM>(target.data()));

			// Add in the characters
			target.insert(target.begin(), 1, ch1);
			target.insert(target.end(), 1, ch2);

			call(SCI_REPLACETARGET, target.length(), reinterpret_cast<LPARAM>(target.c_str()));

			// leave cursor at end of insertion
			if (i == 0)
				call(SCI_SETSELECTION, selection.second + offset + 1, selection.first + offset + 1);
			else
				call(SCI_ADDSELECTION, selection.second + offset + 1, selection.first + offset + 1);

			offset += 2; // Add 2 since the replaced string is 2 chars longer
		}

		call(SCI_ENDUNDOACTION);
	}

	class KeyFilter : public QObject
	{
	public:
		bool eventFilter(QObject* watched, QEvent* event) override
		{
			const QEvent::Type t = event->type();
			if ((t != QEvent::ShortcutOverride && t != QEvent::KeyPress) || watched != QApplication::focusWidget())
				return false;
			auto* ke = static_cast<QKeyEvent*>(event);
			if (!wouldHandle(ke))
				return false;
			if (t == QEvent::ShortcutOverride)
			{
				event->accept(); // keep a menu shortcut on the same key (AltGr combinations) from taking it
				return true;
			}
			const auto [ch1, ch2] = pairFor(ke->text().at(0).toLatin1());
			SurroundSelectionsWith(ch1, ch2);
			return true; // This key has been "handled" and won't propagate
		}

	private:
		static bool wouldHandle(const QKeyEvent* ke)
		{
			if (!hasFocus || !view || ke->text().size() != 1)
				return false;
			if (ke->modifiers() & (Qt::ControlModifier | Qt::MetaModifier))
				return false;
			const QChar c = ke->text().at(0);
			if (c.unicode() > 0x7f || !processChars[c.unicode()])
				return false;
			return call(SCI_GETSELECTIONEMPTY) == 0;
		}
	};

	KeyFilter* keyFilter = nullptr;

	// the filter lives in this library: never leave it installed when the library is unloaded
	struct UnloadGuard
	{
		~UnloadGuard()
		{
			if (keyFilter && QCoreApplication::instance())
				QCoreApplication::instance()->removeEventFilter(keyFilter);
		}
	} unloadGuard;

	void enableSurroundSelection()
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
		}
		nplx::host().setMenuCheck(funcItem[0], enabled);
	}

	void showAbout()
	{
		nplx::messageBox("SurroundSelection",
			"SurroundSelection " VERSION_TEXT "\n\n"
			"Surround the selected text with quotes or brackets by typing them.\n"
			"More characters: AdditionalChars / IgnoreChars in SurroundSelection.ini.\n\n"
			"Copyright (C) 2017 Justin Dailey, GPL v2 or later.\n"
			"https://github.com/dail8859/SurroundSelection\n\n"
			"Ported to NotePadLX.");
	}

	struct Init
	{
		Init()
		{
			nplx::setItemName(funcItem[0], "&Enable");
			funcItem[0]._pFunc = enableSurroundSelection;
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
				prepareKeyboardChars();
				if (settings().getInt("SurroundSelection", "enabled", 1) == 1)
					enableSurroundSelection();
				break;
			case NPPN_SHUTDOWN:
				settings().setInt("SurroundSelection", "enabled", enabled ? 1 : 0);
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

NPLX_PLUGIN_ENTRY_POINTS("S&urroundSelection", funcItem, 3, notify, message)
