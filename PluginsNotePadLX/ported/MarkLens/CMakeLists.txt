find_package(Qt6 REQUIRED COMPONENTS PrintSupport)
nplx_add_port(MarkLens MarkLens.cpp)
target_link_libraries(MarkLens PRIVATE Qt6::PrintSupport)
nplx_port_files(MarkLens markdown.png)
