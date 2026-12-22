nplx_add_port(HLASMLexer HLASMLexer.cpp upstream/hlasm_ilexer.cpp upstream/hlasm_core.h)
target_include_directories(HLASMLexer PRIVATE upstream ${NPLX_SOURCE_DIR}/third_party/lexilla/include)
nplx_port_files(HLASMLexer HLASMLexer.xml)
