nplx_add_port(ModernMarkdownViewer ModernMarkdownViewer.cpp)
target_link_libraries(ModernMarkdownViewer PRIVATE ${CMAKE_DL_LIBS})
nplx_port_files(ModernMarkdownViewer nmd.png)
