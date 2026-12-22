find_package(Qt6 REQUIRED COMPONENTS PrintSupport)
nplx_add_port(MarkdownReader MarkdownReader.cpp)
target_link_libraries(MarkdownReader PRIVATE Qt6::PrintSupport)
