/// @file
/// @brief Tells whether typed text is complete.

#include "slang/driver/repl.hpp"

namespace slang::driver {

bool ReplSession::is_input_complete(std::string_view src) noexcept {
  int brace_depth = 0;
  int paren_depth = 0;
  int bracket_depth = 0;
  int block_comment_depth = 0;
  bool in_line_comment = false;
  bool in_string = false;
  bool in_char = false;

  for (std::size_t i = 0; i < src.size(); ++i) {
    const char c = src[i];
    if (in_line_comment) {
      if (c == '\n')
        in_line_comment = false;
      continue;
    }
    if (block_comment_depth > 0) {
      if (c == '/' && i + 1 < src.size() && src[i + 1] == '*') {
        ++block_comment_depth;
        ++i;
      } else if (c == '*' && i + 1 < src.size() && src[i + 1] == '/') {
        --block_comment_depth;
        ++i;
      }
      continue;
    }
    if (in_string) {
      if (c == '\\') {
        ++i;
        continue;
      }
      if (c == '"')
        in_string = false;
      continue;
    }
    if (in_char) {
      if (c == '\\') {
        ++i;
        continue;
      }
      if (c == '\'')
        in_char = false;
      continue;
    }

    if (c == '/' && i + 1 < src.size()) {
      if (src[i + 1] == '/') {
        in_line_comment = true;
        ++i;
        continue;
      }
      if (src[i + 1] == '*') {
        ++block_comment_depth;
        ++i;
        continue;
      }
    }
    if (c == '"') {
      in_string = true;
      continue;
    }
    if (c == '\'') {
      in_char = true;
      continue;
    }
    if (c == '{')
      ++brace_depth;
    else if (c == '}')
      --brace_depth;
    else if (c == '(')
      ++paren_depth;
    else if (c == ')')
      --paren_depth;
    else if (c == '[')
      ++bracket_depth;
    else if (c == ']')
      --bracket_depth;
  }

  return block_comment_depth == 0 && !in_string && !in_char && brace_depth <= 0 &&
         paren_depth <= 0 && bracket_depth <= 0;
}

} // namespace slang::driver
