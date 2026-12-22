#ifndef _npp_messager_h_
#define _npp_messager_h_
//---------------------------------------------------------------------------
#include "base.h"
#include "Notepad_plus_msgs.h" // NPLX: the host's (upstream npp_files/)
#include "PluginInterface.h" // NPLX: the host's (upstream npp_files/)
#include "menuCmdID.h" // NPLX: the host's (upstream npp_files/)

class CNppMessager
{
    protected:
        NppData m_nppData;

    public:
        CNppMessager();
        CNppMessager(const NppData& nppd);
        virtual ~CNppMessager();

        LRESULT SendNppMsg(UINT uMsg, WPARAM wParam = 0, LPARAM lParam = 0);
        LRESULT SendNppMsg(UINT uMsg, WPARAM wParam = 0, LPARAM lParam = 0) const;

        BOOL    doOpen(const TCHAR* filePath);
        BOOL    getCurrentFileFullPath(int strLen, TCHAR *str) const;
        BOOL    getCurrentFileDirectory(int strLen, TCHAR *str) const;
        BOOL    getCurrentFileNameExt(int strLen, TCHAR *str) const;
        BOOL    getCurrentFileNamePart(int strLen, TCHAR *str) const;
        BOOL    getCurrentFileExtPart(int strLen, TCHAR *str) const;
        int     getCurrentScintillaIdx() const; // 0 - primary, 1 - secondary
        HWND    getCurrentScintillaWnd() const;
        HWND    getCurrentScintillaWndByIdx(int nScintillaIdx) const;
        BOOL    getCurrentWord(int strLen, TCHAR *str) const;
        BOOL    getNppDirectory(int strLen, TCHAR *str) const;
        HWND    getNppWnd() const  { return m_nppData._nppHandle; }
        // NPLX: no getNppMainMenu / getNppPluginMenu (Win32 menus)
        void    getPluginsConfigDir(int strLen, TCHAR *str) const;
        HWND    getSciMainWnd() const  { return m_nppData._scintillaMainHandle; }
        HWND    getSciSecondWnd() const  { return m_nppData._scintillaSecondHandle; }
        void    makeCurrentBufferDirty();
        void    setNppData(const NppData& nppd)  { m_nppData = nppd; }

};

//---------------------------------------------------------------------------
#endif
