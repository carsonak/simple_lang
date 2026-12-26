# Compiled once and linked into every test program
add_library(slang_sanitizer_options OBJECT support/sanitizer_options.cpp)
target_include_directories(slang_sanitizer_options PRIVATE ${PROJECT_SOURCE_DIR}/include)
target_link_libraries(slang_sanitizer_options PRIVATE slang_compiler_options)

# Analyzes a test program together with std.core
add_library(slang_test_core STATIC EXCLUDE_FROM_ALL support/core_module.cpp)
target_include_directories(slang_test_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/support)
target_link_libraries(
    slang_test_core
    PUBLIC slang_parser slang_sema slang_hir slang_diag slang_source
    PRIVATE slang_compiler_options
)
target_compile_definitions(slang_test_core PRIVATE SLANG_SOURCE_STD_DIR="${PROJECT_SOURCE_DIR}/std")

# Builds made by tests keep their modules here, not in the user's cache
set(SLANG_TEST_ENVIRONMENT "SLANG_CACHE_DIR=${CMAKE_BINARY_DIR}/test-cache")

# slang_add_test(<name> [USES_LLVM] SOURCES <file>... LIBRARIES <target>...)
function(slang_add_test name)
    cmake_parse_arguments(PARSE_ARGV 1 arg "USES_LLVM" "" "SOURCES;LIBRARIES")
    add_executable(${name} ${arg_SOURCES})
    target_link_libraries(
        ${name}
        PRIVATE
            Catch2::Catch2WithMain
            slang_compiler_options
            slang_sanitizer_options
            ${arg_LIBRARIES}
    )
    # The macros that LLVM's headers need would not fit the other precompiled header. Clang lets that
    # pass, GCC does not.
    if("slang_codegen" IN_LIST arg_LIBRARIES AND NOT arg_USES_LLVM)
        message(FATAL_ERROR "${name} links slang_codegen, so it needs USES_LLVM")
    endif()
    if(arg_USES_LLVM)
        slang_use_pch(slang_pch_tests_llvm ${name})
    else()
        slang_use_pch(slang_pch_tests ${name})
    endif()
    # CTest knows the tags as labels. What `timing` and `random` are for is in docs/testing.md.
    catch_discover_tests(
        ${name}
        ADD_TAGS_AS_LABELS
        PROPERTIES ENVIRONMENT "${SLANG_TEST_ENVIRONMENT}"
    )
endfunction()

