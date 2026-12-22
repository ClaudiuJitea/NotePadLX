// NotePadLX port of NppVim 1.15.0 by Himanshu (h-jangra). MIT License.
//
// Vim modes in the editor: Normal, Insert, Visual (character, line, block), the Ex command line (in the status bar),
// motions, text objects, operators, registers, marks, macros, search and substitution, nppvim.rc.
//
// NPLX: upstream's sources in upstream/ (patched where they used Windows: the clipboard, the configuration folder, the
// keyboard layouts, the IME, ShellExecute); this file is upstream's NppVim.cpp with
//   - its window procedure on the editors (SetWindowLongPtr) made an event filter of the application, for the events
//     of the editors, installed again when a document is activated so that it runs before the other plugins' filters:
//     a key is given to the upstream code as WM_KEYDOWN, then as WM_CHAR, and kept from the editor when handled
//   - its window procedure on Notepad++ (the Ctrl+D, U, R, F, B, O, I, V, A, X commands taken in Normal and Visual mode
//     when the settings say so): those keys taken from the shortcuts (ShortcutOverride) in those modes
//   - the dialogs in Qt; the keyboard layout switching does nothing (Linux has no layout per window); its settings are
//     kept

#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileInfo>
#include <QEventLoop>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QPointer>
#include <QProcess>
#include <QPushButton>
#include <QSpinBox>
#include <QVBoxLayout>

#include <dlfcn.h>

#include <algorithm>
#include <cmath>
#include <map>
#include <string>
#include <vector>

#include "windows.h"
#include "NplxPluginKit.h"
#include "Scintilla.h"
#include "Notepad_plus_msgs.h"
#include "menuCmdID.h"

// NPLX: View > Line Number is a preference in NotePadLX, as in recent Notepad++: the command does nothing
#ifndef IDM_VIEW_LINENUMBER
#define IDM_VIEW_LINENUMBER (IDM_VIEW + 12)
#endif

#include "NppVim.h"
#include "NormalMode.h"
#include "VisualMode.h"
#include "CommandMode.h"
#include "Utils.h"
#include "Motion.h"
#include "ConfigManager.h"
#include "OptionRegistry.h"
#include "Keymap.h"
#include "RcParser.h"
#include "Marks.h"

using nplx::host;

NppData nppData;
VimState state;

NormalMode* g_normalMode = nullptr;
VisualMode* g_visualMode = nullptr;
CommandMode* g_commandMode = nullptr;

const char* const PLUGIN_NAME = "NppVim";
const char* const kVersion = "1.15.0";
const int nbFunc = 8;
FuncItem funcItem[nbFunc];

static bool g_relNum = false;
static bool g_absNum = false;
// NPLX: the modifiers of the key being handled (upstream: GetKeyState)
static bool g_ctrlDown = false;
static bool g_shiftDown = false;

VimConfig g_config;
HKL g_userLayout = NULL;
HKL g_englishLayout = NULL;

// ---- NPLX: ::SendMessage, and what Windows did for the upstream sources

LRESULT SendMessage(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
	if (!hWnd || msg == WM_SETREDRAW)
		return 0;
	if (hWnd == host().data()._nppHandle)
		return host().npp(msg, wParam, lParam);
	return host().sciOn(hWnd, msg, wParam, lParam);
}

std::string nplxPluginDir()
{
	Dl_info info;
	if (!::dladdr(reinterpret_cast<void*>(&nplxPluginDir), &info) || !info.dli_fname)
		return std::string();
	const std::string path = info.dli_fname;
	return path.substr(0, path.find_last_of('/'));
}

void nplxSetIme(HWND hwnd, bool enabled)
{
	if (auto* w = static_cast<QWidget*>(hwnd))
		w->setAttribute(Qt::WA_InputMethodEnabled, enabled);
}

void nplxSetClipboard(const std::string& text) { QApplication::clipboard()->setText(QString::fromStdString(text)); }
std::string nplxGetClipboard() { return QApplication::clipboard()->text().toStdString(); }
void nplxOpenUrl(const wchar_t* url) { nplx::openUrl(nplx::narrow(url)); }

// the next character typed (upstream: a GetMessage loop until WM_CHAR), for :s///c
int nplxGetCharBlocking()
{
	struct Catcher : QObject
	{
		QEventLoop loop;
		int ch = 0;
		bool eventFilter(QObject*, QEvent* e) override
		{
			if (e->type() == QEvent::ShortcutOverride)
			{
				e->accept();
				return true;
			}
			if (e->type() != QEvent::KeyPress)
				return false;
			auto* k = static_cast<QKeyEvent*>(e);
			if (k->key() == Qt::Key_Escape)
				ch = 27;
			else if (k->key() == Qt::Key_Return || k->key() == Qt::Key_Enter)
				ch = 13;
			else if (!k->text().isEmpty())
				ch = k->text().at(0).unicode();
			else
				return true;
			loop.quit();
			return true;
		}
	} catcher;
	qApp->installEventFilter(&catcher);
	catcher.loop.exec();
	qApp->removeEventFilter(&catcher);
	return catcher.ch;
}

// :!cmd and :range!filter (upstream: CreateProcess of cmd.exe /c, 30 s at most)
bool nplxRunShell(const std::string& cmd, const std::string& dir, const std::string& input, std::string& out, std::string& err, int& exitCode)
{
	QProcess p;
	if (!dir.empty())
		p.setWorkingDirectory(QString::fromStdString(dir));
	p.start(QStringLiteral("/bin/sh"), { QStringLiteral("-c"), QString::fromStdString(cmd) });
	if (!p.waitForStarted(5000))
		return false;
	if (!input.empty())
		p.write(input.data(), static_cast<qint64>(input.size()));
	p.closeWriteChannel();
	if (!p.waitForFinished(30000))
		p.kill();
	out = p.readAllStandardOutput().toStdString();
	err = p.readAllStandardError().toStdString();
	exitCode = p.exitStatus() == QProcess::NormalExit ? p.exitCode() : -1;
	return true;
}

// the paths of the files open, those of the main view first (upstream: NPPM_GETOPENFILENAMES)
void nplxOpenFileNames(wchar_t** names, int count)
{
	int i = 0;
	for (int view : { MAIN_VIEW, SUB_VIEW })
	{
		const int n = static_cast<int>(host().npp(NPPM_GETNBOPENFILES, 0, view == MAIN_VIEW ? PRIMARY_VIEW : SECOND_VIEW));
		for (int pos = 0; pos < n && i < count; ++pos)
		{
			const LRESULT id = host().npp(NPPM_GETBUFFERIDFROMPOS, static_cast<WPARAM>(pos), view);
			if (id)
				host().npp(NPPM_GETFULLPATHFROMBUFFERID, static_cast<WPARAM>(id), reinterpret_cast<LPARAM>(names[i++]));
		}
	}
}

