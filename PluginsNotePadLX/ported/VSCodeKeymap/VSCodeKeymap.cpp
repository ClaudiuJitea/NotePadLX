// VSCode Keymap for NotePadLX (Linux): an independent implementation of the Notepad++ plugin "VSCode Keymap NPP" by
// philip (https://github.com/14ag/vscode-to-notepadpp), whose source has no license. No upstream code or data is used:
// the table below is written for NotePadLX from the VS Code default keyboard shortcuts.
//
// Copyright (C) 2026 the NotePadLX authors. GNU General Public License version 3 or later (LICENSE).
//
// While the keymap is on, the VS Code shortcuts do what they do in VS Code (as far as NotePadLX has the command), in
// place of the NotePadLX command on the same key; VS Code shortcuts with no equivalent are reserved (they do nothing,
// so that an unrelated command does not run). Ctrl+K starts a two-key chord, as in VS Code.
// A focused widget other than the editor that wants a key (a line edit's Ctrl+A, a table's Ctrl+F) keeps it.

#include <QApplication>
#include <QDialog>
#include <QDialogButtonBox>
#include <QHeaderView>
#include <QKeyEvent>
#include <QLabel>
#include <QTableWidget>
#include <QVBoxLayout>

#include <functional>
#include <string>
#include <vector>

#include "NplxPluginKit.h"

namespace
{
	FuncItem funcItem[2];
	bool g_enabled = true;

	LRESULT sci(UINT m, WPARAM w = 0, LPARAM l = 0) { return nplx::host().sci(m, w, l); }
	void cmd(int id) { nplx::host().npp(NPPM_MENUCOMMAND, 0, id); }

	// ---- the actions without a NotePadLX command
	void copyLineDown()
	{
		sci(SCI_BEGINUNDOACTION);
		if (sci(SCI_GETSELECTIONEMPTY))
		{
			sci(SCI_LINEDUPLICATE);
			sci(SCI_LINEDOWN);
		}
		else
			sci(SCI_SELECTIONDUPLICATE);
		sci(SCI_ENDUNDOACTION);
	}
	void copyLineUp()
	{
		if (sci(SCI_GETSELECTIONEMPTY))
			sci(SCI_LINEDUPLICATE); // the caret stays on the upper copy
		else
			sci(SCI_SELECTIONDUPLICATE);
	}

	// Ctrl+L: select the line; again: and the next one (whole lines selected end at the start of the next line, which
	// is the one added)
	void expandLineSelection()
	{
		const Sci_Position start = sci(SCI_GETSELECTIONSTART);
		const Sci_Position end = sci(SCI_GETSELECTIONEND);
		const Sci_Position lineStart = sci(SCI_POSITIONFROMLINE, static_cast<WPARAM>(sci(SCI_LINEFROMPOSITION, static_cast<WPARAM>(start))));
		const Sci_Position lastLine = sci(SCI_LINEFROMPOSITION, static_cast<WPARAM>(end));
		const Sci_Position next = lastLine + 1 < sci(SCI_GETLINECOUNT) ? sci(SCI_POSITIONFROMLINE, static_cast<WPARAM>(lastLine + 1)) : sci(SCI_GETLENGTH);
		sci(SCI_SETSEL, static_cast<WPARAM>(lineStart), next);
	}

	// Ctrl+Alt+Up/Down: a caret on the line above / below, in the same column
	void addCursor(int direction)
	{
		const int main = static_cast<int>(sci(SCI_GETMAINSELECTION));
		const Sci_Position caret = sci(SCI_GETSELECTIONNCARET, static_cast<WPARAM>(main));
		const Sci_Position line = sci(SCI_LINEFROMPOSITION, static_cast<WPARAM>(caret));
		const Sci_Position target = line + direction;
		if (target < 0 || target >= sci(SCI_GETLINECOUNT))
			return;
		const Sci_Position column = sci(SCI_GETCOLUMN, static_cast<WPARAM>(caret));
		const Sci_Position pos = sci(SCI_FINDCOLUMN, static_cast<WPARAM>(target), column);
		sci(SCI_SETMULTIPLESELECTION, 1);
		sci(SCI_SETADDITIONALSELECTIONTYPING, 1);
		sci(SCI_ADDSELECTION, static_cast<WPARAM>(pos), pos);
	}

