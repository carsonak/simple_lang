/// @file
/// @brief Methods written outside the body of their type.

#include "module_analyzer.hpp"
#include "operator_methods.hpp"

#include "slang/support/format.hpp"

#include <algorithm>
#include <cstddef>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>
#include "slang/diag/codes.hpp"
#include "slang/ast/declarations.hpp"
#include "slang/ast/types.hpp"

namespace slang::sema {

using namespace slang::hir;

void ModuleAnalyzer::attach_outside_methods(const ast::Program* prog,
                                            std::string_view prefix)
{
    if (prog == nullptr)
        return;
    for (const ast::Item* item : prog->items) {
        const auto* method = std::get_if<ast::FunDecl>(&item->kind);
        if (method == nullptr || method->owner.empty())
            continue;
        const std::string type = qualify_name(prefix, method->owner);
        const auto st = struct_decls_.find(type);
        const auto en = enum_decls_.find(type);
        if (method->owner.contains('.') ||
            (st == struct_decls_.end() && en == enum_decls_.end())) {
            diag_.report(Code::S0049,
                         support::format("this module declares no struct or "
                                         "enum '{}'",
                                         method->owner),
                         method->span,
                         "only the module of a type can give it methods; "
                         "write a function that takes the value");
            continue;
        }
        if (method->name == "new" || method->name == "drop") {
            diag_.report(Code::S0049,
                         support::format("'{}' belongs in the body of '{}'",
                                         method->name, method->owner),
                         method->span,
                         "there, whoever reads the type sees how its values "
                         "start and end");
            continue;
        }
        const auto generics = st != struct_decls_.end()
                                  ? st->second->generics
                                  : en->second->generics;
        if (method->owner_generics.size() != generics.size()) {
            diag_.report(Code::S0009,
                         support::format("'{}' has {} type parameter(s), not {}",
                                         method->owner, generics.size(),
                                         method->owner_generics.size()),
                         method->span,
                         generics.empty() ? ""
                                          : "name each: 'fun Type![T].method'");
            continue;
        }
        check_unique(method->owner_generics, "type parameter");
        check_signature_names(*method);
        const auto inside = st != struct_decls_.end()
                                ? st->second->methods
                                : en->second->methods;
        const auto same_name = [method](const ast::FunDecl* other) {
            return other->name == method->name;
        };
        auto& known = outside_methods_[type];
        if (std::ranges::any_of(inside, same_name) ||
            std::ranges::any_of(known, same_name)) {
            report_once(Code::S0001,
                        support::format("duplicate method '{}'", method->name),
                        method->span);
            continue;
        }
        known.push_back(method);
    }
}

std::vector<const ast::FunDecl*>
ModuleAnalyzer::methods_of(const std::string& type,
                           std::span<const ast::FunDecl* const> inside) const
{
    std::vector<const ast::FunDecl*> all(inside.begin(), inside.end());
    if (const auto it = outside_methods_.find(type);
        it != outside_methods_.end())
        all.insert(all.end(), it->second.begin(), it->second.end());
    return all;
}

bool ModuleAnalyzer::has_owner_bounds(const ast::FunDecl& method)
{
    return std::ranges::any_of(method.owner_generics, [](const auto& g) {
        return !g.bounds.empty();
    });
}

std::map<std::string, TypeId>
ModuleAnalyzer::rename_params(const ast::FunDecl& method,
                              std::span<const ast::GenericParam> declared,
                              const std::map<std::string, TypeId>& type_env)
{
    std::map<std::string, TypeId> env;
    for (std::size_t i = 0; i < declared.size(); ++i)
        env[std::string(method.owner_generics[i].name)] =
            type_env.at(std::string(declared[i].name));
    return env;
}

bool
ModuleAnalyzer::meets_owner_bounds(const std::string& method,
                                   std::optional<source::SourceSpan> span)
{
    const FnSig& sig = fn_sigs_.at(method);
    const auto& env = method_type_envs_.at(method);
    std::vector<TypeId> args;
    for (const auto& g : sig.ast->owner_generics)
        args.push_back(env.at(std::string(g.name)));
    return check_generic_bounds(sig.ast->owner_generics, args,
                                sig.module_prefix, span);
}

std::string ModuleAnalyzer::make_bounded_method(const std::string& method,
                                                source::SourceSpan span)
{
    FnSig& sig = fn_sigs_.at(method);
    if (!sig.is_generic)
        return method;
    sig.is_generic = false;
    const auto& env = method_type_envs_.at(method);
    {
        const ScopedModulePrefix in_module(cur_module_prefix_, sig.module_prefix);
        resolve_fun_signature(sig, env, sig.owner_struct);
    }
    OperatorMethods(*this).check_signature(sig);
    pending_mono_funs_.push_back(
        PendingMonoFun{method, sig.ast, sig.owner_struct, env,
                       requested_at_.value_or(span)});
    return method;
}

void
ModuleAnalyzer::add_owner_bounds(const ast::FunDecl& method,
                                 const std::map<std::string, TypeId>& env)
{
    for (const auto& g : method.owner_generics) {
        for (const ast::TypeNode* node : g.bounds) {
            if (auto bound = resolve_bound(node, env))
                param_bounds_[env.at(std::string(g.name))].push_back(
                    std::move(*bound));
        }
    }
}

} // namespace slang::sema
