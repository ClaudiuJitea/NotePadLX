# ComparePlus: upstream's sources (upstream/), with the Win32 parts rewritten for Qt (see README.md)
find_package(Threads REQUIRED)
set(_cp upstream)
nplx_add_port(ComparePlus
    ${_cp}/Compare.cpp
    ${_cp}/compat.cpp
    ${_cp}/LibHelpers.cpp
    ${_cp}/NppHelpers.cpp
    ${_cp}/Strings.cpp
    ${_cp}/Tools.cpp
    ${_cp}/UserSettings.cpp
    ${_cp}/Engine/Engine.cpp
    ${_cp}/Dialogs/Dialogs.cpp
    ${_cp}/NavDlg/NavDialog.cpp
    ${_cp}/ProgressDlg/ProgressDlg.cpp)

target_include_directories(ComparePlus PRIVATE
    ${_cp} ${_cp}/Engine ${_cp}/Dialogs ${_cp}/NavDlg ${_cp}/ProgressDlg ${_cp}/Icons)
# vendored: boost.regex (header-only, standalone) and nlohmann json
target_include_directories(ComparePlus SYSTEM PRIVATE ${_cp}/boost_regex/include ${_cp}/nlohmann)
target_compile_definitions(ComparePlus PRIVATE BOOST_REGEX_STANDALONE MULTITHREAD)
target_link_libraries(ComparePlus PRIVATE ${CMAKE_DL_LIBS} Threads::Threads)

file(GLOB _cp_lang RELATIVE ${CMAKE_CURRENT_SOURCE_DIR} localization/*.json)
file(GLOB _cp_icons RELATIVE ${CMAKE_CURRENT_SOURCE_DIR} icons/*/*.ico)
nplx_port_files(ComparePlus LICENSE README.md ${_cp_lang} ${_cp_icons})