	// Shift+Alt+I: a caret at the end of each selected line
	void cursorsAtLineEnds()
	{
		const Sci_Position first = sci(SCI_LINEFROMPOSITION, static_cast<WPARAM>(sci(SCI_GETSELECTIONSTART)));
		const Sci_Position last = sci(SCI_LINEFROMPOSITION, static_cast<WPARAM>(sci(SCI_GETSELECTIONEND)));
		if (first == last)
			return;
		sci(SCI_SETMULTIPLESELECTION, 1);
		sci(SCI_SETADDITIONALSELECTIONTYPING, 1);
		for (Sci_Position l = first; l <= last; ++l)
		{
			const Sci_Position e = sci(SCI_GETLINEENDPOSITION, static_cast<WPARAM>(l));
			if (l == first)
				sci(SCI_SETSELECTION, static_cast<WPARAM>(e), e);
			else
				sci(SCI_ADDSELECTION, static_cast<WPARAM>(e), e);
		}
	}

	// Ctrl+] / Ctrl+[: indent / outdent the line(s), wherever the caret is
	void indentLines(bool in)
	{
		const Sci_Position first = sci(SCI_LINEFROMPOSITION, static_cast<WPARAM>(sci(SCI_GETSELECTIONSTART)));
		const Sci_Position last = sci(SCI_LINEFROMPOSITION, static_cast<WPARAM>(sci(SCI_GETSELECTIONEND)));
		const int indent = static_cast<int>(sci(SCI_GETINDENT) ? sci(SCI_GETINDENT) : sci(SCI_GETTABWIDTH));
		sci(SCI_BEGINUNDOACTION);
		for (Sci_Position l = first; l <= last; ++l)
		{
			const int cur = static_cast<int>(sci(SCI_GETLINEINDENTATION, static_cast<WPARAM>(l)));
			const int next = in ? (cur / indent + 1) * indent : (cur == 0 ? 0 : ((cur - 1) / indent) * indent);
			sci(SCI_SETLINEINDENTATION, static_cast<WPARAM>(l), next);
		}
		sci(SCI_ENDUNDOACTION);
	}

	void insertLineBelow()
	{
		sci(SCI_LINEEND);
		sci(SCI_NEWLINE);
	}
	void insertLineAbove()
	{
		sci(SCI_HOME);
		sci(SCI_NEWLINE);
		sci(SCI_LINEUP);
		sci(SCI_VCHOME);
	}

	bool emptySelection() { return sci(SCI_GETSELECTIONS) == 1 && sci(SCI_GETSELECTIONEMPTY); }

	// ---- the table
	enum class Scope { Editor, Window }; // Editor: only with the focus in a document
	struct Binding
	{
		const char* keys;       // "Ctrl+Shift+K", or a chord "Ctrl+K, Ctrl+C"
		const char* vscode;     // the VS Code command
		std::function<void()> action; // empty: reserved (does nothing)
		Scope scope = Scope::Editor;
		std::function<bool()> when = {}; // the key is taken only if this holds (empty: always)
		QKeySequence seq = {}; // parsed from keys once
	};

