# Fails when a source file has more lines than one can comfortably read.
# Run by CTest: cmake -DSOURCE_DIR=<repository> -P check_file_sizes.cmake
# There is no list of exceptions: split the file by subject instead.

set(max_lines 1000)

set(patterns "")
foreach(dir IN ITEMS benchmarks cmake include lib scripts std tests tools)
    foreach(ext IN ITEMS cmake cpp h hpp py sh sl)
        list(APPEND patterns "${SOURCE_DIR}/${dir}/*.${ext}")
    endforeach()
endforeach()
file(GLOB_RECURSE files RELATIVE "${SOURCE_DIR}" ${patterns})
# Inputs of tests, not code
list(FILTER files EXCLUDE REGEX "^tests/data/")

list(LENGTH files count)
if(count EQUAL 0)
    message(FATAL_ERROR "No source files below '${SOURCE_DIR}'")
endif()

set(too_long "")
foreach(file IN LISTS files)
    file(READ "${SOURCE_DIR}/${file}" content)
    string(REGEX REPLACE "[^\n]+" "" newlines "${content}")
    string(LENGTH "${newlines}" lines)
    if(lines GREATER max_lines)
        string(APPEND too_long "\n  ${file}: ${lines} lines")
    endif()
endforeach()
if(too_long)
    message(FATAL_ERROR "Files over ${max_lines} lines:${too_long}")
endif()
message(STATUS "${count} files, none over ${max_lines} lines")
