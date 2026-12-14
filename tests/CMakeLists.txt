if(SIMPLE_LANG_ENABLE_TESTING)
    add_executable(
        test_bigint
        bigint/test_bigint_parse.cpp
        bigint/test_bigint_compare_shift.cpp
        bigint/test_bigint_add_sub.cpp
        bigint/test_bigint_mul.cpp
        bigint/test_bigint_div_pow.cpp
        bigint/test_bigint_bitwise_nt.cpp
        bigint/test_bigrat.cpp
        bigint/test_bigfloat.cpp
    )
    target_link_libraries(
        test_bigint PRIVATE Catch2::Catch2WithMain slang_compiler_options
                            slang_bigint
    )

    add_executable(test_source_reader source/test_source_reader.cpp)
    target_link_libraries(
        test_source_reader PRIVATE Catch2::Catch2WithMain
                                   slang_compiler_options slang_source
    )

    add_executable(test_lexer lexer/test_lexer.cpp)
    target_link_libraries(
        test_lexer PRIVATE Catch2::Catch2WithMain slang_compiler_options
                           slang_lexer
    )

    add_executable(test_parser parser/test_parser.cpp)
    target_link_libraries(
        test_parser PRIVATE Catch2::Catch2WithMain slang_compiler_options
                            slang_parser slang_module
    )

    add_executable(test_sema_hir sema/test_sema_hir.cpp)
    target_link_libraries(
        test_sema_hir PRIVATE Catch2::Catch2WithMain slang_compiler_options
                              slang_parser slang_sema slang_hir
    )

    add_executable(test_logger_and_diag support/test_logger_and_diag.cpp)
    target_link_libraries(
        test_logger_and_diag PRIVATE Catch2::Catch2WithMain
                                     slang_compiler_options slang_support
                                     slang_diag slang_source
    )

    add_executable(test_driver driver/test_driver.cpp)
    target_link_libraries(
        test_driver PRIVATE Catch2::Catch2WithMain slang_compiler_options
                            slang_driver
    )

    add_executable(test_llvm_smoke codegen/test_llvm_smoke.cpp)
    target_link_libraries(
        test_llvm_smoke PRIVATE Catch2::Catch2WithMain slang_compiler_options
                                slang_codegen
    )

    add_executable(test_codegen_e2e codegen/test_codegen_e2e.cpp)
    target_link_libraries(
        test_codegen_e2e PRIVATE Catch2::Catch2WithMain slang_compiler_options
                                 slang_parser slang_sema slang_codegen
                                 slang_module slang_rt
    )

    catch_discover_tests(test_bigint)
    catch_discover_tests(test_source_reader)
    catch_discover_tests(test_lexer)
    catch_discover_tests(test_parser)
    catch_discover_tests(test_sema_hir)
    catch_discover_tests(test_logger_and_diag)
    catch_discover_tests(test_driver)
    catch_discover_tests(test_llvm_smoke)
    catch_discover_tests(test_codegen_e2e)
endif()

if(SIMPLE_LANG_ENABLE_BENCHMARKS)
    add_executable(slang_benchmarks benchmarks/bench_compiler.cpp)
    target_link_libraries(
        slang_benchmarks PRIVATE Catch2::Catch2WithMain slang_compiler_options
                                 slang_bigint slang_lexer slang_parser
    )
endif()
