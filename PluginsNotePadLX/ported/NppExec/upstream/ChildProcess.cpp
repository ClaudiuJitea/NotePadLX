#include "ChildProcess.h"
#include "NppExecHelpers.h"
#include "NppExec.h"
#include "NppExecScriptEngine.h"
#include "DlgConsoleEncoding.h"
#include "cpp/StrSplitT.h"
#include "c_base/MatchMask.h"
#include "c_base/int2str.h"

// NPLX: POSIX processes (see ChildProcess.h)
#include <cerrno>
#include <csignal>
#include <cstring>
#include <fcntl.h>
#include <poll.h>
#include <pty.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <termios.h>
#include <unistd.h>
#include <string>
#include <thread>
#include <vector>
#include <chrono>
#include <QString>

PseudoConsoleHelper g_pseudoCon;

const int nPseudoConWidth = 192;

enum eNewLine {
    nlNone = 0,
    nlLF = 1, // \n
    nlCR = 3, // \r
    nlBS = 7  // \b
};

CChildProcess::CChildProcess(CScriptEngine* pScriptEngine)
{
    m_strInstance = NppExecHelpers::GetInstanceAsString(this);

    m_pNppExec = pScriptEngine->GetNppExec();
    m_pScriptEngine = pScriptEngine;

    reset();

    Runtime::GetLogger().AddEx_WithoutOutput( _T("; CChildProcess - create (instance = %s)"), GetInstanceStr() );
}

CChildProcess::~CChildProcess()
{
    Runtime::GetLogger().AddEx_WithoutOutput( _T("; CChildProcess - destroy (instance = %s)"), GetInstanceStr() );
}

const TCHAR* CChildProcess::GetInstanceStr() const
{
    return m_strInstance.c_str();
}

void CChildProcess::applyCommandLinePolicy(tstr& sCmdLine, eCommandLinePolicy mode)
{
    if ( mode == clpNone )
        return; // nothing to do

    CStrSplitT<TCHAR> args;
    if ( args.SplitToArgs(sCmdLine, 2) == 0 )
        return; // empty sCmdLine, nothing to do

    const tstr sFileName = args.Arg(0);

    if ( mode == clpComSpec )
    {
        // NPLX: the shell is %COMSPEC% when set, else /bin/sh; "/C" (upstream's default switches) is "-c"
        tstr sComSpec = NppExecHelpers::GetEnvironmentVar( _T("COMSPEC") );
        if ( sComSpec.IsEmpty() )
            sComSpec = _T("/bin/sh");

        const tstr sComSpecNamePart = NppExecHelpers::GetFileNamePart(sComSpec, NppExecHelpers::fnpName);
        const tstr sFileNamePart = NppExecHelpers::GetFileNamePart(sFileName, NppExecHelpers::fnpName);
        if ( NppExecHelpers::StrCmpNoCase(sComSpecNamePart, sFileNamePart) == 0 )
            return; // sCmdLine already starts with "cmd"

        if ( sComSpec.Find(_T(' ')) >= 0 )
            NppExecHelpers::StrQuote(sComSpec);
        
        sComSpec += _T(' '); // e.g. "cmd " (notice the trailing space!)
        
        tstr sComSpecSwitches = Runtime::GetNppExec().GetOptions().GetStr(OPTS_CHILDP_COMSPECSWITCHES);
        if ( sComSpecSwitches == _T("/C") || sComSpecSwitches == _T("/c") )
            sComSpecSwitches = _T("-c");
        if ( !sComSpecSwitches.IsEmpty() )
        {
            sComSpec += sComSpecSwitches;
            sComSpec += _T(' '); // e.g. "cmd /C " (notice the trailing space!)
        }

        // NPLX: the command line is one argument of "sh -c"
        tstr sQuoted = sCmdLine;
        sQuoted.Replace(_T("'"), _T("'\\''"));
        sCmdLine = sComSpec;
        sCmdLine += _T('\'');
        sCmdLine += sQuoted;
        sCmdLine += _T('\'');
        return;
    }

    // NPLX: no %PATHEXT% on Linux: clpPathExt is clpNone
    return;

    // mode == clpPathExt
    tstr sPathExtensions = NppExecHelpers::GetEnvironmentVar( _T("PATHEXT") );
    if ( !sPathExtensions.IsEmpty() )
        NppExecHelpers::StrLower(sPathExtensions); // in lower case!
    else
        sPathExtensions = _T(".com;.exe;.bat;.cmd"); // in lower case!

    CListT<tstr> pathExts;
    if ( StrSplitAsArgs(sPathExtensions.c_str(), pathExts, _T(';')) == 0 )
        return; // no extensions to check, nothing to do

    const tstr existingExt = NppExecHelpers::GetFileNamePart(sFileName, NppExecHelpers::fnpExt);
    if ( !existingExt.IsEmpty() )
    {
        const CListItemT<tstr>* pExt = pathExts.Find( [&existingExt](const tstr& ext) { return (NppExecHelpers::StrCmpNoCase(ext, existingExt) == 0); } );
        if ( pExt )
            return; // the extension from %PATHEXT% is specified explicitly

        // As the existingExt is not empty, we may return here.
        // However, a file name itself may have a form of "file.name", so
        // we still need to inspect all the extensions from %PATHEXT% to
        // check for all possible "file.name.ext" in paths from %PATH%.
    }

    auto findMatchingExtension = [](const tstr& fileName, const CListT<tstr>& exts, const auto& Predicate)
                            {
                                for ( const CListItemT<tstr>* pExt = exts.GetFirst(); pExt != NULL; pExt = pExt->GetNext() )
                                {
                                    const tstr& ext = pExt->GetItem();
                                    if ( Predicate(fileName, ext) )
                                        return ext;
                                }
                                return tstr();
                            };

    auto fexistsWithExt = [](const tstr& fileName, const tstr& ext)
                            {
                                tstr fileNameExt = fileName;
                                fileNameExt += ext;
                                return NppExecHelpers::CheckFileExists(fileNameExt);
                            };

    tstr ext;
    if ( NppExecHelpers::IsFullPath(sFileName) )
    {
        // full path specified...
        if ( NppExecHelpers::CheckFileExists(sFileName) )
            return; // cmd does not try %PATHEXT% for an _existing_ file name

        // check the file extensions in %PATHEXT%...
        ext = findMatchingExtension(sFileName, pathExts, fexistsWithExt);
    }
    else
    {
        // no path specified - check the paths in %PATH% and file extensions in %PATHEXT%...
        tstr sPaths = NppExecHelpers::GetEnvironmentVar( _T("PATH") );
        CListT<tstr> paths;
        if ( !sPaths.IsEmpty() )
        {
            StrSplitAsArgs(sPaths.c_str(), paths, _T(';'));
        }

        const tstr sCurDir = NppExecHelpers::GetCurrentDir();
        if ( !sCurDir.IsEmpty() )
        {
            CListItemT<tstr>* pItem = paths.Find( [&sCurDir](const tstr& path) { return (NppExecHelpers::StrCmpNoCase(path, sCurDir) == 0); } );
            if ( pItem )
            {
                paths.Delete(pItem);
            }
            paths.InsertFirst(sCurDir);
        }

        for ( const CListItemT<tstr>* pPath = paths.GetFirst(); pPath != NULL; pPath = pPath->GetNext() )
        {
            tstr sPathName = pPath->GetItem();
            if ( !sPathName.EndsWith(_T('\\')) && !sPathName.EndsWith(_T('/')) )
                sPathName += _T('\\');
            sPathName += sFileName;
            if ( NppExecHelpers::CheckFileExists(sPathName) )
                return; // cmd does not try %PATHEXT% for an _existing_ file name

            // check the file extensions in %PATHEXT%...
            ext = findMatchingExtension(sPathName, pathExts, fexistsWithExt);
            if ( !ext.IsEmpty() )
                break;
        }
    }

    if ( ext.IsEmpty() )
        return; // no existing full path found - nothing to do

    tstr sFileNameExt = sFileName;
    sFileNameExt += ext;

    int nPos = sCmdLine.Find(sFileName);
    sCmdLine.Replace(nPos, sFileName.length(), sFileNameExt);
}

