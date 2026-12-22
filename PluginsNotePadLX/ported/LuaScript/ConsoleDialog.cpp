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

// NPLX: rewritten with Qt (see ConsoleDialog.h).

#include "ConsoleDialog.h"

#include <algorithm>

#include <QApplication>
#include <QEvent>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QMenu>
#include <QPushButton>
#include <QVBoxLayout>
#include <QWidget>

#include "LuaConsole.h"
#include "Notepad_plus_msgs.h"
#include "PluginDockingQt.h"

namespace
{
using nplx::host;

QWidget *widgetOf(void *handle) { return static_cast<QWidget *>(handle); }

// the panel's views: keys of the input, context menu of the output, the panel shown or hidden (the dock's close button)
class ConsoleFilter : public QObject {
public:
	ConsoleFilter(ConsoleDialog *cd, QObject *parent) : QObject(parent), m_cd(cd) {}
protected:
	bool eventFilter(QObject *watched, QEvent *event) override {
		auto *input = widgetOf(m_cd->getSciInputHwnd());
		auto *output = widgetOf(m_cd->getSciOutputHwnd());
		switch (event->type()) {
			case QEvent::ShortcutOverride:
			case QEvent::KeyPress:
				if (watched == input) {
					auto *ke = static_cast<QKeyEvent *>(event);
					const bool mine = wanted(ke);
					if (event->type() == QEvent::ShortcutOverride) {
						if (mine)
							event->accept(); // not a window shortcut: the console's
						return false;
					}
					if (mine && m_cd->inputKey(ke->key(), ke->modifiers()))
						return true;
				}
				break;
			case QEvent::ContextMenu:
				if (watched == output) {
					m_cd->showContextMenu(static_cast<QContextMenuEvent *>(event)->globalPos());
					return true;
				}
				break;
			case QEvent::Show:
			case QEvent::Hide:
				if (watched == m_cd->panel())
					m_cd->updateConsoleCheckMark(event->type() == QEvent::Show);
				break;
			case QEvent::Resize:
				if (watched == m_cd->panel())
					m_cd->layoutInput();
				break;
			default:
				break;
		}
		return QObject::eventFilter(watched, event);
	}
private:
	static bool wanted(const QKeyEvent *ke) {
		const auto mods = ke->modifiers() & (Qt::ShiftModifier | Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier);
		switch (ke->key()) {
			case Qt::Key_Return:
			case Qt::Key_Enter:
				return mods == Qt::NoModifier || mods == Qt::ShiftModifier;
			case Qt::Key_Up:
			case Qt::Key_Down:
			case Qt::Key_Escape:
				return mods == Qt::NoModifier;
			case Qt::Key_Space:
				return mods == Qt::ControlModifier;
			default:
				return false;
		}
	}
	ConsoleDialog *m_cd;
};
}

void ConsoleNotifier::onNotify(Scintilla::NotificationData *scn) {
	m_cd->inputNotification(reinterpret_cast<const SCNotification *>(scn));
}

ConsoleDialog::ConsoleDialog() :
	m_notifier(this),
	m_console(nullptr),
	m_prompt("> "),
	m_currentHistory(0) {}

ConsoleDialog::~ConsoleDialog() {
	m_console = nullptr;
}

void ConsoleDialog::initDialog(LuaConsole *console) {
	m_console = console;

	m_panel = new QWidget(nullptr);
	m_panel->setObjectName(QStringLiteral("LuaScriptConsole"));
	auto *filter = new ConsoleFilter(this, m_panel);
	m_panel->installEventFilter(filter);

	createOutputWindow();
	createInputWindow();

	auto *layout = new QVBoxLayout(m_panel);
	layout->setContentsMargins(2, 2, 2, 2);
	layout->setSpacing(4);
	if (auto *output = widgetOf(m_sciOutput.GetID())) {
		output->setParent(m_panel);
		output->setObjectName(QStringLiteral("output"));
		output->show();
		output->installEventFilter(filter);
		layout->addWidget(output, 1);
	}
	auto *row = new QHBoxLayout;
	row->setSpacing(4);
	if (auto *input = widgetOf(m_sciInput.GetID())) {
		input->setParent(m_panel);
		input->setObjectName(QStringLiteral("input"));
		input->show();
		input->installEventFilter(filter);
		row->addWidget(input, 1);
		QObject::connect(input, SIGNAL(notify(Scintilla::NotificationData*)), &m_notifier,
			SLOT(onNotify(Scintilla::NotificationData*)));
	}
	m_run = new QPushButton(QStringLiteral("Run"), m_panel);
	m_run->setObjectName(QStringLiteral("run"));
	m_run->setFocusPolicy(Qt::NoFocus);
	QObject::connect(m_run, &QPushButton::clicked, m_panel, [this] {
		runStatement();
		giveInputFocus();
	});
	row->addWidget(m_run, 0, Qt::AlignBottom);
	layout->addLayout(row);
	layoutInput();
}

