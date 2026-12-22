# NppTextFX2: upstream's C (upstream/), its Win32 calls in a shim (upstream/nplx/nplx_win32.*), the menus, clipboard,
# folders and the Find/Replace dialog in Qt (NplxTextFX.cpp). See README.md.
set(_tfx upstream)
set(_tfx_upstream
    ${_tfx}/NPPTextFX.cpp
    ${_tfx}/CapsTables.cpp
    ${_tfx}/TransformsA.cpp
    ${_tfx}/TransformsW.cpp
    ${_tfx}/MicroXML/MicroXML.cpp
    ${_tfx}/poppad/Popfind.cpp
    ${_tfx}/Scintilla/UniConversion.cpp
    minilzo/minilzo.cpp)
nplx_add_port(NppTextFX2 ${_tfx_upstream} ${_tfx}/nplx/nplx_win32.cpp NplxTextFX.cpp)
set_target_properties(NppTextFX2 PROPERTIES AUTOMOC ON)
target_compile_definitions(NppTextFX2 PRIVATE NPLX NPPDEBUG=0)
# upstream's sources: their own Win32 headers (upstream/nplx) and their warnings silenced (old ANSI C as C++)
set_source_files_properties(${_tfx_upstream} PROPERTIES
    COMPILE_OPTIONS "-w;-fpermissive"
    INCLUDE_DIRECTORIES "${CMAKE_CURRENT_SOURCE_DIR}/${_tfx}/nplx;${CMAKE_CURRENT_SOURCE_DIR}/${_tfx};${CMAKE_CURRENT_SOURCE_DIR}/minilzo")
target_link_libraries(NppTextFX2 PRIVATE ${CMAKE_DL_LIBS})
nplx_port_files(NppTextFX2 LICENSE README.md)
