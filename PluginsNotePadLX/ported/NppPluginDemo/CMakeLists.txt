nplx_add_port(NppPluginDemo NppPluginDemo.cpp)
target_link_libraries(NppPluginDemo PRIVATE ${CMAKE_DL_LIBS})
nplx_port_files(NppPluginDemo smiley.png smiley-dark.png)
