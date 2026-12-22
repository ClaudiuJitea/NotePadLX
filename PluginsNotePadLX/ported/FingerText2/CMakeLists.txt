# FingerText2: upstream's engine (upstream/), its SQLite 3.16.2 and DuckEval, on FT2Win.h, with Qt dialogs
find_package(Qt6 REQUIRED COMPONENTS Network)
set(_ft2_upstream upstream/PluginDefinition.cpp upstream/PluginConfig.cpp upstream/NppApiHelpers.cpp
	upstream/ConversionUtils.cpp upstream/StringUtils.cpp upstream/DuckEval.cpp upstream/sqlite3.c)
nplx_add_port(FingerText2 FingerText2.cpp FT2Win.cpp FT2Dialogs.cpp ${_ft2_upstream})
target_include_directories(FingerText2 PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_SOURCE_DIR}/upstream)
# upstream's sources keep their MSVC-era style (char* string literals, int/size_t comparisons): warnings silenced
set_source_files_properties(${_ft2_upstream} PROPERTIES COMPILE_OPTIONS "-w")
target_compile_definitions(FingerText2 PRIVATE SQLITE_OMIT_LOAD_EXTENSION)
target_link_libraries(FingerText2 PRIVATE Qt6::Network ${CMAKE_DL_LIBS} pthread)
nplx_port_files(FingerText2 DefaultSnippetPackage/Default_Snippet_Package-0.2.0.ftd LICENSE README.md)
