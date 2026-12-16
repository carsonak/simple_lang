include_guard(GLOBAL)

# Limits Ninja's parallel jobs to what fits in memory. Ninja's own -j can lower
# these limits but not raise them.

# Highest memory of one job, measured in Debug builds. Compiling takes up to
# 440 MiB with Clang. GCC takes about 630 MiB, and 960 MiB for two files, partly
# the precompiled header that all jobs share.
set(_slang_compile_mb 768)
set(_slang_link_mb 1024)
# Left for the system and everything else that runs
set(_slang_reserve_mb 1024)

# slang_memory_limit(<out-var>)
# Memory that this process may use, in MiB: all of the machine's, or the limit
# of its control group (containers, systemd) when that is lower.
function(slang_memory_limit out_var)
    cmake_host_system_information(RESULT limit QUERY TOTAL_PHYSICAL_MEMORY)
    if(EXISTS /proc/self/cgroup)
        file(STRINGS /proc/self/cgroup entry REGEX "^0::/" LIMIT_COUNT 1)
        string(REGEX REPLACE "^0::" "" group "${entry}")
        # A limit on any parent applies too
        while(NOT group STREQUAL "")
            string(REGEX REPLACE "/+$" "" group "${group}")
            set(file "/sys/fs/cgroup${group}/memory.max")
            if(EXISTS "${file}")
                file(STRINGS "${file}" bytes LIMIT_COUNT 1)
                if(bytes MATCHES "^[0-9]+$")
                    math(EXPR mb "${bytes} / 1048576")
                    if(mb LESS limit)
                        set(limit ${mb})
                    endif()
                endif()
            endif()
            string(REGEX REPLACE "/?[^/]*$" "" group "${group}")
        endwhile()
    endif()
    set(${out_var} "${limit}" PARENT_SCOPE)
endfunction()

# slang_jobs(<out-var> <MiB per job>)
function(slang_jobs out_var per_job)
    cmake_host_system_information(RESULT cores QUERY NUMBER_OF_LOGICAL_CORES)
    slang_memory_limit(memory)
    math(EXPR jobs "(${memory} - ${_slang_reserve_mb}) / ${per_job}")
    if(jobs GREATER cores)
        set(jobs ${cores})
    endif()
    if(jobs LESS 1)
        set(jobs 1)
    endif()
    set(${out_var} ${jobs} PARENT_SCOPE)
endfunction()

if(CMAKE_GENERATOR MATCHES "Ninja" AND NOT DEFINED CMAKE_JOB_POOLS)
    slang_jobs(_slang_compile_jobs ${_slang_compile_mb})
    slang_jobs(_slang_link_jobs ${_slang_link_mb})
    set(CMAKE_JOB_POOLS "compile=${_slang_compile_jobs};link=${_slang_link_jobs}")
    set(CMAKE_JOB_POOL_COMPILE compile)
    set(CMAKE_JOB_POOL_LINK link)
    message(STATUS "Parallel jobs: ${_slang_compile_jobs} compile, ${_slang_link_jobs} link")
endif()
