// This file is part of LuaScript.
// 
// Copyright (C)2016 Justin Dailey <dail8859@yahoo.com>
// 
// LuaScript is free software; you can redistribute it and/or
// modify it under the terms of the GNU General Public License
// as published by the Free Software Foundation; either
// version 2 of the License, or (at your option) any later version.
// 
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
// GNU General Public License for more details.
// 
// You should have received a copy of the GNU General Public License
// along with this program; if not, write to the Free Software
// Foundation, Inc., 675 Mass Ave, Cambridge, MA 02139, USA.

// NPLX: rewritten with Qt. The console is a docked panel holding two Scintilla views made by NotePadLX
// (NPPM_CREATESCINTILLAHANDLE): the output, read-only, and the input with a Run button beside it. Enter runs the input,
// Shift+Enter starts a new line, Up/Down walk the history, Escape clears, Ctrl+Space completes.

#pragma once

#include <string>
#include <vector>

#include <QObject>
#include <QPointer>
#include <QWidget>

#include "GUI.h"
#include "PluginInterface.h"

class QPushButton;
class LuaConsole;

namespace Scintilla
{
struct NotificationData;
}

class ConsoleDialog;

// the input view's notifications (ScintillaEditBase::notify, connected by its signature: the plugin does not link
// with Scintilla)
class ConsoleNotifier : public QObject {
	Q_OBJECT
public:
	explicit ConsoleNotifier(ConsoleDialog *cd) : m_cd(cd) {}
public slots:
	void onNotify(Scintilla::NotificationData *scn);
private:
	ConsoleDialog *m_cd;
};

class ConsoleDialog {
public:
	ConsoleDialog();
	ConsoleDialog(const ConsoleDialog& other) = delete;
	ConsoleDialog& operator=(const ConsoleDialog&) = delete;
	~ConsoleDialog();

	void initDialog(LuaConsole *console);

	void doDialog();
	void hide();
	bool isVisible() const;
	QWidget *panel() const { return m_panel; }

	void writeText(size_t length, const char *text);
	void writeError(size_t length, const char *text);
	void clearText();
	void setPrompt(const char *prompt);

	void *getSciOutputHwnd() { return m_sciOutput.GetID(); }
	void *getSciInputHwnd() { return m_sciInput.GetID(); }

	void giveInputFocus();

	void setCommandID(int *_cmdID);
	void updateConsoleCheckMark(bool check) const;

	// NPLX: used by the panel's event filter and the notifier
	bool inputKey(int key, Qt::KeyboardModifiers modifiers);
	void inputNotification(const SCNotification *scn);
	void showContextMenu(const QPoint &globalPos);
	void layoutInput();
	void runStatement();

private:
	void createOutputWindow();
	void createInputWindow();

	void historyNext();
	void historyPrevious();
	void historyAdd(const char *line);
	void historyEnd();

	QPointer<QWidget> m_panel;
	QPushButton *m_run = nullptr;
	ConsoleNotifier m_notifier;
	bool m_registered = false;

	GUI::ScintillaWindow m_sciOutput;
	GUI::ScintillaWindow m_sciInput;

	LuaConsole *m_console;
	std::string m_prompt;

	std::vector<std::string> m_history;
	std::string m_curLine;
	size_t m_currentHistory;

	int *cmdID = nullptr;
};
