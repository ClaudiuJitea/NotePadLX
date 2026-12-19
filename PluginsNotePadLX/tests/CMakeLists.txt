# Load test: each port's .so loads, exports the NotePadLX ABI and has menu items (tst_load.cpp).
# Functional tests run in NotePadLX itself: tests/tst_ports.cpp of the NotePadLX tree, with -DNPLX_PORTS_DIR=<this build>/plugins.
add_executable(tst_load tst_load.cpp)
target_link_libraries(tst_load PRIVATE nplx_plugin_sdk Qt6::Widgets ${CMAKE_DL_LIBS})
add_test(NAME load COMMAND tst_load ${NPLX_PORTS_OUTPUT_DIR})
set_tests_properties(load PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
