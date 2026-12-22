/// @file
/// @brief Resolution of written types.

#include "interface_values.hpp"
#include "lengths.hpp"
#include "generics.hpp"
#include "module_analyzer.hpp"
#include "operator_methods.hpp"

#include "slang/support/format.hpp"
#include "syntax_queries.hpp"

#include <cstddef>
#include <map>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>
#include "slang/diag/codes.hpp"
#include "slang/ast/types.hpp"

namespace slang::sema {

using namespace slang::hir;

TypeId
ModuleAnalyzer::resolve_type(const ast::TypeNode* node,
                             const std::map<std::string, TypeId>& type_env,
                             const std::string& self_struct)
{
    const InterfaceUse use = std::exchange(interface_use_, InterfaceUse::None);
    if (node == nullptr)
        return mod_.types.void_ty();

    // A type with a part that has an error is that error, so that nothing else is
    // reported about it.
    bool has_error = false;
    const auto part = [&](const ast::TypeNode* inner) {
        const TypeId type = resolve_type(inner, type_env, self_struct);
        has_error = has_error || type == mod_.types.error_ty();
        return type;
    };
    const auto whole = [&](TypeId type) {
        return has_error ? mod_.types.error_ty() : type;
    };
    return std::visit(
        [&](const auto& t) -> TypeId {
            using T = std::decay_t<decltype(t)>;
            if constexpr (std::is_same_v<T, ast::NamedType>) {
                if (t.path.empty())
                    return mod_.types.error_ty();
                // A type parameter hides a declaration of the same name.
                if (t.path.size() == 1) {
                    const auto param = type_env.find(std::string(t.path[0]));
                    if (param != type_env.end()) {
                        if (!Lengths(*this).is_length(param->second))
                            return param->second;
                        report_once(Code::S0008,
                                    support::format("'{}' is a length, not a type",
                                                    t.path[0]),
                                    node->span);
                        return mod_.types.error_ty();
                    }
                }
                std::string name = resolve_local_or_qualified(t.path.back());
                if (t.path.size() >= 2) {
                    if (const std::string* imported =
                            find_import(t.path[0], node->span))
                        name = imported_item(*imported, t.path[1], node->span);
                }

                if (name == "Self") {
                    if (!self_struct.empty() &&
                        struct_name_to_type_.contains(self_struct)) {
                        return struct_name_to_type_.at(self_struct);
                    }
                    if (!self_struct.empty() &&
                        enum_name_to_type_.contains(self_struct)) {
                        return enum_name_to_type_.at(self_struct);
                    }
                    if (!self_struct.empty() &&
                        interface_name_to_type_.contains(self_struct)) {
                        return interface_name_to_type_.at(self_struct);
                    }
                    diag_.report(Code::S0006, "'Self' used outside struct/enum/interface",
                                 node->span);
                    return mod_.types.error_ty();
                }

                // Built-in generic handles: Task![T], Chan![T]
                if (name == "Task" && t.generic_args.size() == 1) {
                    return whole(mod_.types.intern_task(part(t.generic_args[0])));
                }
                if (name == "String")
                    return mod_.types.string_ty();
                if (name == "Chan" && t.generic_args.size() == 1) {
                    return whole(mod_.types.intern_chan(part(t.generic_args[0])));
                }
                if (name == "Union" && !t.generic_args.empty()) {
                    std::vector<TypeId> members;
                    members.reserve(t.generic_args.size());
                    for (const ast::TypeNode* ga : t.generic_args)
                        members.push_back(part(ga));
                    return whole(mod_.types.intern_union(std::move(members)));
                }
                if (name == "Simd") {
                    if (t.generic_args.size() != 2) {
                        diag_.report(
                            Code::S0009,
                            support::format("'Simd' expects 2 type arguments, got {}",
                                            t.generic_args.size()),
                            node->span,
                            "write 'Simd![T, N]', such as 'Simd![u32, 4]'");
                        return mod_.types.error_ty();
                    }
                    const TypeId elem = part(t.generic_args[0]);
                    const TypeId lanes_arg = Lengths(*this).argument(
                        t.generic_args[1], type_env, self_struct);
                    if (has_error || lanes_arg == mod_.types.error_ty())
                        return mod_.types.error_ty();
                    if (!is_type_param(elem) &&
                        !mod_.types.is_valid_simd_elem(elem)) {
                        diag_.report(
                            Code::S0008,
                            support::format(
                                "type '{}' cannot be a 'Simd' lane element",
                                mod_.types.to_string(elem)),
                            t.generic_args[0]->span,
                            "use i8, i16, i32, i64, u8, u16, u32, u64, f32, or f64");
                        return mod_.types.error_ty();
                    }
                    if (const auto* len = std::get_if<LengthType>(
                            &mod_.types.get(lanes_arg).kind)) {
                        if (!TypeTable::is_valid_simd_lanes(len->value)) {
                            diag_.report(
                                Code::S0008,
                                support::format(
                                    "Simd lane count '{}' must be a power of two between 2 and 64",
                                    len->value),
                                t.generic_args[1]->span,
                                "use 2, 4, 8, 16, 32, or 64");
                            return mod_.types.error_ty();
                        }
                        return mod_.types.intern_simd(
                            elem, static_cast<std::uint32_t>(len->value));
                    }
                    if (is_type_param(lanes_arg) &&
                        has_bound(lanes_arg, Bound::Length))
                        return mod_.types.intern_simd(elem, 0, lanes_arg);
                    diag_.report(
                        Code::S0008,
                        "Simd lane count must be a compile-time power-of-two constant in 2..64",
                        t.generic_args[1]->span,
                        "write for example 'Simd![u32, 4]'");
                    return mod_.types.error_ty();
                }

                if (auto bi = mod_.types.resolve_builtin(name))
                    return *bi;

                if (name == "std.core.Lent" && t.generic_args.size() == 1)
                    return OperatorMethods(*this).lent_type(
                        part(t.generic_args[0]));

                if (alias_decls_.contains(name)) {
                    if (!resolving_aliases_.insert(name).second) {
                        diag_.report(
                            Code::S0002,
                            support::format("cyclic type alias '{}'", name),
                            node->span);
                        return mod_.types.error_ty();
                    }
                    const auto* adecl = alias_decls_.at(name);
                    std::map<std::string, TypeId> sub_env = type_env;
                    for (std::size_t i = 0;
                         i < adecl->generics.size() &&
                         i < t.generic_args.size();
                         ++i) {
                        sub_env[std::string(adecl->generics[i].name)] =
                            Lengths(*this).argument(t.generic_args[i],
                                                    type_env, self_struct);
                    }
                    // The names in it are those of the alias's own module.
                    const ScopedModulePrefix in_module(cur_module_prefix_,
                                                       module_prefix_of(name));
                    const TypeId res =
                        resolve_type(adecl->target, sub_env, self_struct);
                    resolving_aliases_.erase(name);
                    return res;
                }

                if (struct_decls_.contains(name)) {
                    const auto* sdecl = struct_decls_.at(name);
                    if (!sdecl->generics.empty()) {
                        return Generics(*this).instantiate_generic_struct(
                            name, sdecl, t.generic_args, type_env,
                            self_struct, node->span);
                    }
                    return struct_name_to_type_.at(name);
                }

                if (enum_decls_.contains(name)) {
                    const auto* edecl = enum_decls_.at(name);
                    if (!edecl->generics.empty()) {
                        return Generics(*this).instantiate_generic_enum(
                            name, edecl, t.generic_args, type_env,
                            self_struct, node->span);
                    }
                    return enum_name_to_type_.at(name);
                }

                if (interface_name_to_type_.contains(name)) {
                    std::vector<TypeId> args;
                    for (const ast::TypeNode* arg : t.generic_args)
                        args.push_back(part(arg));
                    return InterfaceValues(*this).named(name, std::move(args),
                                                        use, node->span);
                }

                diag_.report(Code::S0006,
                             support::format("unknown type '{}'", name),
                             node->span, near_type(t.path.back(), node->span));
                return mod_.types.error_ty();
            } else if constexpr (std::is_same_v<T, ast::PointerType>) {
                interface_use_ = InterfaceUse::Value;
                return whole(
                    mod_.types.intern_pointer(part(t.pointee), t.is_mut));
            } else if constexpr (std::is_same_v<T, ast::SliceType>) {
                return whole(mod_.types.intern_slice(part(t.elem), t.is_mut));
            } else if constexpr (std::is_same_v<T, ast::ArrayType>) {
                const TypeId elem = part(t.elem);
                const auto array =
                    Lengths(*this).array_of(elem, t.length, type_env);
                return array ? whole(*array) : mod_.types.error_ty();
            } else if constexpr (std::is_same_v<T, ast::LengthArg>) {
                report_once(Code::S0008,
                            "a number stands where a type is expected",
                            node->span);
                return mod_.types.error_ty();
            } else if constexpr (std::is_same_v<T, ast::FunType>) {
                FunctionType ft;
                for (const ast::TypeNode* p : t.params)
                    ft.params.push_back(part(p));
                ft.ret = t.ret != nullptr ? part(t.ret) : mod_.types.void_ty();
                return whole(mod_.types.intern_function(std::move(ft)));
            } else if constexpr (std::is_same_v<T, ast::TupleType>) {
                std::vector<TypeId> elems;
                elems.reserve(t.elems.size());
                for (const ast::TypeNode* el : t.elems)
                    elems.push_back(part(el));
                return whole(mod_.types.intern_tuple(std::move(elems)));
            } else {
                return mod_.types.error_ty();
            }
        },
        node->kind);
}

} // namespace slang::sema
