// FingerText2 26.6.15 for NotePadLX (Linux): upstream's DllMain.cpp (the exports and beNotified). The engine is
// upstream's PluginDefinition.cpp (upstream/), on FT2Win.h; the dialogs are Qt (FT2Dialogs.cpp).
// MIT (upstream FingerText2, Jimmy Pautz).
//
// NPLX: the subclassed main window procedure is replaced: SCEN_SETFOCUS/SCEN_KILLFOCUS (sciFocus) come from
//       QApplication::focusChanged, and WM_CLOSE (closing the snippet editor and the ini before the session is
//       saved) is NPPN_BEFORESHUTDOWN, which NotePadLX sends before it saves the session.
// NPLX: the snippet database is upstream's vendored SQLite 3.16.2 (upstream/sqlite3.c), same FingerText2.db3.

#include <QApplication>
#include <QWidget>

#include "PluginDefinition.h"

extern FuncItem funcItem[MENU_LENGTH];
extern DockingDlg snippetDock;
extern int nppLoaded;
extern int sciFocus;
extern bool g_onHotSpot;
extern bool g_inEditSnippet;
extern int g_selectionMonitor;

namespace
{
QMetaObject::Connection focusConnection;

void watchFocus()
{
	// upstream SubWndProcNpp, WM_COMMAND SCEN_SETFOCUS / SCEN_KILLFOCUS of the two editors
	focusConnection = QObject::connect(qApp, &QApplication::focusChanged, qApp, [](QWidget*, QWidget* now) {
		if (!nppLoaded || !now)
			return;
		const void* w = now;
		sciFocus = (w == nppData._scintillaMainHandle || w == nppData._scintillaSecondHandle) ? 1 : 0;
	});
}

void notify(SCNotification* notifyCode)
{
	try
	{
		switch (notifyCode->nmhdr.code)
		{
			case NPPN_BUFFERACTIVATED:
				if (g_inEditSnippet)
					break;
				g_onHotSpot = false;
				updateMode();
				turnOffOptionMode();
				[[fallthrough]]; // upstream: NPPN_BUFFERACTIVATED also updates the dock
			case NPPN_LANGCHANGED:
				if (nppLoaded && !g_inEditSnippet)
				{
					if (!snippetHintUpdate())
						updateDockItems(true, false, "%", true);
				}
				break;
			case SCN_CHARADDED:
				g_onHotSpot = false;
				snippetHintUpdate();
				break;
			case SCN_MODIFIED:
				if (g_inEditSnippet)
					break;
				if (g_selectionMonitor != 1)
					break; // a guarded mutation block
				if (nppLoaded && (notifyCode->modificationType & (SC_MOD_DELETETEXT | SC_MOD_INSERTTEXT | SC_LASTSTEPINUNDOREDO))
					&& !(notifyCode->modificationType & (SC_MOD_CHANGESTYLE | SC_MOD_CHANGEFOLD)))
				{
					turnOffOptionMode();
					::SendScintilla(SCI_AUTOCCANCEL, 0, 0);
					if (!(notifyCode->modificationType & (SC_PERFORMED_UNDO | SC_PERFORMED_REDO)))
					{
						if (!(notifyCode->modificationType & SC_MOD_INSERTTEXT))
							snippetHintUpdate();
						refreshAnnotation();
					}
				}
				break;
			case SCN_UPDATEUI:
				if (g_inEditSnippet)
					break;
				if (nppLoaded)
					selectionMonitor(notifyCode->updated);
				break;
			case NPPN_FILESAVED:
				if (g_inEditSnippet)
					break;
				updateDockItems(true, false, "%", true);
				promptSaveSnippet();
				break;
			case NPPN_READY:
				nppLoaded = 1;
				nppReady();
				break;
			case NPPN_SHORTCUTREMAPPED:
				shortCutRemapped();
				break;
			case NPPN_BEFORESHUTDOWN:
				closeNonSessionTabs(); // upstream WM_CLOSE: keep the snippet editor and the ini out of the session
				updateMode();
				break;
			case NPPN_SHUTDOWN:
				QObject::disconnect(focusConnection);
				ft2GuardTab(false);
				pluginShutdown();
				commandMenuCleanUp(); // upstream DLL_PROCESS_DETACH
				break;
			case SCN_AUTOCSELECTION:
				g_onHotSpot = false;
				if (fingerTextListActive())
				{
					recordLastListItem(notifyCode->text);
					doTabActivate(true);
				}
				break;
			case SCN_AUTOCCANCELLED:
				g_onHotSpot = false;
				fingerTextListActive();
				break;
			default:
				break;
		}
	}
	catch (...)
	{
		// upstream: an exception of a notification handler must not reach the host
	}
}
} // namespace

NPLX_PLUGIN_EXPORT int getAbiVersion()
{
	return NPLX_PLUGIN_ABI_VERSION;
}

NPLX_PLUGIN_EXPORT void setInfo(NppData nppDataInfo)
{
	nppData = nppDataInfo;
	nplx::host().setInfo(nppDataInfo);
	updateScintilla();
	watchFocus();
	ft2GuardTab(true);
	dialogsInit();
	pathInit();
	configInit();
	dataBaseInit();
	commandMenuInit();
	variablesInit();
}

NPLX_PLUGIN_EXPORT const char* getName()
{
	return PLUGIN_NAME;
}

NPLX_PLUGIN_EXPORT FuncItem* getFuncsArray(int* nbF)
{
	*nbF = MENU_LENGTH;
	return funcItem;
}

NPLX_PLUGIN_EXPORT void beNotified(SCNotification* notifyCode)
{
	notify(notifyCode);
}

NPLX_PLUGIN_EXPORT LRESULT messageProc(UINT, WPARAM, LPARAM)
{
	return TRUE;
}
