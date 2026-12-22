nplx_add_port(xsvViewer xsvViewer.cpp TableView.cpp Document.cpp
	upstream/core/Dialect.cpp upstream/core/Export.cpp upstream/core/Filter.cpp upstream/core/Ini.cpp
	upstream/core/Options.cpp upstream/core/Table.cpp upstream/core/Text.cpp upstream/core/View.cpp)
target_include_directories(xsvViewer PRIVATE upstream/core)
nplx_port_files(xsvViewer docs/USER_GUIDE.md)
