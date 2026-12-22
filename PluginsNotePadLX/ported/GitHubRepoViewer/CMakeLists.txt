nplx_add_port(GitHubRepoViewer GitHubRepoViewer.cpp)
find_package(Qt6 REQUIRED COMPONENTS Network)
target_link_libraries(GitHubRepoViewer PRIVATE Qt6::Network)
nplx_port_files(GitHubRepoViewer LICENSE docs/README.md)
