# NppExec: upstream's sources (upstream/), with the Win32 parts in a shim (nplx_win32.*), the dialogs and the
# Console in Qt (NplxDialogs.cpp, NplxConsole.cpp) and the processes in POSIX (ChildProcess.cpp). See README.md.
find_package(Threads REQUIRED)
set(_ne upstream)
set(_ne_sources
    ${_ne}/nplx_win32.cpp
    ${_ne}/NplxConsole.cpp
    ${_ne}/NplxDialogs.cpp
    ${_ne}/CAnyCheckBox.cpp
    ${_ne}/CAnyRichEdit.cpp
    ${_ne}/CAnyWindow.cpp
    ${_ne}/CFileModificationChecker.cpp
    ${_ne}/ChildProcess.cpp
    ${_ne}/CPopupListBox.cpp
    ${_ne}/cpp/CFileBufT.cpp
    ${_ne}/CSimpleLogger.cpp
    ${_ne}/CStaticOptionsManager.cpp
    ${_ne}/c_base/HexStr.c
    ${_ne}/c_base/int2str.c
    ${_ne}/c_base/MatchMask.c
    ${_ne}/c_base/max_int.c
    ${_ne}/c_base/PackDataStr.c
    ${_ne}/c_base/str2int.c
    ${_ne}/c_base/str_func.c
    ${_ne}/DirFileLister.cpp
    ${_ne}/DlgConsole.cpp
    ${_ne}/encodings/SysUniConv.cpp
    ${_ne}/fparser/fparser.cc
    ${_ne}/NppExec.cpp
    ${_ne}/NppExecCommandExecutor.cpp
    ${_ne}/NppExecScriptEngine.cpp
    ${_ne}/NppExecHelpers.cpp
    ${_ne}/NppScript.cpp
    ${_ne}/NppScriptList.cpp
    ${_ne}/PluginCommunication/NppExecPluginInterface.cpp
    ${_ne}/WarningAnalyzer.cpp
    ${_ne}/WarningMaskMatcher.cpp)
nplx_add_port(NppExec ${_ne_sources})

# c_base is C written for TCHAR: built as C++ with the shim
set_source_files_properties(${_ne}/c_base/HexStr.c ${_ne}/c_base/int2str.c ${_ne}/c_base/MatchMask.c
    ${_ne}/c_base/max_int.c ${_ne}/c_base/PackDataStr.c ${_ne}/c_base/str2int.c ${_ne}/c_base/str_func.c
    PROPERTIES LANGUAGE CXX)
# upstream's sources keep their warnings; the files written for NotePadLX are built with them on
foreach(f ${_ne_sources})
    if(NOT f MATCHES "nplx_win32.cpp$|NplxConsole.cpp$|NplxDialogs.cpp$")
        set_source_files_properties(${f} PROPERTIES COMPILE_OPTIONS "-w")
    endif()
endforeach()

target_include_directories(NppExec PRIVATE ${_ne})
target_compile_definitions(NppExec PRIVATE UNICODE _UNICODE)
target_link_libraries(NppExec PRIVATE ${CMAKE_DL_LIBS} Threads::Threads util)

file(GLOB _ne_icons RELATIVE ${CMAKE_CURRENT_SOURCE_DIR} icons/*.ico)
file(GLOB_RECURSE _ne_docs RELATIVE ${CMAKE_CURRENT_SOURCE_DIR} doc/NppExec/*)
nplx_port_files(NppExec LICENSE README.md NppExec/BaseDef.h ${_ne_icons} ${_ne_docs})
# the constants of NppExec's math (set ~ NPPM_GETCURRENTLANGTYPE...): NotePadLX's own headers, as upstream ships
# Notepad++'s in NppExec/
set(_root ${CMAKE_CURRENT_SOURCE_DIR}/../../..)
foreach(h src/core/Notepad_plus_msgs.h src/core/menuCmdID.h third_party/scintilla/include/Scintilla.h)
    get_filename_component(_hn ${h} NAME)
    configure_file(${_root}/${h} ${NPLX_PORTS_OUTPUT_DIR}/NppExec/NppExec/${_hn} COPYONLY)
endforeach()
