file(GLOB FILETOOLS_LIBYAML ${CMAKE_CURRENT_SOURCE_DIR}/vendor/libyaml/src/*.c)
nplx_add_port(FileTools FileTools.cpp upstream/yaml_tidy.cpp upstream/yaml_convert.cpp upstream/json_tools.cpp upstream/csv_tools.cpp
    ${FILETOOLS_LIBYAML})
target_include_directories(FileTools PRIVATE vendor vendor/libyaml/include)
target_compile_definitions(FileTools PRIVATE HAVE_CONFIG_H YAML_DECLARE_STATIC HAVE_LIBYAML)
set_source_files_properties(${FILETOOLS_LIBYAML} PROPERTIES COMPILE_OPTIONS "-w")
nplx_port_files(FileTools help.txt)
