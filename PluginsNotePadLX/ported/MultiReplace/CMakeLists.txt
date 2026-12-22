# MultiReplace: upstream's sources over a small Win32 layer made of Qt widgets (upstream/nplx, see mr_win32.h)
file(GLOB _mr CONFIGURE_DEPENDS upstream/*.cpp upstream/StaticDialog/*.cpp upstream/nplx/*.cpp upstream/engine/*.cpp upstream/exprtk/*.cpp)
file(GLOB _lua CONFIGURE_DEPENDS upstream/lua/*.c)
nplx_add_port(MultiReplace ${_mr} ${_lua})
target_include_directories(MultiReplace PRIVATE upstream/nplx upstream upstream/StaticDialog upstream/engine)
target_include_directories(MultiReplace SYSTEM PRIVATE upstream/lua upstream/exprtk)
target_compile_options(MultiReplace PRIVATE $<$<COMPILE_LANGUAGE:CXX>:-Wno-missing-field-initializers -Wno-sign-compare>)
# vendored: Lua 5.4
set_source_files_properties(${_lua} PROPERTIES COMPILE_OPTIONS "-w" COMPILE_DEFINITIONS "LUA_USE_LINUX")
target_link_libraries(MultiReplace PRIVATE ${CMAKE_DL_LIBS})
file(GLOB_RECURSE _files CONFIGURE_DEPENDS RELATIVE ${CMAKE_CURRENT_SOURCE_DIR} samples/*)
nplx_port_files(MultiReplace LICENSE README.md FORMULA-SUPPORT.md languages.ini
    help_formula_support_dark.html help_formula_support_light.html ${_files})
