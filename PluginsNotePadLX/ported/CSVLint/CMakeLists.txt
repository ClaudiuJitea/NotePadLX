set(_lexlib ${NPLX_SOURCE_DIR}/third_party/lexilla/lexlib)
nplx_add_port(CSVLint CSVLint.cpp CsvDefinition.cpp CsvAnalyze.cpp CsvEdit.cpp CsvGenerateCode.cpp CsvLexer.cpp
	${_lexlib}/DefaultLexer.cxx)
target_include_directories(CSVLint PRIVATE ${_lexlib} ${NPLX_SOURCE_DIR}/third_party/lexilla/include)
set_source_files_properties(${_lexlib}/DefaultLexer.cxx PROPERTIES COMPILE_OPTIONS "-w")
