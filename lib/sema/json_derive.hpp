/// @file
/// @brief Expands `derive_to_json(writer, value)` into calls on a JSON writer.

#ifndef SLANG_SEMA_JSON_DERIVE_HPP
#define SLANG_SEMA_JSON_DERIVE_HPP

#include <functional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "slang/ast/arena.hpp"
#include "slang/ast/fwd.hpp"
#include "slang/hir/module.hpp"

namespace slang::sema {

/// @brief What the expansion needs to know about the types of the module.
struct JsonDeriveQueries {
    /// Generic declaration an instantiated type came from, or empty.
    std::function<std::string_view(hir::TypeId)> generic_base;
    /// First type argument of an instantiated type.
    std::function<hir::TypeId(hir::TypeId)> first_arg;
    /// Whether the named type has a `to_json` method.
    std::function<bool(std::string_view)> has_to_json;
};

/// @brief Result of expanding one value.
struct JsonDerivation {
    /// Block to lower in place of the call; null when the type has no JSON form.
    const ast::Expr* code = nullptr;
    /// Names that @ref code uses for types that have no source spelling.
    std::vector<std::pair<std::string, hir::TypeId>> type_names;
};

/// @brief Builds the code that writes a value of a known type as JSON.
///
/// Only one level is expanded: members go through the writer's generic `write`
/// and `field` methods, whose instances expand the next level. Recursive types
/// therefore end in a recursive call instead of an infinite expansion.
/// @param arena Arena that owns the new nodes.
/// @param mod Module holding the type.
/// @param queries Lookups into the analyzer.
/// @param writer Expression naming the `*mut JsonWriter`.
/// @param value Expression naming the value or a pointer to it.
/// @param type Type of @p value.
/// @param span Span given to all new nodes.
/// @return Expansion; the caller reports a missing one.
JsonDerivation derive_json(ast::BumpArena& arena, const hir::HirModule& mod,
                           const JsonDeriveQueries& queries,
                           const ast::Expr* writer, const ast::Expr* value,
                           hir::TypeId type, source::SourceSpan span);

} // namespace slang::sema

#endif // SLANG_SEMA_JSON_DERIVE_HPP
