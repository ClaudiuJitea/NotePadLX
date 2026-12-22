find_package(Qt6 REQUIRED COMPONENTS Network)
nplx_add_port(RestApiToText RestApiToText.cpp)
target_link_libraries(RestApiToText PRIVATE Qt6::Network)