void ConsoleDialog::doDialog() {
	if (!m_panel)
		return;
	static DockedWidgetData data;
	if (!m_registered) {
		m_registered = true;
		data.hClient = m_panel.data();
		data.pszName = "LuaScript";
		data.dlgID = 0;
		data.uMask = DWS_DF_CONT_BOTTOM;
		data.pszModuleName = "LuaScript.so";
		host().npp(NPPM_DMMREGASDCKDLG, 0, reinterpret_cast<LPARAM>(&data));
	}
	host().npp(NPPM_DMMSHOW, 0, reinterpret_cast<LPARAM>(m_panel.data()));
	updateConsoleCheckMark(true);
	giveInputFocus();
}

void ConsoleDialog::hide() {
	if (m_panel && m_registered)
		host().npp(NPPM_DMMHIDE, 0, reinterpret_cast<LPARAM>(m_panel.data()));
	updateConsoleCheckMark(false);
}

bool ConsoleDialog::isVisible() const {
	return m_panel && m_panel->isVisible();
}

void ConsoleDialog::giveInputFocus() {
	if (auto *input = widgetOf(m_sciInput.GetID()))
		input->setFocus();
}

void ConsoleDialog::setCommandID(int *_cmdID) {
	cmdID = _cmdID;
}

void ConsoleDialog::updateConsoleCheckMark(bool check) const {
	if (cmdID != nullptr && *cmdID)
		host().npp(NPPM_SETMENUITEMCHECK, *cmdID, check);
}

// the input grows with its lines, up to 8
void ConsoleDialog::layoutInput() {
	auto *input = widgetOf(m_sciInput.GetID());
	if (!input)
		return;
	const int lines = static_cast<int>(std::min<intptr_t>(m_sciInput.Send(SCI_GETLINECOUNT), 8));
	const int h = lines * static_cast<int>(m_sciInput.Send(SCI_TEXTHEIGHT, 0)) + 9;
	input->setFixedHeight(std::max(h, 20));
	m_sciOutput.Send(SCI_DOCUMENTEND);
}

void ConsoleDialog::showContextMenu(const QPoint &globalPos) {
	QMenu menu;
	menu.setObjectName(QStringLiteral("LuaScriptConsoleMenu"));
	QAction *selectAll = menu.addAction(QStringLiteral("Select all"));
	QAction *copy = menu.addAction(QStringLiteral("Copy"));
	copy->setEnabled(!m_sciOutput.Send(SCI_GETSELECTIONEMPTY));
	QAction *clear = menu.addAction(QStringLiteral("Clear"));
	QAction *chosen = menu.exec(globalPos);
	if (chosen == selectAll)
		m_sciOutput.Call(SCI_SELECTALL);
	else if (chosen == copy)
		m_sciOutput.Call(SCI_COPY);
	else if (chosen == clear)
		clearText();
}

void ConsoleDialog::inputNotification(const SCNotification *scn) {
	if (!m_console)
		return;
	m_console->processNotification(scn);
	if (scn->nmhdr.code == SCN_MODIFIED && (scn->modificationType & (SC_MOD_INSERTTEXT | SC_MOD_DELETETEXT))) {
		if (scn->linesAdded != 0)
			layoutInput();
		const intptr_t endLine = m_sciInput.Send(SCI_GETLINECOUNT);
		for (intptr_t i = 0; i < endLine; ++i) {
			m_sciInput.Send(SCI_MARGINSETTEXT, i, reinterpret_cast<sptr_t>(">"));
			m_sciInput.Send(SCI_MARGINSETSTYLE, i, STYLE_LINENUMBER);
		}
	}
}

