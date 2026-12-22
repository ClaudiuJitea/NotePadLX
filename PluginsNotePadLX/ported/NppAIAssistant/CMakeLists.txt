# NppAIAssistant: upstream's portable engine (upstream/shared: LLM API client, prompt governance and catalog,
# structured output) with Linux rewrites of its HTTP client, settings and credential storage, and the plugin's
# logic (src/NppAIAssistant.cpp, from upstream) under a Qt panel and dialogs
find_package(Qt6 REQUIRED COMPONENTS Network)
set(_ai_shared upstream/shared)
# upstream's files keep their style (-w); the Linux rewrites are built with warnings on
set(_ai_upstream ${_ai_shared}/LLMApiClient.cpp ${_ai_shared}/PromptCatalog.cpp ${_ai_shared}/PromptGovernance.cpp
	${_ai_shared}/StructuredOutput.cpp)
nplx_add_port(NppAIAssistant src/NppAIAssistant.cpp ${_ai_upstream}
	${_ai_shared}/HttpClient.cpp ${_ai_shared}/SecureStorage.cpp ${_ai_shared}/SettingsStorage.cpp
	${_ai_shared}/PromptCatalogStorage.cpp)
target_include_directories(NppAIAssistant PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/${_ai_shared})
set_source_files_properties(${_ai_upstream} PROPERTIES COMPILE_OPTIONS "-w")
target_link_libraries(NppAIAssistant PRIVATE Qt6::Network ${CMAKE_DL_LIBS} pthread)
nplx_port_files(NppAIAssistant LICENSE README.md)
