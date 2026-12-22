nplx_add_port(OCamlLexer OCamlLexer.cpp upstream/ocaml_ilexer.cpp upstream/ocaml_core.h)
target_include_directories(OCamlLexer PRIVATE upstream ${NPLX_SOURCE_DIR}/third_party/lexilla/include)
target_link_libraries(OCamlLexer PRIVATE ${CMAKE_DL_LIBS})
nplx_port_files(OCamlLexer OCamlLexer.xml)
