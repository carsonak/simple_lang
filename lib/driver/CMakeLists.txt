add_library(
    slang_driver STATIC
    build_cache.cpp
    build_profile.cpp
    command_line.cpp
    compilation.cpp
    compilation_backend.cpp
    driver.cpp
    module_loader.cpp
    module_search.cpp
    parsed_files.cpp
    repl.cpp
    test_command.cpp
    unit_compiler.cpp
)
target_link_libraries(
    slang_driver
    PUBLIC slang_lexer
           slang_ast
           slang_parser
           slang_module
           slang_hir
           slang_sema
           slang_codegen
           slang_rt
           slang_source
           slang_diag
           slang_support
    PRIVATE slang_compiler_options
)
target_include_directories(slang_driver PUBLIC ${PROJECT_SOURCE_DIR}/include)
target_compile_definitions(
    slang_driver PRIVATE SLANG_SOURCE_STD_DIR="${PROJECT_SOURCE_DIR}/std"
                         SLANG_VERSION="${PROJECT_VERSION}"
)
