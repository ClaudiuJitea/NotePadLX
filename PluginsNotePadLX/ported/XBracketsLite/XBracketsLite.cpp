// NotePadLX port of XBrackets Lite 2.0.4 by Vitaliy Dovgan (DV). GNU GPL v3 or later.
//
// Autocompletion of brackets and quotes (also multi-character ones, as configured), highlighting of the brackets at
// the caret, and going to or selecting the matching or nearest brackets.
//
// NPLX: upstream's logic and options (upstream/XBracketsLogic, XBracketsOptions, XBracketsCommon, json11) are kept,
// sending to the editor through upstream/core with a Linux base.h; this file replaces XBracketsPlugin.cpp and
// XBracketsMenu.cpp:
//   - a typed character is taken from the editor views by an event filter before the editor gets it (upstream
//     subclassed the Scintilla windows for WM_CHAR)
//   - the user configuration (XBrackets_UserConfig.json in the plugins configuration folder) is watched with
//     QFileSystemWatcher (upstream: a watcher thread)
//   - autocompletion is not turned off while a macro is recorded or played (upstream hooked Notepad++'s window for the
//     macro commands)

#include <QApplication>
#include <QFileInfo>
#include <QFileSystemWatcher>
#include <QKeyEvent>
#include <QPointer>
#include <QTimer>

#include <dlfcn.h>

#include <chrono>
#include <string>

#include "NplxPluginKit.h"

#include "XBracketsLogic.h"
#include "XBracketsOptions.h"

using nplx::host;
using tstr = XBrackets::tstr;

// ---- upstream/core: ::SendMessage and the string conversions of base.h

LRESULT SendMessage(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
	if (!hWnd || uMsg == WM_SETREDRAW)
		return 0;
	if (hWnd == host().data()._nppHandle)
		return host().npp(uMsg, wParam, lParam);
	return host().sciOn(hWnd, uMsg, wParam, lParam);
}

std::string nplxToUtf8(const std::wstring& s) { return QString::fromStdWString(s).toStdString(); }
std::wstring nplxFromUtf8(const std::string& s) { return QString::fromStdString(s).toStdWString(); }

namespace
{
const char* const kPluginName = "XBrackets Lite";

// upstream's PluginCommunication/xbrackets_msgs.h, for the other plugins
const long XBRM_GETMATCHINGBRACKETS = 0x0201;
const long XBRM_GETNEARESTBRACKETS = 0x0202;
struct tXBracketsPairStruct
{
	const char* pszLeftBr;
	const char* pszRightBr;
	Sci_Position nLeftBrLen;
	Sci_Position nRightBrLen;
	Sci_Position nLeftBrPos;
	Sci_Position nRightBrPos;
	Sci_Position nPos;
};

enum Command { CmdAutocomplete, CmdHighlight, CmdSettings, Sep1, CmdGoMatching, CmdGoNearest, CmdSelMatching, CmdSelNearest,
	Sep2, CmdHelp, CmdAbout, CommandCount };
FuncItem g_items[CommandCount];

QString pluginDir()
{
	Dl_info info;
	if (!::dladdr(reinterpret_cast<void*>(&pluginDir), &info) || !info.dli_fname)
		return QString();
	return QFileInfo(QString::fromUtf8(info.dli_fname)).absolutePath();
}

void messageBox(const tstr& text, bool error = false) { nplx::messageBox(kPluginName, nplxToUtf8(text), error); }

class Plugin
{
public:
	CXBracketsLogic logic;
	CNppMessager nppMsgr;
	bool ready = false;

	struct HighlightPair
	{
		Sci_Position nLeftBrPos = -1;
		Sci_Position nLeftBrLen = 0;
		Sci_Position nRightBrPos = -1;
		Sci_Position nRightBrLen = 0;
	} hlBrPair[2];
	int hlSciIdx = -1;
	int hlInd = -1;
	int hlIndByNpp = -1;
	Sci_Position textLength = 0;
	bool adjustingRightBr = false;
	QTimer* hlTimer = nullptr;
	std::chrono::steady_clock::time_point lastTextChange;
	QFileSystemWatcher* watcher = nullptr;
	tstr userConfig, staticConfig;

	void setInfo(const NppData& data)
	{
		logic.SetNppData(data);
		nppMsgr.setNppData(data);
	}

	bool updateFileInfo(unsigned int flags)
	{
		CSciMessager sci(nppMsgr.getCurrentScintillaWnd());
		textLength = sci.getTextLength();
		return logic.UpdateFileType(flags);
	}

