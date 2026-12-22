find_package(Qt6 REQUIRED COMPONENTS Network)
nplx_add_port(LLMAssistant LLMAssistant.cpp)
target_link_libraries(LLMAssistant PRIVATE Qt6::Network)