BOOL PathFileExistsW(const wchar_t* path) { return path && QFileInfo::exists(QString::fromWCharArray(path)); }
BOOL SetCurrentDirectoryW(const wchar_t* path) { return path && QDir::setCurrent(QString::fromWCharArray(path)); }
DWORD GetCurrentDirectoryW(DWORD size, wchar_t* buf)
{
	const std::wstring cur = QDir::currentPath().toStdWString();
	if (!buf || size == 0)
		return static_cast<DWORD>(cur.size() + 1);
	std::wcsncpy(buf, cur.c_str(), size - 1);
	buf[size - 1] = 0;
	return static_cast<DWORD>(std::min<size_t>(cur.size(), size - 1));
}

// the check mark of a NotePadLX menu command (upstream: GetMenuState)
static bool nplxMenuChecked(int cmd)
{
	if (cmd == IDM_VIEW_LINENUMBER)
	{
		// the line number margin shown
		HWND h = Utils::getCurrentScintillaHandle();
		return h && ::SendMessage(h, SCI_GETMARGINWIDTHN, 0, 0) > 0;
	}
	return false;
}

// Forward declarations
void ensureScintillaHooks();
void toggleVimMode();
void showConfigDialog();
void about();
void loadConfig();
void saveConfig();
void initializeOptions();
void updateRelativeLineNumbers(HWND hwnd, bool force = false);
void applyScintillaScrollPolicy(HWND hwnd);
void updateCursorForCurrentMode();

static char g_firstKey = 0;
static DWORD g_firstKeyTime = 0;

void setNppData(NppData data) {
    Utils::nppData = data;
}

bool isNativeLineNumberEnabled() {
    // NPLX: the check mark of View > Line Number (upstream: GetMenuState)
    return nplxMenuChecked(IDM_VIEW_LINENUMBER);
}

void applyScintillaScrollPolicy(HWND hwnd) {
    if (!hwnd || !IsWindow(hwnd)) return;
    auto val = OptionRegistry::getInstance().getOption("scrolloff");
    int scrolloff = std::holds_alternative<int>(val) ? std::get<int>(val) : 0;
    int slop = (scrolloff > 0) ? scrolloff : 1;
    ::SendMessage(hwnd, SCI_SETYCARETPOLICY, CARET_SLOP | CARET_EVEN | CARET_STRICT, slop);
    ::SendMessage(hwnd, SCI_SETVISIBLEPOLICY, CARET_SLOP | CARET_EVEN, slop);
}

void updateRelativeLineNumbers(HWND hwnd, bool force) {
    if (!hwnd || !state.vimEnabled) return;
    
    bool relNum = g_relNum;
    bool absNum = g_absNum;
    
    struct MarginState {
        int currentLine = -1;
        int firstVisibleLine = -1;
        int lastLineCount = -1;
        COLORREF lastBg = 0xFFFFFFFF;
        int lastWidth = -1;
        int lastDigits = -1;
        int charWidth = 0;
        bool lastRelNum = false;
        bool lastAbsNum = false;
        std::map<int, std::string> lastTexts;
    };
    static std::map<HWND, MarginState> states;
    auto& s = states[hwnd];

    if (force) {
        s.lastTexts.clear();
        s.currentLine = -1;
    }

    // Case 1: Everything Disabled (set nonu nornu)
    if (!relNum && !absNum) {
        if (s.lastRelNum || s.lastAbsNum || force) {
            // Restore native numbering margin type and clear our text
            ::SendMessage(hwnd, SCI_MARGINTEXTCLEARALL, 0, 0);
            ::SendMessage(hwnd, SCI_SETMARGINTYPEN, 0, SC_MARGIN_NUMBER);
            ::SendMessage(nppData._nppHandle, NPPM_SETLINENUMBERWIDTHMODE, 0, LINENUMWIDTH_CONSTANT);
            
            // Sync with NPP native toggle if it's still 'on'
            if (isNativeLineNumberEnabled()) {
                ::SendMessage(nppData._nppHandle, NPPM_MENUCOMMAND, 0, IDM_VIEW_LINENUMBER);
            }
            
            s.lastRelNum = false;
            s.lastAbsNum = false;
            s.lastWidth = 0;
            s.currentLine = -1;
            s.lastTexts.clear();
        }
        return;
    }

    // Case 2: Standard Absolute Numbers Only (set nu nornu)
    if (!relNum && absNum) {
        if (s.lastRelNum || !s.lastAbsNum || force) {
            ::SendMessage(hwnd, SCI_MARGINTEXTCLEARALL, 0, 0);
            ::SendMessage(hwnd, SCI_SETMARGINTYPEN, 0, SC_MARGIN_NUMBER);
            ::SendMessage(nppData._nppHandle, NPPM_SETLINENUMBERWIDTHMODE, 0, LINENUMWIDTH_DYNAMIC);

            // Sync with NPP native toggle if it's 'off'
            if (!isNativeLineNumberEnabled()) {
                ::SendMessage(nppData._nppHandle, NPPM_MENUCOMMAND, 0, IDM_VIEW_LINENUMBER);
            }
            
            s.lastRelNum = false;
            s.lastAbsNum = true;
            s.lastWidth = 50;
            s.currentLine = -1;
            s.lastTexts.clear();
        }
        return;
    }

    // Case 3: Relative numbering active (pure or hybrid)
    int currentLine = (int)::SendMessage(hwnd, SCI_LINEFROMPOSITION, ::SendMessage(hwnd, SCI_GETCURRENTPOS, 0, 0), 0);
    int firstVisibleLine = (int)::SendMessage(hwnd, SCI_GETFIRSTVISIBLELINE, 0, 0);
    int lineCount = (int)::SendMessage(hwnd, SCI_GETLINECOUNT, 0, 0);
    
    // Only update text if cursor moved, scrolled, or line count changed, unless forced
    if (!force && s.currentLine == currentLine && s.firstVisibleLine == firstVisibleLine && s.lastLineCount == lineCount && s.lastRelNum == relNum && s.lastAbsNum == absNum) return;
    s.currentLine = currentLine;
    s.firstVisibleLine = firstVisibleLine;
    s.lastLineCount = lineCount;
    s.lastRelNum = relNum;
    s.lastAbsNum = absNum;

    // Sync theme colors to our margin
    COLORREF bg = (COLORREF)::SendMessage(hwnd, SCI_STYLEGETBACK, STYLE_LINENUMBER, 0);
    
    // Check if we even need to update margin configuration type/offset
    if (::SendMessage(hwnd, SCI_GETMARGINTYPEN, 0, 0) != SC_MARGIN_RTEXT || force) {
        ::SendMessage(hwnd, SCI_SETMARGINTYPEN, 0, SC_MARGIN_RTEXT);
        ::SendMessage(hwnd, SCI_SETMARGINBACKN, 0, bg);
        ::SendMessage(hwnd, SCI_MARGINSETSTYLEOFFSET, STYLE_LINENUMBER, 0);
        
        // As suggested: Use constant width mode to prevent N++ fighting us
        ::SendMessage(nppData._nppHandle, NPPM_SETLINENUMBERWIDTHMODE, 0, LINENUMWIDTH_CONSTANT);
        
        s.lastBg = bg;
        s.charWidth = 0;
    } else if (s.lastBg != bg) {
        ::SendMessage(hwnd, SCI_SETMARGINBACKN, 0, bg);
        s.lastBg = bg;
        s.charWidth = 0;
    }

    // Dynamic width calculation - only update if it changed
    int digits = (int)log10((std::max)(1, lineCount)) + 1;
    int minDigits = 3; // 3 digits min + 1 space = 4 chars width minimum (Vim default numberwidth standard)
    int effectiveDigits = (std::max)(minDigits, digits);
    if (s.charWidth <= 0 || s.lastDigits != effectiveDigits || force) {
        s.charWidth = (int)::SendMessage(hwnd, SCI_TEXTWIDTH, STYLE_LINENUMBER, (LPARAM)"9");
        if (s.charWidth <= 0) s.charWidth = 8;
        s.lastDigits = effectiveDigits;
        int targetWidth = (effectiveDigits + 1) * s.charWidth;
        int actualWidth = (int)::SendMessage(hwnd, SCI_GETMARGINWIDTHN, 0, 0);
        if (actualWidth != targetWidth || s.lastWidth != targetWidth) {
            ::SendMessage(hwnd, SCI_SETMARGINWIDTHN, 0, targetWidth);
            s.lastWidth = targetWidth;
        }
    }

    int displayLines = (int)::SendMessage(hwnd, SCI_LINESONSCREEN, 0, 0);

    for (int i = 0; i <= displayLines; i++) {
        int displayLine = firstVisibleLine + i;
        int docLine = (int)::SendMessage(hwnd, SCI_DOCLINEFROMVISIBLE, displayLine, 0);
        if (docLine < 0 || docLine >= lineCount) continue;

        int rel = abs(docLine - currentLine);
        char buf[32];
        
        if (rel == 0) {
            // Proper Vim behavior: Hybrid only if 'number' is also on
            if (absNum) sprintf_s(buf, sizeof(buf), "%d", docLine + 1);
            else sprintf_s(buf, sizeof(buf), "0");
        } else {
            sprintf_s(buf, sizeof(buf), "%d", rel);
        }
        
        auto it = s.lastTexts.find(docLine);
        if (it == s.lastTexts.end() || it->second != buf) {
            s.lastTexts[docLine] = buf;
            ::SendMessage(hwnd, SCI_MARGINSETTEXT, docLine, (LPARAM)buf);
        }
    }
}

