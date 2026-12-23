include_guard(GLOBAL)

include(CheckCXXCompilerFlag)
include(CheckCXXSourceCompiles)
include(CheckIPOSupported)
include(CheckLinkerFlag)

# Options are chosen by asking the compiler what it accepts, not by its name or version: GCC and
# Clang each find bugs the other misses, and both gain flags with every release. Code does the same
# with slang/support/compiler.h.

option(SIMPLE_LANG_USE_FAST_LINKER "Prefer mold or lld over the default linker when available" ON)
option(SIMPLE_LANG_ENABLE_LTO "Link-time optimization in Release builds" ON)
set(SIMPLE_LANG_SANITIZERS
    "all"
    CACHE STRING
    "Sanitizers of Debug builds: all, address (much faster to build), or none"
)

if(SIMPLE_LANG_ENABLE_LTO)
    check_ipo_supported(RESULT _slang_lto_supported OUTPUT _slang_lto_msg)
    if(_slang_lto_supported)
        # Not ..._RELEASE ON: that would win over the targets that turn it off
        set(CMAKE_INTERPROCEDURAL_OPTIMIZATION ON)
        foreach(config IN ITEMS DEBUG RELWITHDEBINFO MINSIZEREL)
            set(CMAKE_INTERPROCEDURAL_OPTIMIZATION_${config} OFF)
        endforeach()
    else()
        message(WARNING "LTO is not supported: ${_slang_lto_msg}")
    endif()
endif()

set(_slang_fast_linker_flag "")
if(SIMPLE_LANG_USE_FAST_LINKER)
    check_linker_flag(CXX "-fuse-ld=mold" _slang_has_mold)
    if(_slang_has_mold)
        set(_slang_fast_linker_flag "-fuse-ld=mold")
    else()
        check_linker_flag(CXX "-fuse-ld=lld" _slang_has_lld)
        if(_slang_has_lld)
            set(_slang_fast_linker_flag "-fuse-ld=lld")
        endif()
    endif()
    if(_slang_fast_linker_flag)
        message(STATUS "Using fast linker flag: ${_slang_fast_linker_flag}")
    endif()
endif()

# slang_supported_flags(<out-var> <flag>...)
#
# Keeps the flags that the C++ compiler accepts.
function(slang_supported_flags out_var)
    set(supported "")
    foreach(flag IN LISTS ARGN)
        string(MAKE_C_IDENTIFIER "SLANG_HAS${flag}" cache_var)
        check_cxx_compiler_flag("${flag}" ${cache_var})
        if(${cache_var})
            list(APPEND supported "${flag}")
        endif()
    endforeach()
    set(${out_var} "${supported}" PARENT_SCOPE)
endfunction()

# slang_supported_sanitizers(<out-var> <name>...)
#
# Keeps the sanitizers that compile and link together with the ones before them, as a
# comma-separated list. Linking matters: the compiler may know a sanitizer whose library is not
# installed.
function(slang_supported_sanitizers out_var)
    set(supported "")
    foreach(name IN LISTS ARGN)
        string(JOIN "," candidate ${supported} ${name})
        string(MAKE_C_IDENTIFIER "SLANG_HAS_SANITIZER_${name}" cache_var)
        set(CMAKE_REQUIRED_FLAGS "-Werror -fsanitize=${candidate}")
        check_cxx_source_compiles("int main() { return 0; }" ${cache_var})
        if(${cache_var})
            set(supported "${candidate}")
        endif()
    endforeach()
    set(${out_var} "${supported}" PARENT_SCOPE)
endfunction()

slang_supported_flags(
    _slang_warnings
    # Both compilers
    -Wall
    -Wextra
    -Wpedantic
    -Wformat=2
    -Wshadow
    -Wcast-align
    -Wcast-qual
    -Wextra-semi
    -Wimplicit-fallthrough
    -Wnon-virtual-dtor
    -Woverloaded-virtual
    -Wunused
    -Wvla
    # GCC
    -Wduplicated-branches
    -Wduplicated-cond
    -Wlogical-op
    # Clang
    -Wdocumentation
    -Wcomma
    -Wheader-hygiene
    -Wloop-analysis
    -Wunreachable-code-aggressive
    -Wassign-enum
    -Wthread-safety
)

