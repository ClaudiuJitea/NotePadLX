nplx_add_port(RegexViewer RegexViewer.cpp
	upstream/encoding.cpp upstream/explain.cpp upstream/extract.cpp upstream/flavor.cpp
	upstream/matcher.cpp upstream/regex_parse.cpp upstream/util.cpp)
target_include_directories(RegexViewer PRIVATE upstream ${NPLX_SOURCE_DIR}/third_party/boostregex)
nplx_port_files(RegexViewer help.txt)
