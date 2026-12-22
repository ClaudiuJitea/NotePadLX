# Python Script: the C++ side rewritten with Qt, the Npp module in Python over ctypes (see PythonScript.cpp)
nplx_add_port(PythonScript PythonScript.cpp Python.cpp Regex.cpp Console.cpp Config.cpp
    ../ColumnsPlusPlus/Unicode/UnicodeRegexTraits.cpp ../ColumnsPlusPlus/Unicode/UnicodeCharacterData.cpp)
set_target_properties(PythonScript PROPERTIES AUTOMOC ON)
# vendored in Columns++: boost.regex (header-only, standalone) and its traits for Unicode
target_include_directories(PythonScript SYSTEM PRIVATE ../ColumnsPlusPlus/Boost)
target_include_directories(PythonScript PRIVATE ../ColumnsPlusPlus/Unicode)
target_compile_definitions(PythonScript PRIVATE BOOST_REGEX_STANDALONE)
# libpython is loaded when the first script runs and can't be unloaded; the plugin stays with it
target_link_options(PythonScript PRIVATE -Wl,-z,nodelete)
target_link_libraries(PythonScript PRIVATE ${CMAKE_DL_LIBS})
file(GLOB_RECURSE _files CONFIGURE_DEPENDS RELATIVE ${CMAKE_CURRENT_SOURCE_DIR} python/*.py scripts/*.py docs/*.rst)
nplx_port_files(PythonScript LICENSE ${_files})
