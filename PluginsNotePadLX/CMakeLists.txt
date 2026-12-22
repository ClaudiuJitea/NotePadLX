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
add_library(nplx_plugin_kit STATIC ported/common/NplxPluginKit.cpp ported/common/NplxPluginKit.h
    ported/common/NplxIcons.cpp ported/common/NplxIcons.h ported/common/NplxIconSet.inc
    ported/common/MarkdownPreview.cpp ported/common/MarkdownPreview.h)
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
    nplx_port_info(${name})
endfunction()

# nplx_port_info(<Name>): nplx_port_info.h from the port's port.json, for nplx::showAbout (NplxPluginKit.h)
function(nplx_port_info name)
    set(_json ${CMAKE_CURRENT_SOURCE_DIR}/port.json)
    if(NOT EXISTS ${_json})
        return()
    endif()
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${_json})
    file(READ ${_json} _text)
    set(_defs "")
    foreach(pair "FOLDER;folder-name" "NAME;upstream-name" "VERSION;version" "AUTHOR;author" "UPSTREAM;upstream")
        list(GET pair 0 _macro)
        list(GET pair 1 _key)
        string(JSON _value ERROR_VARIABLE _err GET "${_text}" "${_key}")
        if(_err)
            set(_value "")
        endif()
        string(REPLACE "\\" "\\\\" _value "${_value}")
        string(REPLACE "\"" "\\\"" _value "${_value}")
        string(APPEND _defs "#define NPLX_PORT_${_macro} \"${_value}\"\n")
    endforeach()
    set(_dir ${CMAKE_CURRENT_BINARY_DIR}/nplx_port_info)
    file(CONFIGURE OUTPUT ${_dir}/nplx_port_info.h CONTENT "// generated from port.json\n#pragma once\n${_defs}" @ONLY)
    target_include_directories(${name} PRIVATE ${_dir})
endfunction()

# nplx_port_files(<Name> files...): extra files (icons, data) copied next to the .so
function(nplx_port_files name)
    # a relative path keeps its folders (dictionaries/FIX44.xml); an absolute one is copied by its name
    foreach(f ${ARGN})
        if(IS_ABSOLUTE ${f})
            get_filename_component(fn ${f} NAME)
        else()
            set(fn ${f})
        endif()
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
