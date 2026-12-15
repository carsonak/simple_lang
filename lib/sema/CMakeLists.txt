add_library(slang_sema STATIC sema.cpp ownership.cpp borrow_check.cpp json_derive.cpp type_check.cpp)

target_include_directories(
    slang_sema PUBLIC "${PROJECT_SOURCE_DIR}/include"
)

target_link_libraries(
    slang_sema
    PUBLIC slang_ast slang_hir slang_diag slang_support
    PRIVATE slang_compiler_options
)
