/// @file
/// @brief Bounds on type parameters, and the check of generic bodies.

#include "interface_values.hpp"
#include "lengths.hpp"
#include "outside_methods.hpp"
#include "bounds.hpp"
#include "calls.hpp"
#include "generics.hpp"
#include "module_analyzer.hpp"
#include "operator_methods.hpp"
#include "static_calls.hpp"

#include "slang/hir/drop_info.hpp"
#include "slang/support/format.hpp"
#include "syntax_queries.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>
#include "slang/diag/codes.hpp"
#include "slang/ast/declarations.hpp"
#include "slang/ast/expressions.hpp"
#include "slang/ast/operators.hpp"
#include "slang/ast/statements.hpp"
#include "slang/ast/types.hpp"
#include "slang/hir/items.hpp"

namespace slang::sema {

using namespace slang::hir;

namespace {

/// @brief Tag in `ModuleAnalyzer::deciding_` for recursive `Dup` checks.
constexpr int kDupDecidingTag = 100;

/// @brief Recursive worker checking whether @p id is or contains a type
///        excluded from `Copy` (`RawPtr`, `@[cell]`, or non-concrete types).
/// @param mod Module owning the types.
/// @param id Type to inspect.
/// @param path Active cycle-detection stack.
/// @return `true` if @p id cannot be `Copy`.
bool holds_non_copy_part(const HirModule& mod, TypeId id,
                         std::vector<TypeId>& path)
{
    if (id == kInvalidTypeId || std::ranges::find(path, id) != path.end())
        return false;
    path.push_back(id);
    const auto any_of = [&](const std::vector<TypeId>& ids) {
        return std::ranges::any_of(
            ids, [&](TypeId t) { return holds_non_copy_part(mod, t, path); });
    };
    const bool result = std::visit(
        [&](const auto& k) -> bool {
            using T = std::decay_t<decltype(k)>;
            if constexpr (std::is_same_v<T, RawPtrType> ||
                          std::is_same_v<T, InterfaceType> ||
                          std::is_same_v<T, LengthType> ||
                          std::is_same_v<T, ErrorType> ||
                          std::is_same_v<T, UntypedIntType> ||
                          std::is_same_v<T, UntypedFloatType>) {
                return true;
            } else if constexpr (std::is_same_v<T, StructType>) {
                const auto& hs = mod.structs[k.struct_id];
                return hs.is_cell ||
                       std::ranges::any_of(hs.fields, [&](const auto& f) {
                           return holds_non_copy_part(mod, f.type, path);
                       });
            } else if constexpr (std::is_same_v<T, EnumType>) {
                return std::ranges::any_of(
                    mod.enums[k.enum_id].variants,
                    [&](const auto& v) { return any_of(v.payload); });
            } else if constexpr (std::is_same_v<T, TupleType>) {
                return any_of(k.elems);
            } else if constexpr (std::is_same_v<T, ArrayType>) {
                return holds_non_copy_part(mod, k.elem, path);
            } else if constexpr (std::is_same_v<T, UnionType>) {
                return any_of(k.members);
            } else {
                return false;
            }
        },
        mod.types.get(id).kind);
    path.pop_back();
    return result;
}

} // namespace

std::optional<Bound>
Bounds::resolve_bound(const ast::TypeNode* node,
                              const std::map<std::string, TypeId>& env)
{
    const auto* named = std::get_if<ast::NamedType>(&node->kind);
    if (named != nullptr && named->path.size() == 1) {
        const auto built_in = builtin_bound(named->path[0]);
        if (built_in && !a_.interface_decls_.contains(
                            a_.resolve_local_or_qualified(named->path[0])))
            return Bound{.kind = *built_in};
    }
    a_.interface_use_ = InterfaceUse::Bound;
    const TypeId type = a_.resolve_type(node, env, {});
    if (type == a_.mod_.types.error_ty())
        return std::nullopt;
    if (type == a_.mod_.types.usize_ty())
        return Bound{.kind = Bound::Length};
    const auto* iface =
        std::get_if<InterfaceType>(&a_.mod_.types.get(type).kind);
    if (iface == nullptr) {
        a_.report_once(Code::S0008,
                    support::format("'{}' is not an interface",
                                a_.mod_.types.to_string(type)),
                    node->span,
                    a_.mod_.types.is_fixed_int(type)
                        ? "only 'usize' can stand here, for an array length"
                        : "");
        return std::nullopt;
    }
    if (iface->name.starts_with("std.core.")) {
        if (const auto built_in = builtin_bound(iface->name))
            return Bound{.kind = *built_in};
    }
    return Bound{.kind = Bound::Interface,
                 .iface = a_.interface_name_to_type_.at(iface->name),
                 .args = iface->args};
}

bool Bounds::mentions_param(TypeId type) const
{
    if (type == kInvalidTypeId)
        return false;
    if (const auto origin = a_.generic_origins_.find(type);
        origin != a_.generic_origins_.end()) {
        return std::ranges::any_of(origin->second.args, [this](TypeId a) {
            return mentions_param(a);
        });
    }
    const auto& kind = a_.mod_.types.get(type).kind;
    if (std::holds_alternative<TypeParamType>(kind))
        return true;
    if (const auto* p = std::get_if<PointerType>(&kind))
        return mentions_param(p->pointee);
    if (const auto* sl = std::get_if<SliceType>(&kind))
        return mentions_param(sl->elem);
    if (const auto* a = std::get_if<ArrayType>(&kind))
        return a->length_param != kInvalidTypeId || mentions_param(a->elem);
    if (const auto* sv = std::get_if<SimdType>(&kind))
        return sv->lanes_param != kInvalidTypeId || mentions_param(sv->elem);
    const auto mentions = [this](TypeId e) { return mentions_param(e); };
    if (const auto* i = std::get_if<InterfaceType>(&kind))
        return std::ranges::any_of(i->args, mentions);
    if (const auto* t = std::get_if<TupleType>(&kind))
        return std::ranges::any_of(t->elems, mentions);
    return false;
}

TypeId Bounds::substitute(TypeId type, TypeId self, TypeId iface,
                                  const std::map<TypeId, TypeId>& env)
{
    if (type == iface || type == a_.mod_.types.intern_type_param("Self"))
        return self;
    if (const auto it = env.find(type); it != env.end())
        return it->second;
    const auto sub = [&](TypeId t) {
        return substitute(t, self, iface, env);
    };
    if (const auto origin = a_.generic_origins_.find(type);
        origin != a_.generic_origins_.end()) {
        const std::string base = origin->second.base;
        std::vector<TypeId> args = origin->second.args;
        for (TypeId& a : args)
            a = sub(a);
        if (args == a_.generic_origins_.at(type).args)
            return type;
        if (const auto en = a_.enum_decls_.find(base); en != a_.enum_decls_.end())
            return Generics(a_).instantiate_generic_enum(base, en->second, args,
                                            en->second->span);
        return Generics(a_).instantiate_generic_struct(
            base, a_.struct_decls_.at(base), args,
            a_.struct_decls_.at(base)->span);
    }
    // Copied, since interning can move the storage.
    const auto kind = a_.mod_.types.get(type).kind;
    if (const auto* p = std::get_if<PointerType>(&kind))
        return a_.mod_.types.intern_pointer(sub(p->pointee), p->is_mut);
    if (const auto* sl = std::get_if<SliceType>(&kind))
        return a_.mod_.types.intern_slice(sub(sl->elem), sl->is_mut);
    if (const auto* a = std::get_if<ArrayType>(&kind))
    {
        const TypeId elem = sub(a->elem);
        const TypeId length = a->length_param == kInvalidTypeId
                                  ? kInvalidTypeId
                                  : sub(a->length_param);
        const auto* known = length == kInvalidTypeId
                                ? nullptr
                                : std::get_if<LengthType>(
                                      &a_.mod_.types.get(length).kind);
        return known != nullptr
                   ? a_.mod_.types.intern_array(elem, known->value)
                   : a_.mod_.types.intern_array(elem, a->length, length);
    }
    if (const auto* sv = std::get_if<SimdType>(&kind)) {
        const TypeId elem = sub(sv->elem);
        const TypeId lanes = sv->lanes_param == kInvalidTypeId
                                 ? kInvalidTypeId
                                 : sub(sv->lanes_param);
        const auto* known = lanes == kInvalidTypeId
                                ? nullptr
                                : std::get_if<LengthType>(
                                      &a_.mod_.types.get(lanes).kind);
        return known != nullptr
                   ? a_.mod_.types.intern_simd(
                         elem, static_cast<std::uint32_t>(known->value))
                   : a_.mod_.types.intern_simd(elem, sv->lanes, lanes);
    }
    if (const auto* i = std::get_if<InterfaceType>(&kind);
        i != nullptr && !i->args.empty()) {
        std::vector<TypeId> args;
        for (const TypeId arg : i->args)
            args.push_back(sub(arg));
        return a_.mod_.types.intern_interface(i->iface_id, i->name, std::move(args));
    }
    if (const auto* t = std::get_if<TupleType>(&kind)) {
        std::vector<TypeId> elems;
        for (const TypeId e : t->elems)
            elems.push_back(sub(e));
        return a_.mod_.types.intern_tuple(std::move(elems));
    }
    return type;
}

std::map<TypeId, TypeId> Bounds::interface_env(const Bound& bound)
{
    std::map<TypeId, TypeId> env;
    const auto& name =
        std::get<InterfaceType>(a_.mod_.types.get(bound.iface).kind).name;
    const auto decl = a_.interface_decls_.find(name);
    if (decl == a_.interface_decls_.end())
        return env;
    for (std::size_t i = 0;
         i < decl->second->generics.size() && i < bound.args.size(); ++i) {
        env[a_.mod_.types.intern_type_param(std::string(
            decl->second->generics[i].name))] = bound.args[i];
    }
    return env;
}

std::string Bounds::signature_text(std::span<const TypeId> params,
                                           TypeId ret) const
{
    std::string out = "fun(";
    for (std::size_t i = 0; i < params.size(); ++i)
        out += (i == 0 ? "" : ", ") + a_.mod_.types.to_string(params[i]);
    out += ")";
    if (ret != a_.mod_.types.void_ty())
        out += " -> " + a_.mod_.types.to_string(ret);
    return out;
}

FnSig Bounds::as_interface_declares(FnSig sig, std::uint32_t iface_id,
                                            const std::string& method,
                                            std::string& problem)
{
    const std::string& iface = a_.mod_.interfaces[iface_id].name;
    const auto& declared = a_.interface_decls_.at(iface)->methods;
    const auto generics =
        (*std::ranges::find(declared, method, &ast::FunDecl::name))->generics;
    if (generics.size() != sig.ast->generics.size()) {
        problem = support::format("'{}' has {} type Generics(a_).parameter(s), not {}",
                                  method, sig.ast->generics.size(),
                                  generics.size());
        return sig;
    }
    if (generics.empty())
        return sig;
    std::map<std::string, TypeId> names;
    std::vector<TypeId> params;
    {
        const ScopedModulePrefix in_module(
            a_.cur_module_prefix_, module_prefix_of(iface));
        params = declare_params(generics, names);
    }
    if (!check_generic_bounds(sig.ast->generics, params, sig.module_prefix,
                              std::nullopt)) {
        problem = support::format("'{}' asks more of its type parameters than "
                                  "the interface promises",
                                  method);
        return sig;
    }
    auto env = a_.method_type_envs_.at(sig.name);
    for (std::size_t i = 0; i < params.size(); ++i)
        env[std::string(sig.ast->generics[i].name)] = params[i];
    const ScopedModulePrefix in_module(a_.cur_module_prefix_, sig.module_prefix);
    a_.resolve_fun_signature(sig, env, sig.owner_struct);
    return sig;
}

std::vector<std::string> Bounds::interface_problems(TypeId concrete,
                                                            const Bound& bound)
{
    const std::uint32_t iface_id =
        std::get<InterfaceType>(a_.mod_.types.get(bound.iface).kind).iface_id;
    // Method calls go through pointers, so `*mut T` can stand in for `T`.
    if (const auto* ptr =
            std::get_if<PointerType>(&a_.mod_.types.get(concrete).kind);
        ptr != nullptr && ptr->is_mut)
        concrete = ptr->pointee;
    const std::string iface_name = a_.mod_.interfaces[iface_id].name;
    if (iface_name == "Drop" && type_needs_drop(a_.mod_, concrete))
        return {};
    if (iface_name == "std.core.FromStr" &&
        StaticCalls(a_).is_parsed_number(concrete))
        return {};
    std::string owner;
    const auto& kind = a_.mod_.types.get(concrete).kind;
    if (const auto* st = std::get_if<StructType>(&kind))
        owner = a_.mod_.structs[st->struct_id].name;
    else if (const auto* et = std::get_if<EnumType>(&kind))
        owner = a_.mod_.enums[et->enum_id].name;

    if (iface_name == "std.core.Dup") {
        if (const auto* st = std::get_if<StructType>(&kind);
            st != nullptr && a_.mod_.structs[st->struct_id].no_dup)
            return {"marked '@[no_dup]'"};
        if (const auto* et = std::get_if<EnumType>(&kind);
            et != nullptr && a_.mod_.enums[et->enum_id].no_dup)
            return {"marked '@[no_dup]'"};
        const bool has_own_dup =
            !owner.empty() && a_.fn_sigs_.contains(owner + ".dup");
        if (!has_own_dup)
            return dup_problems(concrete, bound);
        const auto entry = a_.deciding_.emplace(concrete, kDupDecidingTag);
        if (!entry.second)
            return {};
    }

    const auto env = interface_env(bound);
    std::vector<std::string> problems;
    // Copied, since substituting can instantiate types.
    const auto methods = a_.mod_.interfaces[iface_id].methods;
    for (const auto& req : methods) {
        std::vector<TypeId> want;
        for (const TypeId p : req.params)
            want.push_back(substitute(p, concrete, bound.iface, env));
        const TypeId ret =
            substitute(req.ret, concrete, bound.iface, env);
        const std::string name = support::format("{}.{}", owner, req.name);
        const auto found = a_.fn_sigs_.find(name);
        const bool exists = !owner.empty() && found != a_.fn_sigs_.end() &&
                            (!OutsideMethods::has_owner_bounds(*found->second.ast) ||
                             OutsideMethods(a_).meets_owner_bounds(name, std::nullopt));
        if (exists && found->second.is_generic &&
            found->second.ast->generics.empty())
            OutsideMethods(a_).make_bounded_method(name, found->second.ast->span);
        if (!exists) {
            problems.push_back(support::format("missing method '{}': {}",
                                           req.name,
                                           signature_text(want, ret)));
            continue;
        }
        const auto outer_bounds = a_.param_bounds_;
        std::string problem;
        const FnSig sig = as_interface_declares(found->second, iface_id,
                                                req.name, problem);
        a_.param_bounds_ = outer_bounds;
        if (!problem.empty()) {
            problems.push_back(std::move(problem));
            continue;
        }
        const std::size_t self_count =
            !sig.ast->params.empty() && sig.ast->params[0].is_self ? 1 : 0;
        const std::vector<TypeId> have(
            sig.param_types.begin() +
                static_cast<std::ptrdiff_t>(self_count),
            sig.param_types.end());
        if (have != want || sig.ret_type != ret) {
            problems.push_back(support::format(
                "'{}' is {}, not {}", req.name,
                signature_text(have, sig.ret_type),
                signature_text(want, ret)));
        }
    }
    if (iface_name == "std.core.Dup")
        a_.deciding_.erase(std::pair{concrete, kDupDecidingTag});
    return problems;
}

bool Bounds::is_copy_type(TypeId type) const
{
    std::vector<TypeId> path;
    return !type_needs_drop(a_.mod_, type) && !type_holds_mut(a_.mod_, type) &&
           !holds_non_copy_part(a_.mod_, type, path);
}

bool Bounds::is_dup_interface(TypeId iface) const
{
    const auto* it = std::get_if<InterfaceType>(&a_.mod_.types.get(iface).kind);
    return it != nullptr &&
           a_.mod_.interfaces[it->iface_id].name == "std.core.Dup";
}

std::vector<std::string> Bounds::dup_problems(TypeId concrete, const Bound& bound)
{
    if (concrete == a_.mod_.types.error_ty())
        return {};
    const auto entry = a_.deciding_.emplace(concrete, kDupDecidingTag);
    if (!entry.second)
        return {};
    struct Guard {
        ModuleAnalyzer& a;
        decltype(a_.deciding_)::iterator it;
        ~Guard() { a.deciding_.erase(it); }
    } guard{a_, entry.first};

    const TypeTable& types = a_.mod_.types;
    if (!handle_clone_fn(types, concrete).empty())
        return {};

    const auto& kind = types.get(concrete).kind;
    if (const auto* st = std::get_if<StructType>(&kind)) {
        const HirStruct& hs = a_.mod_.structs[st->struct_id];
        if (hs.no_dup)
            return {"marked '@[no_dup]'"};
        if (hs.is_cell)
            return {"marked '@[cell]'"};
        if (hs.implements_drop)
            return {"defines 'drop', so it needs a 'fits core.Dup' block"};
        for (const HirStructField& f : hs.fields) {
            if (!check_bound(f.type, bound, std::nullopt))
                return {support::format("field '{}' of type '{}' does not fit 'Dup'",
                                        f.name, types.to_string(f.type))};
        }
        return {};
    }
    if (const auto* et = std::get_if<EnumType>(&kind)) {
        const HirEnum& he = a_.mod_.enums[et->enum_id];
        if (he.no_dup)
            return {"marked '@[no_dup]'"};
        for (const HirEnumVariant& v : he.variants) {
            for (const TypeId p : v.payload) {
                if (!check_bound(p, bound, std::nullopt))
                    return {support::format(
                        "variant '{}' holds '{}', which does not fit 'Dup'",
                        v.name, types.to_string(p))};
            }
        }
        return {};
    }
    if (is_copy_type(concrete))
        return {};
    if (const auto* tt = std::get_if<TupleType>(&kind)) {
        for (const TypeId elem : tt->elems) {
            if (!check_bound(elem, bound, std::nullopt))
                return {support::format("element '{}' does not fit 'Dup'",
                                        types.to_string(elem))};
        }
        return {};
    }
    if (const auto* at = std::get_if<ArrayType>(&kind)) {
        if (!check_bound(at->elem, bound, std::nullopt))
            return {support::format("element '{}' does not fit 'Dup'",
                                    types.to_string(at->elem))};
        return {};
    }
    if (const auto* ut = std::get_if<UnionType>(&kind)) {
        for (const TypeId member : ut->members) {
            if (!check_bound(member, bound, std::nullopt))
                return {support::format("member '{}' does not fit 'Dup'",
                                        types.to_string(member))};
        }
        return {};
    }
    return {support::format("type '{}' does not fit 'Dup'",
                            types.to_string(concrete))};
}

bool Bounds::check_bound(TypeId type, const Bound& bound,
                                 std::optional<source::SourceSpan> span)
{
    if (type == a_.mod_.types.error_ty())
        return true;
    const TypeTable& types = a_.mod_.types;
    // `*mut T` stands in for `T` where methods are asked for.
    if (const auto* ptr = std::get_if<PointerType>(&types.get(type).kind);
        ptr != nullptr && ptr->is_mut && bound.kind == Bound::Interface &&
        a_.is_type_param(ptr->pointee))
        type = ptr->pointee;
    const auto& kind = types.get(type).kind;
    std::string name;
    std::string detail;
    bool ok = false;
    switch (bound.kind) {
    case Bound::Numeric:
        name = "Numeric";
        ok = types.is_numeric(type);
        break;
    case Bound::Ord:
        name = "Ord";
        ok = OperatorMethods(a_).is_ordered(type);
        detail = OperatorMethods(a_).hint(ast::BinaryOp::Lt, type);
        break;
    case Bound::Eq:
        name = "Eq";
        ok = OperatorMethods(a_).is_equatable(type);
        detail = OperatorMethods(a_).hint(ast::BinaryOp::Eq, type);
        break;
    case Bound::Hash:
        name = "Hash";
        ok = OperatorMethods(a_).is_hashable(type);
        detail = OperatorMethods(a_).hash_hint(type);
        break;
    case Bound::Copy:
        name = "Copy";
        ok = is_copy_type(type);
        detail = "a value with a destructor, a '*mut', a 'RawPtr', or a "
                 "'@[cell]' cannot be copied implicitly";
        break;
    case Bound::Word: {
        name = "Word";
        std::uint32_t bits = 0;
        if (const auto* i = std::get_if<SignedIntType>(&kind))
            bits = i->bits;
        else if (const auto* u = std::get_if<UnsignedIntType>(&kind))
            bits = u->bits;
        ok = bits == 8 || bits == 16 || bits == 32 || bits == 64 ||
             type == types.bool_ty() || type == types.char_ty();
        detail = "a processor changes integers of 8, 16, 32, and 64 bits, "
                 "'bool', and 'char' in one step; use a 'Mutex' for others";
        break;
    }
    case Bound::Length:
        name = "usize";
        ok = std::holds_alternative<LengthType>(kind);
        detail = "an array length is expected here: a number, a constant, or a "
                 "parameter declared with ': usize'";
        break;
    case Bound::Interface:
        name = types.to_string(bound.iface);
        if (!a_.is_type_param(type)) {
            const auto problems = interface_problems(type, bound);
            ok = problems.empty();
            for (const std::string& p : problems)
                detail += (detail.empty() ? "" : "; ") + p;
        }
        break;
    }
    if (a_.is_type_param(type)) {
        const auto it = a_.param_bounds_.find(type);
        bool has_iface =
            it != a_.param_bounds_.end() &&
            std::ranges::any_of(it->second, [&](const Bound& b) {
                return b.iface == bound.iface && b.args == bound.args;
            });
        if (!has_iface && bound.kind == Bound::Interface &&
            is_dup_interface(bound.iface)) {
            has_iface = a_.has_bound(type, Bound::Copy);
        }
        ok = bound.kind != Bound::Interface ? a_.has_bound(type, bound.kind)
                                            : has_iface;
        detail = support::format("declare '{}: {}'", types.to_string(type),
                             name);
    }
    if (!ok && span) {
        a_.report_once(Code::S0008,
                    support::format("type '{}' does not satisfy '{}'",
                                a_.mod_.types.to_string(type), name),
                    *span, std::move(detail));
    }
    return ok;
}

bool
Bounds::check_generic_bounds(std::span<const ast::GenericParam> gparams,
                                     const std::vector<TypeId>& gargs,
                                     const std::string& module_prefix,
                                     std::optional<source::SourceSpan> span)
{
    // Bounds name interfaces from the declaring module, not the caller's.
    const ScopedModulePrefix in_module(a_.cur_module_prefix_, module_prefix);
    std::map<std::string, TypeId> env;
    for (std::size_t i = 0; i < gparams.size() && i < gargs.size(); ++i)
        env[std::string(gparams[i].name)] = gargs[i];
    bool ok = true;
    for (std::size_t i = 0; i < gparams.size() && i < gargs.size(); ++i) {
        bool takes_length = false;
        if (InterfaceValues(a_).is_interface(gargs[i])) {
            ok = false;
            if (span)
                a_.report_once(
                    Code::S0062,
                    support::format("'{}' cannot stand for the interface '{}', "
                                    "which is no type of a value",
                                    gparams[i].name,
                                    a_.mod_.types.to_string(gargs[i])),
                    *span, "write the function for a pointer to the interface");
            continue;
        }
        for (const ast::TypeNode* node : gparams[i].bounds) {
            const auto bound = resolve_bound(node, env);
            takes_length |= bound && bound->kind == Bound::Length;
            ok = bound && check_bound(gargs[i], *bound, span) && ok;
        }
        if (ok && !takes_length && Lengths(a_).is_length(gargs[i])) {
            ok = false;
            if (span)
                a_.report_once(
                    Code::S0008,
                    support::format("'{}' is a length, but '{}' stands for a type",
                                    a_.mod_.types.to_string(gargs[i]),
                                    gparams[i].name),
                    *span);
        }
    }
    return ok;
}

std::vector<TypeId>
Bounds::declare_params(std::span<const ast::GenericParam> generics,
                               std::map<std::string, TypeId>& env)
{
    std::vector<TypeId> params;
    for (const auto& g : generics) {
        const TypeId id =
            a_.mod_.types.intern_type_param(std::string(g.name));
        params.push_back(id);
        env[std::string(g.name)] = id;
        a_.param_bounds_.erase(id);
    }
    for (std::size_t i = 0; i < generics.size(); ++i) {
        for (const ast::TypeNode* node : generics[i].bounds) {
            if (auto bound = resolve_bound(node, env))
                a_.param_bounds_[params[i]].push_back(std::move(*bound));
        }
    }
    return params;
}

void Bounds::check_body(const std::string& name,
                                const ast::FunDecl* decl,
                                const std::string& owner,
                                const std::map<std::string, TypeId>& env)
{
    if (decl->body != nullptr)
        a_.lower_function(name, decl, owner, env, false);
    check_defaults(name, decl, owner, env);
}

void Bounds::check_defaults(const std::string& name,
                                    const ast::FunDecl* decl,
                                    const std::string& owner,
                                    const std::map<std::string, TypeId>& env)
{
    if (!a_.checked_defaults_.insert(decl).second)
        return;
    for (std::size_t i = 0; i < decl->params.size(); ++i) {
        const ast::Param& param = decl->params[i];
        if (param.default_value == nullptr)
            continue;
        if (default_reads_params(*decl, i)) {
            const std::string computes = Calls(a_).declare_default(name, i);
            a_.lower_function(computes, a_.fn_sigs_.at(computes).ast, owner, env,
                           false);
            continue;
        }
        // A function without parameters, since this default uses none.
        const ast::Stmt* use = a_.derived_code_.make<ast::Stmt>(
            ast::Stmt{.span = param.span,
                      .kind = ast::VarDeclStmt{.is_const = true,
                                               .name = param.name,
                                               .tuple_names = {},
                                               .type = param.type,
                                               .init = param.default_value}});
        const auto* body = a_.derived_code_.make<ast::BlockStmt>(ast::BlockStmt{
            .label = {},
            .stmts = a_.derived_code_.alloc_span(std::vector{use}),
            .span = param.span});
        ast::FunDecl alone = *decl;
        alone.params = {};
        alone.ret_type = nullptr;
        alone.body = body;
        FnSig sig = a_.fn_sigs_.at(name);
        sig.param_types.clear();
        sig.ret_type = a_.mod_.types.void_ty();
        sig.ast = a_.derived_code_.make<ast::FunDecl>(alone);
        const std::string own_name =
            support::format("{}$default${}", name, param.name);
        a_.fn_sigs_[own_name] = sig;
        a_.lower_function(own_name, sig.ast, owner, env, false);
    }
}

void Bounds::check_concrete_defaults()
{
    std::vector<std::string> names;
    for (const auto& [name, sig] : a_.fn_sigs_) {
        if (!sig.is_generic && sig.ast != nullptr &&
            !a_.checked_defaults_.contains(sig.ast))
            names.push_back(name);
    }
    static const std::map<std::string, TypeId> kNoTypes;
    for (const std::string& name : names) {
        const FnSig sig = a_.fn_sigs_.at(name);
        const auto env = a_.method_type_envs_.find(name);
        check_defaults(name, sig.ast, sig.owner_struct,
                       env != a_.method_type_envs_.end() ? env->second : kNoTypes);
    }
}

void
Bounds::check_generic_methods(
    const std::string& owner, std::span<const ast::FunDecl* const> methods,
    const std::map<std::string, TypeId>& outer)
{
    const auto outer_bounds = a_.param_bounds_;
    for (const ast::FunDecl* m : methods) {
        if (m->generics.empty() && !OutsideMethods::has_owner_bounds(*m))
            continue;
        const std::string name = support::format("{}.{}", owner, m->name);
        auto env = m->owner.empty() ? outer : a_.method_type_envs_.at(name);
        a_.param_bounds_ = outer_bounds;
        OutsideMethods(a_).add_owner_bounds(*m, env);
        const ScopedModulePrefix in_module(a_.cur_module_prefix_, module_prefix_of(owner));
        declare_params(m->generics, env);
        FnSig sig = a_.fn_sigs_.at(name);
        a_.resolve_fun_signature(sig, env, owner);
        a_.fn_sigs_[name + "$check"] = sig;
        check_body(name + "$check", m, owner, env);
    }
    a_.param_bounds_ = outer_bounds;
}

void Bounds::check_generic_types()
{
    struct Template {
        std::map<std::string, TypeId> env = {};
        std::map<TypeId, std::vector<Bound>> bounds = {};
        std::vector<const ast::FunDecl*> methods = {};
    };
    std::map<std::string, Template> templates;
    // Methods are only queued while some function is being lowered.
    HirFunction nowhere;
    const auto instantiate = [&](const std::string& base,
                                 const auto* decl) {
        if (decl->generics.empty())
            return;
        a_.param_bounds_.clear();
        Template t;
        const ScopedModulePrefix in_module(a_.cur_module_prefix_, module_prefix_of(base));
        const auto params = declare_params(decl->generics, t.env);
        t.bounds = a_.param_bounds_;
        t.methods = OutsideMethods(a_).methods_of(base, decl->methods);
        a_.cur_fn_ = &nowhere;
        TypeId self = kInvalidTypeId;
        if constexpr (std::is_same_v<std::decay_t<decltype(*decl)>,
                                     ast::StructDecl>)
            self = Generics(a_).instantiate_generic_struct(base, decl, params,
                                              decl->span);
        else
            self = Generics(a_).instantiate_generic_enum(base, decl, params,
                                            decl->span);
        a_.cur_fn_ = nullptr;
        if (self != a_.mod_.types.error_ty())
            templates.emplace(a_.mod_.types.mangle(base, params), std::move(t));
    };
    for (const auto& [name, decl] : a_.struct_decls_)
        instantiate(name, decl);
    for (const auto& [name, decl] : a_.enum_decls_)
        instantiate(name, decl);

    // One template may have instantiated another, so all of the queue
    // belongs to them. Lowering a body can grow it.
    std::set<std::string> checked;
    for (std::size_t i = 0; i < a_.pending_mono_funs_.size(); ++i) {
        const PendingMonoFun body = a_.pending_mono_funs_[i];
        const auto t = templates.find(body.owner_struct);
        // Those with bounds of their own are checked below, as written.
        if (t == templates.end() || OutsideMethods::has_owner_bounds(*body.ast) ||
            !checked.insert(body.canonical_name).second)
            continue;
        a_.param_bounds_ = t->second.bounds;
        check_body(body.canonical_name, body.ast, body.owner_struct,
                   body.type_env);
    }
    for (const auto& [owner, t] : templates) {
        a_.param_bounds_ = t.bounds;
        check_generic_methods(owner, t.methods, t.env);
    }
}

void Bounds::check_generic_functions()
{
    std::vector<std::string> names;
    for (const auto& [name, sig] : a_.fn_sigs_) {
        if (sig.is_generic && sig.owner_struct.empty() &&
            sig.ast != nullptr)
            names.push_back(name);
    }
    for (const std::string& name : names) {
        a_.param_bounds_.clear();
        std::map<std::string, TypeId> env;
        FnSig sig = a_.fn_sigs_.at(name);
        const ScopedModulePrefix in_module(a_.cur_module_prefix_, sig.module_prefix);
        declare_params(sig.ast->generics, env);
        a_.resolve_fun_signature(sig, env, {});
        sig.is_generic = false;
        a_.fn_sigs_[name + "$check"] = sig;
        check_body(name + "$check", sig.ast, {}, env);
    }
    a_.param_bounds_.clear();
    for (const auto& [name, decl] : a_.struct_decls_) {
        if (decl->generics.empty())
            check_generic_methods(name, OutsideMethods(a_).methods_of(name, decl->methods), {});
    }
    for (const auto& [name, decl] : a_.enum_decls_) {
        if (decl->generics.empty())
            check_generic_methods(name, OutsideMethods(a_).methods_of(name, decl->methods), {});
    }
}

} // namespace slang::sema