void initializeOptions() {
    auto& reg = OptionRegistry::getInstance();
    
    reg.registerOption("number", OptionType::Bool, false, [](const OptionValue& v) {
        g_absNum = std::get<bool>(v);
        HWND hwnd = Utils::getCurrentScintillaHandle();
        if (hwnd) {
            updateRelativeLineNumbers(hwnd, true);
        }
    }, "Show line numbers");

    reg.registerOption("relativenumber", OptionType::Bool, false, [](const OptionValue& v) {
        g_relNum = std::get<bool>(v);
        HWND hwnd = Utils::getCurrentScintillaHandle();
        if (hwnd) updateRelativeLineNumbers(hwnd, true);
    }, "Show relative line numbers");

    reg.registerOption("hlsearch", OptionType::Bool, true, nullptr, "Highlight search matches");
    reg.registerOption("ignorecase", OptionType::Bool, false, nullptr, "Ignore case in search");
    reg.registerOption("smartcase", OptionType::Bool, false, nullptr, "Override ignorecase if pattern contains uppercase");
    reg.registerOption("clipboard", OptionType::String, std::string("unnamed"), nullptr, "Clipboard settings");

    // Vim-specific Options
    reg.registerOption("expandtab", OptionType::Bool, false, [](const OptionValue& v) {
        HWND hwnd = Utils::getCurrentScintillaHandle();
        if (hwnd) ::SendMessage(hwnd, SCI_SETUSETABS, std::get<bool>(v) ? 0 : 1, 0);
    }, "Use spaces instead of tabs");

    reg.registerOption("tabstop", OptionType::Number, 4, [](const OptionValue& v) {
        HWND hwnd = Utils::getCurrentScintillaHandle();
        if (hwnd) ::SendMessage(hwnd, SCI_SETTABWIDTH, std::get<int>(v), 0);
    }, "Number of spaces that a <Tab> in the file counts for");

    reg.registerOption("shiftwidth", OptionType::Number, 4, [](const OptionValue& v) {
        HWND hwnd = Utils::getCurrentScintillaHandle();
        if (hwnd) ::SendMessage(hwnd, SCI_SETINDENT, std::get<int>(v), 0);
    }, "Number of spaces to use for each step of (auto)indent");

    reg.registerOption("wrap", OptionType::Bool, false, [](const OptionValue& v) {
        HWND hwnd = Utils::getCurrentScintillaHandle();
        if (hwnd) ::SendMessage(hwnd, SCI_SETWRAPMODE, std::get<bool>(v) ? SC_WRAP_WORD : SC_WRAP_NONE, 0);
    }, "Wrap long lines");

    reg.registerOption("cursorline", OptionType::Bool, false, [](const OptionValue& v) {
        HWND hwnd = Utils::getCurrentScintillaHandle();
        if (hwnd) ::SendMessage(hwnd, SCI_SETCARETSTICKY, std::get<bool>(v) ? 1 : 0, 0);
        // Note: CaretLine is typically configured in N++ settings directly, but we can try to toggle Scintilla's background caret line.
        if (hwnd) ::SendMessage(hwnd, SCI_SETCARETLINEVISIBLE, std::get<bool>(v) ? 1 : 0, 0);
    }, "Highlight the text line of the cursor");

    reg.registerOption("list", OptionType::Bool, false, [](const OptionValue& v) {
        HWND hwnd = Utils::getCurrentScintillaHandle();
        if (hwnd) ::SendMessage(hwnd, SCI_SETVIEWWS, std::get<bool>(v) ? SCWS_VISIBLEALWAYS : SCWS_INVISIBLE, 0);
    }, "Show whitespace characters");

    reg.registerOption("scrolloff", OptionType::Number, 0, [](const OptionValue&) {
        HWND hwnd = Utils::getCurrentScintillaHandle();
        if (hwnd) applyScintillaScrollPolicy(hwnd);
    }, "Minimal number of screen lines to keep above and below the cursor");

    reg.registerOption("keylayout", OptionType::Bool, false, [](const OptionValue& v) {
        g_config.enableKeyboardLayoutSwitching = std::get<bool>(v);
    }, "Automatically switch keyboard layout between English (Normal) and last used (Insert)");

    reg.registerOption("normallayout", OptionType::String, std::string("en-US"), [](const OptionValue& v) {
        g_config.normallayout = std::get<std::string>(v);
    }, "Keyboard layout for Normal mode");

    reg.registerOption("insertlayout", OptionType::String, std::string("system"), [](const OptionValue& v) {
        g_config.insertlayout = std::get<std::string>(v);
    }, "Keyboard layout for Insert mode");

    reg.registerOption("langmap", OptionType::String, std::string(""), [](const OptionValue& v) {
        Utils::parseLangmap(std::get<std::string>(v));
    }, "Translate characters in Normal/Visual modes");

    reg.registerOption("textwidth", OptionType::Number, 0, [](const OptionValue& v) {
        int width = 0;
        if (std::holds_alternative<int>(v)) {
            width = std::get<int>(v);
        } else if (std::holds_alternative<std::string>(v)) {
            try {
                width = std::stoi(std::get<std::string>(v));
            } catch (...) {
                width = 0;
            }
        } else if (std::holds_alternative<bool>(v)) {
            width = std::get<bool>(v) ? 80 : 0;
        }

        HWND mainWnd = nppData._scintillaMainHandle;
        HWND secondWnd = nppData._scintillaSecondHandle;

        if (width > 0) {
            if (mainWnd) {
                ::SendMessage(mainWnd, SCI_SETEDGECOLUMN, width, 0);
                ::SendMessage(mainWnd, SCI_SETEDGEMODE, EDGE_LINE, 0);
            }
            if (secondWnd) {
                ::SendMessage(secondWnd, SCI_SETEDGECOLUMN, width, 0);
                ::SendMessage(secondWnd, SCI_SETEDGEMODE, EDGE_LINE, 0);
            }
        } else {
            if (mainWnd) ::SendMessage(mainWnd, SCI_SETEDGEMODE, EDGE_NONE, 0);
            if (secondWnd) ::SendMessage(secondWnd, SCI_SETEDGEMODE, EDGE_NONE, 0);
        }
    }, "Maximum width of text that is being inserted");
}

