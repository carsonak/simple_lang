add_library(slang_source STATIC source_buffer.cpp source_reader.cpp)
target_link_libraries(slang_source PRIVATE slang_compiler_options)
target_include_directories(
    slang_source PUBLIC ${PROJECT_SOURCE_DIR}/include
)
