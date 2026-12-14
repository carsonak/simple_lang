include_guard(GLOBAL)

include(FetchContent)

# Locate LLVM 21 portably via CMake config or llvm-config
if(NOT DEFINED LLVM_DIR)
    find_program(_slang_llvm_config NAMES llvm-config-21 llvm-config)
    if(_slang_llvm_config)
        execute_process(
            COMMAND "${_slang_llvm_config}" --cmakedir
            OUTPUT_VARIABLE _slang_llvm_cmakedir
            OUTPUT_STRIP_TRAILING_WHITESPACE
            ERROR_QUIET
        )
        if(_slang_llvm_cmakedir)
            list(APPEND CMAKE_PREFIX_PATH "${_slang_llvm_cmakedir}")
        endif()
    endif()
endif()

find_package(LLVM REQUIRED CONFIG)
if(LLVM_VERSION_MAJOR LESS 21)
    message(FATAL_ERROR "LLVM >= 21 is required (found ${LLVM_PACKAGE_VERSION})")
endif()

add_library(slang_llvm INTERFACE)
target_include_directories(slang_llvm SYSTEM INTERFACE ${LLVM_INCLUDE_DIRS})

separate_arguments(_slang_llvm_defs NATIVE_COMMAND "${LLVM_DEFINITIONS}")
if(_slang_llvm_defs)
    target_compile_definitions(slang_llvm INTERFACE ${_slang_llvm_defs})
endif()

if(TARGET LLVM)
    target_link_libraries(slang_llvm INTERFACE LLVM)
else()
    llvm_map_components_to_libnames(
        _slang_llvm_libs core support native passes orcjit coroutines target mc
    )
    target_link_libraries(slang_llvm INTERFACE ${_slang_llvm_libs})
endif()

if(SIMPLE_LANG_ENABLE_TESTING OR SIMPLE_LANG_ENABLE_BENCHMARKS)
    set(CATCH_CONFIG_DISABLE_EXCEPTIONS ON CACHE BOOL "" FORCE)
    set(CATCH_CONFIG_NO_POSIX_SIGNALS ON CACHE BOOL "" FORCE)
    set(CATCH_INSTALL_DOCS OFF CACHE BOOL "" FORCE)
    set(CATCH_INSTALL_EXTRAS ON CACHE BOOL "" FORCE)

    FetchContent_Declare(
        Catch2
        GIT_REPOSITORY https://github.com/catchorg/Catch2.git
        GIT_TAG v3.8.0
        GIT_SHALLOW TRUE
        FIND_PACKAGE_ARGS 3.8.0 CONFIG
    )
    FetchContent_MakeAvailable(Catch2)

    if(TARGET Catch2)
        get_target_property(_slang_catch2_imported Catch2 IMPORTED)
        if(NOT _slang_catch2_imported)
            target_compile_options(Catch2 PRIVATE -fno-exceptions)
            target_compile_definitions(
                Catch2 PUBLIC CATCH_CONFIG_DISABLE_EXCEPTIONS
            )
        endif()
    endif()
    if(TARGET Catch2WithMain)
        get_target_property(_slang_catch2_main_imported Catch2WithMain IMPORTED)
        if(NOT _slang_catch2_main_imported)
            target_compile_options(Catch2WithMain PRIVATE -fno-exceptions)
        endif()
    endif()

    if(DEFINED catch2_SOURCE_DIR)
        list(APPEND CMAKE_MODULE_PATH "${catch2_SOURCE_DIR}/extras")
    endif()
    include(Catch)
endif()
