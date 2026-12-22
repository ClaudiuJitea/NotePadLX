nplx_add_port(HiddenLexers HiddenLexers.cpp)
target_include_directories(HiddenLexers SYSTEM PRIVATE upstream)
nplx_port_files(HiddenLexers LICENSE docs/README.md docs/ExampleJsonFiles.md docs/KnownProperties.md)
