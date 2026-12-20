add_library(
    slang_hir STATIC
    types.cpp
    hir_nodes.cpp
    drop_info.cpp
    hir_printer.cpp
    packed.cpp
    verifier.cpp
    verifier_expressions.cpp
    walk.cpp
)

target_include_directories(
    slang_hir PUBLIC "${PROJECT_SOURCE_DIR}/include"
)

target_link_libraries(
    slang_hir
    PUBLIC slang_ast slang_bigint slang_source slang_support
    PRIVATE slang_compiler_options
)
