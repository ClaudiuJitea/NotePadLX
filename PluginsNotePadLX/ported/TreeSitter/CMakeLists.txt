nplx_add_port(TreeSitter TreeSitter.cpp TreeSitterLexer.cpp tree-sitter/src/lib.c)
target_include_directories(TreeSitter PRIVATE tree-sitter/include tree-sitter/src
	${NPLX_SOURCE_DIR}/third_party/lexilla/include)
set_source_files_properties(tree-sitter/src/lib.c PROPERTIES COMPILE_OPTIONS "-w")
target_compile_definitions(TreeSitter PRIVATE $<$<COMPILE_LANGUAGE:C>:_DEFAULT_SOURCE>)
nplx_port_files(TreeSitter TreeSitter.xml grammars/grammars.json grammars/build-grammars.py)
file(GLOB _queries RELATIVE ${CMAKE_CURRENT_SOURCE_DIR} grammars/vendored-queries/*.scm)
nplx_port_files(TreeSitter ${_queries})

# the JSON grammar, bundled: "Install Missing Bundled Grammar" installs it
set(_bundled ${NPLX_PORTS_OUTPUT_DIR}/TreeSitter/BundledTreeSitterGrammars)
add_library(tree-sitter-json MODULE grammars/json/parser.c)
target_include_directories(tree-sitter-json PRIVATE grammars/json)
target_compile_options(tree-sitter-json PRIVATE -w)
set_target_properties(tree-sitter-json PROPERTIES PREFIX "" LIBRARY_OUTPUT_DIRECTORY ${_bundled})
configure_file(grammars/json/json-highlights.scm ${_bundled}/json-highlights.scm COPYONLY)
configure_file(grammars/json/LICENSE ${_bundled}/json-LICENSE COPYONLY)
add_dependencies(TreeSitter tree-sitter-json)
