nplx_add_port(Explorer Explorer.cpp)
target_compile_features(Explorer PRIVATE cxx_std_20)
nplx_port_files(Explorer icons/explore.png icons/Heart.png icons/undo.png icons/redo.png icons/newFile.png icons/newFolder.png
	icons/findFile.png icons/folderUser.png icons/folderGo.png icons/update.png icons/linkNewFile.png icons/linkNewFolder.png
	icons/linkNew.png icons/linkDelete.png icons/linkEdit.png icons/folder_ico.png icons/file_ico.png icons/web_ico.png
	icons/session_ico.png icons/group_ico.png icons/parent_ico.png)
