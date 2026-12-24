/// @file
/// @brief Implementation of the Unicode checks on names.
#include "unicode.hpp"

#include <algorithm>
#include <array>
#include <span>
#include <vector>

namespace slang::lexer {
namespace {

#include "unicode_ids.inc"

/// @brief Tells whether @p c lies in one of the sorted, closed @p ranges.
/// @param ranges The ranges, sorted by their first character.
/// @param c The character.
/// @return `true` when it does.
bool in_ranges(std::span<const std::array<char32_t, 2>> ranges, char32_t c) noexcept {
  const auto it = std::ranges::upper_bound(ranges, c, {},
                                           [](const std::array<char32_t, 2>& r) { return r[0]; });
  return it != ranges.begin() && c <= (*std::prev(it))[1];
}

/// @brief Decodes a UTF-8 name into its characters.
/// @param name The name; the lexer has already checked its bytes.
/// @return Its characters.
std::vector<char32_t> code_points(std::string_view name) {
  std::vector<char32_t> out;
  for (std::size_t i = 0; i < name.size();) {
    const auto lead = static_cast<unsigned char>(name[i]);
    const std::size_t size = lead < 0x80U ? 1 : lead < 0xE0U ? 2 : lead < 0xF0U ? 3 : 4;
    char32_t c = size == 1 ? lead : lead & (0x7FU >> size);
    for (std::size_t k = 1; k < size && i + k < name.size(); ++k)
      c = (c << 6U) | (static_cast<unsigned char>(name[i + k]) & 0x3FU);
    out.push_back(c);
    i += size;
  }
  return out;
}

/// @brief Encodes one character as UTF-8.
/// @param c The character.
/// @param out Receives its bytes.
void append_utf8(char32_t c, std::string& out) {
  if (c < 0x80U) {
    out += static_cast<char>(c);
  } else if (c < 0x800U) {
    out += static_cast<char>(0xC0U | (c >> 6U));
    out += static_cast<char>(0x80U | (c & 0x3FU));
  } else if (c < 0x10000U) {
    out += static_cast<char>(0xE0U | (c >> 12U));
    out += static_cast<char>(0x80U | ((c >> 6U) & 0x3FU));
    out += static_cast<char>(0x80U | (c & 0x3FU));
  } else {
    out += static_cast<char>(0xF0U | (c >> 18U));
    out += static_cast<char>(0x80U | ((c >> 12U) & 0x3FU));
    out += static_cast<char>(0x80U | ((c >> 6U) & 0x3FU));
    out += static_cast<char>(0x80U | (c & 0x3FU));
  }
}

/// @brief The character NFC makes of @p base followed by @p mark.
/// @param base The first character.
/// @param mark The combining mark after it.
/// @return The joined character, or 0 when NFC keeps them apart.
char32_t joined(char32_t base, char32_t mark) noexcept {
  const auto it = std::ranges::lower_bound(
      kJoining, std::array<char32_t, 2>{base, mark}, {},
      [](const std::array<char32_t, 3>& r) { return std::array<char32_t, 2>{r[0], r[1]}; });
  return it != kJoining.end() && (*it)[0] == base && (*it)[1] == mark ? (*it)[2] : 0;
}

/// @brief The script of a letter.
/// @param c The character.
/// @return An index into kScriptNames; 0 for no particular script.
std::size_t script_of(char32_t c) noexcept {
  if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'))
    return 1; // Latin
  const auto it = std::ranges::upper_bound(kScripts, c, {},
                                           [](const std::array<char32_t, 3>& r) { return r[0]; });
  if (it == kScripts.begin())
    return 0;
  const auto& r = *std::prev(it);
  return c <= r[1] ? r[2] : 0;
}

/// @brief Tells whether letters of two scripts are easily taken for each other. Latin, Greek and
///        Cyrillic share many shapes; Greek beside Latin is common in formulas (`Δt`), so only
///        Cyrillic beside one of the other two counts. Han beside kana, as Japanese writes, is
///        fine.
/// @param a One script.
/// @param b The other.
/// @return `true` for Cyrillic beside Latin or Greek.
bool confusable(std::size_t a, std::size_t b) noexcept {
  constexpr std::size_t kLatin = 1;
  constexpr std::size_t kGreek = 2;
  constexpr std::size_t kCyrillic = 3;
  const auto pair = [&](std::size_t x, std::size_t y) {
    return (a == x && b == y) || (a == y && b == x);
  };
  return pair(kCyrillic, kLatin) || pair(kCyrillic, kGreek);
}

} // namespace

CodePoint decode_after(char lead, source::SourceReader& reader, std::size_t offset) {
  const auto b0 = static_cast<unsigned char>(lead);
  std::size_t size = 0;
  char32_t c = 0;
  if ((b0 & 0xE0U) == 0xC0U) {
    size = 2;
    c = b0 & 0x1FU;
  } else if ((b0 & 0xF0U) == 0xE0U) {
    size = 3;
    c = b0 & 0x0FU;
  } else if ((b0 & 0xF8U) == 0xF0U) {
    size = 4;
    c = b0 & 0x07U;
  } else {
    return {};
  }
  for (std::size_t k = 1; k < size; ++k) {
    const auto next = reader.peek(offset + k - 1);
    if (!next || (static_cast<unsigned char>(*next) & 0xC0U) != 0x80U)
      return {};
    c = (c << 6U) | (static_cast<unsigned char>(*next) & 0x3FU);
  }
  return {c, size};
}

bool is_xid_start(char32_t c) noexcept {
  return in_ranges(kIdStart, c);
}

bool is_xid_continue(char32_t c) noexcept {
  return in_ranges(kIdContinue, c);
}

std::optional<std::string> nfc_problem(std::string_view name) {
  const auto chars = code_points(name);
  bool fixable = true;
  bool bad = false;
  std::vector<char32_t> fixed;
  for (const char32_t c : chars) {
    if (in_ranges(kNotNfc, c)) {
      bad = true;
      fixable = false;
      fixed.push_back(c);
      continue;
    }
    if (!fixed.empty()) {
      if (const char32_t j = joined(fixed.back(), c); j != 0) {
        bad = true;
        fixed.back() = j;
        continue;
      }
    }
    fixed.push_back(c);
  }
  if (!bad)
    return std::nullopt;
  std::string out;
  if (fixable)
    for (const char32_t c : fixed)
      append_utf8(c, out);
  return out;
}

std::string mixed_scripts(std::string_view name) {
  std::size_t first = 0;
  for (const char32_t c : code_points(name)) {
    const std::size_t s = script_of(c);
    if (s == 0)
      continue;
    if (first == 0)
      first = s;
    else if (s != first && confusable(first, s))
      return std::string(kScriptNames[first]) + " and " + std::string(kScriptNames[s]);
  }
  return {};
}

LookAlike look_alike(char32_t c) noexcept {
  switch (c) {
  case U'\u201C':
  case U'\u201D':
  case U'\u201E':
  case U'\u00AB':
  case U'\u00BB':
    return {.hint = "write '\"' around a text"};
  case U'\u2018':
  case U'\u2019':
    return {.hint = "write '\\'' around a character"};
  case U'\u2212':
  case U'\u2013':
  case U'\u2014':
    return {.hint = "write '-' for minus"};
  case U'\u00D7':
    return {.hint = "write '*' to multiply"};
  case U'\u2260':
    return {.hint = "write '!='"};
  case U'\u2264':
    return {.hint = "write '<='"};
  case U'\u2265':
    return {.hint = "write '>='"};
  case U'\u00A0':
  case U'\u202F':
  case U'\u3000':
    return {.is_visible = false, .hint = "it looks like a space; write one instead"};
  default:
    break;
  }
  const bool is_control = c < 0x20 || (c >= 0x7F && c < 0xA0);
  const bool is_hidden = c == 0xAD || (c >= 0x2000 && c <= 0x200F) ||
                         (c >= 0x2028 && c <= 0x202E) || (c >= 0x205F && c <= 0x206F) ||
                         c == 0xFEFF;
  if (is_control || is_hidden)
    return {.is_visible = false, .hint = "delete it; if you cannot find it, write the line again"};
  return {};
}

std::string_view unicode_version() noexcept {
  return kUnicodeVersion;
}

} // namespace slang::lexer
