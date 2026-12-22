/// @file
/// @brief Names of functions, constants, enum variants, and fields.

#include "constants.hpp"
#include "calls.hpp"
#include "generics.hpp"
#include "module_analyzer.hpp"

#include "lengths.hpp"
#include "operator_methods.hpp"
#include "slang/support/format.hpp"
#include "slang/support/target_features.hpp"
#include "syntax_queries.hpp"

#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <variant>
#include <vector>
#include "slang/diag/codes.hpp"
#include "slang/ast/expressions.hpp"
#include "slang/ast/types.hpp"
#include "slang/hir/expressions.hpp"

namespace slang::sema {

using namespace slang::hir;

template <typename TypeNodes>
std::unique_ptr<HirExpr>
ModuleAnalyzer::lower_function_ref(const std::string& name,
                                   const TypeNodes& generic_args,
                                   source::SourceSpan span)
{
    std::string target = name;
    if (!generic_args.empty()) {
        std::vector<TypeId> gargs;
        for (const ast::TypeNode* a : generic_args)
            gargs.push_back(
                Lengths(*this).argument(a, *cur_type_env_, cur_owner_struct_));
        target = Generics(*this).instantiate_generic_fun(name, gargs, span);
        if (target.empty())
            return error_expr(span);
    } else if (fn_sigs_.at(name).is_generic) {
        diag_.report(
            Code::S0022,
            support::format("generic function '{}' needs type arguments here",
                        name),
            span, support::format("write '{}![...]'", name));
        return error_expr(span);
    }
    const auto& sig = fn_sigs_.at(target);
    fn_values_.insert(name);
    fn_values_.insert(target);
    if (is_unsafe_to_call(sig.ast))
        (void)require_unsafe(sig.ast->is_extern
                                 ? std::string("using an 'extern' function")
                                 : support::format("using '{}', marked '@[unsafe(call)]',",
                                                   sig.ast->name),
                             span);
    if (sig.ast != nullptr) {
        for (const ast::Attribute& attr : sig.ast->attrs) {
            if (attr.name != "target_feature")
                continue;
            std::string bad;
            if (auto feats = support::parse_target_feature_list(attr.arg, bad)) {
                for (const std::string& f : *feats) {
                    if (!cur_target_features_.contains(f)) {
                        (void)require_unsafe(
                            support::format(
                                "using '{}', which requires target feature '{}',",
                                sig.ast->name, f),
                            span);
                        break;
                    }
                }
            }
        }
    }
    const TypeId fty = mod_.types.intern_function(FunctionType{
        .params = sig.param_types,
        .ret = sig.ret_type,
        .allocates = sig.allocates,
        .is_suspending = sig.is_suspending,
    });
    return std::make_unique<HirExpr>(HirExpr{
        .type = fty,
        .span = span,
        .kind = HirGlobalRef{.name = target, .is_const = false},
    });
}

std::unique_ptr<HirExpr>
ModuleAnalyzer::lower_name_or_value(const ast::Expr* expr)
{
    if (const auto* id = std::get_if<ast::IdentExpr>(&expr->kind))
        return lower_ident_expr(*id, expr->span);
    if (const auto* field = std::get_if<ast::FieldExpr>(&expr->kind))
        return lower_field_expr(*field, kInvalidTypeId, expr->span);
    return lower_expr(expr, kInvalidTypeId);
}

std::unique_ptr<HirExpr> Calls::read_local(const ScopeLocal& local,
                                           source::SourceSpan span)
{
    if (!local.unusable.empty()) {
        a_.report_once(Code::S0059, local.unusable, span,
                       "a default may read the parameters before it");
        return a_.error_expr(span);
    }
    auto ref = std::make_unique<HirExpr>(HirExpr{
        .type = local.type,
        .span = span,
        .kind = HirLocalRef{.local_id = local.id, .name = local.name},
    });
    if (!local.is_lent)
        return ref;
    const TypeId seen =
        std::get<PointerType>(a_.mod_.types.get(local.type).kind).pointee;
    return std::make_unique<HirExpr>(HirExpr{
        .type = seen,
        .span = span,
        .kind = HirDeref{.target = std::move(ref),
                         .is_parameter = a_.cur_fn_->locals[local.id].is_param},
    });
}

std::unique_ptr<HirExpr>
ModuleAnalyzer::lower_ident_expr(const ast::IdentExpr& id,
                                 source::SourceSpan span)
{
    const std::string raw_name(id.name);
    if (const auto* loc = lookup_local(raw_name))
        return Calls(*this).read_local(*loc, span);
    if (auto length = Lengths(*this).read(raw_name, span))
        return length;
    if (const std::string* imported = find_import(raw_name, span)) {
        return std::make_unique<HirExpr>(HirExpr{
            .type = mod_.types.void_ty(),
            .span = span,
            .kind = HirGlobalRef{.name = *imported,
                                 .is_const = false},
        });
    }
    const std::string name = resolve_local_or_qualified(id.name);
    if (resolved_consts_.contains(name)) {
        const auto& [cty, _] = resolved_consts_.at(name);
        return std::make_unique<HirExpr>(HirExpr{
            .type = cty,
            .span = span,
            .kind = HirGlobalRef{.name = name, .is_const = true},
        });
    }
    if (fn_sigs_.contains(name))
        return lower_function_ref(name, id.generic_args, span);
    // Built-in namespaces (`Region`, `Task`, `Chan`, `File`, `drop`, `guard`, `print`, `println`, `eprint`, `eprintln`, `dbg`, `bigrat`, `bigfloat`)
    if (name == "Region" || name == "Task" || name == "Chan" ||
        name == "drop" || name == "guard" || name == "print" ||
        name == "println" || name == "eprint" || name == "eprintln" ||
        name == "dbg" || name == "bigrat" || name == "bigfloat" ||
        enum_decls_.contains(name) || struct_decls_.contains(name)) {
        return std::make_unique<HirExpr>(HirExpr{
            .type = mod_.types.void_ty(),
            .span = span,
            .kind = HirGlobalRef{.name = name, .is_const = false},
        });
    }

    report_once(
        Code::S0006, support::format("unresolved identifier '{}'", name), span,
        near_name(id.name, span));
    return std::make_unique<HirExpr>(HirExpr{
        .type = mod_.types.error_ty(),
        .span = span,
        .kind = HirGlobalRef{.name = name, .is_const = false},
    });
}

std::optional<TypeId>
ModuleAnalyzer::resolve_enum_target_type(const ast::Expr* target,
                                         TypeId expected,
                                         source::SourceSpan span)
{
    if (target == nullptr)
        return std::nullopt;
    if (const auto* id = std::get_if<ast::IdentExpr>(&target->kind)) {
        if (lookup_local(id->name) != nullptr)
            return std::nullopt;
        return resolve_enum_name(resolve_local_or_qualified(id->name),
                                 id->generic_args, expected, span);
    }
    const auto* outer = std::get_if<ast::FieldExpr>(&target->kind);
    if (outer == nullptr)
        return std::nullopt;
    const auto* mod = std::get_if<ast::IdentExpr>(&outer->target->kind);
    if (mod == nullptr || lookup_local(mod->name) != nullptr)
        return std::nullopt;
    const std::string* imported = find_import(mod->name, target->span);
    if (imported == nullptr)
        return std::nullopt;
    return resolve_enum_name(
        imported_item(*imported, outer->field, target->span),
        outer->generic_args, expected, span);
}

template <typename TypeNodes>
std::optional<TypeId>
ModuleAnalyzer::resolve_enum_name(const std::string& name,
                                  const TypeNodes& generic_args,
                                  TypeId expected, source::SourceSpan span)
{
    if (const auto it = alias_decls_.find(name);
        it != alias_decls_.end() &&
        it->second->generics.size() == generic_args.size()) {
        std::map<std::string, TypeId> env = *cur_type_env_;
        for (std::size_t i = 0; i < generic_args.size(); ++i) {
            env[std::string(it->second->generics[i].name)] = Lengths(*this).argument(
                generic_args[i], *cur_type_env_, cur_owner_struct_);
        }
        const ScopedModulePrefix in_module(cur_module_prefix_,
                                           module_prefix_of(name));
        const TypeId ty =
            resolve_type(it->second->target, env, cur_owner_struct_);
        if (std::holds_alternative<EnumType>(mod_.types.get(ty).kind))
            return ty;
        return std::nullopt;
    }
    const auto decl = enum_decls_.find(name);
    if (decl == enum_decls_.end())
        return std::nullopt;
    if (!generic_args.empty()) {
        return Generics(*this).instantiate_generic_enum(name, decl->second, generic_args,
                                        *cur_type_env_, cur_owner_struct_,
                                        span);
    }
    if (decl->second->generics.empty()) {
        const auto it = enum_name_to_type_.find(name);
        return it == enum_name_to_type_.end() ? std::nullopt
                                              : std::optional(it->second);
    }
    if (const auto it = generic_origins_.find(expected);
        it != generic_origins_.end() && it->second.base == name)
        return expected;
    diag_.report(
        Code::S0022,
        support::format("cannot infer the type arguments of '{}' here", name),
        span, "write them out as '![...]', or annotate the expected type");
    return mod_.types.error_ty();
}

std::unique_ptr<HirExpr>
ModuleAnalyzer::lower_field_expr(const ast::FieldExpr& f, TypeId expected,
                                 source::SourceSpan span)
{
    if (auto ety = resolve_enum_target_type(f.target, expected, span)) {
        if (*ety == mod_.types.error_ty())
            return error_expr(span);
        if (const auto* et =
                std::get_if<EnumType>(&mod_.types.get(*ety).kind)) {
            const auto& he = mod_.enums[et->enum_id];
            for (const auto& v : he.variants) {
                if (v.name == f.field) {
                    return std::make_unique<HirExpr>(HirExpr{
                        .type = *ety,
                        .span = span,
                        .kind = HirEnumLit{.enum_id = et->enum_id,
                                           .variant_index = v.tag,
                                           .payload = {}},
                    });
                }
            }
        }
    }
    // Enum variant constructor path `Enum.Variant` or `mod.CONST`.
    if (const auto* id = std::get_if<ast::IdentExpr>(&f.target->kind)) {
        const std::string* imported = lookup_local(id->name) == nullptr
                                          ? find_import(id->name, span)
                                          : nullptr;
        if (imported != nullptr) {
            const std::string qname = imported_item(*imported, f.field, span);
            if (const_decls_.contains(qname)) {
                Constants(*this).resolve_top_const(qname, const_decls_.at(qname));
                // The failure was reported at the declaration.
                if (!resolved_consts_.contains(qname))
                    return error_expr(span);
                return std::make_unique<HirExpr>(HirExpr{
                    .type = resolved_consts_.at(qname).first,
                    .span = span,
                    .kind = HirGlobalRef{.name = qname, .is_const = true},
                });
            }
            if (fn_sigs_.contains(qname))
                return lower_function_ref(qname, f.generic_args, span);
            if (enum_decls_.contains(qname) ||
                struct_decls_.contains(qname)) {
                return std::make_unique<HirExpr>(HirExpr{
                    .type = mod_.types.void_ty(),
                    .span = span,
                    .kind = HirGlobalRef{.name = qname, .is_const = false},
                });
            }
        }
        const std::string ename = resolve_local_or_qualified(id->name);
        if (enum_name_to_id_.contains(ename)) {
            const std::uint32_t eid = enum_name_to_id_.at(ename);
            const auto& he = mod_.enums[eid];
            for (const auto& v : he.variants) {
                if (v.name == f.field) {
                    return std::make_unique<HirExpr>(HirExpr{
                        .type = enum_name_to_type_.at(ename),
                        .span = span,
                        .kind = HirEnumLit{.enum_id = eid,
                                           .variant_index = v.tag,
                                           .payload = {}},
                    });
                }
            }
        }
    }

    return lower_member(lower_name_or_value(f.target), f, span);
}

std::unique_ptr<HirExpr>
ModuleAnalyzer::lower_member(std::unique_ptr<HirExpr> tgt,
                             const ast::FieldExpr& f, source::SourceSpan span)
{
    if (auto inner = OperatorMethods(*this).look_inside(tgt, f.field, span))
        tgt = std::move(inner);
    TypeId base_ty = tgt->type;
    bool auto_deref = false;
    if (const auto* pt =
            std::get_if<PointerType>(&mod_.types.get(base_ty).kind)) {
        base_ty = pt->pointee;
        auto_deref = true;
    }

    if (const auto* tt =
            std::get_if<TupleType>(&mod_.types.get(base_ty).kind)) {
        std::size_t idx = 0;
        bool ok = !f.field.empty();
        for (char c : f.field) {
            if (c < '0' || c > '9') {
                ok = false;
                break;
            }
            idx = idx * 10U + static_cast<std::size_t>(c - '0');
        }
        if (ok && idx < tt->elems.size()) {
            return std::make_unique<HirExpr>(HirExpr{
                .type = tt->elems[idx],
                .span = span,
                .kind = HirField{
                    .target = std::move(tgt),
                    .field_name = std::string(f.field),
                    .field_index = static_cast<std::uint32_t>(idx),
                    .auto_deref = auto_deref},
            });
        }
    }

    if (const auto* st =
            std::get_if<StructType>(&mod_.types.get(base_ty).kind)) {
        const auto& hs = mod_.structs[st->struct_id];
        for (std::uint32_t i = 0; i < hs.fields.size(); ++i) {
            if (hs.fields[i].name == f.field) {
                require_visible_field(hs, hs.fields[i], span,
                                      FieldUse::Access);
                return std::make_unique<HirExpr>(HirExpr{
                    .type = hs.fields[i].type,
                    .span = span,
                    .kind = HirField{.target = std::move(tgt),
                                     .field_name = std::string(f.field),
                                     .field_index = i,
                                     .auto_deref = auto_deref},
                });
            }
        }
    }

    if (base_ty != mod_.types.error_ty()) {
        // A type or module name lowers to a void global reference.
        const auto* ref = std::get_if<HirGlobalRef>(&tgt->kind);
        diag_.report(
            Code::S0030,
            support::format("'{}' has no field or method '{}'",
                        ref != nullptr ? ref->name
                                       : mod_.types.to_string(base_ty),
                        f.field),
            span, ref != nullptr ? near_item(ref->name, f.field)
                                 : near_member(base_ty, f.field));
    }
    return error_expr(span);
}

std::optional<std::pair<std::string, std::span<const ast::TypeNode*>>>
ModuleAnalyzer::resolve_static_owner(const ast::Expr* target)
{
    if (const auto* id = std::get_if<ast::IdentExpr>(&target->kind)) {
        const std::string name = resolve_local_or_qualified(id->name);
        if (lookup_local(id->name) == nullptr &&
            (struct_decls_.contains(name) || enum_decls_.contains(name)))
            return std::pair{name, id->generic_args};
    } else if (const auto* outer =
                   std::get_if<ast::FieldExpr>(&target->kind)) {
        const auto* mod = std::get_if<ast::IdentExpr>(&outer->target->kind);
        if (mod == nullptr)
            return std::nullopt;
        const std::string* imported = find_import(mod->name, target->span);
        if (imported == nullptr)
            return std::nullopt;
        const std::string name =
            imported_item(*imported, outer->field, target->span);
        if (struct_decls_.contains(name) || enum_decls_.contains(name))
            return std::pair{name, outer->generic_args};
    }
    return std::nullopt;
}

} // namespace slang::sema
