nplx_add_port(DiscordRPC DiscordRPC.cpp)
target_include_directories(DiscordRPC SYSTEM PRIVATE upstream)
nplx_port_files(DiscordRPC LICENSE docs/README.md docs/DOCUMENTATION.md docs/DOCUMENTATION_SETTINGS.md)
