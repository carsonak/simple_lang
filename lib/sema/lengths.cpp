/// @file
/// @brief Array lengths that are type parameters.

#include "lengths.hpp"

#include "syntax_queries.hpp"

#include <string>
#include <utility>
#include <variant>
#include "slang/ast/expressions.hpp"
#include "slang/ast/types.hpp"
#include "slang/hir/expressions.hpp"
#include "constants.hpp"

namespace slang::sema {

using namespace slang::hir;

bool Lengths::is_length(TypeId type) const
{
    if (type == kInvalidTypeId)
        return false;
    return std::holds_alternative<LengthType>(
               sema_.mod_.types.get(type).kind) ||
           (sema_.is_type_param(type) && sema_.has_bound(type, Bound::Length));
}

TypeId Lengths::find(std::string_view name,
                     const std::map<std::string, TypeId>& env) const
{
    const auto param = env.find(std::string(name));
    return param != env.end() && is_length(param->second) ? param->second
                                                          : kInvalidTypeId;
}

TypeId Lengths::from_constant(const ast::Expr* constant)
{
    const auto value = Constants(sema_).array_length(constant);
    return value ? sema_.mod_.types.intern_length(*value)
                 : sema_.mod_.types.error_ty();
}

TypeId Lengths::argument(const ast::TypeNode* node,
                         const std::map<std::string, TypeId>& env,
                         const std::string& self)
{
    const InterfaceUse use =
        std::exchange(sema_.interface_use_, InterfaceUse::None);
    if (const auto* length = std::get_if<ast::LengthArg>(&node->kind))
        return from_constant(length->value);
    const auto* named = std::get_if<ast::NamedType>(&node->kind);
    if (named != nullptr && named->generic_args.empty() && !named->path.empty()) {
        if (named->path.size() == 1) {
            if (const TypeId param = find(named->path[0], env);
                param != kInvalidTypeId)
                return param;
            if (env.contains(std::string(named->path[0])))
                return sema_.resolve_type(node, env, self);
        }
        std::string name = sema_.resolve_local_or_qualified(named->path.back());
        if (named->path.size() > 1) {
            if (const auto* imported =
                    sema_.find_import(named->path[0], node->span))
                name = sema_.imported_item(*imported, named->path[1], node->span);
        }
        if (sema_.const_decls_.contains(name)) {
            const auto written = [&](auto kind) {
                return sema_.derived_code_.make<ast::Expr>(
                    ast::Expr{.span = node->span, .kind = std::move(kind)});
            };
            const ast::Expr* constant =
                written(ast::IdentExpr{.name = named->path[0], .generic_args = {}});
            if (named->path.size() > 1)
                constant = written(
                    ast::FieldExpr{.target = constant,
                                   .field = named->path[1],
                                   .generic_args = {}});
            return from_constant(constant);
        }
    }
    sema_.interface_use_ = use;
    return sema_.resolve_type(node, env, self);
}

std::optional<TypeId>
Lengths::array_of(TypeId elem, const ast::Expr* length,
                  const std::map<std::string, TypeId>& env)
{
    auto& types = sema_.mod_.types;
    const auto* name = std::get_if<ast::IdentExpr>(&length->kind);
    if (name != nullptr && sema_.lookup_local(name->name) == nullptr) {
        const TypeId param = find(name->name, env);
        if (param != kInvalidTypeId) {
            const auto* known = std::get_if<LengthType>(&types.get(param).kind);
            return known != nullptr ? types.intern_array(elem, known->value)
                                    : types.intern_array(elem, 0, param);
        }
    }
    const auto value = Constants(sema_).array_length(length);
    return value ? std::optional(types.intern_array(elem, *value))
                 : std::nullopt;
}

TypeId Lengths::of(const ArrayType& array)
{
    return array.length_param != kInvalidTypeId
               ? array.length_param
               : sema_.mod_.types.intern_length(array.length);
}

std::optional<BigInt> Lengths::number(std::string_view name) const
{
    if (sema_.cur_type_env_ == nullptr)
        return std::nullopt;
    const TypeId param = find(name, *sema_.cur_type_env_);
    const auto* known =
        param == kInvalidTypeId
            ? nullptr
            : std::get_if<LengthType>(&sema_.mod_.types.get(param).kind);
    return known != nullptr
               ? std::optional(BigInt(static_cast<std::int64_t>(known->value)))
               : std::nullopt;
}

std::unique_ptr<HirExpr> Lengths::read(std::string_view name,
                                       source::SourceSpan span)
{
    if (sema_.cur_type_env_ == nullptr ||
        find(name, *sema_.cur_type_env_) == kInvalidTypeId)
        return nullptr;
    auto out = std::make_unique<HirExpr>(
        HirExpr{.type = sema_.mod_.types.usize_ty(),
                .span = span,
                // The check of a body does not know the number.
                .kind = HirGlobalRef{.name = std::string(name), .is_const = true}});
    if (auto known = number(name))
        out->kind = HirIntLit{.value = std::move(*known)};
    return out;
}

} // namespace slang::sema
