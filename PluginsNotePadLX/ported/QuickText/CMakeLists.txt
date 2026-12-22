nplx_add_port(QuickText QuickText.cpp upstream/INIMap.cpp upstream/INIMap.h)
target_include_directories(QuickText PRIVATE upstream)
target_link_libraries(QuickText PRIVATE ${CMAKE_DL_LIBS})
nplx_port_files(QuickText QuickText.default.ini QuickText.conf.default.ini)
