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
    # Sharded so long fuzz runs start first (via COST) and fit well under the
    # 600 s per-test timeout even in debug-gcc.
    foreach(idx RANGE 0 5)
        add_test(
            NAME fuzz.references.${idx}
            COMMAND slang_fuzz_replay references --seed=${idx} --random=1
        )
        set_tests_properties(
            fuzz.references.${idx} PROPERTIES TIMEOUT 600 COST 120
        )
    endforeach()

    foreach(idx RANGE 0 3)
        add_test(
            NAME fuzz.frontend.${idx}
            COMMAND slang_fuzz_replay frontend --random=200 --shard=${idx}/4
                    ${CMAKE_CURRENT_SOURCE_DIR}/corpus/frontend
                    ${PROJECT_SOURCE_DIR}/tests/lang
        )
        set_tests_properties(
            fuzz.frontend.${idx} PROPERTIES TIMEOUT 600 COST 100
        )
    endforeach()

    foreach(idx RANGE 0 3)
        math(EXPR seed "${idx} * 25")
        add_test(
            NAME fuzz.rejected.${idx}
            COMMAND slang_fuzz_replay rejected --seed=${seed} --random=25
        )
        set_tests_properties(
            fuzz.rejected.${idx} PROPERTIES TIMEOUT 600 COST 80
        )
    endforeach()

    foreach(idx RANGE 0 3)
        math(EXPR seed "${idx} * 6")
        add_test(
            NAME fuzz.programs.${idx}
            COMMAND slang_fuzz_replay programs --seed=${seed} --random=6
        )
        set_tests_properties(
            fuzz.programs.${idx} PROPERTIES TIMEOUT 600 COST 60
        )
    endforeach()

    add_test(
        NAME fuzz.shard_parity
        COMMAND python3 ${CMAKE_CURRENT_SOURCE_DIR}/test_shards.py
                $<TARGET_FILE:slang_fuzz_replay>
                ${CMAKE_CURRENT_SOURCE_DIR}/corpus/frontend
                ${PROJECT_SOURCE_DIR}/tests/lang
    )
    set_tests_properties(fuzz.shard_parity PROPERTIES TIMEOUT 60)
endif()
