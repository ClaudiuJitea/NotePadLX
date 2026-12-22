find_package(ZLIB REQUIRED)
nplx_add_port(CompressedFileViewer CompressedFileViewer.cpp)
target_link_libraries(CompressedFileViewer PRIVATE ZLIB::ZLIB)
