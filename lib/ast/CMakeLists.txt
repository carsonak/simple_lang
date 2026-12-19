add_library(slang_ast STATIC ast_printer.cpp ast_printer_expressions.cpp
    ast_printer_statements.cpp)

target_include_directories(
    slang_ast PUBLIC "${PROJECT_SOURCE_DIR}/include"
)

target_link_libraries(
    slang_ast
    PUBLIC slang_bigint slang_source
    PRIVATE slang_compiler_options
)
