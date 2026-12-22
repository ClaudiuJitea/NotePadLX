nplx_add_port(PlantUmlViewer PlantUmlViewer.cpp)
find_package(Qt6 REQUIRED COMPONENTS Network Xml)
target_link_libraries(PlantUmlViewer PRIVATE Qt6::Network Qt6::Xml)
nplx_port_files(PlantUmlViewer)
