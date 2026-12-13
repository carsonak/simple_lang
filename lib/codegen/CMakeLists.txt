add_library(slang_codegen STATIC llvm_context.cpp)
target_link_libraries(
    slang_codegen
    PUBLIC slang_llvm slang_support
    PRIVATE slang_compiler_options
)
target_include_directories(slang_codegen PUBLIC ${PROJECT_SOURCE_DIR}/include)
