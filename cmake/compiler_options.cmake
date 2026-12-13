include_guard(GLOBAL)

include(CheckIPOSupported)

check_ipo_supported(RESULT _slang_lto_supported OUTPUT _slang_lto_msg)
if(_slang_lto_supported AND NOT DEFINED CMAKE_INTERPROCEDURAL_OPTIMIZATION)
    set(CMAKE_INTERPROCEDURAL_OPTIMIZATION
        "$<NOT:$<CONFIG:Debug>>"
        CACHE BOOL "Enable LTO for non-Debug configurations."
    )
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
)
