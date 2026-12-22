# one source with Markdown Panel (its upstream is a fork of it)
nplx_add_port(AnotherMarkdown ../NppMarkdownPanel/MarkdownPanel.cpp)
target_compile_definitions(AnotherMarkdown PRIVATE NPLX_ANOTHER_MARKDOWN)
nplx_port_files(AnotherMarkdown style.css style-dark.css markdown.png README.md)