	bool highlightEnabled() const
	{
		if (hlInd < 0)
			return false;
		const auto max = static_cast<Sci_Position>(GetOptions().getHighlightMaxTextLength());
		return max == 0 || max >= textLength;
	}

	void clearActive(int which = -1)
	{
		const int from = (which == 0 || which == 1) ? which : 0;
		const int to = (which == 0 || which == 1) ? which + 1 : 2;
		for (int i = from; i < to; ++i)
		{
			if (hlBrPair[i].nLeftBrPos != -1 && hlBrPair[i].nRightBrPos != -1 && hlIndByNpp >= 0)
			{
				CSciMessager sci(nppMsgr.getCurrentScintillaWndByIdx(i));
				sci.SendSciMsg(SCI_SETINDICATORCURRENT, hlInd);
				sci.SendSciMsg(SCI_INDICATORCLEARRANGE, hlBrPair[i].nLeftBrPos, hlBrPair[i].nLeftBrLen);
				sci.SendSciMsg(SCI_INDICATORCLEARRANGE, hlBrPair[i].nRightBrPos, hlBrPair[i].nRightBrLen);
				hlBrPair[i].nLeftBrPos = -1;
				hlBrPair[i].nRightBrPos = -1;
			}
		}
		if (hlBrPair[0].nLeftBrPos == -1 && hlBrPair[1].nLeftBrPos == -1)
			hlSciIdx = -1;
	}

	void highlightActive(Sci_Position pos)
	{
		const int idx = nppMsgr.getCurrentScintillaIdx();
		HighlightPair& pair = hlBrPair[idx];
		CSciMessager sci(nppMsgr.getCurrentScintillaWndByIdx(idx));
		if (!highlightEnabled() || pair.nLeftBrPos != -1)
			return;
		if (pos < 0)
			pos = sci.getCurrentPos();
		const auto* item = logic.FindBracketsByPos(pos, true);
		if (!item || !allocateIndicator())
			return;
		pair.nLeftBrLen = static_cast<Sci_Position>(item->pBrPair->leftBr.length());
		pair.nLeftBrPos = item->nLeftBrPos - pair.nLeftBrLen;
		pair.nRightBrLen = static_cast<Sci_Position>(item->pBrPair->rightBr.length());
		pair.nRightBrPos = item->nRightBrPos;
		hlSciIdx = idx;
		sci.SendSciMsg(SCI_SETINDICATORCURRENT, hlInd);
		sci.SendSciMsg(SCI_INDICATORFILLRANGE, pair.nLeftBrPos, pair.nLeftBrLen);
		sci.SendSciMsg(SCI_INDICATORFILLRANGE, pair.nRightBrPos, pair.nRightBrLen);
	}

	// the highlight once the typing has paused (upstream HlTimerProc)
	void startHighlightTimer(int intervalMs, bool now)
	{
		if (!hlTimer)
		{
			hlTimer = new QTimer;
			QObject::connect(hlTimer, &QTimer::timeout, [this] {
				const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - lastTextChange).count();
				if (elapsed >= static_cast<long long>(GetOptions().getHighlightTypingDelayMs()))
				{
					hlTimer->stop();
					highlightActive(-1);
				}
			});
		}
		if (now)
			lastTextChange = std::chrono::steady_clock::now() - std::chrono::milliseconds(GetOptions().getHighlightTypingDelayMs());
		if (!hlTimer->isActive())
			hlTimer->start(std::max(1, intervalMs));
	}

	// NPLX: the indicator is reserved from the editor when the first brackets are highlighted, not at start: the
	// editor's indicators for plugins are few
	void updateHighlightStyle()
	{
		hlInd = GetOptions().getHighlightSciStyleIndIdx() >= 0 && hlIndByNpp != -2 ? (hlIndByNpp >= 0 ? hlIndByNpp : 0) : -1;
		if (hlIndByNpp >= 0)
			styleIndicator();
	}

	bool allocateIndicator()
	{
		if (hlIndByNpp >= 0)
			return true;
		if (hlIndByNpp == -2)
			return false; // none left
		int ind = -1;
		if (!host().npp(NPPM_ALLOCATEINDICATOR, 1, reinterpret_cast<LPARAM>(&ind)) || ind < 0)
		{
			hlIndByNpp = -2;
			hlInd = -1;
			return false;
		}
		hlIndByNpp = ind;
		hlInd = ind;
		styleIndicator();
		return true;
	}

