set(_lexlib ${NPLX_SOURCE_DIR}/third_party/lexilla/lexlib)
set(_lexlib_sources ${_lexlib}/DefaultLexer.cxx ${_lexlib}/LexAccessor.cxx ${_lexlib}/StyleContext.cxx
	${_lexlib}/CharacterSet.cxx ${_lexlib}/WordList.cxx ${_lexlib}/Accessor.cxx ${_lexlib}/PropSetSimple.cxx)
nplx_add_port(Papyrus Papyrus.cpp
	upstream/Common/Logger.cpp upstream/Common/NotepadPlusPlus.cpp upstream/Common/StringUtil.cpp upstream/Common/Version.cpp
	upstream/CompilationErrorHandling/ErrorAnnotator.cpp upstream/Compiler/CompilerSettings.cpp
	upstream/KeywordMatcher/KeywordMatcher.cpp upstream/Lexer/Lexer.cpp upstream/Lexer/SimpleLexerBase.cpp
	upstream/Settings/Settings.cpp upstream/Settings/SettingsStorage.cpp
	${_lexlib_sources})
find_package(Qt6 REQUIRED COMPONENTS Xml)
target_link_libraries(Papyrus PRIVATE Qt6::Xml)
target_compile_features(Papyrus PRIVATE cxx_std_23)
target_include_directories(Papyrus PRIVATE upstream ${_lexlib} ${NPLX_SOURCE_DIR}/third_party/lexilla/include)
set_source_files_properties(${_lexlib_sources} PROPERTIES COMPILE_OPTIONS "-w")
nplx_port_files(Papyrus Papyrus.xml themes/DarkModeDefault/Papyrus.xml
	"extras/autoCompletion/Papyrus Script.xml" "extras/functionList/Papyrus Script.xml")
