set(_lexlib ${NPLX_SOURCE_DIR}/third_party/lexilla/lexlib)
set(_up ${CMAKE_CURRENT_SOURCE_DIR}/upstream)
file(GLOB _nsclib ${_up}/NscLib/_NscLib/*.cpp ${_up}/NscLib/_NwnBaseLib/*.cpp ${_up}/NscLib/_NwnDataLib/*.cpp ${_up}/NscLib/_NwnUtilLib/*.cpp)
list(FILTER _nsclib EXCLUDE REGEX "Precomp\\.cpp$")
set(_native ${_up}/NativeCompiler/exostring.cpp ${_up}/NativeCompiler/scriptcompcore.cpp ${_up}/NativeCompiler/scriptcompfinalcode.cpp
	${_up}/NativeCompiler/scriptcompidentspec.cpp ${_up}/NativeCompiler/scriptcomplexical.cpp ${_up}/NativeCompiler/scriptcompparsetree.cpp
	${_up}/NativeCompiler/xxhash.c)
set(_lexlib_sources ${_lexlib}/LexAccessor.cxx ${_lexlib}/StyleContext.cxx ${_lexlib}/CharacterSet.cxx ${_lexlib}/WordList.cxx
	${_lexlib}/Accessor.cxx ${_lexlib}/PropSetSimple.cxx ${_lexlib}/DefaultLexer.cxx)
nplx_add_port(NWScript-Npp NWScript-Npp.cpp NWScriptBridge.cpp
	upstream/NWScriptCompiler.cpp upstream/NWScriptLogger.cpp upstream/NWScriptParser.cpp upstream/tinyxml2.cpp
	upstream/Lexers/LexNWScript.cpp upstream/Lexers/LexerCatalogue.cpp
	${_nsclib} ${_native} ${_lexlib_sources})
target_compile_features(NWScript-Npp PRIVATE cxx_std_20)
target_include_directories(NWScript-Npp PRIVATE upstream)
target_include_directories(NWScript-Npp SYSTEM PRIVATE upstream/NativeCompiler
	upstream/NscLib/_NscLib upstream/NscLib/_NwnBaseLib upstream/NscLib/_NwnDataLib upstream/NscLib/_NwnUtilLib
	${_lexlib} ${NPLX_SOURCE_DIR}/third_party/lexilla/include)
target_compile_definitions(NWScript-Npp PRIVATE NWSCRIPTNPP_VERSION="1.2.0" NWSCRIPTNPP_BUILD=2300)
# the bundled NWScript compilers (NscLib, Beamdog's) and lexlib are third-party code: built without warnings shown
set_source_files_properties(${_nsclib} ${_native} ${_lexlib_sources} upstream/tinyxml2.cpp PROPERTIES COMPILE_OPTIONS "-w")
nplx_port_files(NWScript-Npp NWScript-Npp.xml NWScript-Npp-EngineObjects.bin LICENSE
	autoCompletion/nwscript.xml functionList/nwscript.xml functionList/overrideMap.xml
	icons/CompilableFile.svg icons/CompileBatch.svg icons/NeverwinterApp.svg
	icons/dark/CompilableFile.svg icons/dark/CompileBatch.svg icons/dark/NeverwinterApp.svg icons/attribution-notice.md
	upstream/NscLib/License.txt upstream/NativeCompiler/gpl-3.0.txt)
