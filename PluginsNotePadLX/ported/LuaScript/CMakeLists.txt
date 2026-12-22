# LuaScript: Lua 5.3 (upstream's copy, upstream/lua) and SciTE's Lua extension, with a Qt console
file(GLOB _lua_sources ${CMAKE_CURRENT_SOURCE_DIR}/upstream/lua/*.c)
nplx_add_port(LuaScript LuaScript.cpp ConsoleDialog.cpp ConsoleDialog.h NppExtensionAPI.cpp GUI.cpp winfile.cpp
	upstream/LuaConsole.cpp upstream/IFaceTableMixer.cpp upstream/SciIFaceTable.cpp upstream/NppIFaceTable.cpp
	upstream/SciTE/LuaExtension.cpp upstream/SciTE/IFaceTable.cpp upstream/SciTE/StyleWriter.cpp
	${_lua_sources})
set_target_properties(LuaScript PROPERTIES AUTOMOC ON)
target_include_directories(LuaScript PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} upstream upstream/SciTE upstream/lua
	${NPLX_SOURCE_DIR}/third_party/lexilla/include)
target_compile_definitions(LuaScript PRIVATE LUA_USE_LINUX)
# upstream's sources are kept as they are, their warnings (MSVC-era code) silenced
file(GLOB_RECURSE _upstream_cpp ${CMAKE_CURRENT_SOURCE_DIR}/upstream/*.cpp)
set_source_files_properties(${_lua_sources} ${_upstream_cpp} PROPERTIES COMPILE_OPTIONS "-w")
target_link_libraries(LuaScript PRIVATE ${CMAKE_DL_LIBS} m)
file(GLOB_RECURSE _lua_docs RELATIVE ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_SOURCE_DIR}/docs/* ${CMAKE_CURRENT_SOURCE_DIR}/examples/*)
nplx_port_files(LuaScript ${_lua_docs})
