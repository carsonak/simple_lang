include_guard(GLOBAL)

# Headers that never change are parsed once per group of targets with the same
# flags. Sources must not rely on it: with
# -DCMAKE_DISABLE_PRECOMPILE_HEADERS=ON each one has to compile on its own.

# slang_add_pch(<name> <header> [<library>...])
# Declares a precompiled header; the libraries provide include directories.
function(slang_add_pch name header)
    add_library(${name} OBJECT ${PROJECT_SOURCE_DIR}/lib/pch/empty.cpp)
    target_link_libraries(${name} PRIVATE slang_compiler_options ${ARGN})
    target_precompile_headers(${name} PRIVATE ${header})
endfunction()

slang_add_pch(slang_pch_std "${PROJECT_SOURCE_DIR}/lib/pch/std.hpp")
slang_add_pch(
    slang_pch_llvm "${PROJECT_SOURCE_DIR}/lib/pch/llvm.hpp" slang_llvm
)
if(SIMPLE_LANG_ENABLE_TESTING)
    slang_add_pch(
        slang_pch_tests "${PROJECT_SOURCE_DIR}/tests/support/pch.hpp"
        Catch2::Catch2
    )
    # LLVM defines macros, and GCC only accepts a header built with the same ones
    slang_add_pch(
        slang_pch_tests_llvm "${PROJECT_SOURCE_DIR}/tests/support/pch.hpp"
        Catch2::Catch2 slang_llvm
    )
endif()

# slang_use_pch(<pch> <target>...)
function(slang_use_pch pch)
    if(CMAKE_DISABLE_PRECOMPILE_HEADERS)
        return()
    endif()
    foreach(target IN LISTS ARGN)
        target_precompile_headers(${target} REUSE_FROM ${pch})
    endforeach()
endfunction()