// cszCommandLine must be transformed by ModifyCommandLine(...) already
namespace
{

// NPLX: a command line as arguments: blanks separate them, "..." and '...' group (the quotes are removed)
std::vector<std::string> nplxSplitCommandLine(const std::string& line)
{
    std::vector<std::string> args;
    std::string cur;
    bool inArg = false;
    char quote = 0;
    for ( size_t i = 0; i < line.size(); ++i )
    {
        const char c = line[i];
        if ( quote )
        {
            if ( c == quote )
                quote = 0;
            else if ( c == '\\' && quote == '"' && i + 1 < line.size() && (line[i+1] == '"' || line[i+1] == '\\') )
                cur += line[++i];
            else
                cur += c;
            continue;
        }
        if ( c == ' ' || c == '\t' || c == '\n' || c == '\r' )
        {
            if ( inArg )
            {
                args.push_back(cur);
                cur.clear();
                inArg = false;
            }
            continue;
        }
        inArg = true;
        if ( c == '"' || c == '\'' )
            quote = c;
        else if ( c == '\\' && i + 1 < line.size() && (line[i+1] == '"' || line[i+1] == '\'' || line[i+1] == ' ' || line[i+1] == '\\') )
            cur += line[++i];
        else
            cur += c;
    }
    if ( inArg )
        args.push_back(cur);
    return args;
}

} // anonymous namespace

bool NplxProcState::wait(unsigned int nWaitMs)
{
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(nWaitMs);
    for ( ;; )
    {
        {
            std::lock_guard<std::mutex> lock(mutex);
            if ( exited || pid <= 0 )
                return true;
            int status = 0;
            const pid_t r = ::waitpid(pid, &status, WNOHANG);
            if ( r == pid )
            {
                exited = true;
                exitCode = WIFEXITED(status) ? WEXITSTATUS(status) : (WIFSIGNALED(status) ? 128 + WTERMSIG(status) : -1);
                return true;
            }
            if ( r < 0 && errno == ECHILD )
            {
                exited = true;
                return true;
            }
        }
        if ( std::chrono::steady_clock::now() >= deadline )
            return false;
        // NPLX: Sleep() of the shim runs the GUI's sent calls when this is the GUI thread
        ::Sleep(5);
    }
}

