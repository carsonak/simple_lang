# Programs that say in comments what must happen, and the runner that checks them
find_program(
    SLANG_FILECHECK
    NAMES FileCheck-${LLVM_VERSION_MAJOR} FileCheck
    HINTS ${LLVM_TOOLS_BINARY_DIR}
    DOC "Checks the LLVM IR of tests/lang/**.ir.sl"
)

add_library(
    slang_lang_test
    STATIC
    runner/batch_worker.cpp
    runner/book.cpp
    runner/consistency.cpp
    runner/examples.cpp
    runner/matrix.cpp
    runner/read_test.cpp
    runner/run_test.cpp
    runner/text.cpp
)
target_include_directories(slang_lang_test PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/runner)
target_link_libraries(
    slang_lang_test
    PUBLIC slang_support slang_diag
    PRIVATE slang_compiler_options
)
target_compile_definitions(
    slang_lang_test
    PUBLIC
        SLANG_TEST_SLANGC="$<TARGET_FILE:slangc>"
        SLANG_TEST_FILECHECK="${SLANG_FILECHECK}"
        SLANG_TEST_SOURCE_DIR="${PROJECT_SOURCE_DIR}"
)

add_executable(slang_lang_tests runner.cpp)
target_link_libraries(
    slang_lang_tests
    PRIVATE slang_lang_test slang_compiler_options slang_sanitizer_options
)
add_dependencies(slang_lang_tests slangc)

slang_add_test(
    test_lang_runner
    SOURCES
        runner/test_lang_test.cpp
        runner/test_matrix.cpp
        runner/test_consistency.cpp
        runner/test_book.cpp
    LIBRARIES slang_lang_test
)
add_dependencies(test_lang_runner slangc)

# One test for each directory. Give each half the cores (at least 1) so two can run side by side
# under CTest instead of waiting for all other tests to finish.
cmake_host_system_information(RESULT cores QUERY NUMBER_OF_LOGICAL_CORES)
math(EXPR half_cores "${cores} / 2")
if(half_cores LESS 1)
    set(half_cores 1)
endif()
file(GLOB entries LIST_DIRECTORIES true CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/*)
foreach(entry IN LISTS entries)
    get_filename_component(name ${entry} NAME)
    if(IS_DIRECTORY ${entry} AND NOT name STREQUAL "runner")
        add_test(
            NAME lang.${name}
            COMMAND slang_lang_tests -j${half_cores} tests/lang/${name}
            WORKING_DIRECTORY ${PROJECT_SOURCE_DIR}
        )
        set_tests_properties(lang.${name} PROPERTIES PROCESSORS ${half_cores})
    endif()
endforeach()
set_tests_properties(lang.coroutines PROPERTIES LABELS timing)

# The tests of std, in its own files; std has no warnings either
add_test(
    NAME std.tests
    COMMAND slangc test --deny-warnings --jobs ${half_cores} std
    WORKING_DIRECTORY ${PROJECT_SOURCE_DIR}
)
set_tests_properties(std.tests PROPERTIES PROCESSORS ${half_cores} LABELS timing)

# Some mistakes only show in optimised code.
add_test(
    NAME std.tests.optimised
    COMMAND slangc test --deny-warnings -O3 --jobs ${half_cores} std
    WORKING_DIRECTORY ${PROJECT_SOURCE_DIR}
)
set_tests_properties(std.tests.optimised PROPERTIES PROCESSORS ${half_cores} LABELS timing)

# The examples in the documents, such as the page of every error, and in the comments of std,
# sharded 4 ways so all cores stay busy from second 0.
foreach(shard RANGE 0 3)
    add_test(
        NAME docs.examples.${shard}
        COMMAND slang_lang_tests -j1 --shard=${shard}/4 --examples docs std README.md
        WORKING_DIRECTORY ${PROJECT_SOURCE_DIR}
    )
    set_tests_properties(docs.examples.${shard} PROPERTIES PROCESSORS 1 COST 200)
endforeach()
