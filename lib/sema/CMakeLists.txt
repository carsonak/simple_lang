add_library(
    slang_sema STATIC
    arguments.cpp
    borrow_calls.cpp
    borrow_check.cpp
    borrow_expressions.cpp
    borrow_places.cpp
    borrow_statements.cpp
    borrow_types.cpp
    bounds.cpp
    builtins.cpp
    calls.cpp
    static_calls.cpp
    channels.cpp
    construction_calls.cpp
    constant_types.cpp
    constants.cpp
    name_case.cpp
    conversions.cpp
    declarations.cpp
    dup_calls.cpp
    expressions.cpp
    generics.cpp
    integer_methods.cpp
    intrinsics.cpp
    simd_methods.cpp
    fits_blocks.cpp
    decided_match.cpp
    interface_values.cpp
    json_derive.cpp
    format_specs.cpp
    lengths.cpp
    literals.cpp
    loop_items.cpp
    module_analyzer.cpp
    names.cpp
    operator_methods.cpp
    operator_places.cpp
    operators.cpp
    ownership.cpp
    patterns.cpp
    name_lookup.cpp
    outside_methods.cpp
    scopes.cpp
    zero_values.cpp
    sema.cpp
    statements.cpp
    syntax_queries.cpp
    unused_names.cpp
    type_check.cpp
    type_queries.cpp
    type_resolution.cpp
)

target_include_directories(
    slang_sema PUBLIC "${PROJECT_SOURCE_DIR}/include"
)

target_link_libraries(
    slang_sema
    PUBLIC slang_ast slang_hir slang_diag slang_support
    PRIVATE slang_compiler_options
)
