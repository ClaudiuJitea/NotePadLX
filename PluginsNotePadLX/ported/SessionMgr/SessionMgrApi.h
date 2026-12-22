// Session Manager P2P API (upstream SessionMgrApi.h), Copyright 2014,2015 Michael Foster <http://mfoster.com/npp/>.
// GNU GPL v3 or later (see LICENSE).
//
// Clients send NPPM_MSGTOPLUGIN to NotePadLX with wParam pointing to L"SessionMgr.so" and lParam pointing to a
// SessionMgrApiData object, which is compatible with casting to CommunicationInfo.
// NPLX: wchar_t is 4 bytes on Linux; the layout is otherwise upstream's.

#pragma once

#define SM_NULL 0
#define SM_OK -1
#define SM_BUSY -2
#define SM_ERROR -3
#define SM_INVMSG -4
#define SM_INVARG -5

#ifndef MAX_PATH
#define MAX_PATH 260
#endif

struct SessionMgrApiData
{
	long message;          ///< one of the SMM_ message codes
	const wchar_t* caller; ///< for the host, not used
	int iData;             ///< input and output API usage
	wchar_t wData[MAX_PATH]; ///< input or output API usage
};

enum SettingId
{
	kAutomaticSave = 0,
	kAutomaticLoad,
	kLoadIntoCurrent,
	kLoadWithoutClosing,
	kShowInTitlebar,
	kShowInStatusbar,
	kUseGlobalProperties,
	kCleanGlobalProperties,
	kUseContextMenu,
	kBackupOnStartup,
	kSessionSaveDelay,
	kSettingsSavePoll,
	kSessionDirectory,
	kSessionExtension,
	kCurrentMark,
	kCurrentFavMark,
	kPreviousMark,
	kPreviousFavMark,
	kDefaultMark,
	kDefaultFavMark,
	kFavoriteMark,
	kUseFilterWildcards,
	kSessionSortOrder,
	kCurrentSession,
	kPreviousSession,
	kDefaultSession,
	kMenuLabelMain,
	kMenuLabelSub1,
	kMenuLabelSub2,
	kMenuLabelSub3,
	kMenuLabelSub4,
	kMenuLabelSub5,
	kMenuLabelSub6,
	kSessionsDialogWidth,
	kSessionsDialogHeight,
	kSettingsDialogWidth,
	kSettingsDialogHeight,
	kDebugLogLevel,
	kDebugLogFile,
	kSettingsCount
};

#define SM_WM_APP 0x8000
#define SMM_SES_LOAD (SM_WM_APP + 1)     ///< wData = session name; iData = SM_OK, SM_BUSY or SM_INVARG
#define SMM_SES_LOAD_PRV (SM_WM_APP + 2) ///< loads the previous session
#define SMM_SES_LOAD_DEF (SM_WM_APP + 3) ///< loads the default session
#define SMM_SES_SAVE (SM_WM_APP + 4)     ///< saves the current session
#define SMM_SES_GET_NAME (SM_WM_APP + 5) ///< wData = the current session name
#define SMM_SES_GET_FQN (SM_WM_APP + 6)  ///< wData = the current session file
#define SMM_CFG_GET_INT (SM_WM_APP + 7)  ///< iData = SettingId; wData[0] = its value
#define SMM_CFG_PUT_INT (SM_WM_APP + 8)  ///< iData = SettingId, wData[0] = the value
#define SMM_CFG_GET_STR (SM_WM_APP + 9)  ///< iData = SettingId; wData = its value
#define SMM_CFG_PUT_STR (SM_WM_APP + 10) ///< iData = SettingId, wData = the value
#define SMM_FAV_CLR (SM_WM_APP + 11)     ///< removes all favorites
#define SMM_FAV_SET (SM_WM_APP + 12)     ///< wData = session name, iData = 0: remove, 1: add
#define SMM_FIL_CLR (SM_WM_APP + 13)     ///< removes all filters
#define SMM_FIL_ADD (SM_WM_APP + 14)     ///< wData = filter, moved to the top
#define SMM_NPP_CFG_DIR (SM_WM_APP + 15) ///< wData = the host's configuration directory