# For configurations that look for bugs (Debug, RelWithDebInfo). Not pointer-compare and
# pointer-subtract: Clang reports correct code inside libstdc++, such as std::vector::back().
if(SIMPLE_LANG_SANITIZERS STREQUAL "all")
    slang_supported_sanitizers(
        SLANG_SANITIZERS
        address
        undefined
        float-divide-by-zero
        # Clang only
        implicit-integer-conversion
        local-bounds
        nullability
    )
elseif(SIMPLE_LANG_SANITIZERS STREQUAL "address")
    slang_supported_sanitizers(SLANG_SANITIZERS address)
elseif(NOT SIMPLE_LANG_SANITIZERS STREQUAL "none")
    message(FATAL_ERROR "SIMPLE_LANG_SANITIZERS is all, address or none")
endif()
slang_supported_flags(
    _slang_checked_flags
    # UBSan otherwise prints a message and continues, and the test passes
    -fno-sanitize-recover=all
    -fsanitize-address-use-after-scope
    # An uninitialized variable holds garbage every time, not zero by luck
    -ftrivial-auto-var-init=pattern
    -fstack-protector-strong
    "-fsanitize-ignorelist=${CMAKE_CURRENT_LIST_DIR}/sanitizer_ignorelist.txt"
)

# Release: fails at run time on overflows whose bounds the compiler knows. ASan does this better, so
# the configurations above don't use it.
slang_supported_flags(_slang_release_flags -fstack-protector-strong)

set(_slang_is_checked "$<CONFIG:Debug,RelWithDebInfo>")
set(SLANG_SANITIZE_FLAG "")
if(SLANG_SANITIZERS)
    set(SLANG_SANITIZE_FLAG "-fsanitize=${SLANG_SANITIZERS}")
    message(STATUS "Sanitizers in checked builds: ${SLANG_SANITIZERS}")
elseif(NOT SIMPLE_LANG_SANITIZERS STREQUAL "none")
    message(WARNING "No sanitizer works with this compiler; Debug finds fewer bugs")
endif()

# What all code is compiled with, also where the sanitizers are chosen apart
add_library(slang_base_options INTERFACE)
target_compile_features(slang_base_options INTERFACE cxx_std_23)
target_compile_options(slang_base_options INTERFACE -fno-exceptions -Werror ${_slang_warnings})

add_library(slang_compiler_options INTERFACE)
target_link_libraries(slang_compiler_options INTERFACE slang_base_options)

target_compile_options(
    slang_compiler_options
    INTERFACE
        "$<${_slang_is_checked}:${SLANG_SANITIZE_FLAG};${_slang_checked_flags}>"
        "$<$<CONFIG:Release>:${_slang_release_flags}>"
        "$<$<CONFIG:Debug>:-Og>"
)

# The compiler tells the fuzzers which of its code an input reaches
if(SIMPLE_LANG_ENABLE_FUZZING)
    set(CMAKE_REQUIRED_FLAGS "-fsanitize=fuzzer")
    check_cxx_source_compiles(
        "#include <cstddef>
        extern \"C\" int LLVMFuzzerTestOneInput(const unsigned char*, std::size_t);
        int LLVMFuzzerTestOneInput(const unsigned char*, std::size_t) { return 0; }"
        SLANG_HAS_FUZZER
    )
    unset(CMAKE_REQUIRED_FLAGS)
    if(NOT SLANG_HAS_FUZZER)
        message(FATAL_ERROR "SIMPLE_LANG_ENABLE_FUZZING needs Clang's libFuzzer")
    endif()
    target_compile_options(slang_compiler_options INTERFACE -fsanitize=fuzzer-no-link)
    target_link_options(slang_compiler_options INTERFACE -fsanitize=fuzzer-no-link)
endif()

# _GLIBCXX_ASSERTIONS checks indexes and empty containers in libstdc++. Unlike _GLIBCXX_DEBUG it
# keeps the layout of types, so prebuilt LLVM and Catch2 fit.
target_compile_definitions(
    slang_compiler_options
    INTERFACE "$<${_slang_is_checked}:_GLIBCXX_ASSERTIONS>"
)
target_compile_options(
    slang_compiler_options
    INTERFACE "$<$<CONFIG:Release>:-U_FORTIFY_SOURCE;-D_FORTIFY_SOURCE=3>"
)

target_link_options(
    slang_compiler_options
    INTERFACE "$<${_slang_is_checked}:${SLANG_SANITIZE_FLAG}>" ${_slang_fast_linker_flag}
)
