# Load test: each port's .so loads, exports the NotePadLX ABI and has menu items (tst_load.cpp).
# Functional tests run in NotePadLX itself: tests/tst_ports.cpp of the NotePadLX tree, with -DNPLX_PORTS_DIR=<this build>/plugins.
add_executable(tst_load tst_load.cpp)
target_link_libraries(tst_load PRIVATE nplx_plugin_sdk Qt6::Widgets ${CMAKE_DL_LIBS})
add_test(NAME load COMMAND tst_load ${NPLX_PORTS_OUTPUT_DIR})
set_tests_properties(load PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

# upstream's own tests of CalcStudio for Oracle EPM, on the object files of the plugin
if(TARGET CalcStudioEPM)
    find_package(Qt6 REQUIRED COMPONENTS Test Network)
    find_package(ZLIB REQUIRED)
    set(_calc ${CMAKE_CURRENT_SOURCE_DIR}/../ported/CalcStudioEPM)
    add_executable(tst_calcstudio ${_calc}/tests/tst_calcstudio.cpp $<TARGET_OBJECTS:CalcStudioEPM>)
    set_target_properties(tst_calcstudio PROPERTIES AUTOMOC ON)
    target_compile_definitions(tst_calcstudio PRIVATE CALCSTUDIO_FIXTURES="${_calc}/tests/Fixtures")
    target_link_libraries(tst_calcstudio PRIVATE nplx_plugin_kit Qt6::Test Qt6::Network ZLIB::ZLIB ${CMAKE_DL_LIBS} pthread)
    configure_file(${_calc}/groovy_api.json ${CMAKE_CURRENT_BINARY_DIR}/groovy_api.json COPYONLY) # read from the folder of the binary
    add_test(NAME calcstudio COMMAND tst_calcstudio)
    set_tests_properties(calcstudio PROPERTIES ENVIRONMENT "NPLX_CALCSTUDIO_NO_KEYRING=1;QT_QPA_PLATFORM=offscreen")
endif()