	std::vector<Binding>& bindings()
	{
		static std::vector<Binding> b = {
			// basic editing
			// with a selection, Ctrl+X / Ctrl+C stay NotePadLX's (and other plugins')
			{ "Ctrl+X", "Cut line (empty selection)", []() { sci(SCI_COPYALLOWLINE); sci(SCI_LINEDELETE); }, Scope::Editor, emptySelection },
			{ "Ctrl+C", "Copy line (empty selection)", []() { sci(SCI_COPYALLOWLINE); }, Scope::Editor, emptySelection },
			{ "Ctrl+Shift+K", "Delete line", []() { sci(SCI_LINEDELETE); } },
			{ "Ctrl+Return", "Insert line below", insertLineBelow },
			{ "Ctrl+Shift+Return", "Insert line above", insertLineAbove },
			{ "Alt+Down", "Move line down", []() { cmd(IDM_EDIT_LINE_DOWN); } },
			{ "Alt+Up", "Move line up", []() { cmd(IDM_EDIT_LINE_UP); } },
			{ "Shift+Alt+Down", "Copy line down", copyLineDown },
			{ "Shift+Alt+Up", "Copy line up", copyLineUp },
			{ "Ctrl+Shift+Alt+Down", "Copy line down (Linux)", copyLineDown },
			{ "Ctrl+Shift+Alt+Up", "Copy line up (Linux)", copyLineUp },
			{ "Ctrl+D", "Add selection to next find match", []() { cmd(IDM_EDIT_MULTISELECTNEXT); } },
			{ "Ctrl+K, Ctrl+D", "Move last selection to next find match", []() { cmd(IDM_EDIT_MULTISELECTSSKIP); } },
			{ "Ctrl+U", "Undo last cursor operation", []() { cmd(IDM_EDIT_MULTISELECTUNDO); } },
			{ "Ctrl+Shift+L", "Select all occurrences of current selection", []() { cmd(IDM_EDIT_MULTISELECTALL); } },
			{ "Ctrl+F2", "Select all occurrences of current word", []() { cmd(IDM_EDIT_MULTISELECTALL); } },
			{ "Ctrl+L", "Expand line selection", expandLineSelection },
			{ "Ctrl+Alt+Down", "Add cursor below", []() { addCursor(1); } },
			{ "Ctrl+Alt+Up", "Add cursor above", []() { addCursor(-1); } },
			{ "Shift+Alt+I", "Insert cursor at end of each line selected", cursorsAtLineEnds },
			{ "Ctrl+Shift+\\", "Jump to matching bracket", []() { cmd(IDM_SEARCH_GOTOMATCHINGBRACE); } },
			{ "Ctrl+]", "Indent line", []() { indentLines(true); } },
			{ "Ctrl+[", "Outdent line", []() { indentLines(false); } },
			{ "Ctrl+Up", "Scroll line up", []() { sci(SCI_LINESCROLLUP); } },
			{ "Ctrl+Down", "Scroll line down", []() { sci(SCI_LINESCROLLDOWN); } },
			{ "Alt+PgUp", "Scroll page up", []() { sci(SCI_LINESCROLL, 0, -sci(SCI_LINESONSCREEN)); } },
			{ "Alt+PgDown", "Scroll page down", []() { sci(SCI_LINESCROLL, 0, sci(SCI_LINESONSCREEN)); } },
			{ "Ctrl+Shift+[", "Fold region", []() { cmd(IDM_VIEW_FOLD_CURRENT); } },
			{ "Ctrl+Shift+]", "Unfold region", []() { cmd(IDM_VIEW_UNFOLD_CURRENT); } },
			{ "Ctrl+K, Ctrl+0", "Fold all regions", []() { cmd(IDM_VIEW_FOLDALL); } },
			{ "Ctrl+K, Ctrl+J", "Unfold all regions", []() { cmd(IDM_VIEW_UNFOLDALL); } },
			{ "Ctrl+K, Ctrl+C", "Add line comment", []() { cmd(IDM_EDIT_BLOCK_COMMENT_SET); } },
			{ "Ctrl+K, Ctrl+U", "Remove line comment", []() { cmd(IDM_EDIT_BLOCK_UNCOMMENT); } },
			{ "Ctrl+/", "Toggle line comment", []() { cmd(IDM_EDIT_BLOCK_COMMENT); } },
			{ "Shift+Alt+A", "Toggle block comment", []() { cmd(IDM_EDIT_STREAM_COMMENT); } },
			{ "Alt+Z", "Toggle word wrap", []() { cmd(IDM_VIEW_WRAP); }, Scope::Window },
			{ "Ctrl+K, Ctrl+X", "Trim trailing whitespace", []() { cmd(IDM_EDIT_TRIMTRAILING); } },
			// rich languages editing
			{ "Ctrl+Space", "Trigger suggest", []() { cmd(IDM_EDIT_AUTOCOMPLETE); } },
			{ "Ctrl+Shift+Space", "Trigger parameter hints", []() { cmd(IDM_EDIT_FUNCCALLTIP); } },
			{ "Shift+Alt+F", "Format document", {} },
			{ "Ctrl+K, Ctrl+F", "Format selection", {} },
			{ "F12", "Go to definition", {} },
			{ "Alt+F12", "Peek definition", {} },
			{ "Shift+F12", "Show references", {} },
			{ "F2", "Rename symbol", {} },
			{ "Ctrl+.", "Quick fix", {} },
			{ "Ctrl+K, Ctrl+I", "Show hover", {} },
			// navigation
			{ "Ctrl+T", "Show all symbols", []() { cmd(IDM_VIEW_FUNC_LIST); }, Scope::Window },
			{ "Ctrl+G", "Go to line", []() { cmd(IDM_SEARCH_GOTOLINE); }, Scope::Window },
			{ "Ctrl+P", "Quick open, go to file", []() { cmd(IDM_FILE_OPEN); }, Scope::Window },
			{ "Ctrl+Shift+O", "Go to symbol", []() { cmd(IDM_VIEW_FUNC_LIST); }, Scope::Window },
			{ "Ctrl+Shift+M", "Show problems panel", {}, Scope::Window },
			{ "F8", "Go to next error or warning", {} },
			{ "Shift+F8", "Go to previous error or warning", {} },
			{ "Alt+Left", "Go back", {} },
			{ "Alt+Right", "Go forward", {} },
			{ "Ctrl+M", "Toggle Tab moves focus", {} },
			// editor management
			{ "Ctrl+F4", "Close editor", []() { cmd(IDM_FILE_CLOSE); }, Scope::Window },
			{ "Ctrl+W", "Close editor", []() { cmd(IDM_FILE_CLOSE); }, Scope::Window },
			{ "Ctrl+K, F", "Close folder", {}, Scope::Window },
			{ "Ctrl+\\", "Split editor", []() { cmd(IDM_VIEW_CLONE_TO_ANOTHER_VIEW); }, Scope::Window },
			{ "Ctrl+1", "Focus into first editor group", []() { if (nplx::host().npp(NPPM_GETCURRENTVIEW) != MAIN_VIEW) cmd(IDM_VIEW_SWITCHTO_OTHER_VIEW); }, Scope::Window },
			{ "Ctrl+2", "Focus into second editor group", []() { if (nplx::host().npp(NPPM_GETCURRENTVIEW) != SUB_VIEW) cmd(IDM_VIEW_SWITCHTO_OTHER_VIEW); }, Scope::Window },
			{ "Ctrl+K, Ctrl+Left", "Focus into previous editor group", []() { cmd(IDM_VIEW_SWITCHTO_OTHER_VIEW); }, Scope::Window },
			{ "Ctrl+K, Ctrl+Right", "Focus into next editor group", []() { cmd(IDM_VIEW_SWITCHTO_OTHER_VIEW); }, Scope::Window },
			{ "Ctrl+PgDown", "Open next editor", []() { cmd(IDM_VIEW_TAB_NEXT); }, Scope::Window },
			{ "Ctrl+PgUp", "Open previous editor", []() { cmd(IDM_VIEW_TAB_PREV); }, Scope::Window },
			// file management
			{ "Ctrl+N", "New file", []() { cmd(IDM_FILE_NEW); }, Scope::Window },
			{ "Ctrl+O", "Open file", []() { cmd(IDM_FILE_OPEN); }, Scope::Window },
			{ "Ctrl+S", "Save", []() { cmd(IDM_FILE_SAVE); }, Scope::Window },
			{ "Ctrl+Shift+S", "Save as", []() { cmd(IDM_FILE_SAVEAS); }, Scope::Window },
			{ "Ctrl+K, S", "Save all", []() { cmd(IDM_FILE_SAVEALL); }, Scope::Window },
			{ "Ctrl+K, Ctrl+W", "Close all", []() { cmd(IDM_FILE_CLOSEALL); }, Scope::Window },
			{ "Ctrl+Shift+T", "Reopen closed editor", []() { cmd(IDM_FILE_RESTORELASTCLOSEDFILE); }, Scope::Window },
			{ "Ctrl+K, P", "Copy path of active file", []() { cmd(IDM_EDIT_FULLPATHTOCLIP); }, Scope::Window },
			{ "Ctrl+K, R", "Reveal active file in file manager", []() { cmd(IDM_FILE_OPEN_FOLDER); }, Scope::Window },
			{ "Ctrl+K, O", "Show active file in new window", {}, Scope::Window },
			{ "Ctrl+Shift+N", "New window", {}, Scope::Window },
			// display
			{ "F11", "Toggle full screen", []() { cmd(IDM_VIEW_FULLSCREENTOGGLE); }, Scope::Window },
			{ "Ctrl+=", "Zoom in", []() { cmd(IDM_VIEW_ZOOMIN); }, Scope::Window },
			{ "Ctrl+-", "Zoom out", []() { cmd(IDM_VIEW_ZOOMOUT); }, Scope::Window },
			{ "Ctrl+0", "Reset zoom", []() { cmd(IDM_VIEW_ZOOMRESTORE); }, Scope::Window },
			{ "Ctrl+B", "Toggle sidebar visibility", []() { cmd(IDM_VIEW_FILEBROWSER); }, Scope::Window },
			{ "Ctrl+Shift+E", "Show explorer", []() { cmd(IDM_VIEW_FILEBROWSER); }, Scope::Window },
			{ "Ctrl+Shift+F", "Show search", []() { cmd(IDM_SEARCH_FINDINFILES); }, Scope::Window },
			{ "Ctrl+Shift+H", "Replace in files", []() { cmd(IDM_SEARCH_FINDINFILES); }, Scope::Window },
			{ "Ctrl+Shift+G", "Show source control", {}, Scope::Window },
			{ "Ctrl+Shift+D", "Show run and debug", {}, Scope::Window },
			{ "Ctrl+Shift+X", "Show extensions", []() { cmd(IDM_SETTING_PLUGINADM); }, Scope::Window },
			{ "Ctrl+Shift+U", "Show output", {}, Scope::Window },
			{ "Ctrl+Shift+V", "Open Markdown preview", {}, Scope::Window },
			{ "Ctrl+K, V", "Open Markdown preview to the side", {}, Scope::Window },
			{ "Ctrl+K, Z", "Zen mode", []() { cmd(IDM_VIEW_DISTRACTIONFREE); }, Scope::Window },
			{ "Ctrl+Shift+P", "Show all commands", {}, Scope::Window },
			{ "F1", "Show all commands", {}, Scope::Window },
			{ "Ctrl+,", "User settings", []() { cmd(IDM_SETTING_PREFERENCE); }, Scope::Window },
			{ "Ctrl+K, Ctrl+S", "Keyboard shortcuts", []() { cmd(IDM_SETTING_SHORTCUT_MAPPER); }, Scope::Window },
			{ "Ctrl+K, M", "Change language mode", {}, Scope::Window },
			// search and replace (the same keys in NotePadLX, kept here so that the keymap is complete)
			{ "Ctrl+F", "Find", []() { cmd(IDM_SEARCH_FIND); }, Scope::Window },
			{ "Ctrl+H", "Replace", []() { cmd(IDM_SEARCH_REPLACE); }, Scope::Window },
			{ "F3", "Find next", []() { cmd(IDM_SEARCH_FINDNEXT); }, Scope::Window },
			{ "Shift+F3", "Find previous", []() { cmd(IDM_SEARCH_FINDPREV); }, Scope::Window },
			// debug and terminal
			{ "F5", "Start / continue debugging", {}, Scope::Window },
			{ "F9", "Toggle breakpoint", []() { cmd(IDM_SEARCH_TOGGLE_BOOKMARK); } },
			{ "Ctrl+`", "Show integrated terminal", {}, Scope::Window },
			{ "Ctrl+Shift+`", "Create new terminal", {}, Scope::Window },
			{ "Ctrl+Shift+B", "Run build task", {}, Scope::Window },
		};
		return b;
	}

