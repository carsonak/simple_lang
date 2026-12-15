cmake_minimum_required(VERSION 3.27)

project(
    simple_lang
    VERSION 0.2.0
    DESCRIPTION "Simple compiled programming language with arbitrary-precision math and LLVM backend"
    LANGUAGES CXX
)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(CMAKE_GENERATOR MATCHES "Ninja" AND NOT DEFINED CMAKE_JOB_POOLS)
    cmake_host_system_information(RESULT _slang_cores QUERY NUMBER_OF_LOGICAL_CORES)
    cmake_host_system_information(RESULT _slang_ram_mb QUERY TOTAL_PHYSICAL_MEMORY)
    if(NOT _slang_cores OR _slang_cores LESS 1)
        set(_slang_cores 1)
    endif()
    set(_slang_compile_jobs ${_slang_cores})
    set(_slang_link_jobs ${_slang_cores})
    if(_slang_ram_mb AND _slang_ram_mb GREATER 0)
        math(EXPR _slang_ram_compile "${_slang_ram_mb} / 2048")
        if(_slang_ram_compile LESS 1)
            set(_slang_ram_compile 1)
        endif()
        if(_slang_ram_compile LESS _slang_compile_jobs)
            set(_slang_compile_jobs ${_slang_ram_compile})
        endif()

        math(EXPR _slang_ram_link "${_slang_ram_mb} / 3072")
        if(_slang_ram_link LESS 1)
            set(_slang_ram_link 1)
        endif()
        set(_slang_link_jobs ${_slang_compile_jobs})
        if(_slang_ram_link LESS _slang_link_jobs)
            set(_slang_link_jobs ${_slang_ram_link})
        endif()
    endif()
    set(CMAKE_JOB_POOLS "compile=${_slang_compile_jobs};link=${_slang_link_jobs}")
    set(CMAKE_JOB_POOL_COMPILE compile)
    set(CMAKE_JOB_POOL_LINK link)
    message(STATUS "Dynamic Ninja job pools: compile=${_slang_compile_jobs}, link=${_slang_link_jobs} (cores=${_slang_cores}, ram=${_slang_ram_mb} MiB)")
endif()

option(SIMPLE_LANG_ENABLE_TESTING "Enable Catch2 test suites for simple_lang"
       ${PROJECT_IS_TOP_LEVEL}
)
option(SIMPLE_LANG_ENABLE_BENCHMARKS "Enable Catch2 micro-benchmarks" OFF)

include(cmake/compiler_options.cmake)
include(cmake/dependencies.cmake)
include(cmake/precompiled_headers.cmake)

add_subdirectory(lib)
add_subdirectory(tools)

if(SIMPLE_LANG_ENABLE_TESTING OR SIMPLE_LANG_ENABLE_BENCHMARKS)
    enable_testing()
    add_subdirectory(tests)
endif()