void loadConfig() {
    ConfigManager::getInstance().loadConfig();
    ConfigManager::getInstance().ensureDefaultFiles();
    
    g_config.vimEnabled = ConfigManager::getInstance().isEnabled();
    
    ::SendMessage(nppData._nppHandle, NPPM_HIDESTATUSBAR, 0, ConfigManager::getInstance().isShowStatusBar() ? FALSE : TRUE);

    // Load RC file
    RcParser::getInstance().parseFile(ConfigManager::getInstance().getRcPath());
}

void saveConfig() {
    ConfigManager::getInstance().setEnabled(g_config.vimEnabled);
    ConfigManager::getInstance().saveConfig();
    ::SendMessage(nppData._nppHandle, NPPM_HIDESTATUSBAR, 0, ConfigManager::getInstance().isShowStatusBar() ? FALSE : TRUE);
}


bool checkEscapeSequence(char c) {
    DWORD currentTime = GetTickCount64();
    if (g_firstKey != 0 && currentTime - g_firstKeyTime > static_cast<DWORD>(g_config.escapeTimeout)) g_firstKey = 0;
    if (g_config.escapeKey == "custom" && !g_config.customEscape.empty()) {
        if (g_config.customEscape.find("ctrl+") == 0) return false;
        if (g_config.customEscape.length() == 2) {
            if (g_firstKey == 0) { if (c == g_config.customEscape[0]) { g_firstKey = c; g_firstKeyTime = currentTime; return false; } }
            else if (g_firstKey == g_config.customEscape[0] && c == g_config.customEscape[1]) { g_firstKey = 0; return true; }
        }
    }
    if (g_firstKey == 0) {
        if ((g_config.escapeKey == "jj" && c == 'j') || (g_config.escapeKey == "jk" && c == 'j') || (g_config.escapeKey == "kj" && c == 'k')) {
            g_firstKey = c; g_firstKeyTime = currentTime; return false;
        }
        return false;
    }
    if ((g_config.escapeKey == "jj" && g_firstKey == 'j' && c == 'j') || (g_config.escapeKey == "jk" && g_firstKey == 'j' && c == 'k') || (g_config.escapeKey == "kj" && g_firstKey == 'k' && c == 'j')) {
        g_firstKey = 0; return true;
    }
    g_firstKey = 0; return false;
}

static char translateVirtualKey(WPARAM wParam) {
    if (wParam >= VK_F1 && wParam <= VK_F12) {
        return (char)(0x80 + (wParam - VK_F1));
    }
    if (wParam == VK_TAB && g_shiftDown) {
        return (char)0x8C; // Shift-Tab
    }
    return 0;
}

