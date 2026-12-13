add_library(reader STATIC reader.c)
target_link_libraries(reader PRIVATE String_type slang_compiler_options)

find_path(READLINE_INCLUDE_DIR readline/readline.h)
find_library(READLINE_LIBRARY readline)
if(READLINE_INCLUDE_DIR AND READLINE_LIBRARY)
    target_include_directories(reader PRIVATE "${READLINE_INCLUDE_DIR}")
    target_link_libraries(reader PRIVATE "${READLINE_LIBRARY}")
endif()

target_include_directories(
    reader
    PUBLIC ${CMAKE_CURRENT_LIST_DIR}
)
