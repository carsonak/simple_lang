# Tests check_file_sizes.cmake on two made-up trees: 701 lines of code fail, and 700
# lines of code with as many comments and blank lines pass.
# Run by CTest: cmake -DSOURCE_DIR=<repository> -DWORK_DIR=<dir> -P test_file_sizes.cmake

function(write_tree dir code_lines)
    file(REMOVE_RECURSE "${dir}")
    set(text "/// @file\n/* A block\n   of comment. */\n")
    foreach(i RANGE 1 ${code_lines})
        string(APPEND text "int v${i} = ${i}; // and a comment\n\n// a comment line\n")
    endforeach()
    file(WRITE "${dir}/lib/sample.cpp" "${text}")
endfunction()

function(check dir expect_ok)
    execute_process(
        COMMAND "${CMAKE_COMMAND}" -DSOURCE_DIR=${dir}
                -P "${SOURCE_DIR}/cmake/check_file_sizes.cmake"
        RESULT_VARIABLE status OUTPUT_QUIET ERROR_QUIET)
    if(expect_ok AND NOT status EQUAL 0)
        message(FATAL_ERROR "${dir}: rejected, but has 700 lines of code")
    elseif(NOT expect_ok AND status EQUAL 0)
        message(FATAL_ERROR "${dir}: accepted, but has 701 lines of code")
    endif()
endfunction()

get_filename_component(WORK_DIR "${WORK_DIR}" ABSOLUTE)
write_tree("${WORK_DIR}/at_limit" 700)
write_tree("${WORK_DIR}/over_limit" 701)
check("${WORK_DIR}/at_limit" TRUE)
check("${WORK_DIR}/over_limit" FALSE)
message(STATUS "the file size check counts lines of code only")
