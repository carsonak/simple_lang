# Writes the pages of docs/errors as the entries of a C++ array, so `slangc explain`
# can print them without the repository.
# cmake -DPAGES_DIR=<docs/errors> -DOUTPUT=<file> -P embed_error_pages.cmake

# The names of codes start with a capital; index.md lists them.
file(GLOB pages "${PAGES_DIR}/[A-Z]*.md")
list(SORT pages)
set(content "// Made from docs/errors by embed_error_pages.cmake\n")
foreach(page IN LISTS pages)
    get_filename_component(code "${page}" NAME_WE)
    file(READ "${page}" text)
    string(APPEND content "ErrorPage{Code::${code}, R\"slang_page(${text})slang_page\"},\n")
endforeach()
file(WRITE "${OUTPUT}" "${content}")
