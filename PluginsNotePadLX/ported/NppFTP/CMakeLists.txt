# NppFTP rewritten with Qt: see NppFTP.cpp
find_package(Qt6 REQUIRED COMPONENTS Network)
nplx_add_port(NppFTP NppFTP.cpp Crypt.cpp Profile.cpp FtpClient.cpp SftpClient.cpp Session.cpp Dialogs.cpp FtpWindow.cpp)
target_link_libraries(NppFTP PRIVATE Qt6::Network)
nplx_port_files(NppFTP LICENSE)
