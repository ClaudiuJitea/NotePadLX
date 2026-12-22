# the Japanese localization of RDMD (upstream ships the two as separate DLLs): the same source, RDMD_JAPANESE
set(RDMD_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../RDMD)
nplx_add_port(RDMD_ja ${RDMD_DIR}/RDMD.cpp)
target_compile_definitions(RDMD_ja PRIVATE RDMD_JAPANESE)
nplx_port_files(RDMD_ja ${RDMD_DIR}/LICENSE ${RDMD_DIR}/README.md ${RDMD_DIR}/README-ja.md)
foreach(f hello.d hello.go hello.php hello.py hello.rb hello.rs)
    configure_file(${RDMD_DIR}/template_files/${f} ${NPLX_PORTS_OUTPUT_DIR}/RDMD_ja/template_files/${f} COPYONLY)
endforeach()
