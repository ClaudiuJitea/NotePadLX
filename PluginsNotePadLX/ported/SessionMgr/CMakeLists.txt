nplx_add_port(SessionMgr SessionMgr.cpp upstream/tinyxml2.cpp)
target_include_directories(SessionMgr PRIVATE upstream)
set_source_files_properties(upstream/tinyxml2.cpp PROPERTIES COMPILE_OPTIONS "-w")
nplx_port_files(SessionMgr doc/SessionMgr.html doc/SessionMgr.css SessionMgrApi.h)
