/// @file
/// @brief Resolution of written types.

#include "module_analyzer.hpp"

#include "slang/support/format.hpp"

#include <cstddef>
#include <map>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

namespace slang::sema {

using namespace slang::hir;

TypeId
ModuleAnalyzer::resolve_type(const ast::TypeNode* node,
                             const std::map<std::string, TypeId>& type_env,
                             const std::string& self_struct)
{
    if (node == nullptr)
        return mod_.types.void_ty();

    return std::visit(
        [this, node, &type_env, &self_struct](const auto& t) -> TypeId {
            using T = std::decay_t<decltype(t)>;
            if constexpr (std::is_same_v<T, ast::NamedType>) {
                if (t.path.empty())
                    return mod_.types.error_ty();
                // A type parameter hides a declaration of the same name.
                if (t.path.size() == 1) {
                    const auto param = type_env.find(std::string(t.path[0]));
                    if (param != type_env.end())
                        return param->second;
                }
                std::string name = resolve_local_or_qualified(t.path.back());
                if (t.path.size() >= 2) {
                    if (const std::string* imported =
                            find_import(t.path[0], node->span))
                        name = support::format("{}.{}", *imported, t.path[1]);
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
                    return mod_.types.intern_task(resolve_part(
                        t.generic_args[0], type_env, self_struct));
                }
                if (name == "String")
                    return mod_.types.string_ty();
                // Memory a container manages itself (see is_raw_ptr_name).
                if (name == "RawPtr" && t.generic_args.empty())
                    return mod_.types.intern_pointer(
                        mod_.types.intern_unsigned(8), true);
                if (name == "Chan" && t.generic_args.size() == 1) {
                    return mod_.types.intern_chan(resolve_part(
                        t.generic_args[0], type_env, self_struct));
                }
                if (name == "Union" && !t.generic_args.empty()) {
                    std::vector<TypeId> members;
                    members.reserve(t.generic_args.size());
                    for (const ast::TypeNode* ga : t.generic_args) {
                        members.push_back(
                            resolve_part(ga, type_env, self_struct));
                    }
                    return mod_.types.intern_union(std::move(members));
                }

                if (auto bi = mod_.types.resolve_builtin(name))
                    return *bi;

                if (name == "FmtBuf" || name == "SlangFmtBuf")
                    return mod_.types.void_ty();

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
                            resolve_type(t.generic_args[i], type_env,
                                         self_struct);
                    }
                    const TypeId res =
                        resolve_type(adecl->target, sub_env, self_struct);
                    resolving_aliases_.erase(name);
                    return res;
                }

                if (struct_decls_.contains(name)) {
                    const auto* sdecl = struct_decls_.at(name);
                    if (!sdecl->generics.empty()) {
                        return instantiate_generic_struct(
                            name, sdecl, t.generic_args, type_env,
                            self_struct, node->span);
                    }
                    return struct_name_to_type_.at(name);
                }

                if (enum_decls_.contains(name)) {
                    const auto* edecl = enum_decls_.at(name);
                    if (!edecl->generics.empty()) {
                        return instantiate_generic_enum(
                            name, edecl, t.generic_args, type_env,
                            self_struct, node->span);
                    }
                    return enum_name_to_type_.at(name);
                }

                if (interface_name_to_type_.contains(name))
                    return interface_name_to_type_.at(name);

                diag_.report(Code::S0006,
                             support::format("unknown type '{}'", name),
                             node->span);
                return mod_.types.error_ty();
            } else if constexpr (std::is_same_v<T, ast::PointerType>) {
                const TypeId inner =
                    resolve_type(t.pointee, type_env, self_struct);
                return mod_.types.intern_pointer(inner, t.is_mut);
            } else if constexpr (std::is_same_v<T, ast::SliceType>) {
                const TypeId elem =
                    resolve_part(t.elem, type_env, self_struct);
                return mod_.types.intern_slice(elem, t.is_mut);
            } else if constexpr (std::is_same_v<T, ast::ArrayType>) {
                const TypeId elem =
                    resolve_part(t.elem, type_env, self_struct);
                const auto length = array_length(t.length);
                return length ? mod_.types.intern_array(elem, *length)
                              : mod_.types.error_ty();
            } else if constexpr (std::is_same_v<T, ast::FunType>) {
                FunctionType ft;
                for (const ast::TypeNode* p : t.params)
                    ft.params.push_back(resolve_part(p, type_env, self_struct));
                ft.ret = t.ret != nullptr
                             ? resolve_part(t.ret, type_env, self_struct)
                             : mod_.types.void_ty();
                return mod_.types.intern_function(std::move(ft));
            } else if constexpr (std::is_same_v<T, ast::TupleType>) {
                std::vector<TypeId> elems;
                elems.reserve(t.elems.size());
                for (const ast::TypeNode* el : t.elems)
                    elems.push_back(resolve_part(el, type_env, self_struct));
                return mod_.types.intern_tuple(std::move(elems));
            } else {
                return mod_.types.error_ty();
            }
        },
        node->kind);
}

TypeId
ModuleAnalyzer::resolve_part(const ast::TypeNode* node,
                             const std::map<std::string, TypeId>& type_env,
                             const std::string& self_struct)
{
    const TypeId type = resolve_type(node, type_env, self_struct);
    return type;
}

std::string
ModuleAnalyzer::mangle_generic(std::string_view base,
                               const std::vector<TypeId>& args) const
{
    std::string out(base);
    for (TypeId a : args) {
        out += "__";
        for (char c : mod_.types.to_string(a)) {
            if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                (c >= '0' && c <= '9')) {
                out.push_back(c);
            } else {
                out.push_back('_');
            }
        }
    }
    return out;
}

} // namespace slang::sema
