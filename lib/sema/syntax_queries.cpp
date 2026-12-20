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
#include "slang/ast/declarations.hpp"
#include "slang/ast/expressions.hpp"
#include "slang/ast/operators.hpp"
#include "slang/ast/types.hpp"
#include "slang/hir/items.hpp"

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

bool is_written_constant(const ast::Expr* e)
{
    if (e == nullptr)
        return false;
    if (const auto* u = std::get_if<ast::UnaryExpr>(&e->kind))
        return is_written_constant(u->operand);
    if (const auto* b = std::get_if<ast::BinaryExpr>(&e->kind))
        return is_written_constant(b->lhs) && is_written_constant(b->rhs);
    return std::holds_alternative<ast::BoolLitExpr>(e->kind) ||
           std::holds_alternative<ast::IntLitExpr>(e->kind) ||
           std::holds_alternative<ast::FloatLitExpr>(e->kind) ||
           std::holds_alternative<ast::CharLitExpr>(e->kind) ||
           std::holds_alternative<ast::StringLitExpr>(e->kind);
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
    {
        const auto* length = std::get_if<ast::IdentExpr>(&at->length->kind);
        return (length != nullptr && names.contains(length->name)) ||
               mentions_generic(at->elem, names);
    }
    if (const auto* ft = std::get_if<ast::FunType>(&node->kind))
        return any(ft->params) || mentions_generic(ft->ret, names);
    if (const auto* tt = std::get_if<ast::TupleType>(&node->kind))
        return any(tt->elems);
    return false;
}

bool is_made_of_params(const ast::TypeNode* node,
                       const std::map<std::string, hir::TypeId>& params)
{
    if (node == nullptr)
        return true;
    const auto each = [&params](const auto& nodes) {
        return std::ranges::all_of(nodes, [&params](const ast::TypeNode* n) {
            return is_made_of_params(n, params);
        });
    };
    if (const auto* tuple = std::get_if<ast::TupleType>(&node->kind))
        return each(tuple->elems);
    if (const auto* array = std::get_if<ast::ArrayType>(&node->kind))
        return is_made_of_params(array->elem, params);
    const auto* named = std::get_if<ast::NamedType>(&node->kind);
    if (named == nullptr || named->path.empty())
        return false;
    const std::string_view name = named->path.back();
    if (named->path.size() == 1 && params.contains(std::string(name)))
        return true;
    if (name == "Option" || name == "Result")
        return each(named->generic_args);
    hir::TypeTable types;
    const auto plain = types.resolve_builtin(name);
    return named->path.size() == 1 && plain &&
           (types.is_fixed_int(*plain) || *plain == types.bool_ty() ||
            *plain == types.char_ty());
}

} // namespace slang::sema
