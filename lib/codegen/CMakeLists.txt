add_library(
    slang_codegen STATIC
    llvm_context.cpp
    ir_emitter.cpp
    pass_pipeline.cpp
    jit_engine.cpp
    object_emitter.cpp
)
target_link_libraries(
    slang_codegen
    PUBLIC slang_hir slang_rt slang_support slang_llvm
    PRIVATE slang_compiler_options
)
target_include_directories(
    slang_codegen PUBLIC ${PROJECT_SOURCE_DIR}/include
)

# `slangc build` links with the compiler and sanitizers that built the runtime
target_compile_definitions(
    slang_codegen
    PRIVATE
        SLANG_HOST_CXX="${CMAKE_CXX_COMPILER}"
        "SLANG_RUNTIME_LINK_FLAGS=\"$<$<CONFIG:Debug,RelWithDebInfo>:${SLANG_SANITIZE_FLAG}>\""
)