// cszCommandLine must be transformed by ModifyCommandLine(...) already
bool CChildProcess::Create(HWND /*hParentWnd*/, LPCTSTR cszCommandLine)
{
    reset();

    eCommandLinePolicy mode = clpNone;
    switch ( m_pNppExec->GetOptions().GetInt(OPTU_CHILDP_RUNPOLICY) )
    {
        case clpPathExt:
            mode = clpPathExt;
            break;
        case clpComSpec:
            mode = clpComSpec;
            break;
    };
    tstr sCmdLine = cszCommandLine;
    applyCommandLinePolicy(sCmdLine, mode);

    const std::vector<std::string> args = nplxSplitCommandLine(QString::fromWCharArray(sCmdLine.c_str()).toLocal8Bit().toStdString());
    if ( args.empty() )
    {
        m_pNppExec->GetConsole().PrintError( _T("CreateProcess(): empty command line") );
        return false;
    }
    std::vector<char*> argv;
    for ( const std::string& a : args )
        argv.push_back(const_cast<char*>(a.c_str()));
    argv.push_back(nullptr);

    m_bPty = m_pNppExec->GetOptions().GetBool(OPTB_CHILDP_PSEUDOCONSOLE);
    const bool bKillTree = m_pNppExec->GetOptions().GetBool(OPTB_CONSOLE_KILLPROCTREE);

    int inPipe[2] = { -1, -1 };
    int outPipe[2] = { -1, -1 };
    int ptyMaster = -1;
    int ptySlave = -1;
    int errPipe[2] = { -1, -1 }; // reports a failed exec

    if ( m_bPty )
    {
        struct winsize ws {};
        ws.ws_col = nPseudoConWidth;
        ws.ws_row = 50;
        if ( ::openpty(&ptyMaster, &ptySlave, NULL, NULL, &ws) != 0 )
        {
            m_pNppExec->GetConsole().PrintSysError( _T("openpty()"), errno );
            return false;
        }
        // the Console shows the input itself: no echo
        struct termios tio;
        if ( ::tcgetattr(ptySlave, &tio) == 0 )
        {
            tio.c_lflag &= ~(ECHO | ECHONL);
            ::tcsetattr(ptySlave, TCSANOW, &tio);
        }
        ::fcntl(ptyMaster, F_SETFD, FD_CLOEXEC);
    }
    else
    {
        if ( ::pipe2(inPipe, O_CLOEXEC) != 0 || ::pipe2(outPipe, O_CLOEXEC) != 0 )
        {
            m_pNppExec->GetConsole().PrintSysError( _T("pipe()"), errno );
            for ( int fd : { inPipe[0], inPipe[1], outPipe[0], outPipe[1] } )
                if ( fd >= 0 ) ::close(fd);
            return false;
        }
    }
    if ( ::pipe2(errPipe, O_CLOEXEC) != 0 )
    {
        errPipe[0] = errPipe[1] = -1;
    }

    const pid_t pid = ::fork();
    if ( pid == 0 )
    {
        // the child: only async-signal-safe calls until exec
        ::setsid();
        if ( ptySlave >= 0 )
        {
            ::ioctl(ptySlave, TIOCSCTTY, 0);
            ::dup2(ptySlave, 0);
            ::dup2(ptySlave, 1);
            ::dup2(ptySlave, 2);
            if ( ptySlave > 2 )
                ::close(ptySlave);
        }
        else
        {
            ::dup2(inPipe[0], 0);
            ::dup2(outPipe[1], 1);
            ::dup2(outPipe[1], 2);
        }
        ::signal(SIGPIPE, SIG_DFL);
        ::signal(SIGINT, SIG_DFL);
        ::execvp(argv[0], argv.data());
        const int e = errno;
        if ( errPipe[1] >= 0 )
        {
            ssize_t w = ::write(errPipe[1], &e, sizeof(e));
            (void) w;
        }
        ::_exit(127);
    }

    // the parent
    if ( errPipe[1] >= 0 )
        ::close(errPipe[1]);
    int execErrno = (pid < 0) ? errno : 0;
    if ( pid > 0 && errPipe[0] >= 0 )
    {
        int e = 0;
        ssize_t r;
        do { r = ::read(errPipe[0], &e, sizeof(e)); } while ( r < 0 && errno == EINTR );
        if ( r == sizeof(e) )
            execErrno = e;
    }
    if ( errPipe[0] >= 0 )
        ::close(errPipe[0]);

    if ( m_bPty )
    {
        ::close(ptySlave);
        m_fdIn = ptyMaster;
        m_fdOut = ptyMaster;
    }
    else
    {
        ::close(inPipe[0]);
        ::close(outPipe[1]);
        m_fdIn = inPipe[1];
        m_fdOut = outPipe[0];
    }
    ::fcntl(m_fdOut, F_SETFL, ::fcntl(m_fdOut, F_GETFL) | O_NONBLOCK);

    if ( pid > 0 && execErrno != 0 )
    {
        // exec failed: the child ended with 127
        int status = 0;
        ::waitpid(pid, &status, 0);
    }

    if ( pid > 0 && execErrno == 0 )
    {
        m_ProcState.pid = pid;
        m_ProcessInfo.hProcess = &m_ProcState;
        m_ProcessInfo.dwProcessId = static_cast<DWORD>(pid);

        bool isConsoleProcessRunning = true;
    
        const UINT nMsgFlags = CNppExecConsole::pfLogThisMsg | CNppExecConsole::pfNewLine | CNppExecConsole::pfIsInternalMsg;
        m_pNppExec->GetConsole().PrintMessage( tstr().Format(80, _T("Process started (PID=%u) >>>"), m_ProcessInfo.dwProcessId), nMsgFlags );

        {
            TCHAR szProcessId[50];
            c_base::_tint2str(GetProcessId(), szProcessId);
            tstr varName = MACRO_PID;
            m_pNppExec->GetMacroVars().SetUserMacroVar( m_pScriptEngine, varName, szProcessId, CNppExecMacroVars::svLocalVar ); // local var
        }
    
        // this pause is necessary for child processes that return immediatelly
        m_ProcState.wait(m_pNppExec->GetOptions().GetUint(OPTU_CHILDP_STARTUPTIMEOUT_MS));
        
        CStrT<char>  bufLine;
        bool         bPrevLineEmpty = false;
        bool         bDoOutputNext = true;
        int          nPrevState = nlNone;
        DWORD        dwRead = 0;
        unsigned int nEmptyCount = 0;
        const DWORD  dwCycleTimeOut = m_pNppExec->GetOptions().GetUint(OPTU_CHILDP_CYCLETIMEOUT_MS);
        const DWORD  dwExitTimeOut = m_pNppExec->GetOptions().GetUint(OPTU_CHILDP_EXITTIMEOUT_MS);
    
        bufLine.Clear(); // just in case :-)
    
        do 
        {
            // inside this cycle: the bOutputAll parameter must be controlled within readPipesAndOutput
            dwRead = readPipesAndOutput(bufLine, bPrevLineEmpty, nPrevState, false, bDoOutputNext);

            if ( CNppExec::_bIsNppShutdown )
            {
                // Notepad++ is exiting
                if ( dwRead == 0 )
                {
                    // no output from the child process
                    ++nEmptyCount;
                    if ( nEmptyCount > (dwExitTimeOut/dwCycleTimeOut) )
                    {
                        // no output during more than dwExitTimeOut ms, let's kill the process...
                        m_nBreakMethod = CProcessKiller::killCtrlBreak;
                    }
                }
                else
                    nEmptyCount = 0;
            }

        }
        while ( (isConsoleProcessRunning = !m_ProcState.wait(dwCycleTimeOut))
             && m_pScriptEngine->ContinueExecution() && !isBreaking() );
        // NOTE: time-out inside WaitForSingleObject() prevents from 100% CPU usage!

        if ( m_pScriptEngine->ContinueExecution() && (!isBreaking()) && !m_pScriptEngine->GetTriedExitCmd() )
        {
            // maybe the child process is exited but not all its data is read
            readPipesAndOutput(bufLine, bPrevLineEmpty, nPrevState, true, bDoOutputNext);
        }

        if ( (!m_pScriptEngine->ContinueExecution()) || isBreaking() )
        {
            if ( isConsoleProcessRunning )
            {
                int nKillMethods = 0;
                CProcessKiller::eKillMethod arrKillMethods[4];

                // NPLX: every process gets the SIGINT first
                {
                    if ( m_nBreakMethod == CProcessKiller::killCtrlC )
                        arrKillMethods[nKillMethods++] = CProcessKiller::killCtrlC;
                    else
                        arrKillMethods[nKillMethods++] = CProcessKiller::killCtrlBreak;
                }
                arrKillMethods[nKillMethods++] = CProcessKiller::killWmClose;

                Runtime::GetLogger().AddEx( _T("; trying to kill the child process... (instance = %s)"), GetInstanceStr() );

                unsigned int nWaitTimeout = m_pNppExec->GetOptions().GetUint(OPTU_CHILDP_KILLTIMEOUT_MS);
                CProcessKiller::eKillMethod nSucceededKillMethod = CProcessKiller::killNone;
                if ( Kill(arrKillMethods, nKillMethods, nWaitTimeout, &nSucceededKillMethod) )
                {
                    Runtime::GetLogger().AddEx( _T("; the child process has been killed (instance = %s)"), GetInstanceStr() );

                    if ( !m_pNppExec->GetOptions().GetBool(OPTB_CONSOLE_NOINTMSGS) )
                    {
                        tstr Msg;
                        Msg.Format( 80, _T("<<< Process has been killed (PID=%d)"), m_ProcessInfo.dwProcessId );
                        switch ( nSucceededKillMethod )
                        {
                            case CProcessKiller::killCtrlBreak:
                            case CProcessKiller::killCtrlC:
                                Msg += _T(" with SIGINT");
                                break;
                            case CProcessKiller::killWmClose:
                                Msg += _T(" with SIGTERM");
                                break;
                        }
                        Msg += _T('.');
                        const UINT nPrintMsgFlags = CNppExecConsole::pfLogThisMsg | CNppExecConsole::pfNewLine | CNppExecConsole::pfIsInternalMsg;
                        m_pNppExec->GetConsole().PrintMessage( Msg.c_str(), nPrintMsgFlags );
                    }
                    else
                    {
                        if (nPrevState != nlLF /* new line */ )
                        {
                            const UINT nPrintMsgFlags = CNppExecConsole::pfLogThisMsg | CNppExecConsole::pfNewLine;
                            m_pNppExec->GetConsole().PrintMessage( _T(""), nPrintMsgFlags );
                        }
                    }
                }
                else
                {
                    Runtime::GetLogger().AddEx( _T("; trying to terminate the child process... (instance = %s)"), GetInstanceStr() );

                    if ( ::kill(-m_ProcState.pid, SIGKILL) == 0 || ::kill(m_ProcState.pid, SIGKILL) == 0 )
                    {
                        Runtime::GetLogger().AddEx( _T("; the child process has been terminated (instance = %s)"), GetInstanceStr() );

                        if ( !m_pNppExec->GetOptions().GetBool(OPTB_CONSOLE_NOINTMSGS) )
                        {
                            const UINT nPrintMsgFlags = CNppExecConsole::pfLogThisMsg | CNppExecConsole::pfNewLine | CNppExecConsole::pfIsInternalMsg;
                            m_pNppExec->GetConsole().PrintMessage( tstr().Format(80, _T("<<< Process has been terminated (PID=%d)."), m_ProcessInfo.dwProcessId), nPrintMsgFlags );
                        }
                        else
                        {
                            if (nPrevState != nlLF /* new line */ )
                            {
                                const UINT nPrintMsgFlags = CNppExecConsole::pfLogThisMsg | CNppExecConsole::pfNewLine;
                                m_pNppExec->GetConsole().PrintMessage( _T(""), nPrintMsgFlags );
                            }
                        }
                    }
                    else
                    {
                        m_pNppExec->GetConsole().PrintError( tstr().Format(80, _T("<<< kill(SIGKILL) failed (PID=%d)."), m_ProcessInfo.dwProcessId) );
                    }
                }

            }
        }

        if ( !m_ProcState.wait(isConsoleProcessRunning ? 1000 : 0) )
        {
            // still there after the kill
            ::kill(-m_ProcState.pid, SIGKILL);
            ::kill(m_ProcState.pid, SIGKILL);
            m_ProcState.wait(1000);
        }
        m_nExitCode = m_ProcState.exitCode;

        // Process cleanup
        if ( bKillTree )
        {
            // as upstream's job object: what the process started ends with it
            ::kill(-m_ProcState.pid, SIGKILL);
        }
        closePseudoConsole();
        closePipes();

        if ( m_pScriptEngine->ContinueExecution() && !isBreaking() )
        {
            if ( !m_pNppExec->GetOptions().GetBool(OPTB_CONSOLE_NOINTMSGS) )
            {
                const UINT nPrintMsgFlags = CNppExecConsole::pfLogThisMsg | CNppExecConsole::pfNewLine | CNppExecConsole::pfIsInternalMsg;
                m_pNppExec->GetConsole().PrintMessage( tstr().Format(100, _T("<<< Process finished (PID=%u). (Exit code %d)"), m_ProcessInfo.dwProcessId, m_nExitCode), nPrintMsgFlags ); 
            }
            else
            {
                if (nPrevState != nlLF /* new line */ )
                {
                    const UINT nPrintMsgFlags = CNppExecConsole::pfLogThisMsg | CNppExecConsole::pfNewLine;
                    m_pNppExec->GetConsole().PrintMessage( _T(""), nPrintMsgFlags );
                }
            }
        }

        return true;
    }
    else
    {
        closePseudoConsole();
        closePipes();

        if ( m_pScriptEngine )
        {
            m_pNppExec->GetConsole().PrintError( m_pScriptEngine->GetLastLoggedCmd().c_str() );
        }
        m_pNppExec->GetConsole().PrintSysError( _T("CreateProcess()"), static_cast<DWORD>(execErrno) );

        return false;
    }
}

