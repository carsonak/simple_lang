/// @file
/// @brief AST match pattern node definitions.

#ifndef SLANG_AST_PATTERNS_HPP
#define SLANG_AST_PATTERNS_HPP

#include <cstdint>
#include <span>
#include <string_view>
#include <variant>

#include "slang/ast/fwd.hpp"
#include "slang/bigint/bigint.hpp"
#include "slang/source/source_buffer.hpp"

namespace slang::ast {

/// @brief Wildcard pattern (`_`).
struct WildcardPattern {};

/// @brief Integer literal pattern (`42`, `0xFF`).
struct IntPattern {
    std::string_view raw; ///< Raw numeric literal text.
    BigInt value;         ///< Parsed arbitrary-precision value.
};

/// @brief Character literal pattern (`'a'`).
struct CharPattern {
    std::uint32_t codepoint = 0; ///< Unicode scalar code point.
    std::string_view utf8;       ///< UTF-8 encoded scalar bytes.
};

/// @brief String literal pattern (`"ok"`).
struct StringPattern {
    std::string_view value; ///< Decoded string payload.
};

/// @brief Boolean literal pattern (`true` / `false`).
struct BoolPattern {
    bool value = false; ///< Boolean value.
};

/// @brief Identifier binding or enum variant destructuring pattern (`Option.Some(x)`).
struct PathPattern {
    std::span<std::string_view> path;      ///< 1 or 2 path segments (`name` or `Enum.Variant`).
    std::span<const Pattern*> subpatterns; ///< Optional payload sub-patterns.
    bool has_parens = false;               ///< Distinguishes `Foo()` from bare `Foo`.
};

/// @brief Type-narrowing binding pattern (`x: Type` or `x: Enum.Variant`).
struct TypePattern {
    std::string_view binding;        ///< Bound variable identifier.
    const TypeNode* type = nullptr;  ///< Target type or `Enum.Variant` path.
};

/// @brief Variant wrapper for all `match` arm patterns.
struct Pattern {
    /// @brief Variant type enumerating all match pattern kinds.
    using Kind = std::variant<WildcardPattern, IntPattern, CharPattern,
                              StringPattern, BoolPattern, PathPattern,
                              TypePattern>;

    source::SourceSpan span; ///< Source span covering this pattern.
    Kind kind;               ///< Concrete pattern variant.
};

} // namespace slang::ast

#endif // SLANG_AST_PATTERNS_HPP