	// ---- key matching
	// the key as VS Code names it: Ctrl+Shift+[ arrives as Ctrl+Shift+{ (the shifted symbol of a US keyboard)
	QKeyCombination normalize(const QKeyEvent* ke)
	{
		Qt::KeyboardModifiers mods = ke->modifiers() & (Qt::ControlModifier | Qt::ShiftModifier | Qt::AltModifier | Qt::MetaModifier);
		int key = ke->key();
		struct { int shifted, base; } static const unshift[] = {
			{ Qt::Key_BraceLeft, Qt::Key_BracketLeft }, { Qt::Key_BraceRight, Qt::Key_BracketRight },
			{ Qt::Key_Bar, Qt::Key_Backslash }, { Qt::Key_Question, Qt::Key_Slash }, { Qt::Key_Underscore, Qt::Key_Minus },
			{ Qt::Key_Plus, Qt::Key_Equal }, { Qt::Key_AsciiTilde, Qt::Key_QuoteLeft }, { Qt::Key_Less, Qt::Key_Comma },
			{ Qt::Key_Greater, Qt::Key_Period }, { Qt::Key_Colon, Qt::Key_Semicolon }, { Qt::Key_QuoteDbl, Qt::Key_Apostrophe },
			{ Qt::Key_ParenRight, Qt::Key_0 }, { Qt::Key_Exclam, Qt::Key_1 }, { Qt::Key_At, Qt::Key_2 },
		};
		if (mods & Qt::ShiftModifier)
			for (const auto& u : unshift)
				if (key == u.shifted)
					key = u.base;
		if (key == Qt::Key_Enter)
			key = Qt::Key_Return;
		if (key == Qt::Key_Backtab)
			key = Qt::Key_Tab;
		return QKeyCombination(mods & ~Qt::KeypadModifier, static_cast<Qt::Key>(key));
	}