	void styleIndicator()
	{
		for (int i = 0; i < 2; ++i)
		{
			CSciMessager sci(nppMsgr.getCurrentScintillaWndByIdx(i));
			sci.SendSciMsg(SCI_INDICSETSTYLE, hlIndByNpp, GetOptions().getHighlightSciStyleIndType());
			sci.SendSciMsg(SCI_INDICSETFORE, hlIndByNpp, GetOptions().getHighlightSciColor());
		}
	}

	void updateMenu()
	{
		host().setMenuCheck(g_items[CmdAutocomplete], GetOptions().getBracketsAutoComplete());
		host().setMenuCheck(g_items[CmdHighlight], GetOptions().getHighlightSciStyleIndIdx() >= 0);
		onBufferActivated();
	}

	void onBufferActivated()
	{
		if (!ready)
			return;
		clearActive();
		updateFileInfo(CXBracketsLogic::icbfAll);
	}

	void configError(const tstr& file, const tstr& err)
	{
		messageBox(err, true);
		nppMsgr.doOpen(file.c_str());
		const auto n = err.find(_T("Stopped at offset "));
		if (n != tstr::npos)
		{
			const long pos = std::wcstol(err.c_str() + n + 18, nullptr, 10);
			if (pos > 0)
			{
				CSciMessager sci(nppMsgr.getCurrentScintillaWnd());
				sci.setSel(pos - 1, pos - 1);
			}
		}
	}

	void watch()
	{
		if (!watcher)
		{
			watcher = new QFileSystemWatcher;
			QObject::connect(watcher, &QFileSystemWatcher::fileChanged, [this](const QString& path) {
				// an editor may write a new file in place of the old one: watched again
				QTimer::singleShot(100, [this, path] {
					if (QFileInfo(path).size() == 0)
						return;
					if (!watcher->files().contains(path))
						watcher->addPath(path);
					onConfigUpdated();
				});
			});
		}
		const QString file = QString::fromStdWString(userConfig);
		if (!watcher->files().contains(file))
			watcher->addPath(file);
	}

	void onConfigUpdated()
	{
		const tstr err = GetOptions().ReadConfig(userConfig);
		if (!err.empty())
		{
			configError(userConfig, err);
			return;
		}
		clearActive();
		updateHighlightStyle();
		updateMenu();
		updateFileInfo(unsigned(CXBracketsLogic::icbfAll) | unsigned(CXBracketsLogic::uftfConfigUpdated));
	}

	void readOptions()
	{
		userConfig = QString::fromStdString(host().pluginsConfigDir() + "/XBrackets_UserConfig.json").toStdWString();
		staticConfig = (pluginDir() + QStringLiteral("/XBrackets_Config.json")).toStdWString();
		const bool isUser = XBrackets::isExistingFile(userConfig);
		if (!isUser && !XBrackets::isExistingFile(staticConfig))
		{
			messageBox(_T("The default config file does not exist:\n") + staticConfig, true);
			return;
		}
		const tstr err = GetOptions().ReadConfig(isUser ? userConfig : staticConfig);
		if (!err.empty())
		{
			if (isUser)
			{
				GetOptions().ReadConfig(staticConfig);
				configError(userConfig, err);
			}
			else
				messageBox(err, true);
		}
		updateHighlightStyle();
		if (isUser)
			watch();
	}

	void copyStaticConfig()
	{
		if (!XBrackets::isExistingFile(userConfig))
			QFile::copy(QString::fromStdWString(staticConfig), QString::fromStdWString(userConfig));
	}

	void saveOptions()
	{
		if (GetOptions().IsConfigUpdated() && !host().pluginsConfigDir().empty())
		{
			copyStaticConfig();
			GetOptions().WriteConfig(userConfig);
		}
	}

	void onReady();

	void onUpdateUI(SCNotification* n)
	{
		if (!ready || !highlightEnabled())
			return;
		const HWND view = n->nmhdr.hwndFrom;
		const int idx = view == nppMsgr.getSciMainWnd() ? 0 : 1;
		if (hlSciIdx != -1 && idx != hlSciIdx)
		{
			if (hlBrPair[idx].nLeftBrPos != -1 && hlBrPair[idx].nRightBrPos != -1)
				clearActive(idx);
			return;
		}
		CSciMessager sci(view);
		const Sci_Position pos = sci.getCurrentPos();
		const HighlightPair& pair = hlBrPair[idx];
		if (pair.nLeftBrPos != -1 && pair.nRightBrPos != -1)
		{
			if (pos < pair.nLeftBrPos || pos > pair.nRightBrPos + pair.nRightBrLen
				|| (pos > pair.nLeftBrPos + pair.nLeftBrLen && pos < pair.nRightBrPos))
				clearActive();
		}
		if (pair.nLeftBrPos == -1 && pair.nRightBrPos == -1 && logic.IsAtBracketPos(sci, pos))
			startHighlightTimer(1, true);
	}

