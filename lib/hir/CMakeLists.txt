add_library(
    slang_hir
    STATIC
    drop_info.cpp
    hir_nodes.cpp
    hir_printer.cpp
    packed.cpp
    param_captures.cpp
    types.cpp
    verifier.cpp
    verifier_expressions.cpp
    walk.cpp
    work_bounds.cpp
)

target_include_directories(slang_hir PUBLIC "${PROJECT_SOURCE_DIR}/include")

target_link_libraries(
    slang_hir
    PUBLIC slang_ast slang_bigint slang_source slang_support
    PRIVATE slang_compiler_options
)
