# Graph Builder rewritten with Qt: see GraphBuilder.cpp
find_package(Qt6 REQUIRED COMPONENTS PrintSupport)
nplx_add_port(GraphBuilder GraphBuilder.cpp GraphPanel.cpp Graph.cpp Report.cpp Tables.cpp Expr.cpp)
target_link_libraries(GraphBuilder PRIVATE Qt6::PrintSupport)
nplx_port_files(GraphBuilder LICENSE syntax.xml)
