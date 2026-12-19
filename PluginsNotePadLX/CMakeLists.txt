# NotePadLX plugins: Linux ports of Notepad++ plugins, built separately from NotePadLX and installed with
# Plugins > Plugins Admin... (pluginlist.json). Each port is ported/<Name>/ and builds <build>/plugins/<Name>/<Name>.so.
#
#   cmake -S PluginsNotePadLX -B build-plugins -G Ninja && nice cmake --build build-plugins -j2
#   NPLX_PLUGIN_PATH=$PWD/build-plugins/plugins build/src/notepadlx
#
# The upstream (Windows) sources the ports come from are in plugins/ locally; they are not committed.

cmake_minimum_required(VERSION 3.24)
project(NotePadLXPlugins VERSION 1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif()

set(NPLX_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/.." CACHE PATH "The NotePadLX source tree (for the plugin headers)")
find_package(Qt6 6.5 REQUIRED COMPONENTS Core Gui Widgets)

# the NotePadLX plugin SDK headers
add_library(nplx_plugin_sdk INTERFACE)
target_include_directories(nplx_plugin_sdk INTERFACE
    ${NPLX_SOURCE_DIR}/src/plugins
    ${NPLX_SOURCE_DIR}/src/core
    ${NPLX_SOURCE_DIR}/src/core/platform
    ${NPLX_SOURCE_DIR}/third_party/scintilla/include)

# the porting kit (ported/common/), linked into each plugin
add_library(nplx_plugin_kit STATIC ported/common/NplxPluginKit.cpp ported/common/NplxPluginKit.h)
set_target_properties(nplx_plugin_kit PROPERTIES CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN ON)
target_include_directories(nplx_plugin_kit PUBLIC ported/common)
target_link_libraries(nplx_plugin_kit PUBLIC nplx_plugin_sdk Qt6::Widgets)

set(NPLX_PORTS_OUTPUT_DIR ${CMAKE_BINARY_DIR}/plugins)

# nplx_add_port(<Name> sources...): <build>/plugins/<Name>/<Name>.so
function(nplx_add_port name)
    add_library(${name} MODULE ${ARGN})
    set_target_properties(${name} PROPERTIES
        PREFIX ""
        CXX_VISIBILITY_PRESET hidden
        C_VISIBILITY_PRESET hidden
        VISIBILITY_INLINES_HIDDEN ON
        LIBRARY_OUTPUT_DIRECTORY ${NPLX_PORTS_OUTPUT_DIR}/${name})
    target_link_libraries(${name} PRIVATE nplx_plugin_kit)
    target_link_options(${name} PRIVATE -Wl,--no-undefined)
    target_compile_options(${name} PRIVATE $<$<COMPILE_LANGUAGE:CXX>:-Wall -Wextra -Werror=return-type>)
endfunction()

# nplx_port_files(<Name> files...): extra files (icons, data) copied next to the .so
function(nplx_port_files name)
    foreach(f ${ARGN})
        get_filename_component(fn ${f} NAME)
        configure_file(${f} ${NPLX_PORTS_OUTPUT_DIR}/${name}/${fn} COPYONLY)
    endforeach()
endfunction()

file(GLOB _ports LIST_DIRECTORIES true RELATIVE ${CMAKE_CURRENT_SOURCE_DIR}/ported ${CMAKE_CURRENT_SOURCE_DIR}/ported/*)
list(SORT _ports)
foreach(p ${_ports})
    if(NOT p STREQUAL "common" AND EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/ported/${p}/CMakeLists.txt)
        add_subdirectory(ported/${p})
    endif()
endforeach()

enable_testing()
add_subdirectory(tests)
