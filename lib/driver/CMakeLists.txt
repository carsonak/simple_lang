add_library(slang_driver STATIC driver.cpp)
target_link_libraries(
    slang_driver
    PUBLIC slang_lexer slang_source slang_diag slang_support
    PRIVATE slang_compiler_options
)
target_include_directories(slang_driver PUBLIC ${PROJECT_SOURCE_DIR}/include)