// NPLX: upstream's window procedure of the editors, called by the event filter: kNotHandled lets the editor have the
// key (upstream: CallWindowProc(orig, ...))
const LRESULT kNotHandled = -1;
LRESULT vimProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM /*lParam*/) {
        if (!state.vimEnabled) return kNotHandled;

    if (state.bypassKeymap) {
        return kNotHandled;
    }

    if ((state.mode == NORMAL || state.mode == VISUAL) && msg == WM_KEYDOWN) {
        char specialKey = translateVirtualKey(wParam);
        if (specialKey != 0) {
            if (state.mode == NORMAL && g_normalKeymap && g_normalKeymap->handleKey(hwnd, specialKey)) {
                return 0;
            }
            if (state.mode == VISUAL && g_visualKeymap && g_visualKeymap->handleKey(hwnd, specialKey)) {
                return 0;
            }
        }

        bool ctrlPressed = g_ctrlDown;
        if (ctrlPressed) {
            if (wParam == 'Q') { if (state.mode == VISUAL && state.isBlockVisual) g_normalMode->enter(); else g_visualMode->enterBlock(hwnd); return 0; }
            if (wParam == 'D' && g_config.overrideCtrlD) { Motion::pageDown(hwnd); state.repeatCount = 0; return 0; }
            if (wParam == 'U' && g_config.overrideCtrlU) { Motion::pageUp(hwnd); state.repeatCount = 0; return 0; }
            if (wParam == 'R' && g_config.overrideCtrlR && state.mode == NORMAL) { ::SendMessage(hwnd, SCI_REDO, 0, 0); return 0; }
            if (wParam == 'F' && g_config.overrideCtrlF) { Motion::pageDown(hwnd); state.repeatCount = 0; return 0; }
            if (wParam == 'B' && g_config.overrideCtrlB) { Motion::pageUp(hwnd); state.repeatCount = 0; return 0; }
            if (wParam == 'O' && g_config.overrideCtrlO) { if (g_normalMode) g_normalMode->jumpBackward(hwnd); return 0; }
            if (wParam == 'I' && g_config.overrideCtrlI) { if (g_normalMode) g_normalMode->jumpForward(hwnd); return 0; }
            if (wParam == 'V' && g_config.overrideCtrlV) { if (state.mode == VISUAL && state.isBlockVisual) g_normalMode->enter(); else g_visualMode->enterBlock(hwnd); return 0; }
            if (wParam == 'A' && g_config.overrideCtrlA) { if (g_normalMode) g_normalMode->incrementNumber(hwnd, 1); return 0; }
            if (wParam == 'X' && g_config.overrideCtrlX) { if (g_normalMode) g_normalMode->decrementNumber(hwnd, 1); return 0; }
        }
    }

    if (state.commandMode) {
        if (msg == WM_KEYDOWN) {
            if (wParam == VK_RETURN) { g_commandMode->handleEnter(hwnd); return 0; }
            if (wParam == VK_ESCAPE) { Utils::clearSearchHighlights(hwnd); state.lastSearchMatchCount = -1; g_commandMode->exit(); return 0; }
            if (wParam == VK_BACK) { g_commandMode->handleBackspace(hwnd); return 0; }
        }
        if (msg == WM_CHAR) { 
            wchar_t wChar = (wchar_t)wParam;
            g_commandMode->handleKey(hwnd, wChar); 
            return 0; 
        }
        return kNotHandled;
    }

    if (state.mode == INSERT) {
        static DWORD lastInsertKeyTime = 0;
        DWORD currentTime = GetTickCount();
        if (g_insertKeymap && g_insertKeymap->hasPending() && currentTime - lastInsertKeyTime > static_cast<DWORD>(g_config.escapeTimeout)) {
            std::string pending = g_insertKeymap->getPendingSequence();
            g_insertKeymap->reset();
            for (char pc : pending) {
                char str[2] = { pc, '\0' };
                ::SendMessage(hwnd, SCI_ADDTEXT, 1, (LPARAM)str);
            }
        }

        if (msg == WM_KEYDOWN) {
            char specialKey = translateVirtualKey(wParam);
            if (specialKey != 0 && g_insertKeymap) {
                if (g_insertKeymap->handleKey(hwnd, specialKey)) {
                    lastInsertKeyTime = currentTime;
                    return 0;
                }
            }

            bool ctrlPressed = g_ctrlDown;
            if (ctrlPressed) {
                char ctrlChar = 0;
                if (wParam >= 'A' && wParam <= 'Z') ctrlChar = wParam - 'A' + 1;

                if (ctrlChar != 0 && g_insertKeymap && g_insertKeymap->handleKey(hwnd, ctrlChar)) {
                    lastInsertKeyTime = currentTime;
                    return 0;
                }

                if (wParam == 'W') {
                    ::SendMessage(hwnd, SCI_DELWORDLEFT, 0, 0);
                    return 0;
                }
                if (wParam == 'U') {
                    int pos = Utils::caretPos(hwnd);
                    int line = Utils::caretLine(hwnd);
                    int start = Utils::lineStart(hwnd, line);
                    if (pos > start) {
                        Utils::beginUndo(hwnd);
                        ::SendMessage(hwnd, SCI_DELETERANGE, start, pos - start);
                        Utils::endUndo(hwnd);
                    }
                    return 0;
                }
                if (wParam == 'H') {
                    ::SendMessage(hwnd, SCI_DELETEBACK, 0, 0);
                    return 0;
                }
                if (wParam == 'T') {
                    int line = Utils::caretLine(hwnd);
                    int indent = (int)::SendMessage(hwnd, SCI_GETLINEINDENTATION, line, 0);
                    auto val = OptionRegistry::getInstance().getOption("shiftwidth");
                    int shiftWidth = std::holds_alternative<int>(val) ? std::get<int>(val) : 4;
                    Utils::beginUndo(hwnd);
                    ::SendMessage(hwnd, SCI_SETLINEINDENTATION, line, indent + shiftWidth);
                    Utils::endUndo(hwnd);
                    return 0;
                }
                if (wParam == 'D') {
                    int line = Utils::caretLine(hwnd);
                    int indent = (int)::SendMessage(hwnd, SCI_GETLINEINDENTATION, line, 0);
                    auto val = OptionRegistry::getInstance().getOption("shiftwidth");
                    int shiftWidth = std::holds_alternative<int>(val) ? std::get<int>(val) : 4;
                    Utils::beginUndo(hwnd);
                    ::SendMessage(hwnd, SCI_SETLINEINDENTATION, line, (std::max)(0, indent - shiftWidth));
                    Utils::endUndo(hwnd);
                    return 0;
                }
            }
        }

        if (msg == WM_CHAR) {
            wchar_t wChar = (wchar_t)wParam;
            char c = (char)wChar;

            if (g_insertKeymap && g_insertKeymap->handleKey(hwnd, c)) {
                lastInsertKeyTime = currentTime;
                return 0;
            }

            if (state.recordingInsertMacro && wChar != VK_ESCAPE) {
                std::string utf8 = Utils::toUtf8(wChar);
                for (char ch : utf8) state.insertMacroBuffers.back().push_back(ch);
            }
            if (state.recordingMacro && g_macroDepth == 0 && wChar != VK_ESCAPE) {
                std::string utf8 = Utils::toUtf8(wChar);
                for (char ch : utf8) state.macroBuffer.push_back(ch);
            }
            if ((int)wParam == VK_ESCAPE) {
                ::SendMessage(hwnd, SCI_SETOVERTYPE, false, 0);
                g_firstKey = 0;
                if (state.recordingInsertMacro) {
                    state.insertMacroBuffers.back().push_back('\x1B');
                    state.recordingInsertMacro = false;
                }
                if (state.recordingMacro && g_macroDepth == 0) {
                    state.macroBuffer.push_back('\x1B');
                }
                g_normalMode->enter();
                return 0;
            }
            if (g_config.escapeKey != "esc" && checkEscapeSequence((char)wParam)) {
                if (state.recordingInsertMacro && !state.insertMacroBuffers.empty()) {
                    state.insertMacroBuffers.back().push_back('\x1B');
                    state.recordingInsertMacro = false;
                }
                if (state.recordingMacro && g_macroDepth == 0) {
                    size_t escLen = g_config.escapeKey.length();
                    if (escLen > 1) {
                        for (size_t i = 0; i < escLen - 1 && !state.macroBuffer.empty(); ++i) {
                            state.macroBuffer.pop_back();
                        }
                    }
                    state.macroBuffer.push_back('\x1B');
                }
                int pos = (int)::SendMessage(hwnd, SCI_GETCURRENTPOS, 0, 0);
                if (pos >= 1) {
                    ::SendMessage(hwnd, SCI_SETSEL, pos - 1, pos);
                    ::SendMessage(hwnd, SCI_REPLACESEL, 0, (LPARAM)"");
                }
                ::SendMessage(hwnd, SCI_SETOVERTYPE, false, 0);
                g_normalMode->enter();
                return 0;
            }
        }
        return kNotHandled;
    }

    if (msg == WM_CHAR) {
        wchar_t wChar = (wchar_t)wParam;
        char c = Utils::applyLangmap(wChar);
        if (c == 0) return 0; // Consume unmapped non-ASCII in Normal/Visual mode to prevent text insertion

        if (c == 27) {
            if (state.recordingMacro && g_macroDepth == 0 && state.mode == VISUAL) {
                state.macroBuffer.push_back(27);
            }
            g_firstKey = 0;
            g_normalMode->enter();
            return 0;
        }
        if (state.mode == NORMAL) { g_normalMode->handleKey(hwnd, c); return 0; }
        else if (state.mode == VISUAL) { g_visualMode->handleKey(hwnd, c); return 0; }
    }
    return kNotHandled;
}

