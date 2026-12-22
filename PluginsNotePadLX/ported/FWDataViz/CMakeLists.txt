nplx_add_port(FWDataViz FWDataViz.cpp)
target_compile_features(FWDataViz PRIVATE cxx_std_20)
nplx_port_files(FWDataViz
	defaults/default_Visualizer.ini defaults/default_Themes.ini defaults/default_Preferences.ini defaults/default_FieldTypes.ini
	defaults/default_FoldStructs.ini
	samples/IPAC_ANSI.txt samples/IPAC_Unicode.txt samples/MultiGSN.txt samples/MultiLineGSN.txt samples/Ouroboros.txt)
