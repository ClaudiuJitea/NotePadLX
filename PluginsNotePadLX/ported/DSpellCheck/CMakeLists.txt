# DSpellCheck: upstream's spell-checking core (upstream/: SpellChecker, ScintillaUtils, Settings, the Hunspell and Aspell
# spellers) compiled over a Linux shim (upstream/nplx/), the bundled Hunspell (hunspell/), and the NotePadLX side in Qt
# (nplx/: the NppInterface on the plugin kit, the plugin glue, the dialogs and the suggestion button).
find_package(Qt6 REQUIRED COMPONENTS Network)
set(_up upstream)
set(_dsc_upstream
    ${_up}/core/SpellChecker.cpp ${_up}/core/SpellCheckerHelpers.cpp
    ${_up}/npp/EditorInterface.cpp ${_up}/npp/ScintillaUtils.cpp ${_up}/npp/TextUtils.cpp
    ${_up}/spellers/SpellerContainer.cpp ${_up}/spellers/SpellerInterface.cpp ${_up}/spellers/HunspellInterface.cpp
    ${_up}/spellers/AspellInterface.cpp ${_up}/spellers/aspell.cpp
    ${_up}/plugin/Settings.cpp
    ${_up}/common/IniWorker.cpp ${_up}/common/string_utils.cpp ${_up}/common/utf8.cpp ${_up}/common/ProgressData.cpp
    ${_up}/common/Utility.cpp
    ${_up}/ui/ContextMenuHandler.cpp ${_up}/network/UrlHelpers.cpp)
file(GLOB _dsc_hunspell CONFIGURE_DEPENDS hunspell/*.cxx)
list(REMOVE_ITEM _dsc_hunspell ${CMAKE_CURRENT_SOURCE_DIR}/hunspell/utf_info.cxx)
set(_dsc_nplx ${_up}/nplx/dsc_win32.cpp nplx/NppInterface.cpp nplx/TaskWrapper.cpp nplx/MenuItem.cpp nplx/Plugin.cpp
    nplx/Dialogs.cpp nplx/SuggestionMenuButton.cpp)
nplx_add_port(DSpellCheck ${_dsc_upstream} ${_dsc_hunspell} ${_dsc_nplx})
set_target_properties(DSpellCheck PROPERTIES AUTOMOC ON)
target_compile_definitions(DSpellCheck PRIVATE NPLX)
target_include_directories(DSpellCheck PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/${_up}/nplx ${CMAKE_CURRENT_SOURCE_DIR}/${_up}
    ${CMAKE_CURRENT_SOURCE_DIR}/${_up}/deps ${CMAKE_CURRENT_SOURCE_DIR}/${_up}/spellers ${CMAKE_CURRENT_SOURCE_DIR}/${_up}/plugin
    ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_SOURCE_DIR}/nplx ${NPLX_SOURCE_DIR}/third_party/lexilla/include)
# upstream's precompiled header (Windows) replaced by the Linux one, included first in every upstream file
set_source_files_properties(${_dsc_upstream} ${_dsc_nplx} PROPERTIES COMPILE_OPTIONS
    "-include;${CMAKE_CURRENT_SOURCE_DIR}/${_up}/nplx/dsc_prefix.h")
set_source_files_properties(${_dsc_upstream} PROPERTIES COMPILE_OPTIONS
    "-include;${CMAKE_CURRENT_SOURCE_DIR}/${_up}/nplx/dsc_prefix.h;-Wno-unused-parameter;-Wno-sign-compare;-Wno-unused-variable;-Wno-unused-function;-Wno-unused-but-set-variable;-Wno-missing-field-initializers")
set_source_files_properties(${_dsc_hunspell} PROPERTIES COMPILE_OPTIONS "-w")
target_link_libraries(DSpellCheck PRIVATE Qt6::Network ${CMAKE_DL_LIBS})
nplx_port_files(DSpellCheck LICENSE README.md icons/Autocheck.svg icons/Autocheck-dark.svg)
