add_library(
    slang_bigint STATIC
    bigint_core.cpp
    bigint_parse.cpp
    bigint_add_sub.cpp
    bigint_mul.cpp
    bigint_div_pow.cpp
    bigint_bitwise.cpp
    bigint_nt.cpp
    bigrat.cpp
    bigfloat.cpp
)
target_link_libraries(slang_bigint PRIVATE slang_compiler_options)
target_include_directories(slang_bigint PUBLIC ${PROJECT_SOURCE_DIR}/include)
