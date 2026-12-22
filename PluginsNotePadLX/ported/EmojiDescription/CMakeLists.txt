enable_language(ASM)
nplx_add_port(EmojiDescription EmojiDescription.cpp upstream/UnicodeNames.cpp upstream/UnicodeNames.h upstream/UnicodeNamesBlob.S)
target_include_directories(EmojiDescription PRIVATE upstream)
set_source_files_properties(upstream/UnicodeNamesBlob.S PROPERTIES
    COMPILE_DEFINITIONS "UNICODE_NAMES_BIN=\"${CMAKE_CURRENT_SOURCE_DIR}/upstream/UnicodeNames.bin\""
    OBJECT_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/upstream/UnicodeNames.bin)