	void onModified(SCNotification* n)
	{
		if (!ready)
			return;
		if (n->modificationType & (SC_MOD_BEFOREINSERT | SC_MOD_BEFOREDELETE))
		{
			unsigned int flags = CXBracketsLogic::icbfAll;
			if (adjustingRightBr)
				flags ^= CXBracketsLogic::icbfAutoRightBr;
			clearActive();
			logic.InvalidateCachedBrackets(flags, n);
		}
		else if (n->modificationType & (SC_MOD_INSERTTEXT | SC_MOD_DELETETEXT))
		{
			lastTextChange = std::chrono::steady_clock::now();
			startHighlightTimer(static_cast<int>(GetOptions().getHighlightTypingDelayMs() / 4), false);
		}
	}
};

Plugin& plugin()
{
	static Plugin p;
	return p;
}

// a typed character, before the editor gets it (upstream: WM_CHAR in the subclassed Scintilla windows)
class CharFilter : public QObject
{
protected:
	bool eventFilter(QObject* watched, QEvent* event) override
	{
		if (_forwarding || event->type() != QEvent::KeyPress || !plugin().ready)
			return false;
		auto* ke = static_cast<QKeyEvent*>(event);
		if (ke->modifiers() & (Qt::ControlModifier | Qt::MetaModifier))
			return false;
		const QString text = ke->text();
		unsigned int ch = 0;
		if (ke->key() == Qt::Key_Return || ke->key() == Qt::Key_Enter)
			ch = VK_RETURN;
		else if (text.size() == 1 && text[0].unicode() >= 0x20 && text[0].unicode() < 0x7F)
			ch = text[0].unicode(); // the brackets and quotes are ASCII
		else
			return false;
		const auto result = plugin().logic.OnCharPress(ch);
		if (result == CXBracketsLogic::cprNone)
			return false;
		if (result == CXBracketsLogic::cprAdjustRightBrPos)
		{
			// the editor types the character, then the right bracket moves after it
			plugin().adjustingRightBr = true;
			_forwarding = true;
			QCoreApplication::sendEvent(watched, event);
			_forwarding = false;
			plugin().adjustingRightBr = false;
			plugin().logic.OnCharPressed(ch, CXBracketsLogic::cpfAdjustRightBrPos);
		}
		return true; // done by XBrackets
	}

private:
	bool _forwarding = false;
};

void Plugin::onReady()
{
	if (host().pluginsConfigDir().empty())
		return;
	readOptions();
	ready = true;
	updateMenu();
	updateFileInfo(unsigned(CXBracketsLogic::icbfAll) | unsigned(CXBracketsLogic::uftfConfigUpdated));
	host().npp(NPPM_ADDSCNMODIFIEDFLAGS, 0, SC_MOD_INSERTTEXT | SC_MOD_DELETETEXT | SC_MOD_BEFOREINSERT | SC_MOD_BEFOREDELETE);
	static CharFilter* filter = new CharFilter;
	for (void* view : { host().data()._scintillaMainHandle, host().data()._scintillaSecondHandle })
		if (auto* w = static_cast<QObject*>(view))
			w->installEventFilter(filter);
}

void toggleAutocomplete()
{
	GetOptions().setBracketsAutoComplete(!GetOptions().getBracketsAutoComplete());
	plugin().updateMenu();
}

void toggleHighlight()
{
	int idx = GetOptions().getHighlightSciStyleIndIdx();
	idx = (idx != 0) ? -idx : -1;
	GetOptions().setHighlightSciStyleIndIdx(idx);
	plugin().clearActive();
	plugin().updateHighlightStyle();
	plugin().updateMenu();
	SCNotification n{};
	n.nmhdr.hwndFrom = plugin().nppMsgr.getCurrentScintillaWnd();
	plugin().onUpdateUI(&n);
}

void settings()
{
	Plugin& p = plugin();
	if (!p.ready)
		return;
	p.copyStaticConfig();
	p.watch();
	p.nppMsgr.doOpen(p.userConfig.c_str());
}

void help()
{
	const tstr file = (pluginDir() + QStringLiteral("/XBrackets.txt")).toStdWString();
	if (!XBrackets::isExistingFile(file) || !plugin().nppMsgr.doOpen(file.c_str()))
		messageBox(_T("Could not open a file:\n  ") + file, true);
}

