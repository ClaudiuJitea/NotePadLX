nplx_add_port(NestedDSV NestedDSV.cpp)
target_compile_features(NestedDSV PRIVATE cxx_std_20)
nplx_port_files(NestedDSV
	defaults/default_Viewer.ini defaults/default_Themes.ini defaults/default_Preferences.ini defaults/default_FieldTypes.ini
	defaults/default_FoldStructs.ini samples/ApolloMissions-pipe.dsv)
