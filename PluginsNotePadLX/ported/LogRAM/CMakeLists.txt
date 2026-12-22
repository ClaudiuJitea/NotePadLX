find_package(Threads REQUIRED)
nplx_add_port(LogRAM LogRAM.cpp Viewer.cpp Dialogs.cpp LogEngine.cpp SshLog.cpp)
target_link_libraries(LogRAM PRIVATE Threads::Threads)
nplx_port_files(LogRAM ssh_agent.py ssh_bootstrap.sh LICENSE)
