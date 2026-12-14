add_library(slang_module STATIC manifest.cpp lockfile.cpp module_graph.cpp slmod_io.cpp)

target_include_directories(
    slang_module PUBLIC "${PROJECT_SOURCE_DIR}/include"
)

target_link_libraries(
    slang_module
    PUBLIC slang_hir slang_support
    PRIVATE slang_compiler_options
)
