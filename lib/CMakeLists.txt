add_subdirectory(support)
add_subdirectory(source)
add_subdirectory(diag)
add_subdirectory(bigint)
add_subdirectory(runtime)
add_subdirectory(lexer)
add_subdirectory(ast)
add_subdirectory(parser)
add_subdirectory(hir)
add_subdirectory(module)
add_subdirectory(sema)
add_subdirectory(codegen)
add_subdirectory(driver)

slang_use_pch(
    slang_pch_std
    slang_support slang_source slang_diag slang_bigint slang_rt
    slang_lexer slang_ast slang_parser slang_hir slang_module slang_sema
)
slang_use_pch(slang_pch_llvm slang_codegen slang_driver)
