# Installs into an empty folder and builds a program with what is there, as the README says.
#
#   cmake -D BUILD_DIR=<build folder> -D CONFIG=<configuration> -P check_install.cmake

# A name of its own, so that the same test of another build folder can run beside it.
string(RANDOM LENGTH 12 suffix)
set(place "${BUILD_DIR}/install_check_${suffix}")
set(prefix "${place}/tool chain")

function(run output_var)
    execute_process(
        COMMAND ${CMAKE_COMMAND} -E env --unset=SLANG_STD_PATH --unset=SLANG_LIB_DIR ${ARGN}
        WORKING_DIRECTORY "${place}"
        RESULT_VARIABLE status
        OUTPUT_VARIABLE output
        ERROR_VARIABLE errors
    )
    if(NOT status EQUAL 0)
        file(REMOVE_RECURSE "${place}")
        message(FATAL_ERROR "'${ARGN}' failed with ${status}:\n${output}${errors}")
    endif()
    set(${output_var} "${output}" PARENT_SCOPE)
endfunction()

file(MAKE_DIRECTORY "${place}")
run(ignored
    "${CMAKE_COMMAND}"
    --install
    "${BUILD_DIR}"
    --config
    "${CONFIG}"
    --component
    slangc
    --prefix
    "${prefix}"
)

# A module that only the installed library has: slangc must not take the one of the source tree.
file(
    WRITE "${prefix}/lib/slang/std/installed/installed.sl"
    "pub fun where() -> str { return \"here\"; }\n"
)
file(
    WRITE "${place}/hello.sl"
    [=[
import std.collections;
import std.installed;

fun main() {
    const words = collections.Vec.from(["Hello", "from", installed.where()]);
    println(words);
}
]=]
)
run(ignored
    "${prefix}/bin/slangc"
    build
    hello.sl
    -o
    hello
)
run(greeting "${place}/hello")
file(GLOB_RECURSE tests "${prefix}/*_test.sl")
file(REMOVE_RECURSE "${place}")
if(NOT greeting STREQUAL "[\"Hello\", \"from\", \"here\"]\n")
    message(FATAL_ERROR "the program printed '${greeting}'")
endif()
if(tests)
    message(FATAL_ERROR "tests of the library were installed: ${tests}")
endif()
