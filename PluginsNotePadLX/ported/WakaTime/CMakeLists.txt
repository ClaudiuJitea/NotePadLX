find_package(Qt6 REQUIRED COMPONENTS Network)
nplx_add_port(WakaTime WakaTime.cpp)
target_link_libraries(WakaTime PRIVATE Qt6::Network)
