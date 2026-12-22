# Columns++: upstream's sources with the Win32 parts rewritten for Qt (see Plugin.cpp)
find_package(Qt6 REQUIRED COMPONENTS Network)
nplx_add_port(ColumnsPlusPlus
    Plugin.cpp Common.cpp ColumnsPlusPlus.cpp About.cpp Align.cpp Configuration.cpp Convert.cpp Numeric.cpp NumericFormat.cpp
    Options.cpp Profiles.cpp Rectangular.cpp RegularExpression.cpp Search.cpp Selection.cpp Sort.cpp TimeFormats.cpp
    Timestamps.cpp TimestampsHelpers.cpp Unicode/UnicodeRegexTraits.cpp Unicode/UnicodeCharacterData.cpp Host/ScintillaCall.cxx)
# vendored: boost.regex (header-only, standalone) and ExprTk
target_include_directories(ColumnsPlusPlus SYSTEM PRIVATE Boost exprtk)
target_compile_definitions(ColumnsPlusPlus PRIVATE BOOST_REGEX_STANDALONE)
target_link_libraries(ColumnsPlusPlus PRIVATE Qt6::Network)
nplx_port_files(ColumnsPlusPlus LICENSE CHANGELOG.md help.htm)
# std::format of wide chrono values: a false positive inside libstdc++
set_source_files_properties(Timestamps.cpp TimestampsHelpers.cpp PROPERTIES COMPILE_OPTIONS -Wno-maybe-uninitialized)
