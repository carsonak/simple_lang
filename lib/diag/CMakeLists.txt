file(GLOB error_pages CONFIGURE_DEPENDS ${PROJECT_SOURCE_DIR}/docs/errors/[A-Z]*.md)
set(error_pages_inc ${CMAKE_CURRENT_BINARY_DIR}/error_pages.inc)
add_custom_command(
    OUTPUT ${error_pages_inc}
    COMMAND
        ${CMAKE_COMMAND} -DPAGES_DIR=${PROJECT_SOURCE_DIR}/docs/errors -DOUTPUT=${error_pages_inc}
        -P ${PROJECT_SOURCE_DIR}/cmake/embed_error_pages.cmake
    DEPENDS ${error_pages} ${PROJECT_SOURCE_DIR}/cmake/embed_error_pages.cmake
    VERBATIM
)

add_library(slang_diag STATIC ${error_pages_inc} codes.cpp diagnostic.cpp explain.cpp)
target_link_libraries(slang_diag PUBLIC slang_source PRIVATE slang_compiler_options)
target_include_directories(
    slang_diag
    PUBLIC ${PROJECT_SOURCE_DIR}/include
    PRIVATE ${CMAKE_CURRENT_BINARY_DIR}
)