	bool isModifierKey(int key)
	{
		return key == Qt::Key_Control || key == Qt::Key_Shift || key == Qt::Key_Alt || key == Qt::Key_Meta
			|| key == Qt::Key_AltGr || key == Qt::Key_Super_L || key == Qt::Key_Super_R;
	}

	const QKeySequence& sequenceOf(Binding& b)
	{
		if (b.seq.isEmpty())
			b.seq = QKeySequence(QString::fromLatin1(b.keys), QKeySequence::PortableText);
		return b.seq;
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
			if (!g_enabled || isModifierKey(ke->key()))
				return false;
			QWidget* window = QApplication::activeWindow();
			if (!window || !window->inherits("Notepad_plus"))
				return false; // dialogs and panels in their own windows keep their keys
			const bool inEditor = QApplication::focusWidget() && QApplication::focusWidget()->inherits("ScintillaEditBase");
			const QKeyCombination key = normalize(ke);

			const Binding* match = nullptr;
			bool prefix = false;
			for (Binding& b : bindings())
			{
				const QKeySequence& seq = sequenceOf(b);
				if ((b.scope == Scope::Editor && !inEditor) || (b.when && !b.when()))
					continue;
				if (_hasPending)
				{
					if (seq.count() == 2 && seq[0] == _pending && seq[1] == key)
						match = &b;
				}
				else if (seq.count() == 1 && seq[0] == key)
					match = &b;
				else if (seq.count() == 2 && seq[0] == key)
					prefix = true;
				if (match)
					break;
			}

			const bool chordSecondKey = _hasPending;
			if (!match && !prefix && !chordSecondKey)
				return false; // not a VS Code key: NotePadLX handles it
			if (!inEditor && !chordSecondKey && !_asking)
			{
				// a focused widget that wants the key keeps it, the press as well (a line edit's Ctrl+A, a table's
				// Ctrl+F): asked first
				QKeyEvent ask(QEvent::ShortcutOverride, ke->key(), ke->modifiers(), ke->nativeScanCode(), ke->nativeVirtualKey(),
					ke->nativeModifiers(), ke->text(), ke->isAutoRepeat(), static_cast<quint16>(ke->count()));
				ask.ignore();
				_asking = true;
				QCoreApplication::sendEvent(watched, &ask);
				_asking = false;
				if (ask.isAccepted())
					return false;
			}
			if (_asking)
				return false;
			if (t == QEvent::ShortcutOverride)
			{
				event->accept(); // the plugin takes the key from the NotePadLX shortcuts
				return true;
			}
			// KeyPress
			if (chordSecondKey)
			{
				const QString chord = QKeySequence(_pending).toString(QKeySequence::NativeText) + QStringLiteral(", ")
					+ QKeySequence(key).toString(QKeySequence::NativeText);
				_hasPending = false;
				if (match && match->action)
					match->action();
				nplx::host().setStatus(match ? std::string() : ("The key combination (" + chord.toStdString() + ") is not a command."));
				return true;
			}
			if (prefix && !match)
			{
				_pending = key;
				_hasPending = true;
				// the second key is the chord's, even if another plugin filters it too (Ctrl+X): installed again,
				// this filter runs first
				qApp->installEventFilter(this);
				nplx::host().setStatus("(" + QKeySequence(key).toString(QKeySequence::NativeText).toStdString()
					+ ") was pressed. Waiting for second key of chord...");
				return true;
			}
			if (match->action)
				match->action();
			return true;
		}

