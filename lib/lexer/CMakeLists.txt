add_library(
    slang_lexer
    STATIC
    lexer.cpp
    numbers.cpp
    text.cpp
    token.cpp
    unicode.cpp
)
target_link_libraries(
    slang_lexer
    PUBLIC slang_source slang_diag slang_support
    PRIVATE slang_compiler_options
)
target_include_directories(slang_lexer PUBLIC ${PROJECT_SOURCE_DIR}/include)
