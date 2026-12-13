add_library(legacy_c_bridge STATIC legacy_c_bridge.c)
target_link_libraries(legacy_c_bridge PRIVATE Bigint slang_compiler_options)
target_include_directories(
    legacy_c_bridge
    PUBLIC ${CMAKE_CURRENT_LIST_DIR}
    PRIVATE ${PROJECT_SOURCE_DIR}/src ${PROJECT_SOURCE_DIR}/src/Bigint
            ${PROJECT_SOURCE_DIR}/src/Bigint/internals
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
                        legacy_c_bridge Bigint
)
target_include_directories(test_bigint PRIVATE ${CMAKE_CURRENT_LIST_DIR}/bigint)

catch_discover_tests(test_bigint)
