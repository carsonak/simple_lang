/// @file
/// @brief Implementation of the questions about syntax.

#include "syntax_queries.hpp"

#include <algorithm>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <variant>

namespace slang::sema {

bool is_raw_ptr_name(const ast::TypeNode* node)
{
    const auto* named =
        node != nullptr ? std::get_if<ast::NamedType>(&node->kind) : nullptr;
    return named != nullptr && named->path.size() == 1 &&
           named->path[0] == "RawPtr" && named->generic_args.empty();
}

std::string module_prefix_of(std::string_view canonical)
{
    const auto dot = canonical.rfind('.');
    return dot == std::string_view::npos
               ? std::string{}
               : std::string(canonical.substr(0, dot));
}

std::optional<Bound::Kind> builtin_bound(std::string_view name)
{
    if (name.starts_with("std.core."))
        name.remove_prefix(std::string_view("std.core.").size());
    if (name == "Numeric")
        return Bound::Numeric;
    if (name == "Ord")
        return Bound::Ord;
    if (name == "Eq")
        return Bound::Eq;
    if (name == "Hash")
        return Bound::Hash;
    if (name == "Copy")
        return Bound::Copy;
    return std::nullopt;
}

bool is_builtin_type_name(std::string_view name)
{
    return name == "Task" || name == "Chan" || name == "String" ||
           name == "RawPtr" || name == "Union" ||
           hir::TypeTable().resolve_builtin(name).has_value();
}

bool is_number_literal(const ast::Expr* e)
{
    if (const auto* u = std::get_if<ast::UnaryExpr>(&e->kind);
        u != nullptr && u->op == ast::UnaryOp::Neg)
        e = u->operand;
    return std::holds_alternative<ast::IntLitExpr>(e->kind) ||
           std::holds_alternative<ast::FloatLitExpr>(e->kind);
}

bool mentions_generic(const ast::TypeNode* node,
                      const std::set<std::string_view>& names)
{
    if (node == nullptr)
        return false;
    const auto any = [&names](const auto& nodes) {
        return std::ranges::any_of(nodes, [&names](const ast::TypeNode* n) {
            return mentions_generic(n, names);
        });
    };
    if (const auto* nt = std::get_if<ast::NamedType>(&node->kind)) {
        return (nt->path.size() == 1 && names.contains(nt->path[0])) ||
               any(nt->generic_args);
    }
    if (const auto* pt = std::get_if<ast::PointerType>(&node->kind))
        return mentions_generic(pt->pointee, names);
    if (const auto* st = std::get_if<ast::SliceType>(&node->kind))
        return mentions_generic(st->elem, names);
    if (const auto* at = std::get_if<ast::ArrayType>(&node->kind))
        return mentions_generic(at->elem, names);
    if (const auto* ft = std::get_if<ast::FunType>(&node->kind))
        return any(ft->params) || mentions_generic(ft->ret, names);
    if (const auto* tt = std::get_if<ast::TupleType>(&node->kind))
        return any(tt->elems);
    return false;
}

} // namespace slang::sema
