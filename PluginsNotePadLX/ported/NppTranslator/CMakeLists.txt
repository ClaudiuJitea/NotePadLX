find_package(Qt6 REQUIRED COMPONENTS Network)
nplx_add_port(NppTranslator NppTranslator.cpp)
target_link_libraries(NppTranslator PRIVATE Qt6::Network)
