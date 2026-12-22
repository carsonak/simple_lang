/// @file
/// @brief Calls that make values: constructors `T(...)`, calls of types, and enum variants.

#include "arguments.hpp"
#include "integer_methods.hpp"
#include "interface_values.hpp"
#include "lengths.hpp"
#include "zero_values.hpp"
#include "calls.hpp"
#include "generics.hpp"
#include "module_analyzer.hpp"
#include "operator_methods.hpp"
#include "syntax_queries.hpp"

#include "slang/hir/drop_info.hpp"
#include "slang/support/format.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <map>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>
#include "slang/diag/codes.hpp"
#include "slang/ast/declarations.hpp"
#include "slang/ast/expressions.hpp"
#include "slang/ast/types.hpp"
#include "slang/hir/expressions.hpp"
#include "slang/hir/items.hpp"

namespace slang::sema {

using namespace slang::hir;

std::unique_ptr<HirExpr>
Calls::lower_constructor_call(const std::string& base, CallSite site)
{
    const ast::StructDecl* decl = a_.struct_decls_.at(base);
    if (!decl->generics.empty()) {
        const auto ctor_it = std::ranges::find_if(
            decl->methods,
            [](const ast::FunDecl* m) { return m->name == "new"; });
        TypeId sty = kInvalidTypeId;
        if (!site.generic_args.empty()) {
            sty = Generics(a_).instantiate_generic_struct(
                base, decl, site.generic_args, *a_.cur_type_env_,
                a_.cur_owner_struct_, site.span);
        } else if (ctor_it == decl->methods.end()) {
            a_.diag_.report(
                Code::S0022,
                support::format("the type arguments of '{}' cannot be "
                                "inferred here",
                                decl->name),
                site.span,
                support::format("write '{}![...]()'", decl->name));
            return a_.error_expr(site.span);
        } else if (!bind_arguments(site, (*ctor_it)->params, false, decl->name,
                                   a_.derived_code_, a_.diag_)) {
            return a_.error_expr(site.span);
        } else if (auto inferred = Generics(a_).infer_generic_args(
                       decl->generics, (*ctor_it)->params, site,
                       decl->name)) {
            sty = Generics(a_).instantiate_generic_struct(base, decl, *inferred,
                                             site.span);
        } else {
            return a_.error_expr(site.span);
        }
        site.generic_args = {};
        return construct(sty, std::move(site));
    }
    return construct(a_.struct_name_to_type_.at(base), std::move(site));
}

bool Calls::names_type(const ast::Expr* expr)
{
    if (const auto* id = std::get_if<ast::IdentExpr>(&expr->kind))
        return a_.lookup_local(id->name) == nullptr &&
               names_type(id->name, a_.resolve_local_or_qualified(id->name));
    const auto* field = std::get_if<ast::FieldExpr>(&expr->kind);
    const auto* mod =
        field == nullptr ? nullptr
                         : std::get_if<ast::IdentExpr>(&field->target->kind);
    const std::string* imported =
        mod == nullptr || a_.lookup_local(mod->name) != nullptr
            ? nullptr
            : a_.find_import(mod->name, expr->span);
    if (imported == nullptr)
        return false;
    const std::string name = support::format("{}.{}", *imported, field->field);
    return a_.struct_decls_.contains(name) || a_.enum_decls_.contains(name) ||
           a_.alias_decls_.contains(name);
}

bool Calls::names_type(std::string_view written,
                                const std::string& qualified) const
{
    const auto is_builtin_scalar = [](std::string_view n) {
        if (n == "bool" || n == "char" || n == "isize" || n == "usize" ||
            n == "f32" || n == "f64" || n == "str" || n == "bigint" ||
            n == "bigrat" || n == "bigfloat")
            return true;
        if (n.size() >= 2 && (n[0] == 'i' || n[0] == 'u') && n[1] != '0') {
            std::uint32_t bits = 0;
            const auto [ptr, ec] =
                std::from_chars(n.data() + 1, n.data() + n.size(), bits);
            return ec == std::errc{} && ptr == n.data() + n.size() &&
                   bits >= 1 && bits <= 512;
        }
        return false;
    };
    return a_.struct_decls_.contains(qualified) ||
           a_.enum_decls_.contains(qualified) ||
           a_.alias_decls_.contains(qualified) ||
           (!a_.fn_sigs_.contains(qualified) && is_builtin_scalar(written)) ||
           written == "Region" || written == "String" || written == "Chan" ||
           written == "Task" || written == "Simd" ||
           a_.cur_type_env_->contains(std::string(written)) ||
           (written == "Self" && !a_.cur_owner_struct_.empty());
}

std::unique_ptr<HirExpr>
Calls::lower_type_call(std::span<std::string_view> path,
                                const std::string& qualified, CallSite site)
{
    if (const auto decl = a_.struct_decls_.find(qualified);
        decl != a_.struct_decls_.end())
        return lower_constructor_call(qualified, std::move(site));
    const bool is_chan = path.back() == "Chan";
    if ((is_chan || path.back() == "Task") && site.generic_args.size() != 1) {
        a_.diag_.report(Code::S0022,
                     support::format("'{}' needs the type of its value",
                                     path.back()),
                     site.span,
                     is_chan ? "write 'Chan![T]()'"
                             : "'cor f()' starts a task");
        return a_.error_expr(site.span);
    }
    const ast::TypeNode node{
        .span = site.span,
        .kind = ast::NamedType{.path = path,
                               .generic_args = site.generic_args}};
    const TypeId type = a_.resolve_type(&node, *a_.cur_type_env_, a_.cur_owner_struct_);
    site.generic_args = {};
    return construct(type, std::move(site));
}

std::unique_ptr<HirExpr> Calls::construct(TypeId type, CallSite site)
{
    if (type == a_.mod_.types.error_ty())
        return a_.error_expr(site.span);
    if (const auto* st =
            std::get_if<StructType>(&a_.mod_.types.get(type).kind)) {
        // `String(text)` is a copy of a text; its other arguments have names.
        const bool copies =
            type == a_.mod_.types.string_ty() && site.args.size() == 1 &&
            !std::holds_alternative<ast::NamedArgExpr>(site.args[0]->kind);
        const std::string ctor =
            support::format("{}.{}", st->name, copies ? "of" : "new");
        site.is_chosen = copies;
        if (a_.fn_sigs_.contains(ctor))
            return build_direct_call(ctor, nullptr, std::move(site));
    }
    const auto& kind = a_.mod_.types.get(type).kind;
    const bool is_chan = std::holds_alternative<ChanType>(kind);
    if (!site.args.empty() &&
        (is_chan || std::holds_alternative<RegionType>(kind))) {
        if (!bind_builtin_arguments(site, {}, {"cap"},
                                    is_chan ? "Chan" : "Region", a_.derived_code_,
                                    a_.diag_))
            return a_.error_expr(site.span);
        HirCall hc;
        hc.callee_name =
            is_chan ? "slang_rt_chan_new" : "slang_rt_region_with_cap";
        hc.args.push_back(a_.lower_expr(site.args[0], a_.mod_.types.usize_ty()));
        a_.cur_fn_->allocates = true;
        return std::make_unique<HirExpr>(HirExpr{
            .type = type, .span = site.span, .kind = std::move(hc)});
    }
    if (!site.args.empty()) {
        const std::string name = a_.mod_.types.to_string(type);
        const bool is_struct =
            std::holds_alternative<StructType>(a_.mod_.types.get(type).kind);
        a_.diag_.report(
            Code::S0016,
            support::format("'{}' has no 'new', so '{}()' takes no arguments",
                            name, name),
            site.span,
            InterfaceValues(a_).behind(type) != kInvalidTypeId
                ? support::format("write 'Owned(value) as {}'", name)
            : is_struct ? "name the fields: 'Type.{ field: value }'"
                      : "write the value itself, or convert it with 'as'");
        for (const ast::Expr* arg : site.args)
            a_.lower_expr(arg, kInvalidTypeId);
        return a_.error_expr(site.span);
    }
    return ZeroValues(a_).zero_value(type, site.span);
}

std::unique_ptr<HirExpr>
Calls::lower_variant_call(TypeId ety, std::string_view variant,
                                   std::span<const ast::Expr*> args,
                                   source::SourceSpan span)
{
    const auto* et = std::get_if<EnumType>(&a_.mod_.types.get(ety).kind);
    if (et == nullptr)
        return nullptr;
    const std::uint32_t eid = et->enum_id;
    const auto& variants = a_.mod_.enums[eid].variants;
    const auto it = std::ranges::find_if(
        variants,
        [variant](const HirEnumVariant& v) { return v.name == variant; });
    if (it == variants.end())
        return nullptr;
    // Copy: lowering arguments can instantiate enums and move this storage.
    const HirEnumVariant v = *it;
    if (args.size() != v.payload.size()) {
        a_.diag_.report(
            Code::S0016,
            support::format("variant '{}' expects {} value(s), got {}", v.name,
                        v.payload.size(), args.size()),
            span);
    }
    HirEnumLit hel{.enum_id = eid, .variant_index = v.tag, .payload = {}};
    for (std::size_t i = 0; i < args.size() && i < v.payload.size(); ++i)
        hel.payload.push_back(a_.lower_expr(args[i], v.payload[i]));
    return std::make_unique<HirExpr>(HirExpr{
        .type = ety,
        .span = span,
        .kind = std::move(hel),
    });
}

} // namespace slang::sema
