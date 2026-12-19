nplx_add_port(JSONViewer
    JSONViewer.cpp Define.h TreeHandler.h
    upstream/JsonHandler.cpp upstream/JsonHandler.h upstream/RapidJsonHandler.cpp upstream/RapidJsonHandler.h
    upstream/TrackingStream.h upstream/JsonNode.h)
set_target_properties(JSONViewer PROPERTIES CXX_STANDARD 23)
# upstream headers first: Define.h and TreeHandler.h here replace upstream's Win32 ones
target_include_directories(JSONViewer PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_SOURCE_DIR}/upstream)
target_include_directories(JSONViewer SYSTEM PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/external/rapidjson/include)
nplx_port_files(JSONViewer)
foreach(icon icon refresh validate format search)
    configure_file(icons/${icon}.png ${NPLX_PORTS_OUTPUT_DIR}/JSONViewer/icons/${icon}.png COPYONLY)
endforeach()
target_compile_options(JSONViewer PRIVATE -Wno-reorder)
