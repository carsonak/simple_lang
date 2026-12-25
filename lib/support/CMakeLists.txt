add_library(
    slang_support
    STATIC
    format.cpp
    logger.cpp
    process.cpp
    spelling.cpp
    target_features.cpp
    utf8.cpp
)
target_link_libraries(slang_support PRIVATE slang_compiler_options)
target_include_directories(slang_support PUBLIC ${PROJECT_SOURCE_DIR}/include)