// upstream inputWndProc (WM_KEYDOWN, WM_KEYUP, WM_CHAR): true when the key was used
bool ConsoleDialog::inputKey(int key, Qt::KeyboardModifiers modifiers) {
	const bool autoc = m_sciInput.Send(SCI_AUTOCACTIVE) != 0;
	switch (key) {
		case Qt::Key_Up:
			if (autoc) return false; // Pass this along to the Scintilla control
			if (m_sciInput.Send(SCI_GETLINECOUNT) == 1 || m_sciInput.Send(SCI_GETCURRENTPOS) == 0) {
				historyPrevious(); // Only if the cursor is at the beginning of the text (or has a single line)
				return true;
			}
			return false;
		case Qt::Key_Down:
			if (autoc) return false;
			if (m_sciInput.Send(SCI_GETLINECOUNT) == 1 || m_sciInput.Send(SCI_GETCURRENTPOS) == m_sciInput.Send(SCI_GETLENGTH)) {
				historyNext(); // Only if the cursor is at the end of the text (or has a single line)
				return true;
			}
			return false;
		case Qt::Key_Return:
		case Qt::Key_Enter:
			if (autoc) m_sciInput.Call(SCI_AUTOCCOMPLETE);
			else if (modifiers & Qt::ShiftModifier) m_sciInput.Call(SCI_NEWLINE);
			else runStatement();
			return true;
		case Qt::Key_Escape:
			if (autoc) m_sciInput.Call(SCI_AUTOCCANCEL);
			else historyEnd();
			return true;
		case Qt::Key_Space:
			if (m_console) m_console->showAutoCompletion();
			return true;
		default:
			return false;
	}
}

void ConsoleDialog::historyPrevious() {
	if (m_currentHistory > 0) {
		if (m_currentHistory == m_history.size()) { // Yes, this is meant to be "=="
			m_curLine = reinterpret_cast<const char *>(m_sciInput.CallReturnPointer(SCI_GETCHARACTERPOINTER));
		}
		--m_currentHistory;
		m_sciInput.CallString(SCI_SETTEXT, 0, m_history[m_currentHistory].c_str());
		m_sciInput.Call(SCI_DOCUMENTEND);
		m_sciInput.Call(SCI_EMPTYUNDOBUFFER);
		m_sciInput.Call(SCI_SCROLLTOEND);
	}
}

void ConsoleDialog::historyNext() {
	if (m_history.empty()) return;
	if (m_currentHistory < m_history.size() - 1) {
		++m_currentHistory;
		m_sciInput.CallString(SCI_SETTEXT, 0, m_history[m_currentHistory].c_str());
	}
	else if (m_currentHistory == m_history.size() - 1) {
		++m_currentHistory;
		m_sciInput.CallString(SCI_SETTEXT, 0, m_curLine.c_str());
	}
	m_sciInput.Call(SCI_DOCUMENTEND);
	m_sciInput.Call(SCI_EMPTYUNDOBUFFER);
	m_sciInput.Call(SCI_SCROLLTOEND);
}

void ConsoleDialog::historyAdd(const char *line) {
	if (line && line[0] && (m_history.empty() || line != m_history.back()))
		m_history.emplace_back(line);
	m_currentHistory = m_history.size();
	m_curLine.clear();
}

void ConsoleDialog::historyEnd() {
	m_currentHistory = m_history.size();
	m_curLine.clear();
	m_sciInput.Call(SCI_EMPTYUNDOBUFFER); // Empty first in case it was a mistake
	m_sciInput.CallString(SCI_SETTEXT, 0, "");
}

void ConsoleDialog::runStatement() {
	const intptr_t prevLastLine = m_sciOutput.Call(SCI_GETLINECOUNT);

	// the statement, with its colours, is copied into the output
	const intptr_t length = m_sciInput.Call(SCI_GETLENGTH);
	std::vector<char> styled(2 * length + 2);
	Sci_TextRangeFull tr;
	tr.chrg.cpMin = 0;
	tr.chrg.cpMax = length;
	tr.lpstrText = styled.data();
	m_sciInput.CallPointer(SCI_GETSTYLEDTEXTFULL, 0, &tr);

	m_sciOutput.Call(SCI_DOCUMENTEND);
	m_sciOutput.Call(SCI_SETREADONLY, 0);
	m_sciOutput.CallString(SCI_ADDSTYLEDTEXT, 2 * length, styled.data());
	writeText(1, "\n");
	m_sciOutput.Call(SCI_SETREADONLY, 1);

	const intptr_t newLastLine = m_sciOutput.Call(SCI_GETLINECOUNT);
	for (intptr_t i = prevLastLine; i < newLastLine; ++i) {
		m_sciOutput.CallString(SCI_MARGINSETTEXT, i - 1, ">");
		m_sciOutput.Call(SCI_MARGINSETSTYLE, i - 1, STYLE_LINENUMBER);
	}

	const std::string text = reinterpret_cast<const char *>(m_sciInput.CallReturnPointer(SCI_GETCHARACTERPOINTER));
	historyAdd(text.c_str());
	m_sciInput.Call(SCI_CLEARALL);
	m_sciInput.Call(SCI_EMPTYUNDOBUFFER);
	m_sciInput.CallString(SCI_MARGINSETTEXT, 0, ">");
	m_sciInput.Call(SCI_MARGINSETSTYLE, 0, STYLE_LINENUMBER);
	// NPLX: run after the input is cleared, so that a statement may write to it
	m_console->runStatement(text.c_str());
}