void CChildProcess::reset()
{
    m_strOutput.Clear();
    m_nExitCode = -1;
    m_nBreakMethod = CProcessKiller::killNone;
    m_fdIn = -1;
    m_fdOut = -1;
    m_bPty = false;
    {
        std::lock_guard<std::mutex> lock(m_ProcState.mutex);
        m_ProcState.pid = 0;
        m_ProcState.exited = false;
        m_ProcState.exitCode = -1;
    }
    m_ProcessInfo.hProcess = &m_ProcState;
    m_ProcessInfo.dwProcessId = 0;
}

bool CChildProcess::isBreaking() const
{
    return (m_nBreakMethod != CProcessKiller::killNone);
}

bool CChildProcess::applyOutputFilters(const tstr& _line, bool bOutput)
{
    const bool bConFltrEnable = m_pNppExec->GetOptions().GetBool(OPTB_CONFLTR_ENABLE);
    const int  nConFltrInclMask = m_pNppExec->GetOptions().GetInt(OPTI_CONFLTR_INCLMASK);
    const int  nConFltrExclMask = m_pNppExec->GetOptions().GetInt(OPTI_CONFLTR_EXCLMASK);

    tstr _mask;
    tstr sLine;

    // >>> console output filters
    if ( bConFltrEnable && ((nConFltrInclMask > 0) || (nConFltrExclMask > 0)) )
    {
        for ( int i = 0; bOutput && 
               (i < CConsoleOutputFilterDlg::FILTER_ITEMS); i++ )
        {
            int len = 0;
            const TCHAR* cszLine = m_pNppExec->GetOptions().GetStr(OPTS_CONFLTR_INCLLINE1 + i, &len);
            sLine = cszLine;
            if ( m_pNppExec->GetMacroVars().CheckAllMacroVars(m_pScriptEngine, sLine, false) )
            {
                cszLine = sLine.c_str();
                len = sLine.length();
            }

            if ( (nConFltrInclMask & (0x01 << i)) && (len > 0) )
            {
                _mask = cszLine;
                NppExecHelpers::StrLower(_mask);
                if ( !c_base::_tmatch_mask(_mask.c_str(), _line.c_str()) )
                {
                    bOutput = false;
                }
            }

            len = 0;
            cszLine = m_pNppExec->GetOptions().GetStr(OPTS_CONFLTR_EXCLLINE1 + i, &len);
            sLine = cszLine;
            if ( m_pNppExec->GetMacroVars().CheckAllMacroVars(m_pScriptEngine, sLine, false) )
            {
                cszLine = sLine.c_str();
                len = sLine.length();
            }

            if ( bOutput && (nConFltrExclMask & (0x01 << i)) && (len > 0) )
            {
                _mask = cszLine;
                NppExecHelpers::StrLower(_mask);
                if ( c_base::_tmatch_mask(_mask.c_str(), _line.c_str()) )
                {
                    bOutput = false;
                }
            }
        }
    }
    // <<< console output filters

    return bOutput;
}

