file(GLOB XMLT_UPSTREAM CONFIGURE_DEPENDS upstream/QuickXml/*.cpp upstream/SimpleXml/*.cpp upstream/StringXml/*.cpp)
nplx_add_port(XMLTools XMLTools.cpp LibXml2Wrapper.cpp ${XMLT_UPSTREAM})
target_compile_features(XMLTools PRIVATE cxx_std_20)
target_include_directories(XMLTools SYSTEM PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/upstream ${CMAKE_CURRENT_SOURCE_DIR}/upstream/QuickXml
	${CMAKE_CURRENT_SOURCE_DIR}/upstream/SimpleXml ${CMAKE_CURRENT_SOURCE_DIR}/upstream/StringXml)
# libxml2/libxslt: declarations only, the libraries are loaded at run time (LibXml2Wrapper.cpp)
target_include_directories(XMLTools SYSTEM PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/third_party/include)
set_source_files_properties(${XMLT_UPSTREAM} PROPERTIES COMPILE_OPTIONS "-w")
nplx_port_files(XMLTools)
