/// @file
/// @brief Turns the names of symbols back into those of the source.

#include "symbol_names.hpp"

#include <cstddef>

namespace slang::rt {

namespace {

/// @brief Decodes the `_xx` escapes of a type argument.
/// @param text Escaped text.
/// @return The source spelling.
std::string unescape(std::string_view text) {
  std::string out;
  const auto hex = [](char c) -> int {
    if (c >= '0' && c <= '9')
      return c - '0';
    if (c >= 'a' && c <= 'f')
      return c - 'a' + 10;
    return -1;
  };
  for (std::size_t i = 0; i < text.size(); ++i) {
    if (text[i] == '_' && i + 2 < text.size() && hex(text[i + 1]) >= 0 && hex(text[i + 2]) >= 0) {
      out.push_back(static_cast<char>(hex(text[i + 1]) * 16 + hex(text[i + 2])));
      i += 2;
    } else {
      out.push_back(text[i]);
    }
  }
  return out;
}

} // namespace

std::string source_name(std::string_view symbol) {
  // Strip LLVM coroutine split/helper suffixes (`$coro.resume`, `$coro`, `.loop_helper`).
  for (const std::string_view suffix : {".resume", ".destroy", ".cleanup", ".loop_helper"}) {
    if (symbol.ends_with(suffix))
      symbol.remove_suffix(suffix.size());
  }
  if (const std::size_t coro_pos = symbol.find("$coro"); coro_pos != std::string_view::npos) {
    symbol = symbol.substr(0, coro_pos);
  }
  if (symbol.starts_with("_."))
    symbol.remove_prefix(2);
  if (symbol == "__slang_main") // The program's `main`, beside the C entry.
    return "main";
  std::string out;
  std::size_t start = 0;
  while (start <= symbol.size()) {
    std::size_t dot = symbol.find('.', start);
    if (dot == std::string_view::npos)
      dot = symbol.size();
    const std::string_view part = symbol.substr(start, dot - start);
    if (!out.empty() || start > 0)
      out.push_back('.');
    // Type arguments follow the first `__` that is not at the start.
    const std::size_t args = part.find("__", 1);
    if (args == std::string_view::npos || part.starts_with("__")) {
      out += part;
    } else {
      out += part.substr(0, args);
      out += "![";
      std::size_t a = args + 2;
      bool first = true;
      while (a <= part.size()) {
        std::size_t next = part.find("__", a);
        if (next == std::string_view::npos)
          next = part.size();
        if (!first)
          out += ", ";
        out += unescape(part.substr(a, next - a));
        first = false;
        a = next + 2;
      }
      out += "]";
    }
    start = dot + 1;
  }
  return out;
}

bool is_runtime_symbol(std::string_view name) {
  return name.starts_with("slang_rt_") || name.starts_with("_Z") || name.starts_with("_Unwind") ||
         name.starts_with("__libc") || name == "abort";
}

} // namespace slang::rt
