nplx_add_port(CodeStats CodeStats.cpp)
find_package(Qt6 REQUIRED COMPONENTS Network)
target_link_libraries(CodeStats PRIVATE Qt6::Network)
nplx_port_files(CodeStats extension_mapping.json CodeStats.png)
