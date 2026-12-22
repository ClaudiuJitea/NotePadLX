# CalcStudio for Oracle EPM rewritten with Qt: see CalcStudioEPM.cpp
find_package(Qt6 REQUIRED COMPONENTS Network)
find_package(ZLIB REQUIRED)
nplx_add_port(CalcStudioEPM CalcStudioEPM.cpp Base.cpp CsXml.cpp Json.cpp Config.cpp CalcFunctions.cpp Graphical.cpp RuleSet.cpp Variables.cpp Package.cpp
	EpmClient.cpp Metadata.cpp Services.cpp Ipm.cpp Validation.cpp Groovy.cpp Dialogs.cpp Progress.cpp Connections.cpp VariablesDialog.cpp Navigator.cpp
	SettingsDialog.cpp Editor.cpp AutoComplete.cpp)
target_link_libraries(CalcStudioEPM PRIVATE Qt6::Network ZLIB::ZLIB ${CMAKE_DL_LIBS} pthread)
nplx_port_files(CalcStudioEPM groovy_api.json LICENSE README.md)
