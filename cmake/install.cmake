include_guard(GLOBAL)

# What `cmake --install <build folder> --prefix <folder>` copies. slangc finds the rest from where it
# is itself, so the folder can be moved:
#
#   bin/slangc
#   lib/slang/std/          the standard library, as source
#   lib/slang/libslang_*.a  what programs are linked with

# libLLVM is found where it was when slangc was built.
set_target_properties(slangc PROPERTIES INSTALL_RPATH_USE_LINK_PATH TRUE)
install(TARGETS slangc RUNTIME DESTINATION bin COMPONENT slangc)

install(TARGETS slang_rt slang_bigint ARCHIVE DESTINATION lib/slang COMPONENT slangc)
foreach(runtime IN ITEMS slang_rt_asan slang_rt_tsan)
    if(TARGET ${runtime})
        install(TARGETS ${runtime} ARCHIVE DESTINATION lib/slang COMPONENT slangc OPTIONAL)
    endif()
endforeach()

install(
    DIRECTORY "${PROJECT_SOURCE_DIR}/std"
    DESTINATION lib/slang
    COMPONENT slangc
    FILES_MATCHING
    PATTERN "*.sl"
    PATTERN "*_test.sl" EXCLUDE
)
