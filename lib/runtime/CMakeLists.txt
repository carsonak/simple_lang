add_library(
    slang_rt STATIC
    rt_panic.cpp
    rt_string.cpp
    rt_bigint.cpp
    rt_region.cpp
    rt_shared.cpp
    rt_coro.cpp
    rt_channel.cpp
    rt_profile.cpp
    rt_os.cpp
    rt_net_poll.cpp
    rt_sync.cpp
)

target_include_directories(
    slang_rt PUBLIC "${PROJECT_SOURCE_DIR}/include"
)

target_link_libraries(
    slang_rt
    PUBLIC slang_bigint
    PRIVATE slang_compiler_options
)

# Linked into compiled programs too, which must not depend on LTO of this build
set_target_properties(slang_rt PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)
