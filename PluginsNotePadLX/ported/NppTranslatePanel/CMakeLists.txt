nplx_add_port(NppTranslatePanel NppTranslatePanel.cpp)
find_package(Qt6 REQUIRED COMPONENTS Network)
target_link_libraries(NppTranslatePanel PRIVATE Qt6::Network)
