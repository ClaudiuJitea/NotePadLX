find_package(Qt6 REQUIRED COMPONENTS Network)
nplx_add_port(ActivityWatch ActivityWatch.cpp)
target_link_libraries(ActivityWatch PRIVATE Qt6::Network)
