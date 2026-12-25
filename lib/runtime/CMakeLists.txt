set(sources
    aligned_memory.cpp
    rt_panic.cpp
    rt_format.cpp
    rt_output.cpp
    rt_bigint.cpp
    rt_region.cpp
    rt_shared.cpp
    rt_stack.cpp
    rt_profile.cpp
    rt_os.cpp
    program_start.cpp
    rt_arguments.cpp
    rt_built_with.cpp
    rt_cpu_features.cpp
    rt_memory.cpp
    rt_text.cpp
    rt_net.cpp
    rt_test.cpp
    rt_trace.cpp
    coro/call_places.cpp
    coro/channel.cpp
    coro/coroutine_memory.cpp
    coro/deadlock.cpp
    coro/descriptor.cpp
    coro/detached_tasks.cpp
    coro/epoll_poller.cpp
    coro/exit_wait.cpp
    coro/frame_memory.cpp
    coro/io_abi.cpp
    coro/io_handle.cpp
    coro/lock_order.cpp
    coro/monitor.cpp
    coro/mutex.cpp
    coro/outside_events.cpp
    coro/program.cpp
    coro/posix_io.cpp
    coro/posix_process.cpp
    coro/process_abi.cpp
    coro/process_threads.cpp
    coro/program_settings.cpp
    coro/race_view.cpp
    coro/ready_queue.cpp
    coro/real_sync.cpp
    coro/running_calls.cpp
    coro/runtime_abi.cpp
    coro/rw_lock.cpp
    coro/scheduler.cpp
    coro/select.cpp
    coro/semaphore.cpp
    coro/sleep.cpp
    coro/task.cpp
    coro/task_fiber.cpp
    coro/task_join.cpp
    coro/timer_heap.cpp
    coro/turn_hooks.cpp
    coro/usable_cores.cpp
    coro/wait_group.cpp
    coro/worker.cpp
    coro/worker_pool.cpp
    trace/elf_image.cpp
    trace/line_table.cpp
    trace/program_symbols.cpp
    trace/symbol_names.cpp
)
add_library(slang_rt STATIC ${sources})

target_include_directories(slang_rt PUBLIC "${PROJECT_SOURCE_DIR}/include")

target_link_libraries(slang_rt PUBLIC slang_bigint PRIVATE slang_compiler_options)

# Linked into compiled programs too, which must not depend on LTO of this build
set_target_properties(slang_rt PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)
# tests/runtime/simulator/CMakeLists.txt says what this prevents
set_target_properties(slang_rt PROPERTIES INTERFACE_SLANG_SYNC_LAYER real)
set_target_properties(slang_rt PROPERTIES COMPATIBLE_INTERFACE_STRING SLANG_SYNC_LAYER)

# slang_add_runtime_variant(<target>)
#
# Declares the runtime and its big numbers once more, in one archive. What makes it different is up
# to the caller.
function(slang_add_runtime_variant name)
    get_target_property(bigint_sources slang_bigint SOURCES)
    list(TRANSFORM bigint_sources PREPEND ${PROJECT_SOURCE_DIR}/lib/bigint/)
    list(TRANSFORM sources PREPEND ${PROJECT_SOURCE_DIR}/lib/runtime/)
    add_library(${name} STATIC EXCLUDE_FROM_ALL ${sources} ${bigint_sources})
    target_include_directories(${name} PUBLIC ${PROJECT_SOURCE_DIR}/include)
    set_target_properties(${name} PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)
endfunction()

# slang_add_sanitized_runtime(<target> <sanitizer>)
#
# Builds the runtime and its big numbers once more, in one archive, for programs made with `slangc
# build --asan` or `--race`. Without the sanitizer's library there is no archive, and slangc says
# so.
function(slang_add_sanitized_runtime name sanitizer)
    slang_supported_sanitizers(supported ${sanitizer})
    if(NOT supported)
        message(STATUS "No ${name}: -fsanitize=${sanitizer} does not work here")
        return()
    endif()
    slang_add_runtime_variant(${name})
    target_link_libraries(${name} PRIVATE slang_base_options)
    target_compile_definitions(${name} PRIVATE SLANG_SANITIZED_RUNTIME)
    # Line numbers and frame pointers make the reports readable
    target_compile_options(${name} PRIVATE -fsanitize=${sanitizer} -g1 -O1 -fno-omit-frame-pointer)
    add_dependencies(slang_rt ${name})
endfunction()

slang_add_sanitized_runtime(slang_rt_asan address)
if(TARGET slang_rt_asan)
    target_compile_definitions(
        slang_rt_asan
        PRIVATE SLANG_REGION_BLOCKS_ON_HEAP=1 SLANG_RT_BUILT_WITH=slang_rt_built_with_asan
    )
endif()
slang_add_sanitized_runtime(slang_rt_tsan thread)
if(TARGET slang_rt_tsan)
    target_compile_definitions(
        slang_rt_tsan
        PRIVATE
            SLANG_RT_RACE_DETECTOR=1
            SLANG_REGION_BLOCKS_ON_HEAP=1
            SLANG_RT_BUILT_WITH=slang_rt_built_with_race
    )
endif()

# As on systems whose malloc aligns to 8 bytes, such as 32-bit ARM. Only a test uses it.
slang_add_runtime_variant(slang_rt_malloc8)
target_link_libraries(slang_rt_malloc8 PRIVATE slang_compiler_options)
target_compile_definitions(slang_rt_malloc8 PUBLIC SLANG_MALLOC_ALIGN=8)