bool CChildProcess::applyReplaceFilters(tstr& _line, tstr& printLine, bool bOutput)
{
    const bool bRplcFltrEnable = m_pNppExec->GetOptions().GetBool(OPTB_CONFLTR_R_ENABLE);
    const bool bRplcFltrExclEmpty = m_pNppExec->GetOptions().GetBool(OPTB_CONFLTR_R_EXCLEMPTY);
    const int  nRplcFltrFindMask = m_pNppExec->GetOptions().GetInt(OPTI_CONFLTR_R_FINDMASK);
    const int  nRplcFltrCaseMask = m_pNppExec->GetOptions().GetInt(OPTI_CONFLTR_R_CASEMASK);

    tstr _mask;
    tstr sFind;
    tstr sRplc;

    // >>> console replace filters
    if ( bOutput && bRplcFltrEnable && (nRplcFltrFindMask > 0) )
    {
        bool bModified = false;
        
        // >>> for ...
        for ( int i = 0; bOutput && 
               (i < CConsoleOutputFilterDlg::REPLACE_ITEMS); i++ )
        {
            int lenFind = 0;
            const TCHAR* cszFind = m_pNppExec->GetOptions().GetStr(OPTS_CONFLTR_R_FIND1 + i, &lenFind);
            sFind = cszFind;
            if ( m_pNppExec->GetMacroVars().CheckAllMacroVars(m_pScriptEngine, sFind, false) )
            {
                cszFind = sFind.c_str();
                lenFind = sFind.length();
            }

            if ( (nRplcFltrFindMask & (0x01 << i)) && 
                 ( ((lenFind > 0) && (_line.length() > 0)) || 
                   ((lenFind == 0) && (_line.length() == 0)) )
               )
            {
                int lenRplc = 0;
                const TCHAR* cszRplc = m_pNppExec->GetOptions().GetStr(OPTS_CONFLTR_R_RPLC1 + i, &lenRplc);
                sRplc = cszRplc;
                if ( m_pNppExec->GetMacroVars().CheckAllMacroVars(m_pScriptEngine, sRplc, false) )
                {
                    cszRplc = sRplc.c_str();
                    lenRplc = sRplc.length();
                }

                if ( lenFind > 0 )
                {
                    // original string is not empty
                    
                    int pos = 0;
                    if ( nRplcFltrCaseMask & (0x01 << i) )
                    {
                        // match case
                        while ( (pos = printLine.Find(cszFind, pos)) >= 0 )
                        {
                            bModified = true;

                            // both variables must be changed to stay synchronized
                            _line.Replace(pos, lenFind, cszRplc, lenRplc);
                            printLine.Replace(pos, lenFind, cszRplc, lenRplc);
                            pos += lenRplc;
                        }
                    }
                    else
                    {
                        // case-insensitive
                        _mask = cszFind;
                        NppExecHelpers::StrLower(_mask);
                        while ( (pos = _line.Find(_mask.c_str(), pos)) >= 0 )
                        {
                            bModified = true;

                            // both variables must be changed to stay synchronized
                            _line.Replace(pos, lenFind, cszRplc, lenRplc);
                            printLine.Replace(pos, lenFind, cszRplc, lenRplc);
                            pos += lenRplc;
                        }
                    }
                }
                else
                {
                    // replacing original empty string with cszRplc

                    bModified = true;
                    _line = cszRplc;
                    printLine = cszRplc;
                }

                if ( bRplcFltrExclEmpty && bModified && (printLine.length() == 0) )
                {
                    bOutput = false;
                }
            }
        }
        // <<< for ...
        
    }
    // <<< console replace filters

    return bOutput;
}

