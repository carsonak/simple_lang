/// @file
/// @brief Table of every diagnostic and trap code.

#include "slang/diag/codes.hpp"

#include <algorithm>
#include <array>
#include <cstddef>

namespace slang::diag {

namespace {

/// Indexed by the value of the code.
constexpr std::array kCodes{
// Doxygen cannot read the list; docs/errors/ describes each code.
/// @cond
#define SLANG_CODE(code, kind, title) CodeInfo{Code::code, #code, CodeKind::kind, title},
#include "slang/diag/codes.def"
#undef SLANG_CODE
    /// @endcond
};
static_assert(kCodes.size() <= 256, "Code needs a wider underlying type");

} // namespace

std::span<const CodeInfo> all_codes() noexcept {
  return kCodes;
}

const CodeInfo& info(Code code) noexcept {
  return kCodes[static_cast<std::size_t>(code)];
}

std::string_view to_string(Code code) noexcept {
  return info(code).name;
}

bool is_unused_code(Code code) noexcept {
  return code == Code::W0001 || code == Code::W0002 || code == Code::W0006 || code == Code::W0007 ||
         code == Code::W0008;
}

std::optional<Code> find_code(std::string_view name) noexcept {
  const auto it = std::ranges::find(kCodes, name, &CodeInfo::name);
  if (it == kCodes.end())
    return std::nullopt;
  return it->code;
}

} // namespace slang::diag
