find_package(Qt6 REQUIRED COMPONENTS Network)
nplx_add_port(DBGp DBGp.cpp)
target_link_libraries(DBGp PRIVATE Qt6::Network)