DWORD CChildProcess::readPipesAndOutput(CStrT<char>& bufLine, 
                                        bool& bPrevLineEmpty,
                                        int&  nPrevState,
                                        bool  bOutputAll,
                                        bool& bDoOutputNext)
{
    DWORD       dwBytesRead = 0;
    char        Buf[CONSOLEPIPE_BUFSIZE];
    CStrT<char> outLine;
  
    bool bSomethingHasBeenReadFromThePipe = false; // great name for a local variable :-)

    const bool bCondenseEmptyLines = m_pNppExec->GetOptions().GetBool(OPTB_CONSOLE_CONDENSEEMPTYLINES);
    const bool bConFltrEnable = m_pNppExec->GetOptions().GetBool(OPTB_CONFLTR_ENABLE);
    const bool bConFltrExclAllEmpty = m_pNppExec->GetOptions().GetBool(OPTB_CONFLTR_EXCLALLEMPTY);
    const bool bConFltrExclDupEmpty = m_pNppExec->GetOptions().GetBool(OPTB_CONFLTR_EXCLDUPEMPTY);
    const bool bOutputVar = m_pNppExec->GetOptions().GetBool(OPTB_CONSOLE_SETOUTPUTVAR);
    const unsigned int nAnsiEscSeq = GetAnsiEscSeq();

    const int nBufLineLength = bufLine.length();

    do
    { 
        ::Sleep(10);  // it prevents from 100% CPU usage while reading!
        // NPLX: a non-blocking read() is PeekNamedPipe() and ReadFile()
        dwBytesRead = 0;
        ssize_t nRead = -1;
        if ( m_fdOut >= 0 )
        {
            do { nRead = ::read(m_fdOut, Buf, CONSOLEPIPE_BUFSIZE - 1); } while ( nRead < 0 && errno == EINTR );
        }
        if ( nRead > 0 )
        {
            dwBytesRead = static_cast<DWORD>(nRead);
        }
        if ( !dwBytesRead )
        {
            // no data in the pipe
            if ( !bSomethingHasBeenReadFromThePipe )
            {
                // did we read something from the pipe already?
                // if no, then let's output the data from bufLine (if any)
                bOutputAll = true;
            }
        }
        if ( (dwBytesRead > 0) || bOutputAll )
        {
            // some data is in the Pipe or bOutputAll==true

            bool bContainsData = (dwBytesRead > 0) ? true : false;
            // without bContainsData==true the ReadFile operation will never return

            if ( bContainsData || bOutputAll )
            {
                // some data has been read from the Pipe or bOutputAll==true
        
                int copy_len;

                Buf[dwBytesRead/sizeof(char)] = 0;

                bufLine.Append( Buf, dwBytesRead/sizeof(char) );

                if ( dwBytesRead > 0 )
                {
                    bSomethingHasBeenReadFromThePipe = true;
                }

                // The following lines are needed for filtered output only.
                // I.e. you can replace all these lines by this one:
                //     GetConsole().PrintOutput(Buf);
                // if you don't need filtered output. (*)
                // (*) But don't forget about Unicode version:
                //     OEM -> WideChar or UTF-8 -> WideChar
        
                /**/
                do {
         
                    copy_len = -1;

                    for ( int pos = 0; pos < bufLine.length(); pos++ )
                    {
                        int nIsNewLine = nlNone;
                        if ( bufLine[pos] == '\n' )
                        {
                            nIsNewLine = nlLF;
                        }
                        else if ( bufLine[pos] == '\r' )
                        {
                            if ( bufLine[pos+1] != '\n' )
                            {
                                // not "\r\n" pair
                                if ( (bufLine[pos+1] != '\r') || (bufLine.GetAt(pos+2) != '\n') )
                                {
                                    // not "\r\r\n" (stupid M$'s line ending)
                                    // just "\r"
                                    nIsNewLine = nlCR;
                                }
                            }
                        }
                        else if ( bufLine[pos] == '\b' )
                        {
                            nIsNewLine = nlBS;
                        }
                        
                        if ( nIsNewLine || (bOutputAll && (pos == bufLine.length()-1)) )
                        {
                            copy_len = pos;
                            if ( !nIsNewLine )
                            {
                                // i.e. bOutputAll is true
                                copy_len++;
                            }
                            else if ( (pos > 0) && (bufLine[pos-1] == '\r') )
                            {
                                copy_len--;
                                if ( (pos > 1) && (bufLine[pos-2] == '\r') )
                                    copy_len--;
                            }

                            outLine.Assign(bufLine.c_str(), copy_len);

                            if ( nIsNewLine == nlBS ) // '\b'
                            {
                                // counting "\b\b..." and skip them
                                while ( bufLine[pos+1] == '\b' )
                                {
                                    ++nIsNewLine;
                                    ++pos;
                                }
                            }

                            bufLine.Delete(0, pos+1);
                            if ( (copy_len > 0) || (!bCondenseEmptyLines) ||
                                 ( ((!bConFltrExclAllEmpty) || (!bConFltrEnable)) &&
                                   ((!bPrevLineEmpty) || (!bConFltrEnable) || (!bConFltrExclDupEmpty))
                                 ) )
                            {
                                tstr printLine;
                                bool bOutput = bConFltrEnable ? bDoOutputNext : true;

                                if ( bOutput )
                                {
                                    tstr _line;

                                    if ( outLine.length() > 0 )
                                    {
                                        unsigned int enc = CConsoleEncodingDlg::getOutputEncoding(GetEncoding());
                                    
                                      #ifdef UNICODE

                                        switch ( enc )
                                        {
                                            case CConsoleEncodingDlg::ENC_OEM :
                                                _line = NppExecHelpers::CStrToWStr(outLine, CP_OEMCP);
                                                break;
                                            
                                            case CConsoleEncodingDlg::ENC_UTF8 :
                                                _line = NppExecHelpers::CStrToWStr(outLine, CP_UTF8);
                                                break;

                                            default:
                                                _line = NppExecHelpers::CStrToWStr(outLine, CP_ACP);
                                                break;
                                        }

                                        {
                                            wchar_t wchNulChar = CNppConsoleRichEdit::GetNulChar();
                                            if ( wchNulChar != 0 )
                                            {
                                                _line.Replace( wchar_t(0x0000), wchNulChar ); // e.g. to 0x25E6 - the "White Bullet" symbol
                                            }
                                        }

                                      #else

                                        {
                                            char chNulChar = CNppConsoleRichEdit::GetNulChar();
                                            if ( chNulChar != 0 )
                                            {
                                                outLine.Replace( char(0x00), chNulChar ); // e.g. to 0x17 - the "End of Text Block" symbol
                                            }
                                        }

                                        switch ( enc )
                                        {
                                            case CConsoleEncodingDlg::ENC_OEM :
                                                if ( _line.SetSize(outLine.length() + 1) )
                                                {
                                                    ::OemToChar( outLine.c_str(), _line.c_str() );
                                                    _line.CalculateLength();
                                                }
                                                break;
                                            
                                            case CConsoleEncodingDlg::ENC_UTF8 :
                                                {
                                                    char* pStr = SysUniConv::newUTF8ToMultiByte( outLine.c_str() );
                                                    if ( pStr )
                                                    {
                                                        _line = pStr;
                                                        delete [] pStr;
                                                    }
                                                }
                                                break;

                                            default:
                                                _line = outLine;
                                                break;
                                        }

                                      #endif

                                        printLine = _line;
                                        NppExecHelpers::StrLower(_line);
                                    }

                                    // >>> console output filters
                                    bOutput = applyOutputFilters(_line, bOutput);
                                    // <<< console output filters

                                    // >>> console replace filters
                                    bOutput = applyReplaceFilters(_line, printLine, bOutput);
                                    // <<< console replace filters
                                }
                                    
                                if ( bOutput )
                                {
                                    bool bPrintThisLine = true;

                                    if ( nAnsiEscSeq == escRemove )
                                    {
                                        bPrintThisLine = RemoveAnsiEscSequencesFromLine(printLine);
                                    }

                                    if ( nPrevState == nlCR ) // '\r'
                                    {
                                        if ( !(nIsNewLine == nlLF && pos <= 1 && copy_len == 0) )
                                            m_pNppExec->GetConsole().ProcessSlashR();
                                    }
                                    else if ( nPrevState >= nlBS ) // '\b'...
                                    {
                                        m_pNppExec->GetConsole().ProcessSlashB( (nPrevState - nlBS) + 1 );
                                    }

                                    if ( bPrintThisLine )
                                    {
                                        if ( bOutputVar )
                                        {
                                            m_strOutput += printLine;
                                            if ( nIsNewLine == nlLF )
                                            {
                                                m_strOutput += _T("\n");
                                            }
                                        }

                                        UINT nPrintOutFlags = CNppExecConsole::pfLogThisMsg;
                                        if ( nIsNewLine == nlLF )
                                            nPrintOutFlags |= CNppExecConsole::pfNewLine;
                                        m_pNppExec->GetConsole().PrintOutput( printLine.c_str(), nPrintOutFlags );
                                    }
                                }

                                // if the current line is not over, then the current filter 
                                // must be applied to the rest of this line
                                bDoOutputNext = bOutput;
                            }
                            bPrevLineEmpty = (copy_len > 0) ? false : true;
                            nPrevState = nIsNewLine;
                            if ( nIsNewLine == nlLF )
                            {
                                // current line is over - abort current filter
                                bDoOutputNext = true;
                            }
                            break;
                        }
                    
                    }
                } while ( copy_len >= 0 );
                /**/

            }
        }

    } 
    while ( (dwBytesRead > 0) && m_pScriptEngine->ContinueExecution() && !isBreaking() );

    if ( bOutputAll && !dwBytesRead )  dwBytesRead = nBufLineLength;
    return dwBytesRead;
}

