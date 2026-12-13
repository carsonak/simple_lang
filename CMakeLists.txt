cmake_minimum_required(VERSION 3.27)

project(
    simple_lang
    VERSION 0.2.0
    DESCRIPTION "Simple compiled programming language with arbitrary-precision math and LLVM backend"
    LANGUAGES C CXX
)

set(CMAKE_C_STANDARD 17)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(SIMPLE_LANG_ENABLE_TESTING "Enable Catch2 test suites for simple_lang"
       ${PROJECT_IS_TOP_LEVEL}
)
option(SIMPLE_LANG_ENABLE_BENCHMARKS "Enable Catch2 micro-benchmarks" OFF)

include(cmake/compiler_options.cmake)
include(cmake/dependencies.cmake)

# Legacy C executable during incremental C++23 migration
add_executable(calc)
target_link_libraries(calc PRIVATE slang_compiler_options)

add_subdirectory(src)
add_subdirectory(lib)
add_subdirectory(tools)

if(SIMPLE_LANG_ENABLE_TESTING)
    enable_testing()
    add_subdirectory(tests)
endif()
