include_guard(GLOBAL)

include(CheckIPOSupported)
include(CheckLinkerFlag)

option(
    SIMPLE_LANG_USE_FAST_LINKER
    "Prefer mold or lld over the default linker when available"
    ON
)

check_ipo_supported(RESULT _slang_lto_supported OUTPUT _slang_lto_msg)
if(_slang_lto_supported AND NOT DEFINED CMAKE_INTERPROCEDURAL_OPTIMIZATION)
    set(CMAKE_INTERPROCEDURAL_OPTIMIZATION
        "$<NOT:$<CONFIG:Debug>>"
        CACHE BOOL "Enable LTO for non-Debug configurations."
    )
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

add_library(slang_compiler_options INTERFACE)

target_compile_features(slang_compiler_options INTERFACE cxx_std_23)

target_compile_options(
    slang_compiler_options
    INTERFACE
        -fno-exceptions
        -Wall
        -Wextra
        -Wpedantic
        -Wformat=2
        -Wshadow
        -Werror
        "$<$<CXX_COMPILER_ID:GNU>:-Wduplicated-branches>"
        "$<$<CXX_COMPILER_ID:GNU>:-Wduplicated-cond>"
        "$<$<CXX_COMPILER_ID:Clang>:-Wno-gcc-compat>"
        "$<$<CXX_COMPILER_ID:Clang>:-Wdocumentation>"
        "$<$<CONFIG:Debug,RelWithDebInfo>:-fsanitize=address,undefined>"
        "$<$<CONFIG:Debug>:-Og>"
)

target_link_options(
    slang_compiler_options
    INTERFACE
        "$<$<CONFIG:Debug,RelWithDebInfo>:-fsanitize=address,undefined>"
        ${_slang_fast_linker_flag}
)
