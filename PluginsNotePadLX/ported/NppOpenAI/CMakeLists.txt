nplx_add_port(NppOpenAI NppOpenAI.cpp)
find_package(Qt6 REQUIRED COMPONENTS Network)
target_link_libraries(NppOpenAI PRIVATE Qt6::Network ${CMAKE_DL_LIBS})
nplx_port_files(NppOpenAI toolbar_icon_chat_32x32.ico toolbar_icon_chat_32x32_dm.ico INSTRUCTIONS_EXAMPLES.txt LICENSE README.md)
