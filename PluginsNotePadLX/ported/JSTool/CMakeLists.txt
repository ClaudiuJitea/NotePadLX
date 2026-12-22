file(GLOB JSTOOL_UPSTREAM CONFIGURE_DEPENDS upstream/*.cpp)
nplx_add_port(JSTool JSTool.cpp ${JSTOOL_UPSTREAM})
target_include_directories(JSTool SYSTEM PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/upstream)
set_source_files_properties(${JSTOOL_UPSTREAM} PROPERTIES COMPILE_OPTIONS "-w")
