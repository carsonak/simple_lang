/// @file
/// @brief Implementation of the questions about syntax.

#include "syntax_queries.hpp"
#include "slang/support/format.hpp"

#include <algorithm>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <variant>

namespace slang::sema {

std::string module_prefix_of(std::string_view canonical)
{
    const auto dot = canonical.rfind('.');
    return dot == std::string_view::npos
               ? std::string{}
               : std::string(canonical.substr(0, dot));
}

bool has_mark(std::span<const ast::Attribute> marks, std::string_view name)
{
    return std::ranges::contains(marks, name, &ast::Attribute::name);
}

hir::CoroutineUse coroutine_use(const ast::StructDecl& decl)
{
    const auto mark =
        std::ranges::find(decl.attrs, "coroutines", &ast::Attribute::name);
    if (mark == decl.attrs.end())
        return hir::CoroutineUse::ByFields;
    return mark->arg == "one" ? hir::CoroutineUse::One : hir::CoroutineUse::Any;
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
    if (name == "Word")
        return Bound::Word;
    return std::nullopt;
}

bool is_builtin_type_name(std::string_view name)
{
    return name == "Task" || name == "Chan" || name == "String" ||
           name == "Union" ||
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

bool default_reads_params(const ast::FunDecl& decl, std::size_t index)
{
    return std::ranges::any_of(
        decl.params, [&names = decl.params[index].default_names](const auto& p) {
            return std::ranges::contains(names, p.name);
        });
}

std::string why_unusable(std::span<const ast::Param> later,
                         const ast::Param& used)
{
    const ast::Param& own = later.front();
    if (own.name == used.name)
        return support::format("the default of '{}' uses '{}' itself", own.name,
                               own.name);
    if (std::ranges::contains(used.default_names, own.name))
        return support::format("the defaults of '{}' and '{}' use each other",
                               own.name, used.name);
    return support::format("the default of '{}' uses '{}', which comes after it; "
                           "declare '{}' before '{}'",
                           own.name, used.name, used.name, own.name);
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
