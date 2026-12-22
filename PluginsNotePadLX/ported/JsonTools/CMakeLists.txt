# JSON Tools rewritten with Qt: see JsonTools.cpp
find_package(Qt6 REQUIRED COMPONENTS Network)
nplx_add_port(JsonTools JsonTools.cpp JtCore.cpp JtRemesPath.cpp JtRemesFunctions.cpp JtSchema.cpp JtGrepper.cpp JtTests.cpp)
target_link_libraries(JsonTools PRIVATE Qt6::Network)
nplx_port_files(JsonTools LICENSE tests/cases.json)
