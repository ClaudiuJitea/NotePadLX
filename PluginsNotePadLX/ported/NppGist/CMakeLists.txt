nplx_add_port(NppGist NppGist.cpp)
find_package(Qt6 REQUIRED COMPONENTS Network)
target_link_libraries(NppGist PRIVATE Qt6::Network)
nplx_port_files(NppGist dark.png hyperlink.png light.png refresh.png)