bool CChildProcess::RemoveAnsiEscSequencesFromLine(tstr& Line)
{
    // ANSI escape codes, references:
    //   https://en.wikipedia.org/wiki/ANSI_escape_code
    //   https://en.wikipedia.org/wiki/ISO/IEC_2022
    //   https://man7.org/linux/man-pages/man4/console_codes.4.html
    //   http://ascii-table.com/ansi-escape-sequences.php
    //   http://ascii-table.com/ansi-escape-sequences-vt-100.php
    //   https://invisible-island.net/xterm/ctlseqs/ctlseqs.html
    //   https://stackoverflow.com/questions/4842424/list-of-ansi-color-escape-sequences

    enum eEscState {
        esNone = 0,
        esEsc,    // ESC symbol found
        esCsi,    // CSI sequence
        esOsc,    // OSC sequence
        esWaitSt, // wait for ST (ESC \)
        esWait1,  // wait for 1 symbol
        esWait2   // wait for 2 symbols
    };

    
    const TCHAR* p = Line.c_str();
    eEscState state = esNone;
    TCHAR curr_ch = 0;
    TCHAR wait1_ch = 0;
    TCHAR wait2_ch = 0;
    tstr outputLine;

    outputLine.Reserve(Line.length());

    while ( (curr_ch = *p) != 0 )
    {
        switch ( state )
        {
            case esNone:
                if ( curr_ch == 0x1B )  // ESC
                {
                    state = esEsc;
                }
                else
                {
                    outputLine.Append(curr_ch);
                }
                break;

            case esEsc:
                switch ( curr_ch )
                {
                    case _T('['):  // CSI
                        state = esCsi;
                        break;
                    case _T(']'):  // OSC
                        state = esOsc;
                        break;
                    case _T('P'):  // DCS
                    case _T('X'):  // SOS
                    case _T('^'):  // PM
                    case _T('_'):  // APC
                        state = esWaitSt;
                        break;
                    case _T('$'):  // G?DM?
                        state = esWait2;
                        wait2_ch = curr_ch;
                        break;
                    case _T('!'):  // C0-designate
                    case _T('"'):  // C1-designate
                    case _T('#'):  // single control function
                    case _T('%'):  // DOCS
                    case _T('&'):  // IRR
                    case _T('('):  // G0 character set
                    case _T(')'):  // G1 character set
                    case _T('*'):  // G2 character set
                    case _T('+'):  // G3 character set
                    case _T('-'):  // G1 character set, VT300
                    case _T('.'):  // G2 character set, VT300
                    case _T('/'):  // G3 character set, VT300
                    case _T(' '):  // ACS
                        state = esWait1;
                        wait1_ch = curr_ch;
                        break;
                    default:       // RIS, IND, NEL, HTS, RI, ...
                        state = esNone;
                        break;
                }
                break;

            case esCsi:
                if ( (curr_ch >= _T('A') && curr_ch <= _T('Z')) ||
                     (curr_ch >= _T('a') && curr_ch <= _T('z')) ||
                     (curr_ch == _T('@'))  ||
                     (curr_ch == _T('['))  ||
                     (curr_ch == _T('\\')) ||
                     (curr_ch == _T(']'))  ||
                     (curr_ch == _T('^'))  ||
                     (curr_ch == _T('_'))  ||
                     (curr_ch == _T('`'))  ||
                     (curr_ch == _T('{'))  ||
                     (curr_ch == _T('|'))  ||
                     (curr_ch == _T('}'))  ||
                     (curr_ch == _T('~')) )
                {
                    // the "final byte" of the CSI sequence
                    state = esNone;
                }
                // else waiting for the CSI final character...
                break;

            case esOsc:
            case esWaitSt:
                if ( curr_ch == 0x1B )  // ESC
                {
                    const TCHAR next_ch = *(p + 1);
                    if ( next_ch == _T('\\') )  // ST
                    {
                        ++p; // skipping the next character as well
                        state = esNone;
                    }
                    else // ?
                    {
                        state = esEsc; // ?
                    }
                }
                // else waiting for the ST...
                break;

            case esWait1:
                state = esNone;
                if ( wait1_ch == _T('%') )
                {
                    switch ( curr_ch )
                    {
                        case _T('/'):  // ESC % / F
                            state = esWait1;
                            break;
                    }
                }
                wait1_ch = 0;
                break;

            case esWait2:
                state = esWait1;
                if ( wait2_ch == _T('$') )
                {
                    switch ( curr_ch )
                    {
                        case _T('@'):  // ESC $ @
                        case _T('A'):  // ESC $ A
                        case _T('B'):  // ESC $ B
                            state = esNone;
                            break;
                    }
                }
                wait2_ch = 0;
                break;
        }

        ++p;
    }

    Line.Swap(outputLine);
    return (!Line.IsEmpty() || outputLine.IsEmpty());
}

void CChildProcess::MustBreak(unsigned int nBreakMethod)
{
    m_nBreakMethod = nBreakMethod;
}

bool CChildProcess::Kill(const CProcessKiller::eKillMethod arrKillMethods[], int nKillMethods,
                         unsigned int nWaitTimeout,
                         CProcessKiller::eKillMethod* pnSucceededKillMethod)
{
    bool isKilled = false;
    CProcessKiller pk(GetProcessInfo());
    for ( int i = 0; i < nKillMethods; i++ )
    {
        CProcessKiller::eKillMethod nKillMethod = arrKillMethods[i];
        isKilled = pk.Kill(nKillMethod, nWaitTimeout);
        if ( isKilled )
        {
            if ( pnSucceededKillMethod )
                *pnSucceededKillMethod = nKillMethod;
            break;
        }
    }
    return isKilled;
}

