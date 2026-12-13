add_executable(slangc main.cpp)
target_link_libraries(slangc PRIVATE slang_driver slang_compiler_options)
