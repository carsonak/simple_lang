# Checks of programs that nobody wrote. With SIMPLE_LANG_ENABLE_FUZZING (Clang
# only) they are fuzzers; the ordinary suite makes the same checks on the stored
# inputs and on a few random ones.

add_library(slang_fuzz_targets STATIC generator.cpp generator_statements.cpp mistakes.cpp references.cpp
                                      specifiers.cpp targets.cpp)
target_link_libraries(
    slang_fuzz_targets PUBLIC slang_driver slang_support
                       PRIVATE slang_compiler_options
)
target_include_directories(
    slang_fuzz_targets PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}
)
target_compile_definitions(
    slang_fuzz_targets PRIVATE SLANG_FUZZ_SLANGC="$<TARGET_FILE:slangc>"
                               SLANG_SOURCE_STD_DIR="${PROJECT_SOURCE_DIR}/std"
)
add_dependencies(slang_fuzz_targets slangc)

if(SIMPLE_LANG_ENABLE_FUZZING)
    foreach(name IN ITEMS fuzz_programs fuzz_references fuzz_rejected
                          fuzz_frontend)
        add_executable(${name} ${name}.cpp)
        target_link_libraries(
            ${name} PRIVATE slang_fuzz_targets slang_compiler_options
        )
        target_link_options(${name} PRIVATE -fsanitize=fuzzer)
    endforeach()
endif()

add_executable(slang_fuzz_replay replay.cpp)
target_link_libraries(
    slang_fuzz_replay PRIVATE slang_fuzz_targets slang_compiler_options
                              slang_sanitizer_options
)
if(SIMPLE_LANG_ENABLE_TESTING)
    add_test(
        NAME fuzz.programs
        COMMAND slang_fuzz_replay programs --random=24
    )
    add_test(
        NAME fuzz.references
        COMMAND slang_fuzz_replay references --random=6
    )
    add_test(
        NAME fuzz.rejected
        COMMAND slang_fuzz_replay rejected --random=100
    )
    add_test(
        NAME fuzz.frontend
        COMMAND slang_fuzz_replay frontend --random=200
                ${CMAKE_CURRENT_SOURCE_DIR}/corpus/frontend
                ${PROJECT_SOURCE_DIR}/tests/lang
    )
    set_tests_properties(
        fuzz.programs fuzz.references fuzz.rejected fuzz.frontend
        PROPERTIES TIMEOUT 600
    )
endif()