void updateCursorForCurrentMode() {
    HWND hwndEdit = Utils::getCurrentScintillaHandle();
    if (!hwndEdit || !IsWindow(hwndEdit)) return;
    if (state.vimEnabled) {
        if (state.mode == NORMAL || state.mode == VISUAL) ::SendMessage(hwndEdit, SCI_SETCARETSTYLE, CARETSTYLE_BLOCK, 0);
        else if (state.mode == INSERT) ::SendMessage(hwndEdit, SCI_SETCARETSTYLE, CARETSTYLE_LINE, 0);
    } else ::SendMessage(hwndEdit, SCI_SETCARETSTYLE, CARETSTYLE_LINE, 0);
}

void toggleVimMode() {
    state.vimEnabled = !state.vimEnabled; g_config.vimEnabled = state.vimEnabled; saveConfig();
    nplx::host().setMenuCheck(funcItem[0], state.vimEnabled);
    if (state.vimEnabled) {
        ensureScintillaHooks();
        g_normalMode->enter();
        updateCursorForCurrentMode();
        Utils::setStatus(TEXT("-- NORMAL --"));
    }
    else {
        Utils::setStatus(TEXT(" "));
        HWND mainWnd = nppData._scintillaMainHandle;
        HWND secondWnd = nppData._scintillaSecondHandle;
        if (mainWnd && IsWindow(mainWnd)) Utils::enableIme(mainWnd);
        if (secondWnd && IsWindow(secondWnd)) Utils::enableIme(secondWnd);
        updateCursorForCurrentMode();
    }
}

void reloadConfiguration() { 
    if (g_normalMode) delete g_normalMode; 
    if (g_visualMode) delete g_visualMode; 
    if (g_commandMode) delete g_commandMode;
    
    Keymap::clearAllDynamicMappings();
    CommandMode::clearUserCommands();
    OptionRegistry::getInstance().resetToDefaults();

    g_normalMode = new NormalMode(state); 
    g_visualMode = new VisualMode(state); 
    g_commandMode = new CommandMode(state);

    loadConfig(); 
    Utils::setStatus(TEXT("Configuration reloaded")); 
}
void editRcFile() { ConfigManager::getInstance().editRc(); }
void editIniFile() { ConfigManager::getInstance().editIni(); }


void onNotify(SCNotification* notifyCode) {
    if (!notifyCode) return;

    if ((notifyCode->nmhdr.code == NPPN_BUFFERACTIVATED || notifyCode->nmhdr.code == NPPN_READY) && state.vimEnabled) {
        HWND hwnd = Utils::getCurrentScintillaHandle();
        ensureScintillaHooks(); 
        updateCursorForCurrentMode();
        // Force update immediately
        if (hwnd && IsWindow(hwnd)) {
            applyScintillaScrollPolicy(hwnd);
            updateRelativeLineNumbers(hwnd, true);
        }
    }

    if (notifyCode->nmhdr.code == NPPN_WORDSTYLESUPDATED || notifyCode->nmhdr.code == NPPN_DARKMODECHANGED) {
        HWND hwnd = Utils::getCurrentScintillaHandle();
        if (hwnd) {
            ::SendMessage(hwnd, SCI_SETMARGINTYPEN, 0, SC_MARGIN_NUMBER);
            updateRelativeLineNumbers(hwnd, true);
        }
    }

    if (notifyCode->nmhdr.code == NPPN_FILESAVED) {
        TCHAR savedPath[MAX_PATH];
        if (::SendMessage(nppData._nppHandle, NPPM_GETFULLPATHFROMBUFFERID, notifyCode->nmhdr.idFrom, (LPARAM)savedPath) != 0) {
            std::string rcPath = ConfigManager::getInstance().getRcPath();
            std::string iniPath = ConfigManager::getInstance().getConfigPath();
#ifdef UNICODE
            std::string sSavedPath = Utils::toUtf8(savedPath);
#else
            std::string sSavedPath(savedPath);
#endif
            auto normalize = [](std::string p) { return p; }; // NPLX: case-sensitive paths
            std::string normSaved = normalize(sSavedPath);
            std::string normRc = normalize(rcPath);
            std::string normIni = normalize(iniPath);
            if (normSaved == normRc || normSaved == normIni) {
                reloadConfiguration();
            }
        }
    }

    if (notifyCode->nmhdr.code == SCN_UPDATEUI) {
        // Always update on selection/scroll/content change
        if (notifyCode->updated & (SC_UPDATE_SELECTION | SC_UPDATE_V_SCROLL | SC_UPDATE_CONTENT)) {
            updateRelativeLineNumbers((HWND)notifyCode->nmhdr.hwndFrom);
        }
    }

    if (notifyCode->nmhdr.code == SCN_MODIFIED) {
        if (notifyCode->modificationType & (SC_MOD_INSERTTEXT | SC_MOD_DELETETEXT)) {
            Marks::recordLastChange((HWND)notifyCode->nmhdr.hwndFrom);
        }
    }
}


// ---- NPLX: the event filter on the editors (upstream: ScintillaHookProc as their window procedure)

static WPARAM virtualKey(const QKeyEvent* k)
{
	const int key = k->key();
	if (key >= Qt::Key_A && key <= Qt::Key_Z)
		return static_cast<WPARAM>('A' + (key - Qt::Key_A));
	if (key >= Qt::Key_0 && key <= Qt::Key_9)
		return static_cast<WPARAM>('0' + (key - Qt::Key_0));
	if (key >= Qt::Key_F1 && key <= Qt::Key_F12)
		return static_cast<WPARAM>(VK_F1 + (key - Qt::Key_F1));
	switch (key)
	{
		case Qt::Key_Tab:
		case Qt::Key_Backtab: return VK_TAB;
		case Qt::Key_Return:
		case Qt::Key_Enter: return VK_RETURN;
		case Qt::Key_Escape: return VK_ESCAPE;
		case Qt::Key_Backspace: return VK_BACK;
		default: return 0;
	}
}

