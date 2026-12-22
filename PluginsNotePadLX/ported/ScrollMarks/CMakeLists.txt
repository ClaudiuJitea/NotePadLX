nplx_add_port(ScrollMarks ScrollMarks.cpp
	upstream/OccurrenceSearch.cpp upstream/MarkScan.cpp upstream/MarkLayers.cpp
	upstream/Settings.cpp upstream/Strings.cpp upstream/NppPreferences.cpp)
target_include_directories(ScrollMarks PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/upstream ${NPLX_SOURCE_DIR}/src/core/platform)
target_compile_features(ScrollMarks PRIVATE cxx_std_17)
