add_library(legacy_c_bridge STATIC legacy_c_bridge.c)
target_link_libraries(
    legacy_c_bridge PRIVATE Bigint reader parser String_type Deque
                            slang_compiler_options
)
target_include_directories(
    legacy_c_bridge
    PUBLIC ${CMAKE_CURRENT_LIST_DIR}
    PRIVATE ${PROJECT_SOURCE_DIR}/src ${PROJECT_SOURCE_DIR}/src/Bigint
            ${PROJECT_SOURCE_DIR}/src/Bigint/internals
            ${PROJECT_SOURCE_DIR}/src/reader
            ${PROJECT_SOURCE_DIR}/src/parser
            ${PROJECT_SOURCE_DIR}/src/parser/internals
            ${PROJECT_SOURCE_DIR}/src/String
            ${PROJECT_SOURCE_DIR}/src/Deque
            ${PROJECT_SOURCE_DIR}/src/xalloc
)

add_executable(
    test_bigint
    bigint/test_bigint_parse.cpp
    bigint/test_bigint_compare_shift.cpp
    bigint/test_bigint_add_sub.cpp
    bigint/test_bigint_mul.cpp
    bigint/test_bigint_div_pow.cpp
)
target_link_libraries(
    test_bigint PRIVATE Catch2::Catch2WithMain slang_compiler_options
                        slang_bigint
)
target_include_directories(test_bigint PRIVATE ${CMAKE_CURRENT_LIST_DIR}/bigint)

add_executable(test_source_reader source/test_source_reader.cpp)
target_link_libraries(
    test_source_reader PRIVATE Catch2::Catch2WithMain slang_compiler_options
                               slang_source
)

add_executable(test_lexer lexer/test_lexer.cpp)
target_link_libraries(
    test_lexer PRIVATE Catch2::Catch2WithMain slang_compiler_options
                       slang_lexer
)

add_executable(test_logger_and_diag support/test_logger_and_diag.cpp)
target_link_libraries(
    test_logger_and_diag PRIVATE Catch2::Catch2WithMain slang_compiler_options
                                 slang_support slang_diag slang_source
)

add_executable(test_driver driver/test_driver.cpp)
target_link_libraries(
    test_driver PRIVATE Catch2::Catch2WithMain slang_compiler_options
                        slang_driver
)

catch_discover_tests(test_bigint)
catch_discover_tests(test_source_reader)
catch_discover_tests(test_lexer)
catch_discover_tests(test_logger_and_diag)
catch_discover_tests(test_driver)
