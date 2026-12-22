nplx_add_port(Snippets Snippets.cpp)
find_package(Qt6 REQUIRED COMPONENTS Sql)
target_link_libraries(Snippets PRIVATE Qt6::Sql)
nplx_port_files(Snippets snippets.png Template.sqlite LICENSE.md docs/index.rst docs/introduction.rst docs/installation.rst docs/usage.rst docs/libraries.rst docs/options.rst docs/database.rst docs/faq.rst docs/known-issues.rst docs/changelog.rst)
