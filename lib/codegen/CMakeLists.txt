add_library(
    slang_codegen
    STATIC
    c_integers.cpp
    c_signatures.cpp
    calls.cpp
    channel_emitter.cpp
    cleanup.cpp
    closures.cpp
    comparison.cpp
    constants.cpp
    control_flow.cpp
    conversions.cpp
    coro_loop_budget.cpp
    coro_loop_costs.cpp
    coro_loop_outline.cpp
    coro_loop_saves.cpp
    coro_loops.cpp
    coroutine_calls.cpp
    coroutine_frame.cpp
    coroutine_temporaries.cpp
    coroutine_use.cpp
    dynamic_values.cpp
    entry_point.cpp
    expressions.cpp
    formatting.cpp
    functions.cpp
    hashing.cpp
    integer_builtins.cpp
    interface_values.cpp
    intrinsics.cpp
    ir_emitter.cpp
    jit_engine.cpp
    layout.cpp
    layout_report.cpp
    linker.cpp
    llvm_context.cpp
    module_emitter.cpp
    object_emitter.cpp
    operators.cpp
    packed.cpp
    param_attributes.cpp
    pass_pipeline.cpp
    printing.cpp
    relocation.cpp
    runtime_attributes.cpp
    runtime_functions.cpp
    signature_change.cpp
    simd.cpp
    statements.cpp
    architectures.cpp
    target_machine.cpp
    task_emitter.cpp
    thin_lto.cpp
    values.cpp
    wide_vectors.cpp
)
target_link_libraries(
    slang_codegen
    PUBLIC slang_diag slang_hir slang_rt slang_support slang_llvm
    PRIVATE slang_compiler_options
)
target_include_directories(slang_codegen PUBLIC ${PROJECT_SOURCE_DIR}/include)

# `slangc build` links with the compiler and sanitizers that built the runtime
target_compile_definitions(
    slang_codegen
    PRIVATE
        SLANG_HOST_CXX="${CMAKE_CXX_COMPILER}"
        # Names the LLVM pass that breaks the IR. Takes up to five times as long, so only where
        # programs are small: in the fuzzers
        SLANG_VERIFY_EACH_PASS=$<IF:$<CONFIG:RelWithDebInfo>,true,false>
        "SLANG_RUNTIME_LINK_FLAGS=\"$<$<CONFIG:Debug,RelWithDebInfo>:${SLANG_SANITIZE_FLAG}>\""
)