void about()
{
	nplx::showAbout(NPLX_PORT_INFO, "Autocompletes the brackets and quotes.\n(C) Vitaliy Dovgan aka DV, Jan 2009 - Sep 2026\n(C) Vitaliy Dovgan aka DV, Oct 2006 (original idea)\nGNU GPL v3 or later.");
}

void setItem(int index, const char* name, PFUNCPLUGINCMD fn)
{
	nplx::setItemName(g_items[index], name);
	g_items[index]._pFunc = fn;
}

FuncItem* menuItems()
{
	static bool done = false;
	if (!done)
	{
		done = true;
		setItem(CmdAutocomplete, "Autocomplete brackets", toggleAutocomplete);
		setItem(CmdHighlight, "Highlight brackets", toggleHighlight);
		setItem(CmdSettings, "Settings...", settings);
		setItem(CmdGoMatching, "Go To Matching Bracket", [] { plugin().logic.PerformBracketsAction(CXBracketsLogic::baGoToMatching); });
		setItem(CmdGoNearest, "Go To Nearest Bracket", [] { plugin().logic.PerformBracketsAction(CXBracketsLogic::baGoToNearest); });
		setItem(CmdSelMatching, "Select To Matching Bracket", [] { plugin().logic.PerformBracketsAction(CXBracketsLogic::baSelToMatching); });
		setItem(CmdSelNearest, "Select To Nearest Brackets", [] { plugin().logic.PerformBracketsAction(CXBracketsLogic::baSelToNearest); });
		setItem(CmdHelp, "Help...", help);
		setItem(CmdAbout, "About", about);
	}
	return g_items;
}

void onNotify(SCNotification* n)
{
	Plugin& p = plugin();
	static bool infoSet = false;
	if (!infoSet && host().data()._nppHandle)
	{
		infoSet = true;
		p.setInfo(host().data());
	}
	if (n->nmhdr.hwndFrom == host().data()._nppHandle)
	{
		switch (n->nmhdr.code)
		{
			case NPPN_READY: p.onReady(); break;
			case NPPN_BUFFERACTIVATED: p.onBufferActivated(); break;
			case NPPN_FILESAVED:
				if (p.ready && p.updateFileInfo(CXBracketsLogic::icbfTree))
					p.clearActive();
				break;
			case NPPN_SHUTDOWN:
				if (p.ready)
				{
					p.ready = false;
					p.saveOptions();
					delete p.hlTimer;
					p.hlTimer = nullptr;
				}
				break;
			default: break;
		}
		return;
	}
	switch (n->nmhdr.code)
	{
		case SCN_MODIFIED:
			if (n->modificationType & (SC_MOD_INSERTTEXT | SC_MOD_DELETETEXT | SC_MOD_BEFOREINSERT | SC_MOD_BEFOREDELETE))
				p.onModified(n);
			break;
		case SCN_AUTOCCOMPLETED:
			if (p.ready)
			{
				p.clearActive();
				p.logic.OnTextAutoCompleted(n->text, n->position);
			}
			break;
		case SCN_UPDATEUI: p.onUpdateUI(n); break;
		default: break;
	}
}

LRESULT onMessage(UINT message, WPARAM, LPARAM lParam)
{
	if (message != NPPM_MSGTOPLUGIN || !plugin().ready || !lParam)
		return TRUE;
	auto* info = reinterpret_cast<CommunicationInfo*>(lParam);
	if (!info->info || (info->internalMsg != XBRM_GETMATCHINGBRACKETS && info->internalMsg != XBRM_GETNEARESTBRACKETS))
		return FALSE;
	auto* pair = static_cast<tXBracketsPairStruct*>(info->info);
	const Sci_Position pos = pair->nPos;
	*pair = tXBracketsPairStruct{};
	pair->nPos = pos;
	const auto* item = plugin().logic.FindBracketsByPos(pos, info->internalMsg == XBRM_GETMATCHINGBRACKETS);
	if (!item)
		return FALSE;
	pair->pszLeftBr = item->pBrPair->leftBr.c_str();
	pair->pszRightBr = item->pBrPair->rightBr.c_str();
	pair->nLeftBrLen = static_cast<Sci_Position>(item->pBrPair->leftBr.length());
	pair->nRightBrLen = static_cast<Sci_Position>(item->pBrPair->rightBr.length());
	pair->nLeftBrPos = item->nLeftBrPos;
	pair->nRightBrPos = item->nRightBrPos;
	return TRUE;
}
}

// NPLX: for the tests
NPLX_PLUGIN_EXPORT int nplxXBracketsIndicator() { return plugin().hlIndByNpp; }

NPLX_PLUGIN_ENTRY_POINTS(kPluginName, menuItems(), CommandCount, onNotify, onMessage)