bool CChildProcess::WriteInput(const TCHAR* szLine, bool bFFlush )
{
    if ( (!szLine) || (m_fdIn < 0) )
        return false;

    Runtime::GetLogger().AddEx_WithoutOutput( _T("; CChildProcess::WriteInput(\"%s\") (instance = %s)"), szLine, GetInstanceStr() );
    
    char*        pStr = NULL;
    int          len = 0;
    DWORD        dwBytesWritten = 0;
    unsigned int enc = CConsoleEncodingDlg::getInputEncoding(GetEncoding());

  #ifdef UNICODE
    
    switch ( enc )
    {
        case CConsoleEncodingDlg::ENC_OEM :
            pStr = SysUniConv::newUnicodeToMultiByte( szLine, -1, CP_OEMCP, &len );
            break;
        
        case CConsoleEncodingDlg::ENC_UTF8 :
            pStr = SysUniConv::newUnicodeToUTF8( szLine, -1, &len );
            break;

        default:
            pStr = SysUniConv::newUnicodeToMultiByte( szLine, -1, CP_ACP, &len );
            break;
    }
    
    if ( pStr )
    {
        // NPLX: write() to the child's stdin (len counts the trailing '\0')
        const char* pData = pStr;
        size_t nLeft = (len > 0 && pStr[len - 1] == 0) ? len - 1 : len;
        while ( nLeft > 0 )
        {
            const ssize_t w = ::write(m_fdIn, pData, nLeft);
            if ( w < 0 && errno == EINTR )
                continue;
            if ( w <= 0 )
                break;
            pData += w;
            nLeft -= static_cast<size_t>(w);
            dwBytesWritten += static_cast<DWORD>(w);
        }
        (void) bFFlush; // pipes have no buffer of ours to flush
        delete [] pStr;
    }
                  
  #else
    
    bool bNewMemory = false;
    
    switch ( enc )
    {
        case CConsoleEncodingDlg::ENC_OEM :
            len = lstrlen(szLine);
            pStr = new char[len + 1];
            if ( pStr )
            {
                ::CharToOem(szLine, pStr);
                bNewMemory = true;
            }
            break;

        case CConsoleEncodingDlg::ENC_UTF8 :
            pStr = SysUniConv::newMultiByteToUTF8(szLine, -1, CP_ACP, &len);
            if ( pStr )
            {
                bNewMemory = true;
            }
            break;

        default:
            len = lstrlen(szLine);
            pStr = (char *) szLine;
            bNewMemory = false;
            break;
    }

    if ( pStr )
    {
        // NPLX: write() to the child's stdin (len counts the trailing '\0')
        const char* pData = pStr;
        size_t nLeft = (len > 0 && pStr[len - 1] == 0) ? len - 1 : len;
        while ( nLeft > 0 )
        {
            const ssize_t w = ::write(m_fdIn, pData, nLeft);
            if ( w < 0 && errno == EINTR )
                continue;
            if ( w <= 0 )
                break;
            pData += w;
            nLeft -= static_cast<size_t>(w);
            dwBytesWritten += static_cast<DWORD>(w);
        }
        (void) bFFlush; // pipes have no buffer of ours to flush
        if ( bNewMemory )
            delete [] pStr;
    }
  
  #endif

    return true;
}

void CChildProcess::closePipes()
{
    if ( m_fdOut >= 0 && m_fdOut != m_fdIn )
        ::close(m_fdOut);
    if ( m_fdIn >= 0 )
        ::close(m_fdIn);
    m_fdIn = -1;
    m_fdOut = -1;
}

void CChildProcess::closePseudoConsole()
{
    // NPLX: the pty is closed with the pipes
}

tstr& CChildProcess::GetOutput()
{
    return m_strOutput;
}

int CChildProcess::GetExitCode() const
{
    return m_nExitCode;
}

DWORD CChildProcess::GetProcessId() const
{
    return m_ProcessInfo.dwProcessId;
}

const PROCESS_INFORMATION* CChildProcess::GetProcessInfo() const
{
    return &m_ProcessInfo;
}

bool CChildProcess::IsPseudoCon() const
{
    // See also: CNppExecCommandExecutor::IsChildProcessPseudoCon()
    return m_bPty;
}

const TCHAR* CChildProcess::GetNewLine() const
{
    return (m_bPty ? _T("\r") : m_pNppExec->GetOptions().GetStr(OPTS_KEY_ENTER));
}

unsigned int CChildProcess::GetEncoding() const
{
    return (m_bPty ? CConsoleEncodingDlg::getPseudoConsoleEncoding() : m_pNppExec->GetOptions().GetUint(OPTU_CONSOLE_ENCODING));
}

unsigned int CChildProcess::GetAnsiEscSeq() const
{
    int nAnsiEscSeq = m_pNppExec->GetOptions().GetInt(OPTI_CONSOLE_ANSIESCSEQ);
    if ( m_bPty )
    {
        // TODO: NppExec simply removes ANSI Escape Sequences
        // (PsequdoConsole requires _full_ support of them)
        if ( nAnsiEscSeq == escKeepRaw )
            nAnsiEscSeq = escProcess;
    }
    return nAnsiEscSeq;
}


/////////////////////////////////////////////////////////////////////////////

CProcessKiller::CProcessKiller(const PROCESS_INFORMATION* pProcInfo)
{
    m_ProcInfo = *pProcInfo;
}

CProcessKiller::~CProcessKiller()
{
}

bool CProcessKiller::Kill(eKillMethod nKillMethod, unsigned int nWaitTimeout)
{
    bool isKilled = !IsProcessActive();
    if ( !isKilled )
    {
        switch ( nKillMethod )
        {
            case killCtrlBreak:
            case killCtrlC:
                isKilled = KillBySignal(SIGINT, nWaitTimeout);
                break;
            case killWmClose:
                isKilled = KillBySignal(SIGTERM, nWaitTimeout);
                break;
            default:
                break;
        }
    }
    return isKilled;
}

bool CProcessKiller::KillBySignal(int nSignal, unsigned int nWaitTimeout)
{
    NplxProcState* state = m_ProcInfo.hProcess;
    if ( !state || state->pid <= 0 )
        return true;
    // the process group first (the child is its leader), as a terminal does
    if ( ::kill(-state->pid, nSignal) != 0 )
        ::kill(state->pid, nSignal);
    return state->wait(nWaitTimeout);
}

bool CProcessKiller::IsProcessActive() const
{
    NplxProcState* state = m_ProcInfo.hProcess;
    return state && !state->wait(0);
}
