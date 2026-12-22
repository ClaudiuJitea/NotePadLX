find_package(Qt6 REQUIRED COMPONENTS Network Xml)
nplx_add_port(ERPHelper ERPHelper.cpp)
target_link_libraries(ERPHelper PRIVATE Qt6::Network Qt6::Xml)
# libxml2/libxslt: declarations only (the headers shipped with the XML Tools port), loaded at run time
target_include_directories(ERPHelper SYSTEM PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../XMLTools/third_party/include)
nplx_port_files(ERPHelper WDEnvironments.xml)
