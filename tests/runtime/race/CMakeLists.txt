# What `--race` finds between coroutines, with coroutines written in C++. The rest of the tests is
# built with other sanitizers, which cannot be mixed with this one, so this target takes nothing from
# slang_add_test().
if(TARGET slang_rt_tsan)
    add_executable(test_race test_task_fibers.cpp)
    target_compile_definitions(test_race PRIVATE SLANG_RT_RACE_DETECTOR=1)
    target_compile_options(test_race PRIVATE -fsanitize=thread -g1 -O1 -fno-omit-frame-pointer)
    target_link_options(test_race PRIVATE -fsanitize=thread)
    target_include_directories(
        test_race
        PRIVATE
            ${PROJECT_SOURCE_DIR}/lib/runtime
            ${PROJECT_SOURCE_DIR}/lib/runtime/coro
            ${PROJECT_SOURCE_DIR}/tests/runtime/coro
    )
    target_link_libraries(test_race PRIVATE Catch2::Catch2WithMain slang_base_options slang_rt_tsan)
    # ThreadSanitizer looks for __tsan_on_finalize() by its name
    set_target_properties(test_race PROPERTIES ENABLE_EXPORTS ON)
    catch_discover_tests(
        test_race
        PROPERTIES ENVIRONMENT "${SLANG_TEST_ENVIRONMENT}" LABELS timing
    )
endif()
