nplx_add_port(CsvQuery CsvQuery.cpp)
find_package(Qt6 REQUIRED COMPONENTS Sql)
target_link_libraries(CsvQuery PRIVATE Qt6::Sql)
