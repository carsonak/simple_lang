cmake_minimum_required(VERSION 3.27)

project(
    simple_lang
    VERSION 0.2.0
    DESCRIPTION
        "Simple compiled programming language with arbitrary-precision math and LLVM backend"
    LANGUAGES CXX
)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

include(cmake/job_pools.cmake)

option(
    SIMPLE_LANG_ENABLE_TESTING
    "Enable Catch2 test suites for simple_lang"
    ${PROJECT_IS_TOP_LEVEL}
)
option(SIMPLE_LANG_ENABLE_FUZZING "Build the fuzzers of tests/fuzz (Clang only)" OFF)
option(SIMPLE_LANG_ENABLE_BENCHMARKS "Enable Catch2 micro-benchmarks" OFF)

include(cmake/compiler_options.cmake)
include(cmake/dependencies.cmake)
include(cmake/precompiled_headers.cmake)

add_subdirectory(lib)
add_subdirectory(tools)
include(cmake/install.cmake)

if(SIMPLE_LANG_ENABLE_TESTING OR SIMPLE_LANG_ENABLE_BENCHMARKS OR SIMPLE_LANG_ENABLE_FUZZING)
    enable_testing()
    add_subdirectory(tests)
endif()
