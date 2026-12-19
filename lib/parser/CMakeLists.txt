add_library(
    slang_parser STATIC
    control_flow.cpp
    declarations.cpp
    type_declarations.cpp
    expressions.cpp
    literals.cpp
    parser.cpp
    statements.cpp
    types.cpp
)

target_include_directories(
    slang_parser PUBLIC "${PROJECT_SOURCE_DIR}/include"
)

target_link_libraries(
    slang_parser
    PUBLIC slang_ast slang_lexer slang_diag slang_support
    PRIVATE slang_compiler_options
)
