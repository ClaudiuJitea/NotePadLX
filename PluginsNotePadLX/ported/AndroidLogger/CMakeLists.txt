set(_lexlib ${NPLX_SOURCE_DIR}/third_party/lexilla/lexlib)
nplx_add_port(AndroidLogger AndroidLogger.cpp LogLexer.cpp
	${_lexlib}/DefaultLexer.cxx ${_lexlib}/LexAccessor.cxx ${_lexlib}/WordList.cxx ${_lexlib}/CharacterSet.cxx)
target_include_directories(AndroidLogger PRIVATE ${_lexlib} ${NPLX_SOURCE_DIR}/third_party/lexilla/include)
set_source_files_properties(${_lexlib}/DefaultLexer.cxx ${_lexlib}/LexAccessor.cxx ${_lexlib}/WordList.cxx ${_lexlib}/CharacterSet.cxx
	PROPERTIES COMPILE_OPTIONS "-w")
nplx_port_files(AndroidLogger AndroidLogger.xml)
