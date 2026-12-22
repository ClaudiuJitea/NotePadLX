# NppS3: upstream's S3 engine (upstream/: SigV4, S3 client, multipart uploads, transfer queue, profiles, cache, i18n,
# tinyxml2) with Linux replacements for its WinHTTP, CNG and Credential Manager parts, and a Qt panel and dialogs (src/)
find_package(Qt6 REQUIRED COMPONENTS Network)
# the files rewritten for Linux are built with warnings on; the rest of upstream's code keeps its style (-w)
set(_s3_linux upstream/storage/HttpClient.cpp upstream/util/Hash.cpp upstream/security/CredentialStore.cpp
	upstream/cache/CacheManager.cpp upstream/util/StringUtil.cpp)
set(_s3_upstream upstream/storage/MultipartUpload.cpp upstream/storage/S3Client.cpp upstream/storage/S3Xml.cpp
	upstream/storage/SigV4.cpp upstream/storage/UploadJournal.cpp upstream/transfer/TransferManager.cpp
	upstream/config/ProfileManager.cpp upstream/documents/RemoteDocumentManager.cpp upstream/ui/I18n.cpp
	upstream/ui/ErrorText.cpp upstream/util/Log.cpp upstream/util/Mime.cpp upstream/tinyxml2/tinyxml2.cpp)
nplx_add_port(NppS3 src/PluginMain.cpp src/NppS3Plugin.cpp src/DockPanel.cpp src/Dialogs.cpp
	${_s3_linux} ${_s3_upstream})
target_include_directories(NppS3 PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src ${CMAKE_CURRENT_SOURCE_DIR}/upstream
	${CMAKE_CURRENT_SOURCE_DIR}/upstream/tinyxml2)
set_source_files_properties(${_s3_upstream} PROPERTIES COMPILE_OPTIONS "-w")
target_link_libraries(NppS3 PRIVATE Qt6::Network ${CMAKE_DL_LIBS} pthread)
# the icons go to <plugin>/icons/ (Silk, CC-BY 2.5; toolbar*.png are its folder with upstream's "SR" badge)
nplx_port_files(NppS3 LICENSE README.md icons/LICENSE.txt icons/arrow_refresh.png icons/arrow_up.png icons/cog.png
	icons/connect.png icons/database.png icons/folder.png icons/page_white.png icons/toolbar.png icons/toolbar_dark.png)
