set(_lexlib ${NPLX_SOURCE_DIR}/third_party/lexilla/lexlib)
nplx_add_port(RAScript RAScript.cpp upstream/Parser.cpp upstream/tinyxml2.cpp
	${_lexlib}/DefaultLexer.cxx ${_lexlib}/LexAccessor.cxx ${_lexlib}/StyleContext.cxx)
target_include_directories(RAScript PRIVATE upstream ${_lexlib} ${NPLX_SOURCE_DIR}/third_party/lexilla/include
	${NPLX_SOURCE_DIR}/third_party/boostregex)
set_source_files_properties(${_lexlib}/DefaultLexer.cxx ${_lexlib}/LexAccessor.cxx ${_lexlib}/StyleContext.cxx upstream/tinyxml2.cpp PROPERTIES COMPILE_OPTIONS "-w")
nplx_port_files(RAScript RAScript.xml)
target_compile_definitions(RAScript PRIVATE BOOST_REGEX_STANDALONE)