void ConsoleDialog::setPrompt(const char *prompt) {
	m_prompt = prompt;
}

void ConsoleDialog::createOutputWindow() {
	auto *sci = reinterpret_cast<void *>(host().npp(NPPM_CREATESCINTILLAHANDLE, 0, reinterpret_cast<LPARAM>(m_panel.data())));
	m_sciOutput.SetID(sci);
	if (!sci)
		return;
	m_sciOutput.Call(SCI_USEPOPUP, 0);
	m_console->setupOutput(m_sciOutput);
	m_sciOutput.Call(SCI_STYLESETFORE, 39, 0x0000FF); // Red error message
	m_sciOutput.Call(SCI_SETMARGINWIDTHN, 1, m_sciOutput.CallString(SCI_TEXTWIDTH, STYLE_DEFAULT, ">") * 2);
	m_sciOutput.Call(SCI_SETMARGINTYPEN, 1, SC_MARGIN_RTEXT);
	m_sciOutput.Call(SCI_STYLESETBOLD, STYLE_LINENUMBER, true);
}

void ConsoleDialog::createInputWindow() {
	auto *sci = reinterpret_cast<void *>(host().npp(NPPM_CREATESCINTILLAHANDLE, 0, reinterpret_cast<LPARAM>(m_panel.data())));
	m_sciInput.SetID(sci);
	if (!sci)
		return;
	m_console->setupInput(m_sciInput);
	m_sciInput.Call(SCI_SETHSCROLLBAR, 0);
	m_sciInput.Call(SCI_SETVSCROLLBAR, 0);
	m_sciInput.Call(SCI_SETMARGINWIDTHN, 1, m_sciInput.CallString(SCI_TEXTWIDTH, STYLE_DEFAULT, ">") * 2);
	m_sciInput.Call(SCI_SETMARGINTYPEN, 1, SC_MARGIN_RTEXT);
	m_sciInput.Call(SCI_STYLESETBOLD, STYLE_LINENUMBER, true);
	m_sciInput.Call(SCI_SETMARGINLEFT, 0, 2);
	m_sciInput.Call(SCI_CLEARCMDKEY, SCK_RETURN); // don't allow normal new lines
	m_sciInput.CallString(SCI_MARGINSETTEXT, 0, ">");
	m_sciInput.Call(SCI_MARGINSETSTYLE, 0, STYLE_LINENUMBER);
}

void ConsoleDialog::writeText(size_t length, const char *text) {
	if (!m_sciOutput.GetID())
		return;
	m_sciOutput.Call(SCI_SETREADONLY, 0);
	m_sciOutput.CallString(SCI_APPENDTEXT, length, text);
	m_sciOutput.Call(SCI_SETREADONLY, 1);
	m_sciOutput.Call(SCI_DOCUMENTEND);
}

void ConsoleDialog::writeError(size_t length, const char *text) {
	if (!m_sciOutput.GetID())
		return;
	std::vector<char> cells(2 * length + 2, 0);
	for (size_t i = 0; i < length; ++i) {
		cells[2 * i] = text[i];
		cells[2 * i + 1] = 39;
	}
	m_sciOutput.Call(SCI_SETREADONLY, 0);
	m_sciOutput.Call(SCI_DOCUMENTEND);
	m_sciOutput.CallString(SCI_ADDSTYLEDTEXT, 2 * length, cells.data());
	m_sciOutput.Call(SCI_SETREADONLY, 1);
	m_sciOutput.Call(SCI_DOCUMENTEND);
}

void ConsoleDialog::clearText() {
	if (!m_sciOutput.GetID())
		return;
	m_sciOutput.Call(SCI_SETREADONLY, 0);
	m_sciOutput.Call(SCI_CLEARALL);
	m_sciOutput.Call(SCI_SETREADONLY, 1);
}
