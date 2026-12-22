nplx_add_port(SecurePad SecurePad.cpp upstream/blowfish.cpp upstream/blowfish.h)
target_include_directories(SecurePad SYSTEM PRIVATE upstream)
set_source_files_properties(upstream/blowfish.cpp PROPERTIES COMPILE_OPTIONS "-w")
