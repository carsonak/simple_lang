/// @file
/// @brief Module symbol indexing: declarations, signatures, and methods.

#include "outside_methods.hpp"
#include "bounds.hpp"
#include "constants.hpp"
#include "module_analyzer.hpp"
#include "name_case.hpp"
#include "operator_methods.hpp"

#include "syntax_queries.hpp"
#include "slang/support/format.hpp"
#include "slang/support/spelling.hpp"
#include "slang/support/target_features.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>
#include "slang/diag/codes.hpp"
#include "slang/ast/declarations.hpp"
#include "slang/ast/types.hpp"
#include "slang/hir/items.hpp"

namespace slang::sema {

using namespace slang::hir;

void ModuleAnalyzer::index_program_items(const ast::Program* prog,
                                         std::string_view prefix)
{
    if (prog == nullptr)
        return;
    for (const ast::Item* item : prog->items) {
        std::visit(
            [this, prefix, prog](const auto& decl) {
                using T = std::decay_t<decltype(decl)>;
                if constexpr (std::is_same_v<T, ast::StructDecl>) {
                    register_struct_decl(&decl, prefix);
                } else if constexpr (std::is_same_v<T, ast::EnumDecl>) {
                    register_enum_decl(&decl, prefix);
                } else if constexpr (std::is_same_v<
                                         T, ast::InterfaceDecl>) {
                    register_interface_decl(&decl, prefix);
                } else if constexpr (std::is_same_v<
                                         T, ast::TypeAliasDecl>) {
                    register_alias_decl(&decl, prefix);
                } else if constexpr (std::is_same_v<T, ast::ConstDecl>) {
                    register_const_decl(&decl, prefix);
                } else if constexpr (std::is_same_v<T, ast::FunDecl>) {
                    if (prog->is_test_file)
                        test_files_.insert(decl.span.start.file);
                    check_function_marks(decl, prog->is_test_file &&
                                               decl.owner.empty(),
                                         prefix.starts_with("std."));
                    if (decl.owner.empty())
                        register_fun_decl(&decl, prefix);
                }
            },
            item->kind);
    }
}

void ModuleAnalyzer::index_imports(const ast::Program* prog)
{
    if (prog == nullptr)
        return;
    check_name_cases(*prog, [this](std::string_view name, NameCase wanted,
                                   source::SourceSpan span) {
        report_once(Code::W0005,
                    support::format("'{}' is not written in {}", name,
                                    to_string(wanted)),
                    span, support::format("write '{}'", respell(name, wanted)));
    });
    for (const auto& import : prog->imports) {
        if (import.path.empty())
            continue;
        std::string module;
        for (const std::string_view part : import.path) {
            if (!module.empty())
                module += '.';
            module += part;
        }
        const std::string name(import.alias.empty() ? import.path.back()
                                                    : import.alias);
        const auto [known, is_new] =
            import_aliases_[import.span.start.file].try_emplace(name, module);
        if (!is_new && known->second != module)
            diag_.report(Code::S0001,
                         support::format("'{}' already names the module '{}'",
                                         name, known->second),
                         import.span, "give one of them a name: 'import ... as ...'");
        else if (!std::ranges::binary_search(prog->names, std::string_view(name)))
            report_once(Code::W0002,
                        support::format("the module '{}' is imported but not used",
                                        module),
                        import.span, "remove the import");
    }
}

void
ModuleAnalyzer::pass1_index_symbols(
    std::span<const ast::Program* const> programs,
    std::span<const ImportedModule> imports)
{
    for (const auto& imp : imports) {
        for (const ast::Program* prog : imp.programs) {
            index_imports(prog);
            index_program_items(prog, imp.canonical_name);
        }
    }
    for (const ast::Program* prog : programs) {
        index_imports(prog);
        index_program_items(prog, {});
    }

    for (const auto& imp : imports) {
        for (const ast::Program* prog : imp.programs)
            OutsideMethods(*this).attach(prog, imp.canonical_name);
    }
    for (const ast::Program* prog : programs)
        OutsideMethods(*this).attach(prog, {});

    // Resolve concrete struct fields, enum payloads, interface methods,
    // module constants, and non-generic function signatures.
    auto prefix_of = [](std::string_view cname) -> std::string {
        const auto dot = cname.rfind('.');
        return dot == std::string_view::npos
                   ? std::string{}
                   : std::string(cname.substr(0, dot));
    };
    for (const auto& [name, decl] : struct_decls_) {
        if (!decl->generics.empty())
            continue;
        cur_module_prefix_ = prefix_of(name);
        populate_concrete_struct(name, decl, {});
        cur_module_prefix_.clear();
    }

    for (const auto& [name, decl] : enum_decls_) {
        if (!decl->generics.empty())
            continue;
        cur_module_prefix_ = prefix_of(name);
        populate_concrete_enum(name, decl, {});
        cur_module_prefix_.clear();
    }

    for (const auto& [name, decl] : interface_decls_) {
        cur_module_prefix_ = prefix_of(name);
        populate_interface(name, decl);
        cur_module_prefix_.clear();
    }

    for (const auto& [name, decl] : const_decls_) {
        cur_module_prefix_ = prefix_of(name);
        Constants(*this).resolve_top_const(name, decl);
        cur_module_prefix_.clear();
    }

    for (auto& [name, sig] : fn_sigs_) {
        if (sig.is_generic || sig.ast == nullptr ||
            !sig.owner_struct.empty())
            continue;
        cur_module_prefix_ = sig.module_prefix;
        resolve_fun_signature(sig, {}, sig.owner_struct);
        cur_module_prefix_.clear();
    }
}

void ModuleAnalyzer::check_duplicate(std::string_view name,
                                     source::SourceSpan span)
{
    const std::string key(name);
    if (!top_symbols_.insert(key).second) {
        diag_.report(
            Code::S0001, support::format("duplicate top-level symbol '{}'", name),
            span);
    }
}

void ModuleAnalyzer::check_signature_names(const ast::FunDecl& decl)
{
    check_unique(decl.generics, "type parameter");
    check_unique(decl.params, "parameter");
}

void ModuleAnalyzer::check_function_marks(const ast::FunDecl& decl, bool may_test,
                                          bool is_in_std)
{
    static constexpr std::array<std::string_view, 8> kFunctionMarks{
        "inline", "noinline", "no_profile", "intrinsic",
        "test",   "traps",    "unsafe",     "target_feature"};
    for (const ast::Attribute& mark : decl.attrs) {
        if (mark.name == "unsafe" && !mark.arg.empty() && mark.arg != "call") {
            diag_.report(Code::S0052,
                         support::format("'@[unsafe]' takes only 'call', not '{}'", mark.arg),
                         mark.span, "write '@[unsafe(call)]' or '@[unsafe]'");
            continue;
        }
        if (mark.name == "target_feature") {
            std::string bad;
            if (!support::parse_target_feature_list(mark.arg, bad)) {
                support::Closest near(bad);
                support::offer_target_features(near);
                diag_.report(
                    Code::S0052,
                    bad.empty()
                        ? std::string("'@[target_feature]' requires a non-empty comma-separated feature list")
                        : support::format("unknown target feature '{}'", bad),
                    mark.span,
                    bad.empty()
                        ? std::string("write for example '@[target_feature(\"aes,pclmul\")]'")
                        : near.hint());
            }
            continue;
        }
        if (std::ranges::contains(kFunctionMarks, mark.name))
            continue;
        // Says that the runtime has the functions which stop and resume a coroutine for
        // this one; a program cannot provide them.
        if (mark.name == "suspends" && decl.is_extern && is_in_std)
            continue;
        support::Closest near(mark.name);
        for (const std::string_view known : kFunctionMarks)
            near.offer(known);
        diag_.report(Code::S0052,
                     support::format("a function has no mark '{}'", mark.name),
                     mark.span, near.hint());
    }
    const auto find = [&decl](std::string_view name) {
        return std::ranges::find(decl.attrs, name, &ast::Attribute::name);
    };
    const auto test = find("test");
    const auto traps = find("traps");
    if (traps != decl.attrs.end()) {
        const auto code = diag::find_code(traps->arg);
        if (test == decl.attrs.end())
            diag_.report(Code::S0045, "'@[traps]' is only for tests",
                         traps->span, "add '@[test]'");
        else if (!code || diag::info(*code).kind != diag::CodeKind::Trap)
            diag_.report(Code::S0045,
                         support::format("'{}' is not the code of a trap",
                                         traps->arg),
                         traps->span, "write for example '@[traps(\"RT0010\")]'");
    }
    if (test == decl.attrs.end())
        return;
    if (!may_test)
        diag_.report(Code::S0045,
                     "a test is a function of its own in a file named "
                     "'*_test.sl'",
                     test->span);
    else if (!decl.generics.empty())
        diag_.report(Code::S0045, "a test cannot have type parameters",
                     test->span, "call the generic function from a test");
    else if (!decl.params.empty())
        diag_.report(Code::S0045, "a test takes no parameters", test->span);
}

void ModuleAnalyzer::report_duplicate(std::string_view what,
                                      std::string_view name,
                                      source::SourceSpan span)
{
    report_once(Code::S0001, support::format("duplicate {} '{}'", what, name),
                span);
}

void ModuleAnalyzer::register_struct_decl(const ast::StructDecl* decl,
                                          std::string_view prefix)
{
    const std::string name = qualify_name(prefix, decl->name);
    check_duplicate(name, decl->span);
    check_unique(decl->generics, "type parameter");
    check_unique(decl->fields, "field");
    check_unique(decl->methods, "method");
    for (const ast::FunDecl* m : decl->methods) {
        check_signature_names(*m);
        check_function_marks(*m, false);
    }
    check_struct_marks(*decl);
    struct_decls_[name] = decl;
    if (decl->generics.empty()) {
        const auto sid = static_cast<std::uint32_t>(mod_.structs.size());
        mod_.structs.push_back(HirStruct{
            .id = sid,
            .name = name,
            .is_pub = decl->is_pub,
            .is_packed = decl->is_packed,
            .keeps_order = has_mark(decl->attrs, "layout"),
            .is_cell = has_mark(decl->attrs, "cell"),
            .derives_order = has_mark(decl->attrs, "derive"),
            .no_dup = has_mark(decl->attrs, "no_dup"),
            .coroutines = coroutine_use(*decl),
        });
        struct_name_to_id_[name] = sid;
        struct_name_to_type_[name] = mod_.types.intern_struct(sid, name);
    }
}

void ModuleAnalyzer::check_struct_marks(const ast::StructDecl& decl)
{
    const auto names = [](const ast::TypeNode* type, std::string_view name) {
        const auto* named = std::get_if<ast::NamedType>(&type->kind);
        return named != nullptr && named->path.size() == 1 &&
               named->path[0] == name;
    };
    const bool has_raw = std::ranges::any_of(
        decl.fields, [&](const auto& f) { return names(f.type, "RawPtr"); });
    const bool is_unsafe_author = std::ranges::any_of(
        decl.methods, [](const ast::FunDecl* m) {
            return std::ranges::contains(m->attrs, "unsafe",
                                         &ast::Attribute::name);
        });
    for (const ast::Attribute& mark : decl.attrs) {
        std::string why;
        std::string hint;
        if (mark.name == "cell") {
            if (!is_unsafe_author)
                why = "only a struct with '@[unsafe]' methods can change "
                      "through a '*T'";
        } else if (mark.name == "layout") {
            if (mark.arg != "c")
                why = "write '@[layout(c)]', to keep the fields in the order "
                      "they are written";
            else if (decl.is_packed)
                why = "a packed struct keeps its order already";
        } else if (mark.name == "derive") {
            if (mark.arg != "Ord")
                why = "write '@[derive(Ord)]', for '<' and '<=>' by fields; "
                      "'==' needs no mark";
        } else if (mark.name == "no_dup") {
            if (!mark.arg.empty())
                why = "write '@[no_dup]' with no arguments";
        } else if (mark.name != "coroutines") {
            why = support::format("a struct has no mark '{}'", mark.name);
            support::Closest near(mark.name);
            for (const std::string_view known :
                 {"cell", "layout", "derive", "coroutines", "no_dup"})
                near.offer(known);
            hint = near.hint();
        } else if (mark.arg != "any" && mark.arg != "one") {
            why = "write '@[coroutines(any)]' or '@[coroutines(one)]'";
        } else if (has_raw == (mark.arg == "one")) {
            why = has_raw ? "a struct with a 'RawPtr' stays in one coroutine "
                            "without this mark"
                          : "this mark only changes a struct with a 'RawPtr' "
                            "field";
        }
        if (!why.empty())
            diag_.report(Code::S0052, std::move(why), mark.span, std::move(hint));
    }
}

void ModuleAnalyzer::register_enum_decl(const ast::EnumDecl* decl,
                                        std::string_view prefix)
{
    const std::string name = qualify_name(prefix, decl->name);
    check_duplicate(name, decl->span);
    check_unique(decl->generics, "type parameter");
    check_unique(decl->variants, "variant");
    check_unique(decl->methods, "method");
    for (const ast::FunDecl* m : decl->methods) {
        check_signature_names(*m);
        check_function_marks(*m, false);
    }
    for (const ast::Attribute& mark : decl->attrs) {
        if (mark.name == "no_dup") {
            if (!mark.arg.empty())
                diag_.report(Code::S0052,
                             "write '@[no_dup]' with no arguments",
                             mark.span);
        } else if (mark.name != "derive" || mark.arg != "Ord") {
            diag_.report(Code::S0052,
                         support::format("an enum has no mark '{}'", mark.name),
                         mark.span, "write '@[derive(Ord)]' or '@[no_dup]'");
        }
    }
    enum_decls_[name] = decl;
    if (decl->generics.empty()) {
        const auto eid = static_cast<std::uint32_t>(mod_.enums.size());
        mod_.enums.push_back(HirEnum{
            .id = eid,
            .name = name,
            .is_pub = decl->is_pub,
            .derives_order = has_mark(decl->attrs, "derive"),
            .no_dup = has_mark(decl->attrs, "no_dup"),
        });
        enum_name_to_id_[name] = eid;
        enum_name_to_type_[name] = mod_.types.intern_enum(eid, name);
    }
}

void ModuleAnalyzer::register_interface_decl(const ast::InterfaceDecl* decl,
                                             std::string_view prefix)
{
    const std::string name = qualify_name(prefix, decl->name);
    check_duplicate(name, decl->span);
    check_unique(decl->generics, "type parameter");
    check_unique(decl->methods, "method");
    for (const ast::FunDecl* m : decl->methods)
        check_signature_names(*m);
    interface_decls_[name] = decl;
    const auto iid = static_cast<std::uint32_t>(mod_.interfaces.size());
    mod_.interfaces.push_back(HirInterface{
        .id = iid,
        .name = name,
        .is_pub = decl->is_pub,
    });
    interface_name_to_id_[name] = iid;
    interface_name_to_type_[name] =
        mod_.types.intern_interface(iid, name, {}, true);
    for (const ast::Attribute& mark : decl->attrs) {
        if (mark.name == "coroutines" && mark.arg == "any")
            mod_.interfaces[iid].is_sendable = true;
        else
            diag_.report(Code::S0052,
                         support::format("an interface has no mark '{}'",
                                         mark.name),
                         mark.span,
                         "the only one is '@[coroutines(any)]', whose values can "
                         "go to other coroutines");
    }
}

void ModuleAnalyzer::register_alias_decl(const ast::TypeAliasDecl* decl,
                                         std::string_view prefix)
{
    const std::string name = qualify_name(prefix, decl->name);
    check_duplicate(name, decl->span);
    alias_decls_[name] = decl;
}

void ModuleAnalyzer::register_const_decl(const ast::ConstDecl* decl,
                                         std::string_view prefix)
{
    const std::string name = qualify_name(prefix, decl->name);
    check_duplicate(name, decl->span);
    const_decls_[name] = decl;
}

void ModuleAnalyzer::register_fun_decl(const ast::FunDecl* decl,
                                       std::string_view prefix)
{
    const std::string name =
        decl->is_extern ? std::string(decl->name)
                        : qualify_name(prefix, decl->name);
    if (decl->is_extern && fn_sigs_.contains(name))
        return;
    check_duplicate(name, decl->span);
    check_signature_names(*decl);
    fn_sigs_[name] = FnSig{
        .name = name,
        .ast = decl,
        .owner_struct = {},
        .module_prefix = std::string(prefix),
        .is_generic = !decl->generics.empty(),
    };
}

void
ModuleAnalyzer::populate_concrete_struct(
    const std::string& canonical_name, const ast::StructDecl* decl,
    const std::map<std::string, TypeId>& type_env)
{
    const auto dot_pos = canonical_name.rfind('.');
    const std::string mod_pref =
        dot_pos == std::string::npos
            ? std::string{}
            : canonical_name.substr(0, dot_pos);
    const std::string prev_pref = cur_module_prefix_;
    cur_module_prefix_ = mod_pref;

    const std::uint32_t sid = struct_name_to_id_.at(canonical_name);
    mod_.structs[sid].fields.clear();
    mod_.structs[sid].methods.clear();

    std::vector<HirStructField> fields;
    fields.reserve(decl->fields.size());
    for (const auto& f : decl->fields) {
        fields.push_back(HirStructField{
            .name = std::string(f.name),
            .type = resolve_type(f.type, type_env, canonical_name),
            .is_pub = f.is_pub,
            .span = f.span,
        });
    }
    mod_.structs[sid].fields = std::move(fields);

    auto methods =
        register_methods(canonical_name, mod_pref,
                         OutsideMethods(*this).methods_of(
                             qualify_name(mod_pref, decl->name),
                                    decl->methods),
                         decl->generics, type_env);
    auto& hs = mod_.structs[sid];
    hs.methods = std::move(methods);
    const bool has_drop = std::ranges::any_of(
        decl->methods,
        [](const ast::FunDecl* m) { return m->name == "drop"; });
    if (has_drop) {
        hs.implements_drop = true;
        hs.drop_fn_name = support::format("{}.drop", canonical_name);
    }
    // Only std containers name a method `relocate` for the compiler.
    if ((canonical_name.starts_with("std.collections.") ||
         canonical_name.starts_with("std.core.Owned") ||
         canonical_name == "std.core.String") &&
        std::ranges::any_of(decl->methods, [](const ast::FunDecl* m) {
            return m->name == "relocate";
        })) {
        hs.relocate_fn_name = support::format("{}.relocate", canonical_name);
    }
    cur_module_prefix_ = prev_pref;
}

std::vector<std::string>
ModuleAnalyzer::register_methods(const std::string& owner,
                                 const std::string& mod_pref,
                                 std::span<const ast::FunDecl* const> decls,
                                 std::span<const ast::GenericParam> generics,
                                 const std::map<std::string, TypeId>& type_env)
{
    std::vector<std::string> names;
    for (const ast::FunDecl* m : decls) {
        const std::string mname = support::format("{}.{}", owner, m->name);
        names.push_back(mname);
        FnSig sig{
            .name = mname,
            .ast = m,
            .owner_struct = owner,
            .module_prefix = mod_pref,
            // One with bounds of its own is made when it is first called.
            .is_generic = !m->generics.empty() || OutsideMethods::has_owner_bounds(*m),
        };
        auto env = m->owner.empty() ? type_env
                                    : OutsideMethods::rename_params(*m, generics, type_env);
        if (!sig.is_generic)
            resolve_fun_signature(sig, env, owner);
        check_called_by_language(sig);
        if (!sig.is_generic || !m->generics.empty())
            OperatorMethods(*this).check_signature(sig);
        fn_sigs_[mname] = std::move(sig);
        method_type_envs_[mname] = std::move(env);
        // The language calls `fmt` and `repr` by itself when a value is
        // printed, so an instance that meets their bounds gets them now.
        if ((m->name == "fmt" || m->name == "repr") && m->generics.empty() &&
            OutsideMethods::has_owner_bounds(*m) &&
            std::ranges::none_of(type_env, [this](const auto& entry) {
                return Bounds(*this).mentions_param(entry.second);
            }) &&
            OutsideMethods(*this).meets_owner_bounds(mname, std::nullopt))
            OutsideMethods(*this).make_bounded_method(mname, m->span);
    }
    return names;
}

void ModuleAnalyzer::check_called_by_language(const FnSig& sig)
{
    const ast::FunDecl& m = *sig.ast;
    const bool is_drop = m.name == "drop";
    if (!is_drop && m.name != "fmt" && m.name != "repr")
        return;
    const auto is_wanted = [&] {
        // With bounds on the type, the signature is not known yet.
        if (!m.generics.empty() || (sig.is_generic && is_drop))
            return false;
        if (sig.is_generic)
            return true;
        if (m.params.size() != (is_drop ? 1U : 2U) || !m.params[0].is_self ||
            sig.ret_type != mod_.types.void_ty())
            return false;
        const auto* self = std::get_if<PointerType>(
            &mod_.types.get(sig.param_types[0]).kind);
        return self != nullptr && self->is_mut == is_drop &&
               (is_drop || sig.param_types[1] ==
                               mod_.types.intern_pointer(
                                   struct_name_to_type_.at("std.core.FmtBuf"), true));
    };
    if (is_wanted())
        return;
    diag_.report(
        Code::S0055,
        support::format("'{}' cannot have this signature, since the language "
                        "calls it by itself",
                        m.name),
        m.span,
        is_drop ? "write 'fun drop(self: *mut Self)'"
                : support::format("write 'fun {}(self: *Self, buf: *mut FmtBuf)', "
                                  "or take another name",
                                  m.name));
}

void
ModuleAnalyzer::queue_method_bodies(
    const std::string& owner, const std::vector<std::string>& methods)
{
    if (cur_fn_ == nullptr)
        return;
    for (const std::string& mname : methods) {
        const auto& sig = fn_sigs_.at(mname);
        if (!sig.is_generic && sig.ast != nullptr &&
            sig.ast->body != nullptr) {
            pending_mono_funs_.push_back(
                PendingMonoFun{mname, sig.ast, owner,
                               method_type_envs_.at(mname),
                               requested_at_});
        }
    }
}

source::SourceSpan ModuleAnalyzer::type_decl_span(const std::string& name) const
{
    if (auto it = struct_decls_.find(name); it != struct_decls_.end())
        return it->second->span;
    if (auto it = enum_decls_.find(name); it != enum_decls_.end())
        return it->second->span;
    return {};
}

void
ModuleAnalyzer::populate_concrete_enum(
    const std::string& canonical_name, const ast::EnumDecl* decl,
    const std::map<std::string, TypeId>& type_env)
{
    const auto dot_pos = canonical_name.rfind('.');
    const std::string prev_pref = cur_module_prefix_;
    cur_module_prefix_ =
        dot_pos == std::string::npos
            ? std::string{}
            : canonical_name.substr(0, dot_pos);
    const std::uint32_t eid = enum_name_to_id_.at(canonical_name);
    mod_.enums[eid].variants.clear();

    std::vector<HirEnumVariant> variants;
    std::uint32_t tag = 0;
    for (const auto& v : decl->variants) {
        HirEnumVariant hv{.name = std::string(v.name), .tag = tag++};
        for (const ast::TypeNode* fty : v.fields)
            hv.payload.push_back(resolve_type(fty, type_env, canonical_name));
        variants.push_back(std::move(hv));
    }
    mod_.enums[eid].variants = std::move(variants);
    const std::string mod_pref = cur_module_prefix_;
    const auto methods =
        register_methods(canonical_name, mod_pref,
                         OutsideMethods(*this).methods_of(
                             qualify_name(mod_pref, decl->name),
                                    decl->methods),
                         decl->generics, type_env);
    for (const ast::FunDecl* m : decl->methods) {
        if (m->name == "drop") {
            diag_.report(
                Code::S0029, "an enum cannot define its own destructor", m->span,
                "payloads are destroyed automatically; put the destructor on a payload type");
        }
    }
    queue_method_bodies(canonical_name, methods);
    cur_module_prefix_ = prev_pref;
}

void ModuleAnalyzer::populate_interface(const std::string& name,
                                        const ast::InterfaceDecl* decl)
{
    const std::uint32_t iid = interface_name_to_id_.at(name);
    std::map<std::string, TypeId> base_env;
    for (const auto& g : decl->generics)
        base_env[std::string(g.name)] = mod_.types.intern_type_param(std::string(g.name));
    // `Self` is a type parameter that each type that fits replaces, so it may
    // stand anywhere, even in `Result![Self, E]` of a function without `self`.
    base_env["Self"] = mod_.types.intern_type_param("Self");
    std::vector<HirInterfaceMethod> methods;
    for (const ast::FunDecl* m : decl->methods) {
        std::map<std::string, TypeId> m_env = base_env;
        const auto outer_bounds = param_bounds_;
        Bounds(*this).declare_params(m->generics, m_env);
        HirInterfaceMethod hm{.name = std::string(m->name)};
        for (const auto& p : m->params) {
            if (p.is_self) {
                hm.is_mut = p.is_mut_self;
                continue;
            }
            hm.params.push_back(resolve_type(p.type, m_env, name));
        }
        hm.ret = m->ret_type != nullptr ? resolve_type(m->ret_type, m_env, name)
                                        : mod_.types.void_ty();
        param_bounds_ = outer_bounds;
        methods.push_back(std::move(hm));
    }
    mod_.interfaces[iid].methods = std::move(methods);
}

void
ModuleAnalyzer::resolve_fun_signature(
    FnSig& sig, const std::map<std::string, TypeId>& type_env,
    const std::string& self_struct)
{
    sig.param_types.clear();
    for (const auto& p : sig.ast->params) {
        if (p.is_self) {
            TypeId self_ty = mod_.types.error_ty();
            if (const auto st = struct_name_to_type_.find(self_struct);
                st != struct_name_to_type_.end())
                self_ty = st->second;
            else if (const auto en = enum_name_to_type_.find(self_struct);
                     en != enum_name_to_type_.end())
                self_ty = en->second;
            if (p.is_ptr_self)
                self_ty = mod_.types.intern_pointer(self_ty, p.is_mut_self);
            sig.param_types.push_back(self_ty);
        } else {
            sig.param_types.push_back(
                resolve_type(p.type, type_env, self_struct));
        }
    }
    sig.ret_type = sig.ast->ret_type != nullptr
                       ? resolve_type(sig.ast->ret_type, type_env, self_struct)
                       : mod_.types.void_ty();
}

} // namespace slang::sema