// the characters of the key (upstream: the WM_CHAR messages TranslateMessage made of it)
static std::vector<wchar_t> characters(const QKeyEvent* k, WPARAM vk)
{
	switch (k->key())
	{
		case Qt::Key_Escape: return { 27 };
		case Qt::Key_Return:
		case Qt::Key_Enter: return { 13 };
		case Qt::Key_Backspace: return { 8 };
		case Qt::Key_Tab: return { 9 };
		case Qt::Key_Backtab: return {};
		default: break;
	}
	const Qt::KeyboardModifiers mods = k->modifiers();
	if ((mods & Qt::ControlModifier) && !(mods & Qt::AltModifier))
	{
		if (vk >= 'A' && vk <= 'Z')
			return { static_cast<wchar_t>(vk - 'A' + 1) };
		return {};
	}
	std::vector<wchar_t> chars;
	for (const uint cp : k->text().toUcs4())
		if (cp >= 32 && cp != 127)
			chars.push_back(static_cast<wchar_t>(cp));
	return chars;
}

// in Normal and Visual mode the Ctrl keys NppVim takes are kept from the shortcuts of NotePadLX
static bool takesShortcut(const QKeyEvent* k)
{
	if (!state.vimEnabled || state.bypassKeymap || state.commandMode || (state.mode != NORMAL && state.mode != VISUAL))
		return false;
	const Qt::KeyboardModifiers mods = k->modifiers() & (Qt::ControlModifier | Qt::AltModifier | Qt::ShiftModifier | Qt::MetaModifier);
	if (mods != Qt::ControlModifier)
		return false;
	switch (virtualKey(k))
	{
		case 'Q': return true;
		case 'D': return g_config.overrideCtrlD;
		case 'U': return g_config.overrideCtrlU;
		case 'R': return g_config.overrideCtrlR && state.mode == NORMAL;
		case 'F': return g_config.overrideCtrlF;
		case 'B': return g_config.overrideCtrlB;
		case 'O': return g_config.overrideCtrlO;
		case 'I': return g_config.overrideCtrlI;
		case 'V': return g_config.overrideCtrlV;
		case 'A': return g_config.overrideCtrlA;
		case 'X': return g_config.overrideCtrlX;
		default: return false;
	}
}

class KeyFilter : public QObject
{
public:
	bool eventFilter(QObject* obj, QEvent* e) override
	{
		if (!state.vimEnabled)
			return false;
		// an application filter (other plugins' filters of the application run before those of the editors): the
		// events of the two editors
		if (obj != nppData._scintillaMainHandle && obj != nppData._scintillaSecondHandle)
			return false;
		HWND hwnd = obj;
		if (e->type() == QEvent::FocusIn)
		{
			nplx::post([hwnd] {
				Utils::updateImeForMode(hwnd, state.mode);
				updateCursorForCurrentMode();
			});
			return false;
		}
		if (e->type() == QEvent::ShortcutOverride)
		{
			auto* k = static_cast<QKeyEvent*>(e);
			// Escape and the keys of the Ex command line are the editor's
			if (takesShortcut(k) || (state.commandMode && !(k->modifiers() & (Qt::ControlModifier | Qt::AltModifier))))
			{
				e->accept();
				return true;
			}
			return false;
		}
		if (e->type() != QEvent::KeyPress)
			return false;
		auto* k = static_cast<QKeyEvent*>(e);
		g_ctrlDown = k->modifiers() & Qt::ControlModifier;
		g_shiftDown = (k->modifiers() & Qt::ShiftModifier) || k->key() == Qt::Key_Backtab;
		const WPARAM vk = virtualKey(k);
		if (vk && vimProc(hwnd, WM_KEYDOWN, vk, 0) != kNotHandled)
			return true;
		if (k->key() == Qt::Key_Escape)
		{
			// upstream: the editor had WM_KEYDOWN before WM_CHAR
			::SendMessage(hwnd, SCI_AUTOCCANCEL, 0, 0);
			::SendMessage(hwnd, SCI_CALLTIPCANCEL, 0, 0);
		}
		bool handled = false;
		for (const wchar_t c : characters(k, vk))
			if (vimProc(hwnd, WM_CHAR, static_cast<WPARAM>(c), 0) != kNotHandled)
				handled = true;
		return handled;
	}
};

static KeyFilter* g_keyFilter = nullptr;

void ensureScintillaHooks() {
    if (!g_keyFilter)
        g_keyFilter = new KeyFilter;
    // the latest filter of the application runs first: installed again, after the notification
    qApp->removeEventFilter(g_keyFilter);
    qApp->installEventFilter(g_keyFilter);
    nplx::post([] {
        qApp->removeEventFilter(g_keyFilter);
        qApp->installEventFilter(g_keyFilter);
    });
    applyScintillaScrollPolicy(nppData._scintillaMainHandle);
    applyScintillaScrollPolicy(nppData._scintillaSecondHandle);
    if (state.vimEnabled) {
        Utils::syncAllScintillaIme();
    }
}

// ---- NPLX: the dialogs in Qt (upstream: IDD_CONFIG, IDD_ABOUT)

static QWidget* mainWindow() { return static_cast<QWidget*>(nppData._nppHandle); }