if(SIMPLE_LANG_ENABLE_TESTING)
    slang_add_test(
        test_bigint
        SOURCES
            bigint/test_bigint_parse.cpp
            bigint/test_bigint_compare_shift.cpp
            bigint/test_bigint_add_sub.cpp
            bigint/test_bigint_mul.cpp
            bigint/test_bigint_div_pow.cpp
            bigint/test_bigint_bitwise_nt.cpp
            bigint/test_bigrat.cpp
            bigint/test_bigfloat.cpp
            bigint/test_rounding.cpp
        LIBRARIES slang_bigint
    )
    slang_add_test(test_source_reader SOURCES source/test_source_reader.cpp LIBRARIES slang_source)
    slang_add_test(test_lexer SOURCES lexer/test_lexer.cpp LIBRARIES slang_lexer)
    target_compile_definitions(
        test_lexer
        PRIVATE
            SLANG_GRAMMAR="${PROJECT_SOURCE_DIR}/docs/simple_lang.g4"
            SLANG_LEXER_GRAMMAR="${PROJECT_SOURCE_DIR}/docs/simple_lang_lexer.g4"
    )
    slang_add_test(test_parser SOURCES parser/test_parser.cpp LIBRARIES slang_parser slang_module)
    slang_add_test(
        test_sema_hir
        SOURCES
            sema/test_borrow.cpp
            sema/test_borrow_path.cpp
            sema/test_hir_verifier.cpp
            sema/test_names.cpp
            sema/test_sema_hir.cpp
            sema/test_work_bounds.cpp
        LIBRARIES slang_test_core
    )
    target_include_directories(test_sema_hir PRIVATE ${PROJECT_SOURCE_DIR}/lib/sema)
    slang_add_test(
        test_logger_and_diag
        SOURCES support/test_logger_and_diag.cpp
        LIBRARIES slang_support slang_diag slang_source
    )
    slang_add_test(test_portability SOURCES portability/test_sources.cpp)
    target_compile_definitions(
        test_portability
        PRIVATE SLANG_PROJECT_FOLDER="${PROJECT_SOURCE_DIR}"
    )
    slang_add_test(
        test_driver
        USES_LLVM
        SOURCES
            driver/std_program.cpp
            driver/test_build_cache.cpp
            driver/test_command_line.cpp
            driver/test_driver.cpp
            driver/test_driver_build.cpp
            driver/test_program_files.cpp
            driver/test_json.cpp
            driver/test_language.cpp
            driver/test_output.cpp
            driver/test_program_streams.cpp
            driver/test_sanitizers.cpp
            driver/test_std.cpp
            driver/test_test_command.cpp
            driver/test_trace.cpp
            driver/test_target_cpu.cpp
            driver/test_target.cpp
            driver/test_profiles.cpp
            driver/test_program_end.cpp
        LIBRARIES slang_driver
    )
    # The cache's settings are internal to the driver.
    target_include_directories(test_driver PRIVATE ${PROJECT_SOURCE_DIR}/lib/driver)
    slang_add_test(
        test_llvm_smoke
        USES_LLVM
        SOURCES codegen/test_llvm_smoke.cpp
        LIBRARIES slang_codegen
    )
    slang_add_test(test_linker USES_LLVM SOURCES codegen/test_linker.cpp LIBRARIES slang_codegen)
    slang_add_test(
        test_runtime_functions
        USES_LLVM
        SOURCES codegen/test_runtime_functions.cpp
        LIBRARIES slang_driver slang_codegen
    )
    # The table of runtime functions is internal to the code generator.
    target_include_directories(test_runtime_functions PRIVATE ${PROJECT_SOURCE_DIR}/lib/codegen)
    slang_add_test(
        test_targets
        USES_LLVM
        SOURCES
            codegen/test_clang_signatures.cpp
            codegen/test_target_programs.cpp
            codegen/test_targets.cpp
        LIBRARIES slang_test_core slang_codegen
    )
    # Only a test needs Clang, so a build with GCC alone works; the test then says that it is skipped.
    find_program(SLANG_CLANG NAMES clang-21 clang)
    target_compile_definitions(
        test_targets
        PRIVATE
            SLANG_LANGUAGE_TESTS="${PROJECT_SOURCE_DIR}/tests/lang"
            SLANG_INCLUDE_FOLDER="${PROJECT_SOURCE_DIR}/include"
            SLANG_SYSTEMS_PAGE="${PROJECT_SOURCE_DIR}/docs/reference/systems.md"
            SLANG_CLANG="$<$<BOOL:${SLANG_CLANG}>:${SLANG_CLANG}>"
    )
    # The table of architectures is internal to the code generator, and its twin to the runtime.
    target_include_directories(
        test_targets
        PRIVATE ${PROJECT_SOURCE_DIR}/lib/codegen ${PROJECT_SOURCE_DIR}/lib/runtime
    )
    slang_add_test(
        test_wide_vectors
        USES_LLVM
        SOURCES codegen/test_wide_vectors.cpp
        LIBRARIES slang_codegen
    )
    target_include_directories(test_wide_vectors PRIVATE ${PROJECT_SOURCE_DIR}/lib/codegen)
    slang_add_test(
        test_loop_costs
        USES_LLVM
        SOURCES codegen/test_loop_costs.cpp
        LIBRARIES slang_codegen
    )
    target_include_directories(test_loop_costs PRIVATE ${PROJECT_SOURCE_DIR}/lib/codegen)
    slang_add_test(
        test_c_signatures
        USES_LLVM
        SOURCES codegen/test_c_signatures.cpp
        LIBRARIES slang_codegen
    )
    target_include_directories(test_c_signatures PRIVATE ${PROJECT_SOURCE_DIR}/lib/codegen)
    slang_add_test(
        test_codegen_e2e
        USES_LLVM
        SOURCES
            codegen/jit_support.cpp
            codegen/test_c_calls.cpp
            codegen/test_codegen_e2e.cpp
            codegen/test_codegen_values.cpp
            codegen/test_cpu_features.cpp
        LIBRARIES slang_test_core slang_codegen slang_module slang_rt
    )
    # The JIT finds the C functions of test_c_calls.cpp by their names.
    set_target_properties(test_codegen_e2e PROPERTIES ENABLE_EXPORTS ON)
    slang_add_test(
        test_runtime
        SOURCES
            runtime/coro/test_program_settings.cpp
            runtime/test_aligned_memory.cpp
            runtime/test_trace.cpp
            runtime/test_utf8.cpp
            runtime/test_region_descriptors.cpp
            runtime/coro/test_layering.cpp
        LIBRARIES slang_rt
    )
    set_property(
        SOURCE runtime/coro/test_layering.cpp
        PROPERTY
            COMPILE_DEFINITIONS SLANG_COROUTINE_SOURCES="${PROJECT_SOURCE_DIR}/lib/runtime/coro"
    )
    # The trace's helpers are internal to the runtime.
    target_include_directories(test_runtime PRIVATE ${PROJECT_SOURCE_DIR}/lib/runtime)
    # The same for a malloc that aligns to 8 bytes. Built and run by scripts/verify.sh only, since it
    # compiles the whole runtime again.
    add_executable(
        test_runtime_malloc8
        EXCLUDE_FROM_ALL
        runtime/test_aligned_memory.cpp
        runtime/test_region_descriptors.cpp
    )
    target_include_directories(test_runtime_malloc8 PRIVATE ${PROJECT_SOURCE_DIR}/lib/runtime)
    target_link_libraries(
        test_runtime_malloc8
        PRIVATE
            Catch2::Catch2WithMain
            slang_compiler_options
            slang_sanitizer_options
            slang_rt_malloc8
    )
    add_subdirectory(runtime/race)
    # The concurrency runtime under simulated threads. Its sources are listed in
    # runtime/simulator/CMakeLists.txt; slang_rt must not be linked here.
    add_subdirectory(runtime/simulator)
    slang_add_test(
        test_concurrency
        SOURCES
            runtime/coro/scheduler_alone.cpp
            runtime/coro/simulated_poller.cpp
            runtime/coro/test_deadlock.cpp
            runtime/coro/test_exit_wait.cpp
            runtime/coro/test_descriptors.cpp
            runtime/coro/test_lock_order.cpp
            runtime/coro/test_mutex.cpp
            runtime/coro/test_scheduler.cpp
            runtime/coro/test_semaphore_rwlock.cpp
            runtime/coro/test_frame_memory.cpp
            runtime/coro/test_tasks.cpp
            runtime/coro/test_time.cpp
            runtime/coro/test_wait_sources.cpp
            runtime/simulator/test_planted_bugs.cpp
            runtime/simulator/test_replay.cpp
            runtime/simulator/test_simulated_sync.cpp
        LIBRARIES slang_rt_simulated
    )
    target_include_directories(test_concurrency PRIVATE runtime/coro)
    # The benchmark programs keep compiling and give their known output on a small input: a language
    # change that breaks one fails the suite.
    add_test(
        NAME bench_bignum_runs
        COMMAND
            $<TARGET_FILE:slangc> run ${PROJECT_SOURCE_DIR}/benchmarks/kernels/slang/bignum.sl -- 20
    )
    set_tests_properties(
        bench_bignum_runs
        PROPERTIES
            ENVIRONMENT "${SLANG_TEST_ENVIRONMENT}"
            PASS_REGULAR_EXPRESSION
                "bignum terms=20 pi_head=3\\.141592653589793238 harmonic_num_bits=13 mp_mod=383848568"
    )
    add_test(
        NAME bench_region_json_runs
        COMMAND
            $<TARGET_FILE:slangc> run ${PROJECT_SOURCE_DIR}/benchmarks/kernels/slang/region_json.sl
            -- 300 ${CMAKE_CURRENT_BINARY_DIR}/bench_region_json.json
    )
    set_tests_properties(
        bench_region_json_runs
        PROPERTIES
            ENVIRONMENT "${SLANG_TEST_ENVIRONMENT}"
            PASS_REGULAR_EXPRESSION "region_json count=300 acc=[0-9a-f]+"
    )
    add_test(
        NAME bench_coro_runs
        COMMAND
            $<TARGET_FILE:slangc> run --deny-warnings
            ${PROJECT_SOURCE_DIR}/benchmarks/kernels/slang/coro.sl -- 500
    )
    set_tests_properties(
        bench_coro_runs
        PROPERTIES
            ENVIRONMENT "${SLANG_TEST_ENVIRONMENT}"
            LABELS "timing"
            PASS_REGULAR_EXPRESSION
                "coro dispatched=500 tasks=500 checksum=cab45cd96239c8a2 xor=f9d17fce1b21f018"
    )
    add_test(
        NAME bench_pingpong_runs
        COMMAND
            $<TARGET_FILE:slangc> run --deny-warnings
            ${PROJECT_SOURCE_DIR}/benchmarks/kernels/slang/pingpong.sl -- 2000
    )
    set_tests_properties(
        bench_pingpong_runs
        PROPERTIES
            ENVIRONMENT "${SLANG_TEST_ENVIRONMENT}"
            LABELS "timing"
            PASS_REGULAR_EXPRESSION "^2001000\n?$"
    )
    add_test(
        NAME bench_fan_runs
        COMMAND
            $<TARGET_FILE:slangc> run --deny-warnings
            ${PROJECT_SOURCE_DIR}/benchmarks/kernels/slang/fan.sl -- 2000
    )
    set_tests_properties(
        bench_fan_runs
        PROPERTIES
            ENVIRONMENT "${SLANG_TEST_ENVIRONMENT}"
            LABELS "timing"
            PASS_REGULAR_EXPRESSION "^4000000\n?$"
    )
    add_test(
        NAME bench_locks_runs
        COMMAND
            $<TARGET_FILE:slangc> run --deny-warnings
            ${PROJECT_SOURCE_DIR}/benchmarks/kernels/slang/locks.sl -- 2000
    )
    set_tests_properties(
        bench_locks_runs
        PROPERTIES
            ENVIRONMENT "${SLANG_TEST_ENVIRONMENT}"
            LABELS "timing"
            PASS_REGULAR_EXPRESSION "^2000\n?$"
    )
    add_test(
        NAME bench_idle_runs
        COMMAND
            $<TARGET_FILE:slangc> run --deny-warnings
            ${PROJECT_SOURCE_DIR}/benchmarks/kernels/slang/idle.sl -- 500
    )
    set_tests_properties(
        bench_idle_runs
        PROPERTIES
            ENVIRONMENT "${SLANG_TEST_ENVIRONMENT}"
            LABELS "timing"
            PASS_REGULAR_EXPRESSION "^ok\n?$"
    )
    add_test(
        NAME install
        COMMAND
            ${CMAKE_COMMAND} -D BUILD_DIR=${PROJECT_BINARY_DIR} -D CONFIG=$<CONFIG> -P
            ${CMAKE_CURRENT_SOURCE_DIR}/install/check_install.cmake
    )
    find_program(SLANG_ANTLR4 NAMES antlr4 DOC "ANTLR4 tool for checking docs/simple_lang.g4")
    find_program(SLANG_JAVA NAMES java DOC "Java runtime for checking docs/simple_lang.g4")
    find_program(SLANG_JAVAC NAMES javac DOC "Java compiler for checking docs/simple_lang.g4")
    set(SLANG_GRAMMAR_CMD
        python3
        ${PROJECT_SOURCE_DIR}/tests/grammar/check_grammar.py
        --repo
        ${PROJECT_SOURCE_DIR}
    )
    if(SLANG_ANTLR4)
        list(APPEND SLANG_GRAMMAR_CMD "--antlr4=${SLANG_ANTLR4}")
    endif()
    if(SLANG_JAVA)
        list(APPEND SLANG_GRAMMAR_CMD "--java=${SLANG_JAVA}")
    endif()
    if(SLANG_JAVAC)
        list(APPEND SLANG_GRAMMAR_CMD "--javac=${SLANG_JAVAC}")
    endif()
    add_test(NAME docs.grammar COMMAND ${SLANG_GRAMMAR_CMD} WORKING_DIRECTORY ${PROJECT_SOURCE_DIR})
    set_tests_properties(docs.grammar PROPERTIES SKIP_REGULAR_EXPRESSION "^SKIP:")
    slang_add_test(test_process SOURCES support/test_process.cpp LIBRARIES slang_support)
    slang_add_test(test_spelling SOURCES support/test_spelling.cpp LIBRARIES slang_support)
    add_subdirectory(lang)
    target_compile_definitions(test_driver PRIVATE SLANG_SOURCE_STD_DIR="${PROJECT_SOURCE_DIR}/std")
    target_compile_definitions(
        test_runtime_functions
        PRIVATE SLANG_SOURCE_STD_DIR="${PROJECT_SOURCE_DIR}/std"
    )
endif()

if(SIMPLE_LANG_ENABLE_TESTING OR SIMPLE_LANG_ENABLE_FUZZING)
    add_subdirectory(fuzz)
endif()

# Every other test of this directory and the ones below it
function(slang_set_test_environment directory)
    get_property(tests DIRECTORY ${directory} PROPERTY TESTS)
    if(tests)
        set_tests_properties(
            ${tests}
            DIRECTORY ${directory}
            PROPERTIES ENVIRONMENT "${SLANG_TEST_ENVIRONMENT}"
        )
    endif()
    get_property(children DIRECTORY ${directory} PROPERTY SUBDIRECTORIES)
    foreach(child IN LISTS children)
        slang_set_test_environment(${child})
    endforeach()
endfunction()
slang_set_test_environment(${CMAKE_CURRENT_SOURCE_DIR})

if(SIMPLE_LANG_ENABLE_BENCHMARKS)
    add_executable(slang_benchmarks benchmarks/bench_compiler.cpp)
    target_link_libraries(
        slang_benchmarks
        PRIVATE Catch2::Catch2WithMain slang_compiler_options slang_bigint slang_lexer slang_parser
    )
endif()
