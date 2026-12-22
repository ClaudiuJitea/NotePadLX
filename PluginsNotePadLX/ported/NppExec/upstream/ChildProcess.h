#ifndef _child_process_h_
#define _child_process_h_
//--------------------------------------------------------------------

#include "base.h"
#include "cpp/CStrT.h"

class CNppExec;
class CScriptEngine;

// NPLX: a child process is fork()/exec() with pipes, or a pty for the "pseudo console" option;
// NPLX: the kill methods are signals to its process group: Ctrl-Break and Ctrl-C send SIGINT, "WM_CLOSE" SIGTERM,
// NPLX: TerminateProcess SIGKILL.

#include <mutex>
#include <sys/types.h>

struct NplxProcState
{
    pid_t pid = 0;
    bool  exited = false;
    int   exitCode = -1;
    std::mutex mutex;

    // true when the process has ended (waits up to nWaitMs)
    bool wait(unsigned int nWaitMs);
};

struct PROCESS_INFORMATION
{
    NplxProcState* hProcess;
    DWORD dwProcessId;
};

class CProcessKiller
{
    public:
        enum eKillMethod {
            killNone = 0,      // do nothing
            killCtrlBreak = 1,
            killCtrlC,
            killWmClose
        };

        CProcessKiller(const PROCESS_INFORMATION* pProcInfo);
        ~CProcessKiller();

        bool Kill(eKillMethod nKillMethod, unsigned int nWaitTimeout = 0);

    protected:
        bool KillBySignal(int nSignal, unsigned int nWaitTimeout);
        bool IsProcessActive() const;

    protected:
        PROCESS_INFORMATION m_ProcInfo;
};

struct PseudoConsoleHelper
{
    // NPLX: a pty is always there
    const void* pfnCreatePseudoConsole = "pty";
};

class CChildProcess
{
    public:
        enum eAnsiEscSeq {
            escKeepRaw = 0,  // keep the esc-sequence characters without processing
            escRemove,       // remove the esc-sequence characters
            escProcess = escRemove, // = escRemove (the processing is not implemented yet)

            escTotalCount    // the last item here!
        };

    public:
        //CChildProcess();
        CChildProcess(CScriptEngine* pScriptEngine);
        ~CChildProcess();
        const TCHAR* GetInstanceStr() const;
        bool Create(HWND hParentWnd, LPCTSTR cszCommandLine);
        bool Kill(const CProcessKiller::eKillMethod arrKillMethods[], int nKillMethods,
                  unsigned int nWaitTimeout,
                  CProcessKiller::eKillMethod* pnSucceededKillMethod);
        void MustBreak(unsigned int nBreakMethod);

        bool WriteInput(const TCHAR* szLine, bool bFFlush = false);

        tstr& GetOutput(); // non-const allows to avoid copying at the very end
        int   GetExitCode() const;
        DWORD GetProcessId() const;
        const PROCESS_INFORMATION* GetProcessInfo() const;

        bool IsPseudoCon() const;
        const TCHAR* GetNewLine() const; // usually "\n" or "\r"
        unsigned int GetEncoding() const;
        unsigned int GetAnsiEscSeq() const;

        static bool RemoveAnsiEscSequencesFromLine(tstr& Line);

    protected:

        enum eCommandLinePolicy {
            clpNone = 0, // do nothing
            clpPathExt,  // try %PATH% and extensions from %PATHEXT%
            clpComSpec   // start with "%COMSPEC% /C" or "cmd /C"
        };
        static void applyCommandLinePolicy(tstr& sCmdLine, eCommandLinePolicy mode);

        void  reset();
        bool  isBreaking() const;
        void  closePipes();
        void  closePseudoConsole();
        bool  applyOutputFilters(const tstr& _line, bool bOutput);
        bool  applyReplaceFilters(tstr& _line, tstr& printLine, bool bOutput);
        DWORD readPipesAndOutput(CStrT<char>& bufLine, 
                                 bool& bPrevLineEmpty,
                                 int&  nPrevState,
                                 bool  bOutputAll,
                                 bool& bDoOutputNext);

    private:
        CNppExec*           m_pNppExec;
        CScriptEngine*      m_pScriptEngine;
        tstr                m_strInstance;
        tstr                m_strOutput;
        int                 m_nExitCode;
        unsigned int        m_nBreakMethod;
        int                 m_fdIn;      // NPLX: the child's stdin (or the pty)
        int                 m_fdOut;     // NPLX: the child's stdout and stderr (or the pty)
        bool                m_bPty;
        NplxProcState       m_ProcState;
        PROCESS_INFORMATION m_ProcessInfo;
};

//--------------------------------------------------------------------
#endif
