nplx_add_port(NppMenuSearch NppMenuSearch.cpp)
find_package(Qt6 REQUIRED COMPONENTS Xml)
target_link_libraries(NppMenuSearch PRIVATE Qt6::Xml)
nplx_port_files(NppMenuSearch NppMenuSearch.so.english.xml NppMenuSearch.so.german.xml NppMenuSearch.so.italian.xml NppMenuSearch.so.serbian.xml NppMenuSearch.so.serbianCyrillic.xml)