		void reset() { _hasPending = false; }

	private:
		QKeyCombination _pending; // the first key of a chord, while _hasPending
		bool _hasPending = false;
		bool _asking = false; // the focused widget is being asked whether it wants a key
	};

	KeyFilter* keyFilter = nullptr;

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
		static nplx::Settings s("VSCodeKeymapNpp");
		return s;
	}

	void setEnabled(bool on)
	{
		g_enabled = on;
		if (!keyFilter)
			keyFilter = new KeyFilter;
		keyFilter->reset();
		if (on)
			qApp->installEventFilter(keyFilter);
		else
			qApp->removeEventFilter(keyFilter);
		nplx::host().setMenuCheck(funcItem[0], on);
	}

	void ToggleKeymap()
	{
		setEnabled(!g_enabled);
		settings().setBool("Settings", "Enabled", g_enabled);
		settings().save();
		nplx::host().setStatus(std::string("VSCode strict keymap is now ") + (g_enabled ? "enabled." : "disabled."));
	}

	void ShowCoverage()
	{
		int mapped = 0, reserved = 0;
		for (const Binding& b : bindings())
			(b.action ? mapped : reserved)++;
		QDialog dlg(QApplication::activeWindow());
		dlg.setWindowTitle(QStringLiteral("VSCode Keymap - Coverage Summary"));
		dlg.resize(620, 560);
		auto* layout = new QVBoxLayout(&dlg);
		auto* summary = new QLabel(QStringLiteral("Strict keymap: %1\n%2 VS Code shortcuts: %3 mapped to NotePadLX, "
			"%4 reserved (they do nothing while the keymap is on).")
			.arg(g_enabled ? QStringLiteral("on") : QStringLiteral("off"))
			.arg(mapped + reserved).arg(mapped).arg(reserved));
		summary->setWordWrap(true);
		layout->addWidget(summary);
		auto* table = new QTableWidget(static_cast<int>(bindings().size()), 3);
		table->setHorizontalHeaderLabels({ QStringLiteral("Keys"), QStringLiteral("VS Code command"), QStringLiteral("Status") });
		table->verticalHeader()->hide();
		table->setEditTriggers(QAbstractItemView::NoEditTriggers);
		table->setSelectionBehavior(QAbstractItemView::SelectRows);
		int row = 0;
		for (Binding& b : bindings())
		{
			table->setItem(row, 0, new QTableWidgetItem(sequenceOf(b).toString(QKeySequence::NativeText)));
			table->setItem(row, 1, new QTableWidgetItem(QString::fromUtf8(b.vscode)));
			table->setItem(row, 2, new QTableWidgetItem(b.action ? QStringLiteral("mapped") : QStringLiteral("reserved")));
			++row;
		}
		table->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
		table->resizeColumnToContents(0);
		layout->addWidget(table);
		auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close);
		QObject::connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
		layout->addWidget(buttons);
		dlg.exec();
	}

	struct Init
	{
		Init()
		{
			nplx::setItemName(funcItem[0], "Toggle VSCode Strict Keymap");
			funcItem[0]._pFunc = ToggleKeymap;
			nplx::setItemName(funcItem[1], "Show VSCode Coverage Summary");
			funcItem[1]._pFunc = ShowCoverage;
		}
	} init;

	void notify(SCNotification* n)
	{
		if (n->nmhdr.code == NPPN_READY)
			setEnabled(settings().getBool("Settings", "Enabled", true));
	}
	LRESULT message(UINT, WPARAM, LPARAM) { return TRUE; }
}

NPLX_PLUGIN_ENTRY_POINTS("VSCode Keymap NPP", funcItem, 2, notify, message)
