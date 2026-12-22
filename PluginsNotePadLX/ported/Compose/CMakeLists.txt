nplx_add_port(Compose Compose.cpp)
target_include_directories(Compose SYSTEM PRIVATE upstream)
nplx_port_files(Compose compose-default.jsonc userdefinitions-model.jsonc help.htm CHANGELOG.md LICENSE.txt README.md)
