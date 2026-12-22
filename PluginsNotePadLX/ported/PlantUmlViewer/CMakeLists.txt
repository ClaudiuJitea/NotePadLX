nplx_add_port(PlantUmlViewer PlantUmlViewer.cpp)
find_package(Qt6 REQUIRED COMPONENTS Network Xml)
target_link_libraries(PlantUmlViewer PRIVATE Qt6::Network Qt6::Xml)
nplx_port_files(PlantUmlViewer icons/Image.png icons/Refresh.png icons/Save.png icons/ZoomIn.png icons/ZoomOut.png icons/ZoomFit.png icons/ZoomReset.png icons/NavigateLeft.png icons/NavigateRight.png icons/NavigateUp.png icons/NavigateDown.png)
