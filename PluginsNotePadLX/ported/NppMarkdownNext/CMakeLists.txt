nplx_add_port(NppMarkdownNext NppMarkdownNext.cpp
	upstream/src/MarkdownParser.cpp upstream/src/BiDiEngine.cpp upstream/src/Config.cpp
	upstream/src/HtmlExporter.cpp upstream/src/SyntaxHighlighter.cpp)
target_compile_features(NppMarkdownNext PRIVATE cxx_std_20)
set_source_files_properties(upstream/src/MarkdownParser.cpp upstream/src/BiDiEngine.cpp upstream/src/Config.cpp
	upstream/src/HtmlExporter.cpp upstream/src/SyntaxHighlighter.cpp PROPERTIES COMPILE_OPTIONS "-w")
nplx_port_files(NppMarkdownNext themes/BEARDED_LICENSE themes/THIRD_PARTY_NOTICES.md)