void showConfigDialog()
{
	QDialog dlg(mainWindow());
	dlg.setObjectName(QStringLiteral("NppVimConfig"));
	dlg.setWindowTitle(QStringLiteral("NppVim Configuration"));
	auto* layout = new QVBoxLayout(&dlg);
	auto* escBox = new QGroupBox(QStringLiteral("Escape"), &dlg);
	auto* escForm = new QFormLayout(escBox);
	auto* escape = new QComboBox(escBox);
	escape->setObjectName(QStringLiteral("escapeKey"));
	const QStringList escKeys = { QStringLiteral("esc"), QStringLiteral("jj"), QStringLiteral("jk"), QStringLiteral("kj"), QStringLiteral("custom") };
	escape->addItems({ QStringLiteral("Esc"), QStringLiteral("jj"), QStringLiteral("jk"), QStringLiteral("kj"), QStringLiteral("Custom") });
	escape->setCurrentIndex(std::max<qsizetype>(0, escKeys.indexOf(QString::fromStdString(g_config.escapeKey))));
	escForm->addRow(QStringLiteral("Escape key:"), escape);
	auto* custom = new QLineEdit(QString::fromStdString(g_config.customEscape), escBox);
	custom->setObjectName(QStringLiteral("customEscape"));
	custom->setMaxLength(2);
	custom->setEnabled(escape->currentIndex() == 4);
	escForm->addRow(QStringLiteral("Custom sequence:"), custom);
	auto* timeout = new QSpinBox(escBox);
	timeout->setObjectName(QStringLiteral("escapeTimeout"));
	timeout->setRange(100, 1000);
	timeout->setSuffix(QStringLiteral(" ms"));
	timeout->setValue(g_config.escapeTimeout);
	escForm->addRow(QStringLiteral("Sequence timeout:"), timeout);
	QObject::connect(escape, &QComboBox::currentIndexChanged, custom, [custom](int i) { custom->setEnabled(i == 4); });
	layout->addWidget(escBox);

	auto* ctrlBox = new QGroupBox(QStringLiteral("Keys taken from NotePadLX in Normal and Visual mode"), &dlg);
	auto* ctrlGrid = new QFormLayout(ctrlBox);
	struct Override { const char* name; const char* text; bool* value; };
	const Override overrides[] = {
		{ "ctrlD", "Ctrl+D: half page down", &g_config.overrideCtrlD }, { "ctrlU", "Ctrl+U: half page up", &g_config.overrideCtrlU },
		{ "ctrlR", "Ctrl+R: redo", &g_config.overrideCtrlR }, { "ctrlF", "Ctrl+F: page down", &g_config.overrideCtrlF },
		{ "ctrlB", "Ctrl+B: page up", &g_config.overrideCtrlB }, { "ctrlO", "Ctrl+O: jump back", &g_config.overrideCtrlO },
		{ "ctrlI", "Ctrl+I: jump forward", &g_config.overrideCtrlI }, { "ctrlV", "Ctrl+V: visual block", &g_config.overrideCtrlV },
		{ "ctrlA", "Ctrl+A: increment number", &g_config.overrideCtrlA }, { "ctrlX", "Ctrl+X: decrement number", &g_config.overrideCtrlX },
	};
	std::vector<QCheckBox*> overrideBoxes;
	for (const Override& o : overrides)
	{
		auto* c = new QCheckBox(QLatin1String(o.text), ctrlBox);
		c->setObjectName(QLatin1String(o.name));
		c->setChecked(*o.value);
		ctrlGrid->addRow(c);
		overrideBoxes.push_back(c);
	}
	layout->addWidget(ctrlBox);
	auto* clipBox = new QGroupBox(QStringLiteral("Clipboard"), &dlg);
	auto* clipForm = new QFormLayout(clipBox);
	auto* dClip = new QCheckBox(QStringLiteral("d stores in the clipboard"), clipBox);
	dClip->setObjectName(QStringLiteral("dClipboard"));
	dClip->setChecked(g_config.dStoreClipboard);
	auto* cClip = new QCheckBox(QStringLiteral("c stores in the clipboard"), clipBox);
	cClip->setObjectName(QStringLiteral("cClipboard"));
	cClip->setChecked(g_config.cStoreClipboard);
	auto* xClip = new QCheckBox(QStringLiteral("x stores in the clipboard"), clipBox);
	xClip->setObjectName(QStringLiteral("xClipboard"));
	xClip->setChecked(g_config.xStoreClipboard);
	clipForm->addRow(dClip);
	clipForm->addRow(cClip);
	clipForm->addRow(xClip);
	layout->addWidget(clipBox);
	auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel | QDialogButtonBox::Reset, &dlg);
	layout->addWidget(buttons);
	QObject::connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
	QObject::connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
	QObject::connect(buttons->button(QDialogButtonBox::Reset), &QPushButton::clicked, &dlg, [&] {
		escape->setCurrentIndex(0);
		timeout->setValue(300);
		custom->clear();
		for (QCheckBox* c : overrideBoxes)
			c->setChecked(false);
		dClip->setChecked(true);
		cClip->setChecked(true);
		xClip->setChecked(true);
	});
	if (dlg.exec() != QDialog::Accepted)
		return;
	g_config.escapeKey = escKeys[escape->currentIndex()].toStdString();
	g_config.customEscape = custom->text().toStdString();
	g_config.escapeTimeout = timeout->value();
	for (size_t i = 0; i < overrideBoxes.size(); ++i)
		*overrides[i].value = overrideBoxes[i]->isChecked();
	g_config.dStoreClipboard = dClip->isChecked();
	g_config.cStoreClipboard = cClip->isChecked();
	g_config.xStoreClipboard = xClip->isChecked();
	saveConfig();
}

void about()
{
	nplx::showAbout(NPLX_PORT_INFO, "Vim modes, by Himanshu. MIT License.\n:help shows the help, :tutor the key bindings.");
}


static bool g_started = false;

static void start()
{
	if (g_started)
		return;
	g_started = true;
	initializeOptions();
	g_normalMode = new NormalMode(state); g_visualMode = new VisualMode(state); g_commandMode = new CommandMode(state);
	loadConfig();
	state.vimEnabled = g_config.vimEnabled;
	nplx::host().setMenuCheck(funcItem[0], state.vimEnabled);
	if (state.vimEnabled) {
        ensureScintillaHooks();
        g_normalMode->enter();
        updateCursorForCurrentMode();
        Utils::syncAllScintillaIme();
    }
}

static FuncItem* menuItems()
{
	static bool done = false;
	if (!done)
	{
		done = true;
		nppData = host().data();
		setNppData(nppData);
		auto set = [](int i, const char* name, PFUNCPLUGINCMD fn) {
			nplx::setItemName(funcItem[i], name);
			funcItem[i]._pFunc = fn;
		};
		set(0, "Toggle Vim Mode", toggleVimMode);
		set(1, "Configuration Dialog", showConfigDialog);
		set(2, "Reload nppvim.rc", reloadConfiguration);
		set(4, "Edit nppvim.rc", editRcFile);
		set(5, "Edit config.ini", editIniFile);
		set(7, "About", about);
	}
	return funcItem;
}

static void notify(SCNotification* n)
{
	if (!n)
		return;
	if (n->nmhdr.hwndFrom == host().data()._nppHandle && n->nmhdr.code == NPPN_READY)
		start();
	if (!g_started)
		return;
	if (n->nmhdr.hwndFrom == host().data()._nppHandle && n->nmhdr.code == NPPN_SHUTDOWN)
	{
		if (g_keyFilter)
			qApp->removeEventFilter(g_keyFilter);
		return;
	}
	onNotify(n);
}

static LRESULT vimMessageProc(UINT, WPARAM, LPARAM) { return TRUE; }

// NPLX: for the tests
NPLX_PLUGIN_EXPORT int nplxVimMode() { return state.vimEnabled ? static_cast<int>(state.mode) : -1; }
NPLX_PLUGIN_EXPORT bool nplxVimCommandMode() { return state.commandMode; }

NPLX_PLUGIN_ENTRY_POINTS(PLUGIN_NAME, menuItems(), nbFunc, notify, vimMessageProc)
