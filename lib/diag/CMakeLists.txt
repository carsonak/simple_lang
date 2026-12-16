add_library(slang_diag STATIC codes.cpp diagnostic.cpp)
target_link_libraries(slang_diag PUBLIC slang_source PRIVATE slang_compiler_options)
target_include_directories(
    slang_diag PUBLIC ${PROJECT_SOURCE_DIR}/include
)
