/// @file
/// @brief Implementation of Pass 1 module symbol indexing and Pass 2 Typed HIR lowering.

#include "slang/sema/sema.hpp"

#include "json_derive.hpp"
#include "borrow_check.hpp"
#include "ownership.hpp"
#include "place.hpp"
#include "type_check.hpp"
#include "slang/hir/drop_info.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <format>
#include <limits>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <tuple>
#include <unordered_map>
#include <utility>
#include <vector>

namespace slang::sema {

namespace {

using namespace slang::hir;

/// @brief Tests whether @p value fits inside a signed `bits`-bit two's-complement integer.
/// @param value Exact BigInt literal value.
/// @param bits Bit width (`1..65535`).
/// @return `true` if `-2^(bits-1) <= value <= 2^(bits-1) - 1`.
bool fits_signed_bits(const BigInt& value, std::uint32_t bits)
{
    if (bits == 64) {
        static const BigInt kMin(std::numeric_limits<std::int64_t>::min());
        static const BigInt kMax(std::numeric_limits<std::int64_t>::max());
        return value >= kMin && value <= kMax;
    }
    const auto half =
        BigInt(2).checked_pow(static_cast<std::int64_t>(bits - 1));
    if (!half)
        return false;
    const BigInt min_val = -(*half);
    const BigInt max_val = (*half) - BigInt(1);
    return value >= min_val && value <= max_val;
}

/// @brief Tests whether @p value fits inside an unsigned `bits`-bit integer.
/// @param value Exact BigInt literal value.
/// @param bits Bit width (`1..65535`).
/// @return `true` if `0 <= value <= 2^bits - 1`.
bool fits_unsigned_bits(const BigInt& value, std::uint32_t bits)
{
    if (value.is_negative())
        return false;
    if (bits == 64) {
        static const BigInt kMax =
            BigInt::from_u64(std::numeric_limits<std::uint64_t>::max());
        return value <= kMax;
    }
    const auto limit = BigInt(2).checked_pow(static_cast<std::int64_t>(bits));
    if (!limit)
        return false;
    return value < *limit;
}

/// @brief Tests whether @p text is well-formed UTF-8, without overlong forms,
///        surrogates, or code points past U+10FFFF.
bool is_utf8(std::string_view text)
{
    for (std::size_t i = 0; i < text.size();) {
        const auto lead = static_cast<unsigned char>(text[i]);
        std::size_t length = 1;
        std::uint32_t low = 0;
        std::uint32_t code = lead;
        if (lead >= 0x80) {
            if (lead >= 0xC2 && lead <= 0xDF) {
                length = 2;
                low = 0x80;
                code = lead & 0x1FU;
            } else if (lead >= 0xE0 && lead <= 0xEF) {
                length = 3;
                low = 0x800;
                code = lead & 0x0FU;
            } else if (lead >= 0xF0 && lead <= 0xF4) {
                length = 4;
                low = 0x10000;
                code = lead & 0x07U;
            } else {
                return false;
            }
        }
        if (text.size() - i < length)
            return false;
        for (std::size_t k = 1; k < length; ++k) {
            const auto next = static_cast<unsigned char>(text[i + k]);
            if ((next & 0xC0U) != 0x80U)
                return false;
            code = (code << 6U) | (next & 0x3FU);
        }
        if (code < low || code > 0x10FFFF ||
            (code >= 0xD800 && code <= 0xDFFF))
            return false;
        i += length;
    }
    return true;
}

/// @brief Internal Pass 1 + Pass 2 semantic analysis context for a single module.
class ModuleAnalyzer {
public:
    ModuleAnalyzer(std::string_view module_name, diag::DiagnosticEngine& diag,
                   support::Logger* logger)
        : diag_(diag), logger_(logger)
    {
        mod_.name = std::string(module_name);
    }

    HirModule run(std::span<const ast::Program* const> programs,
                  std::span<const ImportedModule> imports = {})
    {
        support::ScopedPhaseTimer timer(logger_, support::LogCategory::Sema,
                                        "analyze_module");
        pass1_index_symbols(programs, imports);
        pass2_lower_bodies();
        check_finite_layouts();
        check_types(
            mod_,
            [this](TypeId actual, TypeId expected) {
                return is_type_compatible(actual, expected);
            },
            diag_);
        check_ownership(mod_, diag_);
        check_borrows(mod_, diag_);
        propagate_call_graph_effects();
        return std::move(mod_);
    }

    /// @brief Checks the body of every generic function where it is written,
    ///        with its type parameters standing for unknown types.
    ///
    /// Only what a bound promises may be done with such a value. The analyzer
    /// is used up afterwards: instances made of placeholder types are not code.
    /// @param programs Files of the module.
    /// @param imports Imported modules.
    void check_generics(std::span<const ast::Program* const> programs,
                        std::span<const ImportedModule> imports)
    {
        pass1_index_symbols(programs, imports);
        const std::size_t signature_work = pending_mono_funs_.size();
        check_generic_types();
        check_generic_functions();
        check_types(
            mod_,
            [this](TypeId actual, TypeId expected) {
                return is_type_compatible(actual, expected);
            },
            diag_);
        pending_mono_funs_.resize(signature_work);
    }

private:
    /// @brief What a type argument must support.
    struct Bound {
        enum Kind : std::uint8_t { Numeric, Ord, Eq, Hash, Interface };
        Kind kind = Interface;
        TypeId iface = kInvalidTypeId;  ///< For `Interface`.
        std::vector<TypeId> args = {};  ///< Type arguments of the interface.
    };
    struct ScopeLocal {
        LocalId id = 0;
        std::string name;
        TypeId type = kInvalidTypeId;
        bool is_const = false;
        bool moved = false;
        std::optional<std::size_t> origin_region_depth;
        std::optional<LocalId> origin_region_local;
        std::optional<ConstValue> const_val;
    };

    /// @brief Type that the `yield` statements of one construct agree on.
    struct YieldInfo {
        /// Required type, or the type found so far; invalid while unknown.
        TypeId type = kInvalidTypeId;
        /// Literals that chose `type` by their default. They adapt to the first
        /// yielded value that has a type of its own.
        std::vector<HirExpr*> literals = {};
    };

    struct ScopeFrame {
        std::string label = {};
        bool is_loop = false;
        bool is_region = false;
        std::optional<LocalId> region_local = std::nullopt;
        YieldInfo* yields = nullptr; ///< Null when `yield` cannot target the scope.
        std::vector<LocalId> declared_locals = {};
    };

    struct FnSig {
        std::string name = {};
        const ast::FunDecl* ast = nullptr;
        std::string owner_struct = {};
        std::string module_prefix = {};
        bool is_generic = false;
        std::vector<TypeId> param_types = {};
        TypeId ret_type = kInvalidTypeId;
        bool allocates = false;
        bool is_suspending = false;
    };

    std::string qualify_name(std::string_view prefix,
                             std::string_view name) const
    {
        if (prefix.empty())
            return std::string(name);
        return std::format("{}.{}", prefix, name);
    }

    std::string resolve_local_or_qualified(std::string_view name) const
    {
        if (!cur_module_prefix_.empty()) {
            const std::string q = std::format("{}.{}", cur_module_prefix_, name);
            if (fn_sigs_.contains(q) || struct_decls_.contains(q) ||
                enum_decls_.contains(q) || const_decls_.contains(q) ||
                alias_decls_.contains(q) || interface_decls_.contains(q)) {
                return q;
            }
        }
        return std::string(name);
    }

    void index_program_items(const ast::Program* prog,
                             std::string_view prefix)
    {
        if (prog == nullptr)
            return;
        for (const ast::Item* item : prog->items) {
            std::visit(
                [this, prefix](const auto& decl) {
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
                        register_fun_decl(&decl, prefix);
                    }
                },
                item->kind);
        }
    }

    void pass1_index_symbols(std::span<const ast::Program* const> programs,
                             std::span<const ImportedModule> imports)
    {
        // Step 1a: Register imported modules under `<canonical_name>.<sym>` and aliases.
        for (const auto& imp : imports) {
            import_aliases_[imp.alias] = imp.canonical_name;
            import_aliases_[imp.canonical_name] = imp.canonical_name;
            for (const ast::Program* prog : imp.programs)
                index_program_items(prog, imp.canonical_name);
        }

        // Step 1b: Register current module's top-level names and import aliases.
        for (const ast::Program* prog : programs) {
            if (prog == nullptr)
                continue;
            for (const auto& imp : prog->imports) {
                if (!imp.path.empty()) {
                    std::string canon;
                    for (std::size_t i = 0; i < imp.path.size(); ++i) {
                        if (i > 0) canon.push_back('.');
                        canon += imp.path[i];
                    }
                    const std::string alias =
                        imp.alias.empty() ? std::string(imp.path.back())
                                          : std::string(imp.alias);
                    import_aliases_[alias] = canon;
                }
            }
            index_program_items(prog, {});
        }

        // Step 1c: Resolve concrete struct fields, enum payloads, interface methods,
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
            resolve_top_const(name, decl);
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

    void check_duplicate(std::string_view name, source::SourceSpan span)
    {
        const std::string key(name);
        if (!top_symbols_.insert(key).second) {
            diag_.report_error(
                "S0001", std::format("duplicate top-level symbol '{}'", name),
                span);
        }
    }

    /// @brief Reports names that occur twice in @p items (`S0001`).
    /// @param items Declarations with a `name` and a `span`.
    /// @param what Kind of declaration, for the message.
    template <typename Items>
    void check_unique(const Items& items, std::string_view what)
    {
        std::set<std::string_view> seen;
        for (const auto& item : items) {
            const auto& decl = deref_item(item);
            if (decl.name != "_" && !seen.insert(decl.name).second)
                report_once("S0001",
                            std::format("duplicate {} '{}'", what, decl.name),
                            decl.span);
        }
    }

    template <typename Item>
    static const Item& deref_item(const Item& item)
    {
        return item;
    }

    static const ast::FunDecl& deref_item(const ast::FunDecl* item)
    {
        return *item;
    }

    /// @brief Checks the type and value parameter names of one function.
    void check_signature_names(const ast::FunDecl& decl)
    {
        check_unique(decl.generics, "type parameter");
        check_unique(decl.params, "parameter");
    }

    void register_struct_decl(const ast::StructDecl* decl,
                              std::string_view prefix = {})
    {
        const std::string name = qualify_name(prefix, decl->name);
        check_duplicate(name, decl->span);
        check_unique(decl->generics, "type parameter");
        check_unique(decl->fields, "field");
        check_unique(decl->methods, "method");
        for (const ast::FunDecl* m : decl->methods)
            check_signature_names(*m);
        struct_decls_[name] = decl;
        if (decl->generics.empty()) {
            const auto sid = static_cast<std::uint32_t>(mod_.structs.size());
            mod_.structs.push_back(HirStruct{
                .id = sid,
                .name = name,
                .is_pub = decl->is_pub,
                .is_packed = decl->is_packed,
            });
            struct_name_to_id_[name] = sid;
            struct_name_to_type_[name] = mod_.types.intern_struct(sid, name);
        }
    }

    void register_enum_decl(const ast::EnumDecl* decl,
                            std::string_view prefix = {})
    {
        const std::string name = qualify_name(prefix, decl->name);
        check_duplicate(name, decl->span);
        check_unique(decl->generics, "type parameter");
        check_unique(decl->variants, "variant");
        check_unique(decl->methods, "method");
        for (const ast::FunDecl* m : decl->methods)
            check_signature_names(*m);
        enum_decls_[name] = decl;
        if (decl->generics.empty()) {
            const auto eid = static_cast<std::uint32_t>(mod_.enums.size());
            mod_.enums.push_back(HirEnum{
                .id = eid,
                .name = name,
                .is_pub = decl->is_pub,
            });
            enum_name_to_id_[name] = eid;
            enum_name_to_type_[name] = mod_.types.intern_enum(eid, name);
        }
    }

    void register_interface_decl(const ast::InterfaceDecl* decl,
                                 std::string_view prefix = {})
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
        interface_name_to_type_[name] = mod_.types.intern_interface(iid, name);
    }

    void register_alias_decl(const ast::TypeAliasDecl* decl,
                             std::string_view prefix = {})
    {
        const std::string name = qualify_name(prefix, decl->name);
        check_duplicate(name, decl->span);
        alias_decls_[name] = decl;
    }

    void register_const_decl(const ast::ConstDecl* decl,
                             std::string_view prefix = {})
    {
        const std::string name = qualify_name(prefix, decl->name);
        check_duplicate(name, decl->span);
        const_decls_[name] = decl;
    }

    void register_fun_decl(const ast::FunDecl* decl,
                           std::string_view prefix = {})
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

    /// @brief Returns whether a field type is written as `RawPtr`.
    /// @param node Field type annotation.
    [[nodiscard]] static bool is_raw_ptr_name(const ast::TypeNode* node)
    {
        const auto* named =
            node != nullptr ? std::get_if<ast::NamedType>(&node->kind) : nullptr;
        return named != nullptr && named->path.size() == 1 &&
               named->path[0] == "RawPtr" && named->generic_args.empty();
    }

    void populate_concrete_struct(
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
                .type = resolve_part(f.type, type_env, canonical_name),
                .is_pub = f.is_pub,
                .is_raw = is_raw_ptr_name(f.type),
            });
        }
        mod_.structs[sid].fields = std::move(fields);

        auto methods =
            register_methods(canonical_name, mod_pref, decl->methods, type_env);
        auto& hs = mod_.structs[sid];
        hs.methods = std::move(methods);
        const bool has_drop = std::ranges::any_of(
            decl->methods,
            [](const ast::FunDecl* m) { return m->name == "drop"; });
        if (has_drop) {
            hs.implements_drop = true;
            hs.drop_fn_name = std::format("{}.drop", canonical_name);
        }
        // Only std containers name a method `relocate` for the compiler.
        if ((canonical_name.starts_with("std.collections.") ||
             canonical_name.starts_with("std.core.Owned")) &&
            std::ranges::any_of(decl->methods, [](const ast::FunDecl* m) {
                return m->name == "relocate";
            })) {
            hs.relocate_fn_name = std::format("{}.relocate", canonical_name);
        }
        cur_module_prefix_ = prev_pref;
    }

    /// @brief Registers the methods of a concrete struct or enum.
    /// @param owner Canonical name of the type.
    /// @param mod_pref Module the type was declared in.
    /// @param decls Method declarations.
    /// @param type_env Type arguments of the owning instance.
    /// @return Canonical method names in declaration order.
    std::vector<std::string>
    register_methods(const std::string& owner, const std::string& mod_pref,
                     std::span<const ast::FunDecl* const> decls,
                     const std::map<std::string, TypeId>& type_env)
    {
        std::vector<std::string> names;
        for (const ast::FunDecl* m : decls) {
            const std::string mname = std::format("{}.{}", owner, m->name);
            names.push_back(mname);
            FnSig sig{
                .name = mname,
                .ast = m,
                .owner_struct = owner,
                .module_prefix = mod_pref,
                .is_generic = !m->generics.empty(),
            };
            if (!sig.is_generic)
                resolve_fun_signature(sig, type_env, owner);
            fn_sigs_[mname] = std::move(sig);
            method_type_envs_[mname] = type_env;
        }
        return names;
    }

    /// @brief Queues the bodies of methods that came up while lowering another
    ///        body; earlier ones are picked up by `pass2_lower_bodies`.
    /// @param owner Canonical name of the owning type.
    /// @param methods Canonical method names.
    /// @param type_env Type arguments of the owning instance.
    void queue_method_bodies(const std::string& owner,
                             const std::vector<std::string>& methods,
                             const std::map<std::string, TypeId>& type_env)
    {
        if (cur_fn_ == nullptr)
            return;
        for (const std::string& mname : methods) {
            const auto& sig = fn_sigs_.at(mname);
            if (!sig.is_generic && sig.ast != nullptr &&
                sig.ast->body != nullptr) {
                pending_mono_funs_.push_back(
                    PendingMonoFun{mname, sig.ast, owner, type_env});
            }
        }
    }

    /// @brief Reports structs/enums that contain themselves by value (infinite size).
    void check_finite_layouts()
    {
        enum class Mark : std::uint8_t { White, Grey, Black };
        std::unordered_map<TypeId, Mark> marks;
        auto visit = [this, &marks](auto&& self, TypeId id) -> void {
            const auto kind = mod_.types.get(id).kind;
            const bool nominal = std::holds_alternative<StructType>(kind) ||
                                 std::holds_alternative<EnumType>(kind);
            if (nominal) {
                Mark& mark = marks[id];
                if (mark == Mark::Black)
                    return;
                if (mark == Mark::Grey) {
                    diag_.report_error(
                        "S0021",
                        std::format("type '{}' contains itself by value and has infinite size",
                                    mod_.types.to_string(id)),
                        type_decl_span(mod_.types.to_string(id)),
                        "store the recursive part behind a pointer or a collection such as Vec");
                    mark = Mark::Black;
                    return;
                }
                mark = Mark::Grey;
            }
            if (const auto* st = std::get_if<StructType>(&kind)) {
                for (const auto& f : mod_.structs[st->struct_id].fields)
                    self(self, f.type);
            } else if (const auto* et = std::get_if<EnumType>(&kind)) {
                for (const auto& v : mod_.enums[et->enum_id].variants) {
                    for (const TypeId p : v.payload)
                        self(self, p);
                }
            } else if (const auto* ar = std::get_if<ArrayType>(&kind)) {
                self(self, ar->elem);
            } else if (const auto* tt = std::get_if<TupleType>(&kind)) {
                for (const TypeId el : tt->elems)
                    self(self, el);
            } else if (const auto* ut = std::get_if<UnionType>(&kind)) {
                for (const TypeId m : ut->members)
                    self(self, m);
            }
            if (nominal)
                marks[id] = Mark::Black;
        };
        for (const auto& [name, id] : struct_name_to_type_)
            visit(visit, id);
        for (const auto& [name, id] : enum_name_to_type_)
            visit(visit, id);
    }

    /// @brief Finds the declaration span of a struct/enum by canonical name.
    /// @param name Canonical or monomorphized type name.
    /// @return Declaration span, or an empty span for synthesized types.
    source::SourceSpan type_decl_span(const std::string& name) const
    {
        if (auto it = struct_decls_.find(name); it != struct_decls_.end())
            return it->second->span;
        if (auto it = enum_decls_.find(name); it != enum_decls_.end())
            return it->second->span;
        return {};
    }

    void populate_concrete_enum(const std::string& canonical_name,
                                const ast::EnumDecl* decl,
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
                hv.payload.push_back(resolve_part(fty, type_env, canonical_name));
            variants.push_back(std::move(hv));
        }
        mod_.enums[eid].variants = std::move(variants);
        const std::string mod_pref = cur_module_prefix_;
        const auto methods =
            register_methods(canonical_name, mod_pref, decl->methods, type_env);
        for (const ast::FunDecl* m : decl->methods) {
            if (m->name == "drop") {
                diag_.report_error(
                    "S0029", "an enum cannot define its own destructor", m->span,
                    "payloads are destroyed automatically; put the destructor on a payload type");
            }
        }
        queue_method_bodies(canonical_name, methods, type_env);
        cur_module_prefix_ = prev_pref;
    }

    void populate_interface(const std::string& name,
                            const ast::InterfaceDecl* decl)
    {
        const std::uint32_t iid = interface_name_to_id_.at(name);
        std::map<std::string, TypeId> base_env;
        for (const auto& g : decl->generics)
            base_env[std::string(g.name)] = mod_.types.intern_type_param(std::string(g.name));
        std::vector<HirInterfaceMethod> methods;
        for (const ast::FunDecl* m : decl->methods) {
            std::map<std::string, TypeId> m_env = base_env;
            for (const auto& g : m->generics)
                m_env[std::string(g.name)] = mod_.types.intern_type_param(std::string(g.name));
            HirInterfaceMethod hm{.name = std::string(m->name)};
            for (const auto& p : m->params) {
                if (p.is_self)
                    continue;
                hm.params.push_back(resolve_type(p.type, m_env, name));
            }
            hm.ret = m->ret_type != nullptr ? resolve_type(m->ret_type, m_env, name)
                                            : mod_.types.void_ty();
            methods.push_back(std::move(hm));
        }
        mod_.interfaces[iid].methods = std::move(methods);
    }

    void resolve_fun_signature(FnSig& sig,
                               const std::map<std::string, TypeId>& type_env,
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
                else if (p.type != nullptr)
                    self_ty = resolve_type(p.type, type_env, self_struct);
                sig.param_types.push_back(self_ty);
            } else {
                sig.param_types.push_back(
                    resolve_part(p.type, type_env, self_struct));
            }
        }
        sig.ret_type = sig.ast->ret_type != nullptr
                           ? resolve_part(sig.ast->ret_type, type_env, self_struct)
                           : mod_.types.void_ty();
    }

    void resolve_top_const(const std::string& name, const ast::ConstDecl* decl)
    {
        if (resolved_consts_.contains(name))
            return;
        if (!resolving_consts_.insert(name).second) {
            diag_.report_error(
                "S0002", std::format("cyclic const initializer for '{}'", name),
                decl->span);
            return;
        }
        // Names in the initializer are looked up in the constant's module.
        const auto dot = name.rfind('.');
        const std::string outer = std::exchange(
            cur_module_prefix_,
            dot == std::string::npos ? std::string{} : name.substr(0, dot));
        define_const(name, decl);
        cur_module_prefix_ = outer;
        resolving_consts_.erase(name);
    }

    /// @brief Returns the type a constant has when none is written.
    [[nodiscard]] TypeId const_value_type(const ConstValue& value) const
    {
        if (const auto* number = std::get_if<BigInt>(&value))
            return default_int_type_for_literal(*number);
        if (std::holds_alternative<double>(value))
            return mod_.types.f64_ty();
        if (std::holds_alternative<bool>(value))
            return mod_.types.bool_ty();
        if (std::holds_alternative<std::uint32_t>(value))
            return mod_.types.char_ty();
        if (std::holds_alternative<std::string>(value))
            return mod_.types.str_ty();
        return mod_.types.error_ty();
    }

    /// @brief Reports a folded value that cannot have type @p type.
    /// @param what Names the value in the message.
    void require_const_type(const ConstValue& value, TypeId type,
                            std::string_view what, source::SourceSpan span)
    {
        if (const auto* text = std::get_if<std::string>(&value))
            require_text(*text, span);
        if (type == mod_.types.error_ty())
            return;
        const TypeTable& types = mod_.types;
        const bool fits = std::visit(
            [&](const auto& v) {
                using V = std::decay_t<decltype(v)>;
                if constexpr (std::is_same_v<V, BigInt>)
                    return types.is_numeric(type);
                else if constexpr (std::is_same_v<V, double>)
                    return types.is_float(type);
                else if constexpr (std::is_same_v<V, bool>)
                    return type == types.bool_ty();
                else if constexpr (std::is_same_v<V, std::uint32_t>)
                    return type == types.char_ty();
                else if constexpr (std::is_same_v<V, std::string>)
                    return type == types.str_ty();
                else
                    return true;
            },
            value);
        if (!fits) {
            diag_.report_error("S0010",
                               std::format("{} is not a '{}'", what,
                                           mod_.types.to_string(type)),
                               span);
        } else if (const auto* number = std::get_if<BigInt>(&value)) {
            validate_int_fits_type(*number, type, span);
        }
    }

    /// @brief Folds one module constant and records it.
    void define_const(const std::string& name, const ast::ConstDecl* decl)
    {
        const TypeId expected = decl->type != nullptr
                                    ? resolve_type(decl->type, {}, {})
                                    : kInvalidTypeId;
        if (const auto* list =
                std::get_if<ast::ArrayLitExpr>(&decl->init->kind)) {
            define_const_array(name, decl, *list, expected);
            return;
        }

        auto val = eval_const_expr(decl->init, expected);
        if (!val.has_value()) {
            diag_.report_error(
                "S0003",
                std::format("module const '{}' requires a compile-time constant initializer",
                            name),
                decl->span);
            return;
        }

        const TypeId type = expected != kInvalidTypeId ? expected
                                                       : const_value_type(*val);
        require_const_type(*val, type,
                           std::format("the value of '{}'", name),
                           decl->init->span);
        resolved_consts_[name] = std::pair<TypeId, ConstValue>{type, *val};
        mod_.consts.push_back(HirConst{
            .name = name,
            .is_pub = decl->is_pub,
            .type = type,
            .value = std::move(*val),
        });
    }

    /// @brief Folds a constant array, written as a list or `[value; length]`.
    /// @param expected Written type, or `kInvalidTypeId`.
    void define_const_array(const std::string& name,
                            const ast::ConstDecl* decl,
                            const ast::ArrayLitExpr& list, TypeId expected)
    {
        if (expected == mod_.types.error_ty())
            return;
        TypeId elem = kInvalidTypeId;
        std::optional<std::uint64_t> wanted;
        if (expected != kInvalidTypeId) {
            const auto* array =
                std::get_if<ArrayType>(&mod_.types.get(expected).kind);
            if (array == nullptr) {
                diag_.report_error(
                    "S0010",
                    std::format("'{}' is given an array, not a '{}'", name,
                                mod_.types.to_string(expected)),
                    decl->init->span, "write its type as '[N]T'");
                return;
            }
            elem = array->elem;
            wanted = array->length;
        }

        std::vector<ConstValue> values;
        for (const ast::Expr* item : list.elements) {
            // `0 as u8` states the element type.
            const ast::Expr* value = item;
            if (const auto* cast = std::get_if<ast::CastExpr>(&item->kind)) {
                const TypeId to = resolve_type(cast->target_type, {}, {});
                if (elem == kInvalidTypeId)
                    elem = to;
                if (to == elem)
                    value = cast->operand;
            }
            auto folded = eval_const_expr(value, elem);
            if (!folded.has_value()) {
                diag_.report_error(
                    "S0003",
                    std::format("module const '{}' requires a compile-time constant initializer",
                                name),
                    item->span);
                return;
            }
            if (elem == kInvalidTypeId)
                elem = const_value_type(*folded);
            require_const_type(*folded, elem,
                               std::format("an element of '{}'", name),
                               item->span);
            values.push_back(std::move(*folded));
        }
        if (elem == kInvalidTypeId) {
            diag_.report_error("S0010",
                               std::format("'{}' needs a type", name),
                               decl->span, "write its type as '[0]T'");
            return;
        }
        const auto& kind = mod_.types.get(elem).kind;
        if (!std::holds_alternative<SignedIntType>(kind) &&
            !std::holds_alternative<UnsignedIntType>(kind) &&
            !std::holds_alternative<FloatType>(kind) &&
            elem != mod_.types.bool_ty() && elem != mod_.types.char_ty() &&
            elem != mod_.types.str_ty()) {
            if (elem != mod_.types.error_ty())
                diag_.report_error(
                    "S0003",
                    std::format("a constant array cannot hold '{}'",
                                mod_.types.to_string(elem)),
                    decl->init->span,
                    "use numbers, 'bool', 'char', or 'str'");
            return;
        }

        const std::uint64_t length = list.repeat != nullptr
                                         ? array_length(list.repeat)
                                         : values.size();
        if (wanted.has_value() && *wanted != length) {
            diag_.report_error(
                "S0010",
                std::format("'{}' has {} element(s), not {}", name, length,
                            *wanted),
                decl->init->span);
            return;
        }
        const TypeId type = mod_.types.intern_array(elem, length);
        resolved_consts_[name] =
            std::pair<TypeId, ConstValue>{type, std::monostate{}};
        mod_.consts.push_back(HirConst{
            .name = name,
            .is_pub = decl->is_pub,
            .type = type,
            .value = std::monostate{},
            .elements = std::move(values),
        });
    }

    // ========================================================================
    // Type Resolution & Generic Instantiation
    // ========================================================================

    TypeId resolve_type(const ast::TypeNode* node,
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
                    std::string name = resolve_local_or_qualified(t.path.back());
                    if (t.path.size() >= 2 &&
                        import_aliases_.contains(std::string(t.path[0]))) {
                        name = std::format(
                            "{}.{}", import_aliases_.at(std::string(t.path[0])),
                            t.path[1]);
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
                        diag_.report_error("S0006", "'Self' used outside struct/enum/interface",
                                           node->span);
                        return mod_.types.error_ty();
                    }

                    if (type_env.contains(name))
                        return type_env.at(name);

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
                            diag_.report_error(
                                "S0002",
                                std::format("cyclic type alias '{}'", name),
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

                    diag_.report_error("S0006",
                                       std::format("unknown type '{}'", name),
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
                    return mod_.types.intern_array(elem, array_length(t.length));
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

    /// @brief Reports text that is not UTF-8 (`S0040`).
    void require_text(std::string_view text, source::SourceSpan span)
    {
        if (!is_utf8(text))
            report_once("S0040", "a 'str' holds text, and these bytes are not "
                        "UTF-8", span, "write 'b\"...\"' for arbitrary bytes");
    }

    /// @brief Evaluates the length of an array type or `[value; length]`.
    /// @return The length, or 0 after a diagnostic (`S0007`).
    std::uint64_t array_length(const ast::Expr* expr)
    {
        const auto value = eval_const_expr(expr, mod_.types.usize_ty());
        if (value && std::holds_alternative<BigInt>(*value)) {
            const auto& number = std::get<BigInt>(*value);
            if (!number.is_negative() && fits_unsigned_bits(number, 32))
                return std::stoull(number.to_string());
            report_once("S0007", "array length must be a non-negative u32",
                        expr->span);
            return 0;
        }
        report_once("S0007",
                    "array length must be a compile-time constant integer",
                    expr->span);
        return 0;
    }

    /// @brief Resolves the type of a parameter, result, member, or element,
    ///        none of which can be a region.
    TypeId resolve_part(const ast::TypeNode* node,
                        const std::map<std::string, TypeId>& type_env,
                        const std::string& self_struct)
    {
        const TypeId type = resolve_type(node, type_env, self_struct);
        return type;
    }

    std::string mangle_generic(std::string_view base,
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

    /// @brief Resolves names relative to another module for the guard's lifetime.
    class ScopedModulePrefix {
    public:
        ScopedModulePrefix(ModuleAnalyzer& owner, std::string prefix)
            : owner_(owner), saved_(std::move(owner.cur_module_prefix_))
        {
            owner_.cur_module_prefix_ = std::move(prefix);
        }
        ~ScopedModulePrefix() { owner_.cur_module_prefix_ = std::move(saved_); }
        ScopedModulePrefix(const ScopedModulePrefix&) = delete;
        ScopedModulePrefix& operator=(const ScopedModulePrefix&) = delete;

    private:
        ModuleAnalyzer& owner_;
        std::string saved_;
    };

    /// @brief Returns the module part of a canonical name (`a.b.T` -> `a.b`).
    static std::string module_prefix_of(std::string_view canonical)
    {
        const auto dot = canonical.rfind('.');
        return dot == std::string_view::npos
                   ? std::string{}
                   : std::string(canonical.substr(0, dot));
    }

    // ------------------------------------------------------------------
    // Bounds
    // ------------------------------------------------------------------

    /// @brief Returns the built-in bound that @p name stands for.
    static std::optional<Bound::Kind> builtin_bound(std::string_view name)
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
        return std::nullopt;
    }

    /// @brief Resolves one bound of a type parameter.
    /// @param node Bound as written.
    /// @param env Type parameters the bound may mention.
    /// @return The bound, or nothing after a diagnostic.
    std::optional<Bound> resolve_bound(const ast::TypeNode* node,
                                       const std::map<std::string, TypeId>& env)
    {
        const auto* named = std::get_if<ast::NamedType>(&node->kind);
        if (named != nullptr && named->path.size() == 1) {
            const std::string name =
                resolve_local_or_qualified(named->path[0]);
            const auto built_in = builtin_bound(name);
            if (built_in && !interface_decls_.contains(name))
                return Bound{.kind = *built_in};
        }
        const TypeId type = resolve_type(node, env, {});
        if (type == mod_.types.error_ty())
            return std::nullopt;
        const auto* iface =
            std::get_if<InterfaceType>(&mod_.types.get(type).kind);
        if (iface == nullptr) {
            report_once("S0008",
                        std::format("'{}' is not an interface",
                                    mod_.types.to_string(type)),
                        node->span);
            return std::nullopt;
        }
        if (iface->name.starts_with("std.core.")) {
            if (const auto built_in = builtin_bound(iface->name))
                return Bound{.kind = *built_in};
        }
        Bound bound{.kind = Bound::Interface, .iface = type};
        for (const ast::TypeNode* arg : named->generic_args)
            bound.args.push_back(resolve_type(arg, env, {}));
        return bound;
    }

    /// @brief Returns whether the type parameter @p type promises @p kind.
    [[nodiscard]] bool has_bound(TypeId type, Bound::Kind kind) const
    {
        const auto it = param_bounds_.find(type);
        if (it == param_bounds_.end())
            return false;
        return std::ranges::any_of(it->second, [kind](const Bound& b) {
            // Numbers can be ordered, and what can be ordered can be compared.
            return b.kind == kind ||
                   (kind == Bound::Ord && b.kind == Bound::Numeric) ||
                   (kind == Bound::Eq &&
                    (b.kind == Bound::Numeric || b.kind == Bound::Ord));
        });
    }

    [[nodiscard]] bool is_type_param(TypeId type) const
    {
        return type != kInvalidTypeId &&
               std::holds_alternative<TypeParamType>(mod_.types.get(type).kind);
    }

    /// @brief Returns whether @p type is or is built from a type parameter.
    [[nodiscard]] bool mentions_param(TypeId type) const
    {
        if (type == kInvalidTypeId)
            return false;
        if (const auto origin = generic_origins_.find(type);
            origin != generic_origins_.end()) {
            return std::ranges::any_of(origin->second.args, [this](TypeId a) {
                return mentions_param(a);
            });
        }
        const auto& kind = mod_.types.get(type).kind;
        if (std::holds_alternative<TypeParamType>(kind))
            return true;
        if (const auto* p = std::get_if<PointerType>(&kind))
            return mentions_param(p->pointee);
        if (const auto* sl = std::get_if<SliceType>(&kind))
            return mentions_param(sl->elem);
        if (const auto* a = std::get_if<ArrayType>(&kind))
            return mentions_param(a->elem);
        if (const auto* t = std::get_if<TupleType>(&kind))
            return std::ranges::any_of(
                t->elems, [this](TypeId e) { return mentions_param(e); });
        return false;
    }

    /// @brief Replaces the placeholders of an interface method signature.
    /// @param type Type as the interface writes it.
    /// @param self Type that stands for `Self`.
    /// @param iface Interface the signature belongs to.
    /// @param env Its type parameters and their arguments.
    TypeId substitute(TypeId type, TypeId self, TypeId iface,
                      const std::map<TypeId, TypeId>& env)
    {
        if (type == iface)
            return self;
        if (const auto it = env.find(type); it != env.end())
            return it->second;
        const auto sub = [&](TypeId t) {
            return substitute(t, self, iface, env);
        };
        if (const auto origin = generic_origins_.find(type);
            origin != generic_origins_.end()) {
            const std::string base = origin->second.base;
            std::vector<TypeId> args = origin->second.args;
            for (TypeId& a : args)
                a = sub(a);
            if (args == generic_origins_.at(type).args)
                return type;
            if (const auto en = enum_decls_.find(base); en != enum_decls_.end())
                return instantiate_generic_enum(base, en->second, args,
                                                en->second->span);
            return instantiate_generic_struct(
                base, struct_decls_.at(base), args,
                struct_decls_.at(base)->span);
        }
        // Copied, since interning can move the storage.
        const auto kind = mod_.types.get(type).kind;
        if (const auto* p = std::get_if<PointerType>(&kind))
            return mod_.types.intern_pointer(sub(p->pointee), p->is_mut);
        if (const auto* sl = std::get_if<SliceType>(&kind))
            return mod_.types.intern_slice(sub(sl->elem), sl->is_mut);
        if (const auto* a = std::get_if<ArrayType>(&kind))
            return mod_.types.intern_array(sub(a->elem), a->length);
        if (const auto* t = std::get_if<TupleType>(&kind)) {
            std::vector<TypeId> elems;
            for (const TypeId e : t->elems)
                elems.push_back(sub(e));
            return mod_.types.intern_tuple(std::move(elems));
        }
        return type;
    }

    /// @brief Maps the type parameters of the interface in @p bound to the
    ///        arguments the bound gives.
    [[nodiscard]] std::map<TypeId, TypeId> interface_env(const Bound& bound)
    {
        std::map<TypeId, TypeId> env;
        const auto& name =
            std::get<InterfaceType>(mod_.types.get(bound.iface).kind).name;
        const auto decl = interface_decls_.find(name);
        if (decl == interface_decls_.end())
            return env;
        for (std::size_t i = 0;
             i < decl->second->generics.size() && i < bound.args.size(); ++i) {
            env[mod_.types.intern_type_param(std::string(
                decl->second->generics[i].name))] = bound.args[i];
        }
        return env;
    }

    /// @brief Spells a method signature for a diagnostic.
    [[nodiscard]] std::string signature_text(std::span<const TypeId> params,
                                             TypeId ret) const
    {
        std::string out = "fun(";
        for (std::size_t i = 0; i < params.size(); ++i)
            out += (i == 0 ? "" : ", ") + mod_.types.to_string(params[i]);
        out += ")";
        if (ret != mod_.types.void_ty())
            out += " -> " + mod_.types.to_string(ret);
        return out;
    }

    /// @brief Lists what @p concrete lacks to satisfy the interface in
    ///        @p bound; empty when nothing.
    std::vector<std::string> interface_problems(TypeId concrete,
                                                const Bound& bound)
    {
        const std::uint32_t iface_id =
            std::get<InterfaceType>(mod_.types.get(bound.iface).kind).iface_id;
        // Method calls go through pointers, so `*mut T` can stand in for `T`.
        if (const auto* ptr =
                std::get_if<PointerType>(&mod_.types.get(concrete).kind);
            ptr != nullptr && ptr->is_mut)
            concrete = ptr->pointee;
        const std::string iface_name = mod_.interfaces[iface_id].name;
        if (iface_name == "Drop" && type_needs_drop(mod_, concrete))
            return {};
        std::string owner;
        const auto& kind = mod_.types.get(concrete).kind;
        if (const auto* st = std::get_if<StructType>(&kind))
            owner = mod_.structs[st->struct_id].name;
        else if (const auto* et = std::get_if<EnumType>(&kind))
            owner = mod_.enums[et->enum_id].name;

        const auto env = interface_env(bound);
        std::vector<std::string> problems;
        // Copied, since substituting can instantiate types.
        const auto methods = mod_.interfaces[iface_id].methods;
        for (const auto& req : methods) {
            std::vector<TypeId> want;
            for (const TypeId p : req.params)
                want.push_back(substitute(p, concrete, bound.iface, env));
            const TypeId ret =
                substitute(req.ret, concrete, bound.iface, env);
            const auto found =
                fn_sigs_.find(std::format("{}.{}", owner, req.name));
            if (owner.empty() || found == fn_sigs_.end()) {
                problems.push_back(std::format("missing method '{}': {}",
                                               req.name,
                                               signature_text(want, ret)));
                continue;
            }
            const FnSig& sig = found->second;
            if (sig.is_generic) // Checked where the instance calls it.
                continue;
            const std::size_t self_count =
                !sig.ast->params.empty() && sig.ast->params[0].is_self ? 1 : 0;
            const std::vector<TypeId> have(
                sig.param_types.begin() +
                    static_cast<std::ptrdiff_t>(self_count),
                sig.param_types.end());
            if (have != want || sig.ret_type != ret) {
                problems.push_back(std::format(
                    "'{}' is {}, not {}", req.name,
                    signature_text(have, sig.ret_type),
                    signature_text(want, ret)));
            }
        }
        return problems;
    }

    /// @brief Reports that @p type does not meet @p bound, if so (`S0008`).
    bool check_bound(TypeId type, const Bound& bound, source::SourceSpan span)
    {
        if (type == mod_.types.error_ty())
            return true;
        const TypeTable& types = mod_.types;
        // `*mut T` stands in for `T` where methods are asked for.
        if (const auto* ptr = std::get_if<PointerType>(&types.get(type).kind);
            ptr != nullptr && ptr->is_mut && bound.kind == Bound::Interface &&
            is_type_param(ptr->pointee))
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
            ok = types.is_numeric(type) || type == types.char_ty() ||
                 type == types.str_ty() || type == types.string_ty();
            detail = "numbers, 'char', 'str', and 'String' can be ordered";
            break;
        case Bound::Eq:
            name = "Eq";
            ok = types.is_numeric(type) || type == types.char_ty() ||
                 type == types.str_ty() || type == types.string_ty() ||
                 type == types.bool_ty() ||
                 std::holds_alternative<PointerType>(kind);
            detail = "numbers, 'bool', 'char', 'str', 'String', and pointers "
                     "can be compared";
            break;
        case Bound::Hash:
            name = "Hash";
            ok = types.is_fixed_int(type) || type == types.str_ty() ||
                 type == types.string_ty() || type == types.bool_ty();
            detail = "fixed-width integers, 'bool', 'str', and 'String' can be "
                     "hashed";
            break;
        case Bound::Interface:
            name = types.to_string(bound.iface);
            if (!is_type_param(type)) {
                const auto problems = interface_problems(type, bound);
                ok = problems.empty();
                for (const std::string& p : problems)
                    detail += (detail.empty() ? "" : "; ") + p;
            }
            break;
        }
        if (is_type_param(type)) {
            const auto it = param_bounds_.find(type);
            ok = bound.kind != Bound::Interface
                     ? has_bound(type, bound.kind)
                     : it != param_bounds_.end() &&
                           std::ranges::any_of(it->second, [&](const Bound& b) {
                               return b.iface == bound.iface &&
                                      b.args == bound.args;
                           });
            detail = std::format("declare '{}: {}'", types.to_string(type),
                                 name);
        }
        if (!ok) {
            report_once("S0008",
                        std::format("type '{}' does not satisfy '{}'",
                                    mod_.types.to_string(type), name),
                        span, std::move(detail));
        }
        return ok;
    }

    /// @brief Checks type arguments against the bounds of their parameters.
    /// @return Whether they all fit; errors have been reported otherwise.
    bool check_generic_bounds(std::span<const ast::GenericParam> gparams,
                              const std::vector<TypeId>& gargs,
                              const std::string& module_prefix,
                              source::SourceSpan span)
    {
        // Bounds name interfaces from the declaring module, not the caller's.
        const ScopedModulePrefix in_module(*this, module_prefix);
        std::map<std::string, TypeId> env;
        for (std::size_t i = 0; i < gparams.size() && i < gargs.size(); ++i)
            env[std::string(gparams[i].name)] = gargs[i];
        bool ok = true;
        for (std::size_t i = 0; i < gparams.size() && i < gargs.size(); ++i) {
            for (const ast::TypeNode* node : gparams[i].bounds) {
                const auto bound = resolve_bound(node, env);
                ok = bound && check_bound(gargs[i], *bound, span) && ok;
            }
        }
        return ok;
    }

    // ------------------------------------------------------------------
    // Generic bodies, checked where they are written
    // ------------------------------------------------------------------

    /// @brief Makes placeholders for @p generics, records their bounds, and
    ///        adds them to @p env.
    /// @return The placeholders in declaration order.
    std::vector<TypeId>
    declare_params(std::span<const ast::GenericParam> generics,
                   std::map<std::string, TypeId>& env)
    {
        std::vector<TypeId> params;
        for (const auto& g : generics) {
            const TypeId id =
                mod_.types.intern_type_param(std::string(g.name));
            params.push_back(id);
            env[std::string(g.name)] = id;
            param_bounds_.erase(id);
        }
        for (std::size_t i = 0; i < generics.size(); ++i) {
            for (const ast::TypeNode* node : generics[i].bounds) {
                if (auto bound = resolve_bound(node, env))
                    param_bounds_[params[i]].push_back(std::move(*bound));
            }
        }
        return params;
    }

    /// @brief Lowers one body whose types may be placeholders.
    void check_body(const std::string& name, const ast::FunDecl* decl,
                    const std::string& owner,
                    const std::map<std::string, TypeId>& env)
    {
        if (decl->body != nullptr)
            lower_function(name, decl, owner, env, true);
    }

    /// @brief Checks the generic methods of @p owner, whose own type
    ///        parameters are in @p outer.
    void check_generic_methods(const std::string& owner,
                               std::span<const ast::FunDecl* const> methods,
                               const std::map<std::string, TypeId>& outer)
    {
        const auto outer_bounds = param_bounds_;
        for (const ast::FunDecl* m : methods) {
            if (m->generics.empty())
                continue;
            const std::string name = std::format("{}.{}", owner, m->name);
            auto env = outer;
            param_bounds_ = outer_bounds;
            const ScopedModulePrefix in_module(*this, module_prefix_of(owner));
            declare_params(m->generics, env);
            FnSig sig = fn_sigs_.at(name);
            resolve_fun_signature(sig, env, owner);
            fn_sigs_[name + "$check"] = sig;
            check_body(name + "$check", m, owner, env);
        }
        param_bounds_ = outer_bounds;
    }

    /// @brief Instantiates each generic type with its own placeholders and
    ///        checks its methods.
    void check_generic_types()
    {
        struct Template {
            std::map<std::string, TypeId> env = {};
            std::map<TypeId, std::vector<Bound>> bounds = {};
            std::span<const ast::FunDecl* const> methods = {};
        };
        std::map<std::string, Template> templates;
        // Methods are only queued while some function is being lowered.
        HirFunction nowhere;
        const auto instantiate = [&](const std::string& base,
                                     const auto* decl) {
            if (decl->generics.empty())
                return;
            param_bounds_.clear();
            Template t;
            const ScopedModulePrefix in_module(*this, module_prefix_of(base));
            const auto params = declare_params(decl->generics, t.env);
            t.bounds = param_bounds_;
            t.methods = decl->methods;
            cur_fn_ = &nowhere;
            TypeId self = kInvalidTypeId;
            if constexpr (std::is_same_v<std::decay_t<decltype(*decl)>,
                                         ast::StructDecl>)
                self = instantiate_generic_struct(base, decl, params,
                                                  decl->span);
            else
                self = instantiate_generic_enum(base, decl, params,
                                                decl->span);
            cur_fn_ = nullptr;
            if (self != mod_.types.error_ty())
                templates.emplace(mangle_generic(base, params), std::move(t));
        };
        for (const auto& [name, decl] : struct_decls_)
            instantiate(name, decl);
        for (const auto& [name, decl] : enum_decls_)
            instantiate(name, decl);

        // One template may have instantiated another, so all of the queue
        // belongs to them. Lowering a body can grow it.
        std::set<std::string> checked;
        for (std::size_t i = 0; i < pending_mono_funs_.size(); ++i) {
            const PendingMonoFun body = pending_mono_funs_[i];
            const auto t = templates.find(body.owner_struct);
            if (t == templates.end() ||
                !checked.insert(body.canonical_name).second)
                continue;
            param_bounds_ = t->second.bounds;
            check_body(body.canonical_name, body.ast, body.owner_struct,
                       body.type_env);
        }
        for (const auto& [owner, t] : templates) {
            param_bounds_ = t.bounds;
            check_generic_methods(owner, t.methods, t.env);
        }
    }

    /// @brief Checks generic functions and the generic methods of plain types.
    void check_generic_functions()
    {
        std::vector<std::string> names;
        for (const auto& [name, sig] : fn_sigs_) {
            if (sig.is_generic && sig.owner_struct.empty() &&
                sig.ast != nullptr)
                names.push_back(name);
        }
        for (const std::string& name : names) {
            param_bounds_.clear();
            std::map<std::string, TypeId> env;
            FnSig sig = fn_sigs_.at(name);
            const ScopedModulePrefix in_module(*this, sig.module_prefix);
            declare_params(sig.ast->generics, env);
            resolve_fun_signature(sig, env, {});
            sig.is_generic = false;
            fn_sigs_[name + "$check"] = sig;
            check_body(name + "$check", sig.ast, {}, env);
        }
        param_bounds_.clear();
        for (const auto& [name, decl] : struct_decls_) {
            if (decl->generics.empty())
                check_generic_methods(name, decl->methods, {});
        }
        for (const auto& [name, decl] : enum_decls_) {
            if (decl->generics.empty())
                check_generic_methods(name, decl->methods, {});
        }
    }

    TypeId instantiate_generic_struct(
        const std::string& base_name, const ast::StructDecl* decl,
        std::span<const ast::TypeNode*> ast_args,
        const std::map<std::string, TypeId>& type_env,
        const std::string& self_struct, source::SourceSpan span)
    {
        if (ast_args.size() != decl->generics.size()) {
            diag_.report_error(
                "S0009",
                std::format("struct '{}' expects {} generic arguments, got {}",
                            base_name, decl->generics.size(), ast_args.size()),
                span);
            return mod_.types.error_ty();
        }
        std::vector<TypeId> args;
        for (const ast::TypeNode* a : ast_args)
            args.push_back(resolve_type(a, type_env, self_struct));
        return instantiate_generic_struct(base_name, decl, args, span);
    }

    /// @brief Instantiates generic struct @p base_name with resolved arguments.
    TypeId instantiate_generic_struct(const std::string& base_name,
                                      const ast::StructDecl* decl,
                                      const std::vector<TypeId>& args,
                                      source::SourceSpan span)
    {
        if (!check_generic_bounds(decl->generics, args,
                                  module_prefix_of(base_name), span))
            return mod_.types.error_ty();

        const std::string mangled = mangle_generic(base_name, args);
        if (struct_name_to_type_.contains(mangled))
            return struct_name_to_type_.at(mangled);

        const auto sid = static_cast<std::uint32_t>(mod_.structs.size());
        mod_.structs.push_back(HirStruct{
            .id = sid,
            .name = mangled,
            .is_pub = decl->is_pub,
            .is_packed = decl->is_packed,
        });
        struct_name_to_id_[mangled] = sid;
        const TypeId tid = mod_.types.intern_struct(sid, mangled);
        struct_name_to_type_[mangled] = tid;
        generic_origins_[tid] = GenericOrigin{base_name, args};
        mod_.structs[sid].type_args = args;

        std::map<std::string, TypeId> sub_env;
        for (std::size_t i = 0; i < decl->generics.size(); ++i)
            sub_env[std::string(decl->generics[i].name)] = args[i];
        populate_concrete_struct(mangled, decl, sub_env);
        queue_method_bodies(mangled, std::vector(mod_.structs[sid].methods),
                            sub_env);
        return tid;
    }

    TypeId instantiate_generic_enum(
        const std::string& base_name, const ast::EnumDecl* decl,
        std::span<const ast::TypeNode*> ast_args,
        const std::map<std::string, TypeId>& type_env,
        const std::string& self_struct, source::SourceSpan span)
    {
        if (ast_args.size() != decl->generics.size()) {
            diag_.report_error(
                "S0009",
                std::format("enum '{}' expects {} generic arguments, got {}",
                            base_name, decl->generics.size(), ast_args.size()),
                span);
            return mod_.types.error_ty();
        }
        std::vector<TypeId> args;
        for (const ast::TypeNode* a : ast_args)
            args.push_back(resolve_type(a, type_env, self_struct));
        return instantiate_generic_enum(base_name, decl, args, span);
    }

    /// @brief Instantiates generic enum @p base_name with resolved arguments.
    TypeId instantiate_generic_enum(const std::string& base_name,
                                    const ast::EnumDecl* decl,
                                    const std::vector<TypeId>& args,
                                    source::SourceSpan span)
    {
        if (!check_generic_bounds(decl->generics, args,
                                  module_prefix_of(base_name), span))
            return mod_.types.error_ty();

        const std::string mangled = mangle_generic(base_name, args);
        if (enum_name_to_type_.contains(mangled))
            return enum_name_to_type_.at(mangled);

        const auto eid = static_cast<std::uint32_t>(mod_.enums.size());
        mod_.enums.push_back(HirEnum{
            .id = eid, .name = mangled, .is_pub = decl->is_pub});
        enum_name_to_id_[mangled] = eid;
        const TypeId tid = mod_.types.intern_enum(eid, mangled);
        enum_name_to_type_[mangled] = tid;
        generic_origins_[tid] = GenericOrigin{base_name, args};
        mod_.enums[eid].type_args = args;

        std::map<std::string, TypeId> sub_env;
        for (std::size_t i = 0; i < decl->generics.size(); ++i)
            sub_env[std::string(decl->generics[i].name)] = args[i];
        populate_concrete_enum(mangled, decl, sub_env);
        return tid;
    }

    std::string instantiate_generic_fun(
        const std::string& base_name, const std::vector<TypeId>& gargs,
        source::SourceSpan span)
    {
        const auto& tmpl = fn_sigs_.at(base_name);
        if (gargs.size() != tmpl.ast->generics.size()) {
            diag_.report_error(
                "S0009",
                std::format("function '{}' expects {} generic arguments, got {}",
                            base_name, tmpl.ast->generics.size(), gargs.size()),
                span);
            return base_name;
        }
        if (!check_generic_bounds(tmpl.ast->generics, gargs,
                                  tmpl.module_prefix, span))
            return {};

        const std::string mangled = mangle_generic(base_name, gargs);
        if (fn_sigs_.contains(mangled))
            return mangled;

        // Methods of generic structs also see the struct's own type arguments.
        std::map<std::string, TypeId> sub_env;
        if (auto it = method_type_envs_.find(base_name);
            it != method_type_envs_.end()) {
            sub_env = it->second;
        }
        for (std::size_t i = 0; i < tmpl.ast->generics.size(); ++i)
            sub_env[std::string(tmpl.ast->generics[i].name)] = gargs[i];

        FnSig spec{
            .name = mangled,
            .ast = tmpl.ast,
            .owner_struct = tmpl.owner_struct,
            .module_prefix = tmpl.module_prefix,
            .is_generic = false,
        };
        {
            const ScopedModulePrefix in_module(*this, tmpl.module_prefix);
            resolve_fun_signature(spec, sub_env, tmpl.owner_struct);
        }
        fn_sigs_[mangled] = spec;
        pending_mono_funs_.push_back(
            PendingMonoFun{mangled, tmpl.ast, tmpl.owner_struct, std::move(sub_env)});
        return mangled;
    }

    // ========================================================================
    // Compile-Time Constant Evaluation
    // ========================================================================

    std::optional<ConstValue> eval_const_expr(const ast::Expr* expr,
                                              TypeId /*expected*/)
    {
        if (expr == nullptr)
            return std::nullopt;
        return std::visit(
            [this](const auto& e) -> std::optional<ConstValue> {
                using T = std::decay_t<decltype(e)>;
                if constexpr (std::is_same_v<T, ast::IntLitExpr>) {
                    return ConstValue{e.value};
                } else if constexpr (std::is_same_v<T, ast::FloatLitExpr>) {
                    return ConstValue{e.value};
                } else if constexpr (std::is_same_v<T, ast::BoolLitExpr>) {
                    return ConstValue{e.value};
                } else if constexpr (std::is_same_v<T, ast::CharLitExpr>) {
                    return ConstValue{e.codepoint};
                } else if constexpr (std::is_same_v<T, ast::StringLitExpr>) {
                    if (e.is_bytes)
                        return std::nullopt;
                    return ConstValue{std::string(e.value)};
                } else if constexpr (std::is_same_v<T, ast::IdentExpr>) {
                    const std::string name(e.name);
                    if (const auto* loc = lookup_local(name)) {
                        if (loc->is_const && loc->const_val.has_value())
                            return loc->const_val;
                    }
                    const std::string full = resolve_local_or_qualified(name);
                    if (const_decls_.contains(full)) {
                        resolve_top_const(full, const_decls_.at(full));
                        // An array has no single value to fold.
                        if (resolved_consts_.contains(full) &&
                            !std::holds_alternative<std::monostate>(
                                resolved_consts_.at(full).second))
                            return resolved_consts_.at(full).second;
                    }
                    return std::nullopt;
                } else if constexpr (std::is_same_v<T, ast::UnaryExpr>) {
                    auto inner = eval_const_expr(e.operand, kInvalidTypeId);
                    if (!inner) return std::nullopt;
                    if (e.op == ast::UnaryOp::Neg) {
                        if (auto* bi = std::get_if<BigInt>(&*inner))
                            return ConstValue{-(*bi)};
                        if (auto* d = std::get_if<double>(&*inner))
                            return ConstValue{-(*d)};
                    } else if (e.op == ast::UnaryOp::Pos) {
                        return inner;
                    } else if (e.op == ast::UnaryOp::Not) {
                        if (auto* b = std::get_if<bool>(&*inner))
                            return ConstValue{!(*b)};
                    }
                    return std::nullopt;
                } else if constexpr (std::is_same_v<T, ast::BinaryExpr>) {
                    auto lv = eval_const_expr(e.lhs, kInvalidTypeId);
                    auto rv = eval_const_expr(e.rhs, kInvalidTypeId);
                    if (!lv || !rv) return std::nullopt;
                    if (auto* l = std::get_if<BigInt>(&*lv)) {
                        if (auto* r = std::get_if<BigInt>(&*rv)) {
                            switch (e.op) {
                            case ast::BinaryOp::Add: return ConstValue{*l + *r};
                            case ast::BinaryOp::Sub: return ConstValue{*l - *r};
                            case ast::BinaryOp::Mul: return ConstValue{*l * *r};
                            case ast::BinaryOp::Div: {
                                auto d = l->checked_div(*r);
                                return d ? std::optional<ConstValue>{*d}
                                         : std::nullopt;
                            }
                            case ast::BinaryOp::Mod: {
                                auto m = l->checked_mod(*r);
                                return m ? std::optional<ConstValue>{*m}
                                         : std::nullopt;
                            }
                            case ast::BinaryOp::Pow: {
                                if (r->is_negative() || !fits_signed_bits(*r, 64))
                                    return std::nullopt;
                                auto p = l->checked_pow(std::stoll(r->to_string()));
                                return p ? std::optional<ConstValue>{*p}
                                         : std::nullopt;
                            }
                            case ast::BinaryOp::Eq: return ConstValue{*l == *r};
                            case ast::BinaryOp::Ne: return ConstValue{*l != *r};
                            case ast::BinaryOp::Lt: return ConstValue{*l < *r};
                            case ast::BinaryOp::Le: return ConstValue{*l <= *r};
                            case ast::BinaryOp::Gt: return ConstValue{*l > *r};
                            case ast::BinaryOp::Ge: return ConstValue{*l >= *r};
                            default: return std::nullopt;
                            }
                        }
                    }
                    if (auto* l = std::get_if<bool>(&*lv)) {
                        if (auto* r = std::get_if<bool>(&*rv)) {
                            if (e.op == ast::BinaryOp::And) return ConstValue{*l && *r};
                            if (e.op == ast::BinaryOp::Or) return ConstValue{*l || *r};
                            if (e.op == ast::BinaryOp::Eq) return ConstValue{*l == *r};
                            if (e.op == ast::BinaryOp::Ne) return ConstValue{*l != *r};
                        }
                    }
                    return std::nullopt;
                } else {
                    return std::nullopt;
                }
            },
            expr->kind);
    }

    // ========================================================================
    // Untyped Integer Coercion & Drop Queries
    // ========================================================================

    TypeId default_int_type_for_literal(const BigInt& val) const
    {
        if (fits_signed_bits(val, 64))
            return mod_.types.i64_ty();
        // Auto-promote unannotated integer literals exceeding i64 to bigint.
        return mod_.types.bigint_ty();
    }

    void validate_int_fits_type(const BigInt& val, TypeId target,
                                source::SourceSpan span)
    {
        const auto& tk = mod_.types.get(target).kind;
        if (const auto* s = std::get_if<SignedIntType>(&tk)) {
            if (!fits_signed_bits(val, s->bits)) {
                diag_.report_error(
                    "S0004",
                    std::format("integer literal {} overflows signed type '{}'",
                                val.to_string(), mod_.types.to_string(target)),
                    span);
            }
        } else if (const auto* u = std::get_if<UnsignedIntType>(&tk)) {
            if (!fits_unsigned_bits(val, u->bits)) {
                diag_.report_error(
                    "S0004",
                    std::format("integer literal {} does not fit unsigned type '{}'",
                                val.to_string(), mod_.types.to_string(target)),
                    span);
            }
        }
    }

    // ========================================================================
    // Pass 2: Function Body Lowering & Monomorphization Queue
    // ========================================================================

    struct PendingMonoFun {
        std::string canonical_name;
        const ast::FunDecl* ast = nullptr;
        std::string owner_struct;
        std::map<std::string, TypeId> type_env;
    };

    void pass2_lower_bodies()
    {
        // Snapshot initial concrete functions (monomorphized functions may append).
        std::vector<std::string> concrete_names;
        for (const auto& [name, sig] : fn_sigs_) {
            if (!sig.is_generic && sig.ast != nullptr && sig.ast->body != nullptr)
                concrete_names.push_back(name);
        }

        for (const std::string& name : concrete_names) {
            const auto& sig = fn_sigs_.at(name);
            const auto env_it = method_type_envs_.find(name);
            lower_function(name, sig.ast, sig.owner_struct,
                           env_it != method_type_envs_.end()
                               ? env_it->second
                               : std::map<std::string, TypeId>{},
                           false);
        }

        // Also emit declarations for extern "C" and @[intrinsic] functions.
        for (const auto& [name, sig] : fn_sigs_) {
            if (!sig.is_generic && sig.ast != nullptr &&
                sig.ast->body == nullptr) {
                std::string intr;
                for (const auto& attr : sig.ast->attrs) {
                    if (attr.name == "intrinsic") {
                        intr = std::string(attr.arg);
                        break;
                    }
                }
                if (!sig.ast->is_extern && intr.empty())
                    continue;
                HirFunction fn;
                fn.name = name;
                fn.is_pub = sig.ast->is_pub;
                fn.is_extern = sig.ast->is_extern;
                fn.intrinsic_name = std::move(intr);
                fn.ret_type = sig.ret_type;
                fn.span = sig.ast->span;
                for (std::size_t i = 0; i < sig.ast->params.size(); ++i) {
                    fn.locals.push_back(HirLocal{
                        .id = static_cast<LocalId>(i),
                        .name = std::string(sig.ast->params[i].name),
                        .type = sig.param_types[i],
                        .is_const = true,
                        .is_param = true,
                        .span = sig.ast->params[i].span,
                    });
                    fn.params.push_back(static_cast<LocalId>(i));
                }
                mod_.functions.push_back(std::move(fn));
            }
        }

        // Drain worklist of monomorphized generic functions (may discover transitive instantiations).
        std::size_t idx = 0;
        while (idx < pending_mono_funs_.size()) {
            const auto item = pending_mono_funs_[idx++];
            if (item.ast != nullptr && item.ast->body != nullptr) {
                lower_function(item.canonical_name, item.ast, item.owner_struct,
                               item.type_env, true);
            }
        }
    }

    void lower_function(const std::string& canonical_name,
                        const ast::FunDecl* decl,
                        const std::string& owner_struct,
                        const std::map<std::string, TypeId>& type_env,
                        bool is_monomorphized)
    {
        const auto& sig = fn_sigs_.at(canonical_name);
        HirFunction fn;
        fn.name = canonical_name;
        fn.is_pub = decl->is_pub;
        fn.is_extern = decl->is_extern;
        for (const auto& attr : decl->attrs) {
            if (attr.name == "inline")
                fn.is_inline = true;
            else if (attr.name == "noinline")
                fn.is_noinline = true;
            else if (attr.name == "no_profile")
                fn.is_no_profile = true;
            else if (attr.name == "intrinsic")
                fn.intrinsic_name = std::string(attr.arg);
        }
        fn.is_monomorphized = is_monomorphized;
        fn.ret_type = sig.ret_type;
        fn.span = decl->span;

        cur_unsafe_ = std::ranges::any_of(
            decl->attrs, [](const auto& a) { return a.name == "unsafe"; });
        cur_fn_ = &fn;
        cur_declares_return_ = decl->ret_type != nullptr;
        cur_owner_struct_ = owner_struct;
        cur_module_prefix_ = sig.module_prefix;
        cur_type_env_ = &type_env;
        scopes_.clear();
        local_states_.clear();
        cur_region_depth_ = 0;
        active_regions_.clear();

        push_scope({}, false, false, std::nullopt);
        for (std::size_t i = 0; i < decl->params.size(); ++i) {
            const auto& p = decl->params[i];
            const TypeId pty = sig.param_types[i];
            const LocalId lid =
                declare_local(p.name, pty, true, true, p.span, std::nullopt,
                              std::nullopt, std::nullopt);
            fn.params.push_back(lid);
        }

        fn.body = lower_block(decl->body, {}, false, false, std::nullopt,
                              nullptr);
        pop_scope();

        cur_fn_ = nullptr;
        cur_module_prefix_.clear();
        cur_type_env_ = nullptr;
        mod_.functions.push_back(std::move(fn));
    }

    void push_scope(std::string_view label, bool is_loop, bool is_region,
                    std::optional<LocalId> region_local,
                    YieldInfo* yields = nullptr)
    {
        scopes_.push_back(ScopeFrame{
            .label = std::string(label),
            .is_loop = is_loop,
            .is_region = is_region,
            .region_local = region_local,
            .yields = yields,
        });
        if (is_region)
            ++cur_region_depth_;
    }

    void pop_scope()
    {
        if (scopes_.empty())
            return;
        if (scopes_.back().is_region && cur_region_depth_ > 0)
            --cur_region_depth_;
        scopes_.pop_back();
    }

    LocalId declare_local(std::string_view name, TypeId type, bool is_const,
                          bool is_param, source::SourceSpan span,
                          std::optional<std::size_t> region_depth,
                          std::optional<LocalId> region_local,
                          std::optional<ConstValue> const_val)
    {
        // Parameters are checked with their declaration.
        if (!is_param && !scopes_.empty() && name != "_" &&
            !name.starts_with("__")) {
            for (const LocalId other : scopes_.back().declared_locals) {
                if (local_states_[other].name == name)
                    report_once("S0001",
                                std::format("'{}' is already declared in this "
                                            "scope",
                                            name),
                                span);
            }
        }
        const auto id = static_cast<LocalId>(cur_fn_->locals.size());
        cur_fn_->locals.push_back(HirLocal{
            .id = id,
            .name = std::string(name),
            .type = type,
            .is_const = is_const,
            .is_param = is_param,
            .span = span,
        });
        local_states_.push_back(ScopeLocal{
            .id = id,
            .name = std::string(name),
            .type = type,
            .is_const = is_const,
            .moved = false,
            .origin_region_depth = region_depth,
            .origin_region_local = region_local,
            .const_val = std::move(const_val),
        });
        if (!scopes_.empty())
            scopes_.back().declared_locals.push_back(id);
        return id;
    }

    ScopeLocal* lookup_local(std::string_view name) noexcept
    {
        for (std::size_t s = scopes_.size(); s > 0; --s) {
            const auto& frame = scopes_[s - 1];
            for (std::size_t i = frame.declared_locals.size(); i > 0; --i) {
                auto& loc = local_states_[frame.declared_locals[i - 1]];
                if (loc.name == name)
                    return &loc;
            }
        }
        return nullptr;
    }

    std::unique_ptr<HirBlock>
    lower_block(const ast::BlockStmt* blk, std::string_view label, bool is_loop,
                bool is_region, std::optional<LocalId> region_local,
                YieldInfo* yields)
    {
        auto out = std::make_unique<HirBlock>();
        out->label = std::string(!label.empty() ? label
                                                : (blk ? blk->label : ""));
        out->span = blk != nullptr ? blk->span : source::SourceSpan{};

        push_scope(out->label, is_loop, is_region, region_local, yields);

        if (blk != nullptr) {
            for (const ast::Stmt* stmt : blk->stmts) {
                if (auto lowered = lower_stmt(stmt))
                    out->stmts.push_back(std::move(lowered));
            }
        }

        pop_scope();
        return out;
    }

    /// @brief Type of a construct once all its `yield` statements are lowered.
    [[nodiscard]] TypeId result_type(const YieldInfo& yields) const
    {
        return yields.type != kInvalidTypeId ? yields.type
                                             : mod_.types.void_ty();
    }

    /// @brief Returns whether @p e is a number literal, possibly negated.
    static bool is_number_literal(const ast::Expr* e)
    {
        if (const auto* u = std::get_if<ast::UnaryExpr>(&e->kind);
            u != nullptr && u->op == ast::UnaryOp::Neg)
            e = u->operand;
        return std::holds_alternative<ast::IntLitExpr>(e->kind) ||
               std::holds_alternative<ast::FloatLitExpr>(e->kind);
    }

    /// @brief Lowers the value of a `yield` and settles the type it agrees on.
    /// @param value Yielded expression; may be null.
    /// @param yields Construct that receives the value.
    /// @return Lowered value.
    std::unique_ptr<HirExpr> lower_yielded(const ast::Expr* value,
                                           YieldInfo& yields)
    {
        const bool undecided =
            yields.type == kInvalidTypeId || !yields.literals.empty();
        if (value == nullptr || !undecided)
            return lower_expr(value, yields.type);

        const bool is_literal = is_number_literal(value);
        auto val = lower_expr(value, is_literal ? yields.type : kInvalidTypeId);
        const bool adapt = mod_.types.is_numeric(val->type);
        for (HirExpr* lit : yields.literals) {
            const auto* number = std::get_if<HirIntLit>(&lit->kind);
            if (!adapt || (number == nullptr && !mod_.types.is_float(val->type)))
                continue;
            if (number != nullptr)
                validate_int_fits_type(number->value, val->type, lit->span);
            lit->type = val->type;
        }
        if (is_literal)
            yields.literals.push_back(val.get());
        else
            yields.literals.clear();
        yields.type = val->type;
        return val;
    }

    bool is_zero_initializable(TypeId ty) const
    {
        return std::visit(
            [this](const auto& k) -> bool {
                using T = std::decay_t<decltype(k)>;
                if constexpr (std::is_same_v<T, VoidType> ||
                              std::is_same_v<T, BoolType> ||
                              std::is_same_v<T, CharType> ||
                              std::is_same_v<T, SignedIntType> ||
                              std::is_same_v<T, UnsignedIntType> ||
                              std::is_same_v<T, FloatType> ||
                              std::is_same_v<T, StrType> ||
                              std::is_same_v<T, SliceType> ||
                              std::is_same_v<T, BigIntType> ||
                              std::is_same_v<T, BigRatType> ||
                              std::is_same_v<T, BigFloatType> ||
                              std::is_same_v<T, StringType> ||
                              std::is_same_v<T, TypeParamType> ||
                              std::is_same_v<T, ErrorType>) {
                    // A type parameter is judged in each instance.
                    return true;
                } else if constexpr (std::is_same_v<T, ArrayType>) {
                    return is_zero_initializable(k.elem);
                } else if constexpr (std::is_same_v<T, TupleType>) {
                    for (TypeId el : k.elems) {
                        if (!is_zero_initializable(el))
                            return false;
                    }
                    return true;
                } else if constexpr (std::is_same_v<T, StructType>) {
                    const std::string ctor = std::format("{}.new", k.name);
                    if (fn_sigs_.contains(ctor)) {
                        const auto& sig = fn_sigs_.at(ctor);
                        bool has_zero_arg = true;
                        for (std::size_t i = 0; i < sig.ast->params.size(); ++i) {
                            if (sig.ast->params[i].default_value == nullptr) {
                                has_zero_arg = false;
                                break;
                            }
                        }
                        if (has_zero_arg)
                            return true;
                    }
                    for (const auto& f : mod_.structs[k.struct_id].fields) {
                        if (!is_zero_initializable(f.type))
                            return false;
                    }
                    return true;
                } else {
                    return false;
                }
            },
            mod_.types.get(ty).kind);
    }

    std::unique_ptr<HirExpr> synthesize_default_init(TypeId ty,
                                                     source::SourceSpan span)
    {
        if (ty == mod_.types.bigint_ty()) {
            return std::make_unique<HirExpr>(HirExpr{
                .type = ty,
                .span = span,
                .kind = HirIntLit{.value = BigInt(0)},
            });
        }
        if (const auto* st =
                std::get_if<StructType>(&mod_.types.get(ty).kind)) {
            const std::string ctor = std::format("{}.new", st->name);
            if (fn_sigs_.contains(ctor)) {
                const auto& sig = fn_sigs_.at(ctor);
                bool can_call = true;
                for (const auto& p : sig.ast->params) {
                    if (p.default_value == nullptr) {
                        can_call = false;
                        break;
                    }
                }
                if (can_call) {
                    HirCall hc;
                    hc.callee_name = ctor;
                    for (std::size_t i = 0; i < sig.ast->params.size(); ++i) {
                        hc.args.push_back(lower_expr(
                            sig.ast->params[i].default_value,
                            sig.param_types[i]));
                    }
                    call_edges_[cur_fn_->name].insert(ctor);
                    hc.region_override = region_of_construction(ctor, span);
                    return std::make_unique<HirExpr>(HirExpr{
                        .type = ty,
                        .span = span,
                        .kind = std::move(hc),
                    });
                }
            }
        }
        if (!is_zero_initializable(ty)) {
            diag_.report_error(
                "S0020",
                std::format(
                    "type '{}' cannot be zero-initialized; provide an explicit initializer or wrap in Option![T]",
                    mod_.types.to_string(ty)),
                span);
        }
        return nullptr;
    }

    std::unique_ptr<HirStmt> lower_stmt(const ast::Stmt* stmt)
    {
        if (stmt == nullptr)
            return nullptr;
        return std::visit(
            [this, stmt](const auto& s) -> std::unique_ptr<HirStmt> {
                using T = std::decay_t<decltype(s)>;
                if constexpr (std::is_same_v<T, ast::VarDeclStmt>) {
                    if (!s.tuple_names.empty()) {
                        auto init = lower_expr(s.init, kInvalidTypeId);
                        const TypeId tup_ty = init->type;
                        const auto* tt = std::get_if<TupleType>(
                            &mod_.types.get(tup_ty).kind);
                        if (tt == nullptr ||
                            tt->elems.size() != s.tuple_names.size()) {
                            diag_.report_error(
                                "S0010",
                                std::format(
                                    "cannot destructure type '{}' into {} bindings",
                                    mod_.types.to_string(tup_ty),
                                    s.tuple_names.size()),
                                stmt->span);
                            return nullptr;
                        }
                        const LocalId tmp_id = declare_local(
                            "__tup_tmp", tup_ty, true, false, stmt->span,
                            std::nullopt, std::nullopt, std::nullopt);
                        HirBlock blk;
                        blk.is_scope = false;
                        blk.stmts.push_back(std::make_unique<HirStmt>(HirStmt{
                            .span = stmt->span,
                            .kind = HirLocalInit{.local_id = tmp_id,
                                                 .init = std::move(init)},
                        }));
                        for (std::size_t i = 0; i < s.tuple_names.size(); ++i) {
                            const TypeId el_ty = tt->elems[i];
                            const LocalId lid = declare_local(
                                s.tuple_names[i], el_ty, s.is_const, false,
                                stmt->span, std::nullopt, std::nullopt,
                                std::nullopt);
                            auto ref = std::make_unique<HirExpr>(HirExpr{
                                .type = tup_ty,
                                .span = stmt->span,
                                .kind = HirLocalRef{.local_id = tmp_id,
                                                    .name = "__tup_tmp"},
                            });
                            auto fld = std::make_unique<HirExpr>(HirExpr{
                                .type = el_ty,
                                .span = stmt->span,
                                .kind = HirField{
                                    .target = std::move(ref),
                                    .field_name = std::to_string(i),
                                    .field_index =
                                        static_cast<std::uint32_t>(i),
                                    .auto_deref = false},
                            });
                            blk.stmts.push_back(std::make_unique<HirStmt>(HirStmt{
                                .span = stmt->span,
                                .kind = HirLocalInit{.local_id = lid,
                                                     .init = std::move(fld)},
                            }));
                        }
                        return std::make_unique<HirStmt>(HirStmt{
                            .span = stmt->span,
                            .kind = std::move(blk),
                        });
                    }

                    TypeId expected = s.type != nullptr
                                          ? resolve_type(s.type, *cur_type_env_,
                                                         cur_owner_struct_)
                                          : kInvalidTypeId;
                    std::unique_ptr<HirExpr> init;
                    TypeId final_ty = expected;
                    if (s.init != nullptr) {
                        track_address_ =
                            s.type == nullptr && cur_region_depth_ > 0 &&
                            std::holds_alternative<ast::AddrOfExpr>(
                                s.init->kind);
                        init = lower_expr(s.init, expected);
                        final_ty =
                            expected != kInvalidTypeId ? expected : init->type;
                    } else {
                        init = synthesize_default_init(expected, stmt->span);
                    }
                    if (final_ty == mod_.types.untyped_float_ty())
                        final_ty = mod_.types.f64_ty();
                    std::optional<ConstValue> cval;
                    if (s.is_const && s.init != nullptr)
                        cval = eval_const_expr(s.init, final_ty);

                    std::optional<std::size_t> orig_reg_depth;
                    std::optional<LocalId> orig_reg_local;
                    if (const auto* pt = std::get_if<PointerType>(
                            &mod_.types.get(final_ty).kind)) {
                        if (pt->is_region_fat && cur_region_depth_ > 0) {
                            orig_reg_depth = cur_region_depth_;
                            for (std::size_t i = scopes_.size(); i > 0; --i) {
                                if (scopes_[i - 1].is_region) {
                                    orig_reg_local = scopes_[i - 1].region_local;
                                    break;
                                }
                            }
                        }
                    }

                    const LocalId lid = declare_local(
                        s.name, final_ty, s.is_const, false, stmt->span,
                        orig_reg_depth, orig_reg_local, std::move(cval));
                    return std::make_unique<HirStmt>(HirStmt{
                        .span = stmt->span,
                        .kind = HirLocalInit{.local_id = lid,
                                             .init = std::move(init)},
                    });
                } else if constexpr (std::is_same_v<T, ast::AssignStmt>) {
                    const auto* name =
                        std::get_if<ast::IdentExpr>(&s.target->kind);
                    if (name != nullptr && name->name == "_" &&
                        s.op == ast::AssignOp::Assign) {
                        // `_ = value;` evaluates and drops the value.
                        return std::make_unique<HirStmt>(HirStmt{
                            .span = stmt->span,
                            .kind = HirExprStmt{
                                .expr = lower_expr(s.value, kInvalidTypeId)},
                        });
                    }
                    auto target = lower_expr(s.target, kInvalidTypeId);
                    if (const auto* lref =
                            std::get_if<HirLocalRef>(&target->kind)) {
                        auto& loc = local_states_[lref->local_id];
                        if (loc.is_const) {
                            diag_.report_error(
                                "S0005",
                                std::format("cannot assign to immutable const binding '{}'",
                                            loc.name),
                                stmt->span,
                                "declare with 'var' if mutation is intended");
                        } else if (s.op == ast::AssignOp::Assign) {
                            loc.moved = false; // Re-initializes moved var.
                        }
                    }
                    auto val = lower_expr(s.value, target->type);
                    if (s.op != ast::AssignOp::Assign)
                        check_operands(ast::compound_operator(s.op), target->type,
                                       val->type, stmt->span);
                    return std::make_unique<HirStmt>(HirStmt{
                        .span = stmt->span,
                        .kind = HirAssign{.op = s.op,
                                          .target = std::move(target),
                                          .value = std::move(val)},
                    });
                } else if constexpr (std::is_same_v<T, ast::ChannelSendStmt>) {
                    cur_fn_->is_suspending = true;
                    auto ch = lower_expr(s.channel, kInvalidTypeId);
                    TypeId elem_ty = kInvalidTypeId;
                    if (const auto* ct = std::get_if<ChanType>(
                            &mod_.types.get(ch->type).kind)) {
                        elem_ty = ct->elem;
                    }
                    auto val = lower_expr(s.value, elem_ty);
                    return std::make_unique<HirStmt>(HirStmt{
                        .span = stmt->span,
                        .kind = HirChanSend{.channel = std::move(ch),
                                            .value = std::move(val)},
                    });
                } else if constexpr (std::is_same_v<T, ast::ForStmt>) {
                    return lower_for_stmt(s, stmt->span);
                } else if constexpr (std::is_same_v<T, ast::ReturnStmt>) {
                    std::unique_ptr<HirExpr> val;
                    if (s.value != nullptr) {
                        val = lower_expr(s.value, cur_fn_->ret_type);
                        reject_region(*val);
                        if (!cur_declares_return_) {
                            report_once(
                                "S0010",
                                "a function without a return type cannot "
                                "return a value",
                                stmt->span,
                                "write 'return;', or declare a return type");
                            val.reset();
                        }
                    }
                    return std::make_unique<HirStmt>(HirStmt{
                        .span = stmt->span,
                        .kind = HirReturn{.value = std::move(val)},
                    });
                } else if constexpr (std::is_same_v<T, ast::BreakStmt>) {
                    find_target_scope(s.label, true, stmt->span, "break");
                    if (s.value != nullptr) {
                        diag_.report_error(
                            "S0011", "a loop has no value, so 'break' cannot carry one",
                            stmt->span,
                            "assign to a variable, or 'yield' from a labelled block");
                    }
                    return std::make_unique<HirStmt>(HirStmt{
                        .span = stmt->span,
                        .kind = HirBreak{.label = std::string(s.label),
                                         .value = nullptr},
                    });
                } else if constexpr (std::is_same_v<T, ast::ContinueStmt>) {
                    find_target_scope(s.label, true, stmt->span, "continue");
                    return std::make_unique<HirStmt>(HirStmt{
                        .span = stmt->span,
                        .kind = HirContinue{.label = std::string(s.label)},
                    });
                } else if constexpr (std::is_same_v<T, ast::YieldStmt>) {
                    const auto target_idx =
                        find_target_scope(s.label, false, stmt->span, "yield");
                    YieldInfo nowhere;
                    auto val = lower_yielded(
                        s.value,
                        target_idx ? *scopes_[*target_idx].yields : nowhere);
                    reject_region(*val);
                    return std::make_unique<HirStmt>(HirStmt{
                        .span = stmt->span,
                        .kind = HirYield{.label = std::string(s.label),
                                         .value = std::move(val)},
                    });
                } else if constexpr (std::is_same_v<T, ast::ExprStmt>) {
                    const auto* me = std::get_if<ast::MatchExpr>(&s.expr->kind);
                    auto e = me != nullptr
                                 ? lower_match_expr(*me, kInvalidTypeId,
                                                    s.expr->span, true)
                                 : lower_expr(s.expr, kInvalidTypeId);
                    if (me == nullptr)
                        check_used_result(*e);
                    return std::make_unique<HirStmt>(HirStmt{
                        .span = stmt->span,
                        .kind = HirExprStmt{.expr = std::move(e)},
                    });
                } else if constexpr (std::is_same_v<T, ast::BlockStmt>) {
                    auto b = lower_block(&s, s.label, false, false, std::nullopt,
                                         nullptr);
                    return std::make_unique<HirStmt>(
                        HirStmt{.span = stmt->span, .kind = std::move(*b)});
                } else {
                    return nullptr;
                }
            },
            stmt->kind);
    }

    std::unique_ptr<HirStmt> lower_for_stmt(const ast::ForStmt& fs,
                                            source::SourceSpan span)
    {
        HirFor hf;
        hf.label = std::string(fs.label);

        push_scope(fs.label, true, false, std::nullopt);

        std::visit(
            [this, &hf, span](const auto& cl) {
                using C = std::decay_t<decltype(cl)>;
                if constexpr (std::is_same_v<C, ast::ForInfinite>) {
                    hf.mode = HirFor::Mode::Infinite;
                } else if constexpr (std::is_same_v<C, ast::ForCondition>) {
                    hf.mode = HirFor::Mode::Condition;
                    hf.condition = lower_expr(cl.condition, mod_.types.bool_ty());
                } else if constexpr (std::is_same_v<C, ast::ForRange>) {
                    hf.mode = HirFor::Mode::Range;
                    TypeId elem_ty = mod_.types.i64_ty();
                    if (cl.end != nullptr) {
                        // A literal bound takes the type of the other one.
                        if (is_number_literal(cl.iterable) &&
                            !is_number_literal(cl.end)) {
                            hf.range_end = lower_expr(cl.end, kInvalidTypeId);
                            hf.iterable = lower_expr(cl.iterable,
                                                     hf.range_end->type);
                        } else {
                            hf.iterable =
                                lower_expr(cl.iterable, kInvalidTypeId);
                            hf.range_end =
                                lower_expr(cl.end, hf.iterable->type);
                        }
                        elem_ty = hf.iterable->type;
                        if (!cl.index_var.empty()) {
                            report_once("S0016",
                                        "a 'start..end' loop has one variable",
                                        span);
                        }
                    } else {
                        hf.iterable = lower_expr(cl.iterable, kInvalidTypeId);
                    }
                    const auto& ik = mod_.types.get(hf.iterable->type).kind;
                    if (cl.end != nullptr) {
                        // The loop variable has the type of the bounds.
                    } else if (const auto* sl = std::get_if<SliceType>(&ik)) {
                        elem_ty = sl->elem;
                    } else if (const auto* ar = std::get_if<ArrayType>(&ik)) {
                        elem_ty = ar->elem;
                    } else if (const auto* ch = std::get_if<ChanType>(&ik)) {
                        elem_ty = ch->elem;
                        hf.iterable_is_channel = true;
                        cur_fn_->is_suspending = true;
                    }
                    if (!cl.index_var.empty()) {
                        hf.index_local = declare_local(
                            cl.index_var, mod_.types.usize_ty(), true, false,
                            span, std::nullopt, std::nullopt, std::nullopt);
                    }
                    hf.item_local = declare_local(
                        cl.item_var, elem_ty, true, false, span, std::nullopt,
                        std::nullopt, std::nullopt);
                } else if constexpr (std::is_same_v<C, ast::ForThreeClause>) {
                    hf.mode = HirFor::Mode::ThreeClause;
                    if (cl.init != nullptr)
                        hf.init = lower_stmt(cl.init);
                    if (cl.condition != nullptr) {
                        hf.condition =
                            lower_expr(cl.condition, mod_.types.bool_ty());
                    }
                    if (cl.post != nullptr)
                        hf.post = lower_stmt(cl.post);
                }
            },
            fs.clause);

        hf.body = lower_block(fs.body, {}, true, false, std::nullopt, nullptr);
        if (fs.then_block != nullptr) {
            hf.then_block = lower_block(fs.then_block, {}, false, false,
                                        std::nullopt, nullptr);
        }
        if (fs.finally_block != nullptr) {
            hf.finally_block = lower_block(fs.finally_block, {}, false, false,
                                           std::nullopt, nullptr);
        }
        pop_scope();

        return std::make_unique<HirStmt>(
            HirStmt{.span = span, .kind = std::move(hf)});
    }

    /// @brief Reports an error once, however often a generic body is lowered.
    void report_once(std::string code, std::string message,
                     source::SourceSpan span, std::string hint = {})
    {
        if (reported_
                .emplace(span.start.file, span.start.offset, span.length,
                         message)
                .second)
            diag_.report_error(std::move(code), std::move(message), span,
                               std::move(hint));
    }

    /// @brief Reports that the active region of a `region` block would leave it.
    void report_active_region(source::SourceSpan span)
    {
        report_once("S0039",
                    "the region of a 'region' block stays in that block: it "
                    "cannot be returned, yielded, moved, or stored",
                    span,
                    "lend it with '@(region: r)'; to keep memory for reuse, "
                    "store a 'Region' and write 'region r(from: pool.&mut)'");
    }

    /// @brief Reports @p value if it is the active region of a `region` block
    ///        (`S0039`).
    /// @return Whether it was.
    bool reject_region(const HirExpr& value)
    {
        const auto* ref = std::get_if<HirLocalRef>(&value.kind);
        if (ref == nullptr || !active_regions_.contains(ref->local_id))
            return false;
        report_active_region(value.span);
        return true;
    }

    /// @brief Lowers the region given to a call with `@(region: r)`.
    ///
    /// Only an active region can take allocations: the `r` of a `region`
    /// block, or `active_region()`. A stored `Region` holds no objects; it
    /// is activated with `region r(from: pool.&mut)` first.
    /// @param value Expression after `region:`.
    /// @return Expression for the region pointer.
    std::unique_ptr<HirExpr> lower_region_option(const ast::Expr* value)
    {
        auto reg = lower_expr(value, kInvalidTypeId);
        const TypeId region = mod_.types.region_ty();
        if (const auto* pt =
                std::get_if<PointerType>(&mod_.types.get(reg->type).kind);
            pt != nullptr && pt->pointee == region) {
            const auto span = reg->span;
            return std::make_unique<HirExpr>(HirExpr{
                .type = region,
                .span = span,
                .kind = HirDeref{.target = std::move(reg)},
            });
        }
        if (reg->type == region) {
            report_once("S0039",
                        "a stored 'Region' must be activated before it can "
                        "take allocations",
                        reg->span,
                        "write 'region r(from: pool.&mut) { f@(region: r)(...); }'");
        }
        return reg;
    }

    /// @brief Reports @p what outside a function marked `@[unsafe]` (`S0038`).
    void require_unsafe(std::string_view what, source::SourceSpan span)
    {
        if (!cur_unsafe_)
            report_once("S0038",
                        std::format("{} needs a function marked '@[unsafe]'",
                                    what),
                        span,
                        "the author of such a function, not the compiler, "
                        "guarantees that it is correct");
    }

    /// @brief Returns the error type when @p type is a `Result`-like enum, that
    ///        is one with `Ok` and `Err` variants.
    [[nodiscard]] std::optional<TypeId> result_error_type(TypeId type) const
    {
        const auto* et = std::get_if<EnumType>(&mod_.types.get(type).kind);
        if (et == nullptr)
            return std::nullopt;
        bool has_ok = false;
        std::optional<TypeId> error;
        for (const auto& v : mod_.enums[et->enum_id].variants) {
            if (v.name == "Ok")
                has_ok = true;
            else if (v.name == "Err")
                error = v.payload.empty() ? mod_.types.void_ty() : v.payload[0];
        }
        return has_ok ? error : std::nullopt;
    }

    /// @brief Reports a statement that loses a `Result` (`S0037`).
    void check_used_result(const HirExpr& value)
    {
        if (result_error_type(value.type))
            report_once("S0037", "this Result is ignored", value.span,
                        "handle it with 'match' or '?', or discard it with "
                        "'_ = ...;'");
    }

    /// @brief Checks that `?` can hand its failure to the current function.
    /// @param source Type of the operand.
    /// @param is_option Whether the operand is an `Option`.
    /// @param span Span of the whole expression.
    void check_try_propagation(TypeId source, bool is_option,
                               source::SourceSpan span)
    {
        const TypeId ret = cur_fn_->ret_type;
        if (source == mod_.types.error_ty() || ret == mod_.types.error_ty())
            return;
        const auto from = result_error_type(source);
        const auto into = result_error_type(ret);
        if (is_option) {
            const auto* et = std::get_if<EnumType>(&mod_.types.get(ret).kind);
            if (et != nullptr &&
                std::ranges::any_of(mod_.enums[et->enum_id].variants,
                                    [](const auto& v) {
                                        return v.name == "None";
                                    }))
                return;
            report_once("S0018",
                        "'?' on an Option needs a function that returns an "
                        "Option",
                        span);
        } else if (from && !into) {
            report_once("S0018",
                        "'?' on a Result needs a function that returns a Result",
                        span);
        } else if (from && into && *from != *into) {
            report_once(
                "S0018",
                std::format("'?' cannot return a '{}' from a function that "
                            "fails with '{}'",
                            mod_.types.to_string(*from),
                            mod_.types.to_string(*into)),
                span, "convert it first: '.map_err(...)?'");
        }
    }

    std::optional<std::size_t>
    find_target_scope(std::string_view label, bool must_be_loop,
                      source::SourceSpan span, std::string_view kw)
    {
        for (std::size_t s = scopes_.size(); s > 0; --s) {
            const auto& f = scopes_[s - 1];
            const bool is_target = must_be_loop ? f.is_loop : f.yields != nullptr;
            if (is_target && (label.empty() || f.label == label))
                return s - 1;
        }
        diag_.report_error(
            "S0011",
            label.empty()
                ? std::format("'{}' used outside enclosing target block/loop", kw)
                : std::format("'{}' references unknown label ':{}'", kw, label),
            span);
        return std::nullopt;
    }

    bool is_type_compatible(TypeId actual, TypeId expected) const noexcept
    {
        if (actual == expected || actual == mod_.types.never_ty() ||
            actual == mod_.types.error_ty() || expected == mod_.types.error_ty()) {
            return true;
        }
        // `*mut T` coerces to `*T`.
        const auto* ap = std::get_if<PointerType>(&mod_.types.get(actual).kind);
        const auto* ep =
            std::get_if<PointerType>(&mod_.types.get(expected).kind);
        if (ap && ep && ap->pointee == ep->pointee && (!ep->is_mut || ap->is_mut))
            return true;
        // A `String` is lent as a `str`.
        if (actual == mod_.types.string_ty() && expected == mod_.types.str_ty())
            return true;
        // `[]mut T` coerces to `[]T`.
        const auto* as = std::get_if<SliceType>(&mod_.types.get(actual).kind);
        const auto* es = std::get_if<SliceType>(&mod_.types.get(expected).kind);
        if (as && es && as->elem == es->elem && (!es->is_mut || as->is_mut))
            return true;
        // `[N]T` coerces to `[]T` and `[]mut T`; the type pass checks that
        // an array lent as `[]mut T` may be changed.
        const auto* aa = std::get_if<ArrayType>(&mod_.types.get(actual).kind);
        if (aa && es && aa->elem == es->elem)
            return true;
        // Any concrete non-void/non-error type coerces to Any.
        if (expected == mod_.types.any_ty() &&
            actual != mod_.types.void_ty() &&
            actual != mod_.types.error_ty()) {
            return true;
        }
        // Any member type coerces to Union![..., T, ...].
        if (const auto* ut =
                std::get_if<UnionType>(&mod_.types.get(expected).kind)) {
            for (TypeId m : ut->members) {
                if (m == actual)
                    return true;
            }
        }
        return false;
    }

    /// @brief Returns whether `value as dst` is defined for a value of type @p src.
    [[nodiscard]] bool is_castable(TypeId src, TypeId dst) const
    {
        const TypeTable& t = mod_.types;
        if (src == dst || src == t.error_ty() || dst == t.error_ty())
            return true;
        const bool src_param = has_bound(src, Bound::Numeric);
        const bool dst_param = has_bound(dst, Bound::Numeric);
        if (src_param || dst_param)
            return (src_param || t.is_numeric(src)) &&
                   (dst_param || t.is_numeric(dst));
        const auto is_pointer = [&t](TypeId ty) {
            return std::holds_alternative<PointerType>(t.get(ty).kind);
        };
        const auto is_int_like = [&t](TypeId ty) {
            return t.is_fixed_int(ty) || ty == t.bool_ty() || ty == t.char_ty();
        };
        if (is_pointer(src))
            return is_pointer(dst) || t.is_fixed_int(dst);
        if (is_pointer(dst))
            return t.is_fixed_int(src);
        if (is_int_like(src) && is_int_like(dst))
            return true;
        const auto is_native_float = [&t](TypeId ty) {
            return ty == t.f32_ty() || ty == t.f64_ty();
        };
        const auto is_native = [&](TypeId ty) {
            return t.is_fixed_int(ty) || is_native_float(ty);
        };
        if (is_native(src) && is_native(dst))
            return true;
        if (src == t.bigint_ty())
            return is_native(dst) || dst == t.bigrat_ty() ||
                   dst == t.bigfloat_ty();
        if (src == t.bigrat_ty() || src == t.bigfloat_ty())
            return is_native_float(dst);
        if (dst == t.bigint_ty() || dst == t.bigfloat_ty())
            return is_native(src);
        return dst == t.bigrat_ty() && t.is_fixed_int(src);
    }

    /// @brief Converts a region-tracked pointer to a plain one.
    /// @param e Expression of any type.
    /// @return @p e itself, or a cast that checks that the region is still alive.
    std::unique_ptr<HirExpr> to_plain_pointer(std::unique_ptr<HirExpr> e)
    {
        const auto* pt =
            std::get_if<PointerType>(&mod_.types.get(e->type).kind);
        if (pt == nullptr || !pt->is_region_fat)
            return e;
        const TypeId plain = mod_.types.intern_pointer(pt->pointee, pt->is_mut);
        const auto span = e->span;
        return std::make_unique<HirExpr>(HirExpr{
            .type = plain,
            .span = span,
            .kind = HirCast{.operand = std::move(e)},
        });
    }

    /// @brief Builds a call of a `String` builtin.
    std::unique_ptr<HirExpr> string_call(std::string_view op, TypeId type,
                                         std::unique_ptr<HirExpr> first,
                                         source::SourceSpan span)
    {
        HirCall hc;
        hc.callee_name = std::format("__slang_string_{}", op);
        if (first != nullptr)
            hc.args.push_back(std::move(first));
        return std::make_unique<HirExpr>(
            HirExpr{.type = type, .span = span, .kind = std::move(hc)});
    }

    /// @brief Views a `String` as a `str`; other values are returned as they are.
    std::unique_ptr<HirExpr> lend_string(std::unique_ptr<HirExpr> value)
    {
        if (value->type != mod_.types.string_ty())
            return value;
        const auto span = value->span;
        return string_call("view", mod_.types.str_ty(), std::move(value),
                           span);
    }

    /// @brief Returns whether destroying a value of type @p id runs a `drop`
    ///        method of a struct whose own fields hold references.
    ///
    /// Containers reach their elements only through their type arguments,
    /// which are checked in turn: `Vec![*Node]` is fine.
    [[nodiscard]] bool drop_sees_reference(TypeId id,
                                           std::set<TypeId>& seen) const
    {
        if (id == kInvalidTypeId || !seen.insert(id).second)
            return false;
        const auto any_of = [&](const std::vector<TypeId>& ids) {
            return std::ranges::any_of(
                ids, [&](TypeId t) { return drop_sees_reference(t, seen); });
        };
        return std::visit(
            [&](const auto& k) -> bool {
                using T = std::decay_t<decltype(k)>;
                if constexpr (std::is_same_v<T, StructType>) {
                    const auto& hs = mod_.structs[k.struct_id];
                    if (hs.implements_drop &&
                        std::ranges::any_of(hs.fields, [&](const auto& f) {
                            return !f.is_raw &&
                                   type_holds_reference(mod_, f.type);
                        }))
                        return true;
                    std::vector<TypeId> parts = hs.type_args;
                    for (const auto& f : hs.fields)
                        parts.push_back(f.type);
                    return any_of(parts);
                } else if constexpr (std::is_same_v<T, EnumType>) {
                    const auto& he = mod_.enums[k.enum_id];
                    std::vector<TypeId> parts = he.type_args;
                    for (const auto& v : he.variants)
                        parts.insert(parts.end(), v.payload.begin(),
                                     v.payload.end());
                    return any_of(parts);
                } else if constexpr (std::is_same_v<T, TupleType>) {
                    return any_of(k.elems);
                } else if constexpr (std::is_same_v<T, UnionType>) {
                    return any_of(k.members);
                } else if constexpr (std::is_same_v<T, ArrayType>) {
                    return drop_sees_reference(k.elem, seen);
                } else {
                    return false;
                }
            },
            mod_.types.get(id).kind);
    }

    /// @brief Lowers `r.alloc(value)`: moves @p value into the active region
    ///        @p recv and returns a `*T` valid until the region ends.
    ///
    /// The value is destroyed with the region, newest first. A value with a
    /// destructor that also holds references is refused (`S0044`): its
    /// destructor might reach a value destroyed before it.
    std::unique_ptr<HirExpr> lower_region_alloc(std::unique_ptr<HirExpr> recv,
                                                const ast::Expr* arg,
                                                source::SourceSpan span)
    {
        if (!std::holds_alternative<PointerType>(
                mod_.types.get(recv->type).kind)) {
            report_once("S0039",
                        "a stored Region must be activated before it can take "
                        "allocations",
                        span, "write 'region r(from: pool.&mut) { ... }'");
            return error_expr(span);
        }
        auto value = lower_expr(arg, kInvalidTypeId);
        const TypeId type = value->type;
        std::set<TypeId> seen;
        if (drop_sees_reference(type, seen))
            report_once("S0044",
                        std::format("'{}' has a destructor and holds "
                                    "references, so it cannot be kept in a "
                                    "region",
                                    mod_.types.to_string(type)),
                        span,
                        "a destructor could reach a value the region already "
                        "destroyed");
        HirCall hc;
        hc.callee_name = "__slang_region_alloc";
        hc.args.push_back(std::move(recv));
        hc.args.push_back(std::move(value));
        return std::make_unique<HirExpr>(HirExpr{
            .type = mod_.types.intern_pointer(type, false),
            .span = span,
            .kind = std::move(hc),
        });
    }

    /// @brief Lowers a method of `String`; those of `str` work on it too.
    /// @param recv The `String` or a pointer to it; taken when handled.
    /// @return The call, or null when `String` has no method of that name.
    std::unique_ptr<HirExpr>
    lower_string_method(std::string_view name,
                        std::span<const ast::Expr* const> args,
                        std::unique_ptr<HirExpr>& recv,
                        source::SourceSpan span)
    {
        const bool changes =
            name == "push_str" || name == "push_char" || name == "clear";
        const bool reads =
            name == "as_str" || name == "len" || name == "as_bytes";
        const std::size_t want = name == "push_str" || name == "push_char";
        if ((!changes && !reads) || args.size() != want)
            return nullptr;

        std::unique_ptr<HirExpr> target = std::move(recv);
        if (const auto* pt = std::get_if<PointerType>(
                &mod_.types.get(target->type).kind)) {
            const TypeId pointee = pt->pointee;
            const auto at = target->span;
            target = std::make_unique<HirExpr>(HirExpr{
                .type = pointee,
                .span = at,
                .kind = HirDeref{.target = std::move(target)},
            });
        }
        if (changes) {
            const ReadOnly why =
                find_read_only(mod_.types, *cur_fn_, target.get());
            if (!why.writable())
                report_once("S0005",
                            std::format("'{}' changes a String that cannot be "
                                        "changed here", name),
                            span, "take a 'var' or a '*mut String'");
        }

        if (name == "clear")
            return string_call("clear", mod_.types.void_ty(),
                               std::move(target), span);
        if (changes) {
            const bool text = name == "push_str";
            auto out = string_call(text ? "push" : "push_char",
                                   mod_.types.void_ty(), std::move(target),
                                   span);
            std::get<HirCall>(out->kind).args.push_back(lower_expr(
                args[0], text ? mod_.types.str_ty() : mod_.types.char_ty()));
            return out;
        }
        auto view = lend_string(std::move(target));
        if (name == "as_str")
            return view;
        HirCall hc;
        hc.callee_name = name == "len" ? "__slang_slice_len"
                                       : "__slang_str_as_bytes";
        hc.args.push_back(std::move(view));
        return std::make_unique<HirExpr>(HirExpr{
            .type = name == "len"
                        ? mod_.types.usize_ty()
                        : mod_.types.intern_slice(mod_.types.intern_unsigned(8)),
            .span = span,
            .kind = std::move(hc),
        });
    }

    std::unique_ptr<HirExpr> wrap_implicit_conversion(
        std::unique_ptr<HirExpr> res, TypeId expected)
    {
        if (res == nullptr || expected == kInvalidTypeId ||
            res->type == expected || res->type == mod_.types.error_ty() ||
            expected == mod_.types.error_ty()) {
            return res;
        }
        const auto sp = res->span;
        if (expected == mod_.types.any_ty() && reject_region(*res))
            return res;
        if (const auto* ep =
                std::get_if<PointerType>(&mod_.types.get(expected).kind);
            ep != nullptr && !ep->is_region_fat)
            return to_plain_pointer(std::move(res));
        if (expected == mod_.types.str_ty() &&
            res->type == mod_.types.string_ty())
            return lend_string(std::move(res));
        const auto* arr =
            std::get_if<ArrayType>(&mod_.types.get(res->type).kind);
        const auto* slice =
            std::get_if<SliceType>(&mod_.types.get(expected).kind);
        if (arr != nullptr && slice != nullptr && arr->elem == slice->elem) {
            return std::make_unique<HirExpr>(HirExpr{
                .type = expected,
                .span = sp,
                .kind = HirSlice{.target = std::move(res),
                                 .start = nullptr,
                                 .end = nullptr},
            });
        }
        if (expected == mod_.types.any_ty() &&
            res->type != mod_.types.void_ty()) {
            const TypeId src = res->type;
            return std::make_unique<HirExpr>(HirExpr{
                .type = expected,
                .span = sp,
                .kind = HirBoxAny{.value = std::move(res), .source_type = src},
            });
        }
        if (const auto* ut =
                std::get_if<UnionType>(&mod_.types.get(expected).kind)) {
            for (std::uint32_t i = 0; i < ut->members.size(); ++i) {
                if (ut->members[i] == res->type) {
                    const TypeId src = res->type;
                    return std::make_unique<HirExpr>(HirExpr{
                        .type = expected,
                        .span = sp,
                        .kind = HirUnionWrap{.value = std::move(res),
                                             .source_type = src,
                                             .member_index = i},
                    });
                }
            }
        }
        return res;
    }

    std::unique_ptr<HirExpr> lower_expr(const ast::Expr* expr, TypeId expected)
    {
        auto res = lower_expr_inner(expr, expected);
        return wrap_implicit_conversion(std::move(res), expected);
    }

    std::unique_ptr<HirExpr> lower_expr_inner(const ast::Expr* expr,
                                              TypeId expected)
    {
        if (expr == nullptr) {
            return std::make_unique<HirExpr>(HirExpr{
                .type = mod_.types.error_ty(),
                .span = {},
                .kind = HirBoolLit{.value = false},
            });
        }

        return std::visit(
            [this, expr, expected](const auto& e) -> std::unique_ptr<HirExpr> {
                using T = std::decay_t<decltype(e)>;
                if constexpr (std::is_same_v<T, ast::IntLitExpr>) {
                    TypeId resolved = default_int_type_for_literal(e.value);
                    if (expected != kInvalidTypeId &&
                        (mod_.types.is_fixed_int(expected) ||
                         expected == mod_.types.bigint_ty() ||
                         expected == mod_.types.bigrat_ty() ||
                         expected == mod_.types.bigfloat_ty() ||
                         mod_.types.is_float(expected) ||
                         has_bound(expected, Bound::Numeric))) {
                        validate_int_fits_type(e.value, expected, expr->span);
                        resolved = expected;
                    }
                    return std::make_unique<HirExpr>(HirExpr{
                        .type = resolved,
                        .span = expr->span,
                        .kind = HirIntLit{.value = e.value},
                    });
                } else if constexpr (std::is_same_v<T, ast::FloatLitExpr>) {
                    TypeId resolved =
                        (expected != kInvalidTypeId &&
                         (mod_.types.is_float(expected) ||
                          expected == mod_.types.bigfloat_ty() ||
                          has_bound(expected, Bound::Numeric)))
                            ? expected
                            : mod_.types.f64_ty();
                    return std::make_unique<HirExpr>(HirExpr{
                        .type = resolved,
                        .span = expr->span,
                        .kind = HirFloatLit{.value = e.value},
                    });
                } else if constexpr (std::is_same_v<T, ast::CharLitExpr>) {
                    return std::make_unique<HirExpr>(HirExpr{
                        .type = mod_.types.char_ty(),
                        .span = expr->span,
                        .kind = HirCharLit{.codepoint = e.codepoint},
                    });
                } else if constexpr (std::is_same_v<T, ast::StringLitExpr>) {
                    if (e.is_bytes) {
                        HirCall hc;
                        hc.callee_name = "__slang_str_as_bytes";
                        hc.args.push_back(std::make_unique<HirExpr>(HirExpr{
                            .type = mod_.types.str_ty(),
                            .span = expr->span,
                            .kind = HirStringLit{.value = std::string(e.value)},
                        }));
                        return std::make_unique<HirExpr>(HirExpr{
                            .type = mod_.types.intern_slice(
                                mod_.types.intern_unsigned(8)),
                            .span = expr->span,
                            .kind = std::move(hc),
                        });
                    }
                    require_text(e.value, expr->span);
                    return std::make_unique<HirExpr>(HirExpr{
                        .type = mod_.types.str_ty(),
                        .span = expr->span,
                        .kind = HirStringLit{.value = std::string(e.value)},
                    });
                } else if constexpr (std::is_same_v<T, ast::FormatStringExpr>) {
                    cur_fn_->allocates = true;
                    HirFormatExpr hf;
                    for (const auto& part : e.parts) {
                        if (!part.is_expr) {
                            require_text(part.text, expr->span);
                            hf.parts.push_back(HirFormatPart{
                                .is_expr = false,
                                .text = std::string(part.text),
                                .expr = nullptr,
                            });
                        } else {
                            auto sub = lower_expr(part.expr, kInvalidTypeId);
                            hf.parts.push_back(HirFormatPart{
                                .is_expr = true,
                                .text = {},
                                .expr = std::move(sub),
                                .spec = part.spec,
                                .spec_raw = part.spec
                                                ? std::string(part.spec->raw)
                                                : std::string{},
                            });
                        }
                    }
                    return std::make_unique<HirExpr>(HirExpr{
                        .type = mod_.types.string_ty(),
                        .span = expr->span,
                        .kind = std::move(hf),
                    });
                } else if constexpr (std::is_same_v<T, ast::BoolLitExpr>) {
                    return std::make_unique<HirExpr>(HirExpr{
                        .type = mod_.types.bool_ty(),
                        .span = expr->span,
                        .kind = HirBoolLit{.value = e.value},
                    });
                } else if constexpr (std::is_same_v<T, ast::SelfExpr>) {
                    if (auto* loc = lookup_local("self")) {
                        return std::make_unique<HirExpr>(HirExpr{
                            .type = loc->type,
                            .span = expr->span,
                            .kind = HirLocalRef{.local_id = loc->id,
                                                .name = loc->name},
                        });
                    }
                    diag_.report_error("S0006", "'self' not in scope", expr->span);
                    return std::make_unique<HirExpr>(HirExpr{
                        .type = mod_.types.error_ty(),
                        .span = expr->span,
                        .kind = HirBoolLit{.value = false},
                    });
                } else if constexpr (std::is_same_v<T, ast::IdentExpr>) {
                    return lower_ident_expr(e, expr->span);
                } else if constexpr (std::is_same_v<T, ast::UnaryExpr>) {
                    return lower_unary_expr(e, expected, expr->span);
                } else if constexpr (std::is_same_v<T, ast::BinaryExpr>) {
                    return lower_binary_expr(e, expected, expr->span);
                } else if constexpr (std::is_same_v<T, ast::CastExpr>) {
                    const TypeId dst = resolve_type(
                        e.target_type, *cur_type_env_, cur_owner_struct_);
                    // A literal takes the target type itself, so nothing is
                    // lost on the way there.
                    const bool is_exact =
                        is_number_literal(e.operand) &&
                        (dst == mod_.types.bigint_ty() ||
                         dst == mod_.types.bigrat_ty() ||
                         dst == mod_.types.bigfloat_ty());
                    auto op = lower_expr(e.operand,
                                         is_exact ? dst : kInvalidTypeId);
                    if (op->type == dst)
                        return op;
                    if (dst == mod_.types.any_ty() ||
                        std::holds_alternative<UnionType>(
                            mod_.types.get(dst).kind)) {
                        op = wrap_implicit_conversion(std::move(op), dst);
                        if (op->type == dst)
                            return op;
                    }
                    if (!is_castable(op->type, dst)) {
                        diag_.report_error(
                            "S0034",
                            std::format("cannot convert '{}' to '{}'",
                                        mod_.types.to_string(op->type),
                                        mod_.types.to_string(dst)),
                            expr->span);
                        return error_expr(expr->span);
                    }
                    if (const auto* to = std::get_if<PointerType>(
                            &mod_.types.get(dst).kind)) {
                        const auto* from = std::get_if<PointerType>(
                            &mod_.types.get(op->type).kind);
                        if (from == nullptr)
                            require_unsafe("making a pointer from a number",
                                           expr->span);
                        else if (from->pointee != to->pointee ||
                                 (to->is_mut && !from->is_mut))
                            require_unsafe("changing what a pointer points to",
                                           expr->span);
                    }
                    return std::make_unique<HirExpr>(HirExpr{
                        .type = dst,
                        .span = expr->span,
                        .kind = HirCast{.operand = std::move(op)},
                    });
                } else if constexpr (std::is_same_v<T, ast::CallExpr>) {
                    return lower_call_expr(e, expected, expr->span, false);
                } else if constexpr (std::is_same_v<T, ast::IndexExpr>) {
                    auto tgt = lower_expr(e.target, kInvalidTypeId);
                    auto idx = lower_expr(e.index, mod_.types.usize_ty());
                    TypeId elem_ty = mod_.types.error_ty();
                    const auto& tk = mod_.types.get(tgt->type).kind;
                    if (const auto* sl = std::get_if<SliceType>(&tk))
                        elem_ty = sl->elem;
                    else if (const auto* ar = std::get_if<ArrayType>(&tk))
                        elem_ty = ar->elem;
                    return std::make_unique<HirExpr>(HirExpr{
                        .type = elem_ty,
                        .span = expr->span,
                        .kind = HirIndex{.target = std::move(tgt),
                                         .index = std::move(idx)},
                    });
                } else if constexpr (std::is_same_v<T, ast::SliceExpr>) {
                    auto tgt = lower_expr(e.target, kInvalidTypeId);
                    std::unique_ptr<HirExpr> start_hir;
                    std::unique_ptr<HirExpr> end_hir;
                    if (e.start != nullptr)
                        start_hir = lower_expr(e.start, mod_.types.usize_ty());
                    if (e.end != nullptr)
                        end_hir = lower_expr(e.end, mod_.types.usize_ty());
                    TypeId res_ty = mod_.types.error_ty();
                    const auto& tk = mod_.types.get(tgt->type).kind;
                    if (std::holds_alternative<StrType>(tk)) {
                        res_ty = mod_.types.str_ty();
                    } else if (std::holds_alternative<SliceType>(tk)) {
                        res_ty = tgt->type;
                    } else if (const auto* ar = std::get_if<ArrayType>(&tk)) {
                        res_ty = mod_.types.intern_slice(
                            ar->elem,
                            find_read_only(mod_.types, *cur_fn_, tgt.get())
                                .writable());
                    } else {
                        diag_.report_error(
                            "S0013",
                            std::format("cannot slice value of type '{}'",
                                        mod_.types.to_string(tgt->type)),
                            expr->span);
                    }
                    return std::make_unique<HirExpr>(HirExpr{
                        .type = res_ty,
                        .span = expr->span,
                        .kind = HirSlice{.target = std::move(tgt),
                                         .start = std::move(start_hir),
                                         .end = std::move(end_hir)},
                    });
                } else if constexpr (std::is_same_v<T, ast::FieldExpr>) {
                    return lower_field_expr(e, expected, expr->span);
                } else if constexpr (std::is_same_v<T, ast::DerefExpr>) {
                    auto tgt = lower_expr(e.target, kInvalidTypeId);
                    TypeId elem_ty = mod_.types.error_ty();
                    bool check_gen = false;
                    if (const auto* pt = std::get_if<PointerType>(
                            &mod_.types.get(tgt->type).kind)) {
                        elem_ty = pt->pointee;
                        if (pt->is_region_fat) {
                            // Static dominance elision: elide check iff pointer originates
                            // from an active enclosing region dominating this dereference.
                            check_gen = true;
                            if (const auto* lref =
                                    std::get_if<HirLocalRef>(&tgt->kind)) {
                                const auto& loc = local_states_[lref->local_id];
                                if (loc.origin_region_depth.has_value() &&
                                    *loc.origin_region_depth <= cur_region_depth_) {
                                    check_gen = false;
                                }
                            }
                        }
                    } else if (tgt->type != mod_.types.error_ty()) {
                        diag_.report_error(
                            "S0013",
                            std::format("cannot dereference non-pointer type '{}'",
                                        mod_.types.to_string(tgt->type)),
                            expr->span);
                    }
                    return std::make_unique<HirExpr>(HirExpr{
                        .type = elem_ty,
                        .span = expr->span,
                        .kind = HirDeref{.target = std::move(tgt),
                                         .check_gen_required = check_gen},
                    });
                } else if constexpr (std::is_same_v<T, ast::AddrOfExpr>) {
                    const bool tracked = std::exchange(track_address_, false);
                    auto tgt = lower_expr(e.target, kInvalidTypeId);
                    const TypeId pty = mod_.types.intern_pointer(
                        tgt->type, e.is_mut, tracked);
                    return std::make_unique<HirExpr>(HirExpr{
                        .type = pty,
                        .span = expr->span,
                        .kind = HirAddrOf{.target = std::move(tgt),
                                          .is_mut = e.is_mut},
                    });
                } else if constexpr (std::is_same_v<T, ast::TryExpr>) {
                    auto tgt = lower_expr(e.target, kInvalidTypeId);
                    TypeId ok_ty = tgt->type;
                    std::uint32_t ok_tag = 0;
                    std::uint32_t err_tag = 1;
                    bool is_option = false;
                    if (const auto* et = std::get_if<EnumType>(
                            &mod_.types.get(tgt->type).kind)) {
                        const auto& he = mod_.enums[et->enum_id];
                        bool found_ok = false;
                        for (const auto& v : he.variants) {
                            if (v.name == "Ok" || v.name == "Some") {
                                ok_tag = v.tag;
                                is_option = (v.name == "Some");
                                ok_ty = v.payload.empty() ? mod_.types.void_ty()
                                                          : v.payload[0];
                                found_ok = true;
                            } else if (v.name == "Err" || v.name == "None") {
                                err_tag = v.tag;
                            }
                        }
                        if (!found_ok) {
                            diag_.report_error(
                                "S0018",
                                std::format("'?' requires Option or Result enum, got '{}'",
                                            he.name),
                                expr->span);
                        }
                    } else if (tgt->type != mod_.types.error_ty()) {
                        diag_.report_error(
                            "S0018",
                            std::format("'?' requires Option or Result, got '{}'",
                                        mod_.types.to_string(tgt->type)),
                            expr->span);
                    }
                    check_try_propagation(tgt->type, is_option, expr->span);
                    return std::make_unique<HirExpr>(HirExpr{
                        .type = ok_ty,
                        .span = expr->span,
                        .kind = HirTry{.target = std::move(tgt),
                                       .ok_tag = ok_tag,
                                       .err_tag = err_tag,
                                       .is_option = is_option},
                    });
                } else if constexpr (std::is_same_v<T, ast::StructLitExpr>) {
                    return lower_struct_lit(e, expected, expr->span);
                } else if constexpr (std::is_same_v<T, ast::ArrayLitExpr>) {
                    TypeId elem_expected = kInvalidTypeId;
                    if (expected != kInvalidTypeId) {
                        const auto& ek = mod_.types.get(expected).kind;
                        if (const auto* ar = std::get_if<ArrayType>(&ek))
                            elem_expected = ar->elem;
                        else if (const auto* sl = std::get_if<SliceType>(&ek))
                            elem_expected = sl->elem;
                    }
                    HirArrayLit hal;
                    TypeId elem_ty = elem_expected != kInvalidTypeId
                                         ? elem_expected
                                         : mod_.types.i64_ty();
                    for (std::size_t i = 0; i < e.elements.size(); ++i) {
                        auto el = lower_expr(e.elements[i],
                                             i == 0 ? elem_expected : elem_ty);
                        if (i == 0 && elem_expected == kInvalidTypeId)
                            elem_ty = el->type;
                        hal.elements.push_back(std::move(el));
                    }
                    std::uint64_t length = hal.elements.size();
                    if (e.repeat != nullptr) {
                        length = array_length(e.repeat);
                        hal.repeat = length;
                        if (type_needs_drop(mod_, elem_ty)) {
                            report_once("S0025",
                                        std::format("'[value; length]' copies "
                                                    "its value, and '{}' can "
                                                    "only be moved",
                                                    mod_.types.to_string(
                                                        elem_ty)),
                                        expr->span);
                        }
                        if (length == 0)
                            hal.elements.clear();
                    }
                    const TypeId arr_ty =
                        mod_.types.intern_array(elem_ty, length);
                    return std::make_unique<HirExpr>(HirExpr{
                        .type = arr_ty,
                        .span = expr->span,
                        .kind = std::move(hal),
                    });
                } else if constexpr (std::is_same_v<T, ast::TupleLitExpr>) {
                    const auto* exp_tt =
                        expected != kInvalidTypeId
                            ? std::get_if<TupleType>(
                                  &mod_.types.get(expected).kind)
                            : nullptr;
                    HirTupleLit htl;
                    std::vector<TypeId> elem_tys;
                    for (std::size_t i = 0; i < e.elements.size(); ++i) {
                        const TypeId el_exp =
                            (exp_tt != nullptr && i < exp_tt->elems.size())
                                ? exp_tt->elems[i]
                                : kInvalidTypeId;
                        auto el = lower_expr(e.elements[i], el_exp);
                        elem_tys.push_back(el->type);
                        htl.elements.push_back(std::move(el));
                    }
                    const TypeId tup_ty =
                        mod_.types.intern_tuple(std::move(elem_tys));
                    return std::make_unique<HirExpr>(HirExpr{
                        .type = tup_ty,
                        .span = expr->span,
                        .kind = std::move(htl),
                    });
                } else if constexpr (std::is_same_v<T, ast::ClosureExpr>) {
                    return lower_closure(e, expr->span);
                } else if constexpr (std::is_same_v<T, ast::IfExpr>) {
                    bool has_pat_branch = false;
                    for (const auto& br : e.branches) {
                        if (br.is_pattern_branch) {
                            has_pat_branch = true;
                            break;
                        }
                    }
                    if (has_pat_branch) {
                        YieldInfo yields{.type = expected};
                        return lower_pattern_if_expr(e, 0, yields, expr->span);
                    }

                    HirIf hi;
                    hi.label = std::string(e.label);
                    YieldInfo yields{.type = expected};
                    for (const auto& br : e.branches) {
                        auto cond = lower_expr(br.condition, mod_.types.bool_ty());
                        auto body = lower_block(br.body, e.label, false, false,
                                                std::nullopt, &yields);
                        hi.branches.push_back(HirIfBranch{
                            .condition = std::move(cond),
                            .body = std::move(body),
                        });
                    }
                    if (e.else_block != nullptr) {
                        hi.else_block = lower_block(e.else_block, e.label, false,
                                                    false, std::nullopt, &yields);
                    }
                    return std::make_unique<HirExpr>(HirExpr{
                        .type = result_type(yields),
                        .span = expr->span,
                        .kind = std::move(hi),
                    });
                } else if constexpr (std::is_same_v<T, ast::MatchExpr>) {
                    return lower_match_expr(e, expected, expr->span);
                } else if constexpr (std::is_same_v<T, ast::SelectExpr>) {
                    return lower_select_expr(e, expected, expr->span);
                } else if constexpr (std::is_same_v<T, ast::BlockExpr>) {
                    YieldInfo yields{.type = expected};
                    auto blk = lower_block(e.block, e.label, false, false,
                                           std::nullopt, &yields);
                    return std::make_unique<HirExpr>(HirExpr{
                        .type = result_type(yields),
                        .span = expr->span,
                        .kind = HirBlockExpr{.label = std::string(e.label),
                                             .body = std::move(blk)},
                    });
                } else if constexpr (std::is_same_v<T, ast::RegionExpr>) {
                    cur_fn_->allocates = true;
                    HirRegionExpr hre;
                    hre.label = std::string(e.label);
                    if (e.capacity != nullptr)
                        hre.capacity = lower_expr(e.capacity, mod_.types.usize_ty());
                    const TypeId lent_region =
                        mod_.types.intern_pointer(mod_.types.region_ty(), true);
                    if (e.from != nullptr) {
                        hre.from = lower_expr(e.from, lent_region);
                        if (hre.from->type != lent_region &&
                            hre.from->type != mod_.types.error_ty()) {
                            report_once(
                                "S0010",
                                std::format("'from' takes a '*mut Region', not '{}'",
                                            mod_.types.to_string(hre.from->type)),
                                hre.from->span, "write 'region r(from: pool.&mut)'");
                        }
                    }

                    YieldInfo yields{.type = expected};
                    push_scope(e.label, false, true, std::nullopt, &yields);
                    if (!e.name.empty()) {
                        // `r` lends the block's region; the block itself owns it.
                        const LocalId rloc = declare_local(
                            e.name, lent_region, true, false, expr->span,
                            std::nullopt, std::nullopt, std::nullopt);
                        scopes_.back().region_local = rloc;
                        hre.region_local = rloc;
                        active_regions_.insert(rloc);
                    }
                    hre.body = lower_block(e.body, {}, false, false,
                                           hre.region_local, &yields);
                    pop_scope();

                    return std::make_unique<HirExpr>(HirExpr{
                        .type = result_type(yields),
                        .span = expr->span,
                        .kind = std::move(hre),
                    });
                } else {
                    return std::make_unique<HirExpr>(HirExpr{
                        .type = mod_.types.error_ty(),
                        .span = expr->span,
                        .kind = HirBoolLit{.value = false},
                    });
                }
            },
            expr->kind);
    }

    /// @brief Lowers a function named without being called, as a function value.
    /// @param name Canonical function name present in `fn_sigs_`.
    /// @param generic_args Explicit type arguments (`![T]`), possibly empty.
    /// @param span Source span of the reference.
    /// @return Reference to the function, or an error expression when a generic
    ///         function is missing its type arguments (`S0022`).
    template <typename TypeNodes>
    std::unique_ptr<HirExpr> lower_function_ref(const std::string& name,
                                                const TypeNodes& generic_args,
                                                source::SourceSpan span)
    {
        std::string target = name;
        if (!generic_args.empty()) {
            std::vector<TypeId> gargs;
            for (const ast::TypeNode* a : generic_args)
                gargs.push_back(
                    resolve_type(a, *cur_type_env_, cur_owner_struct_));
            target = instantiate_generic_fun(name, gargs, span);
            if (target.empty())
                return error_expr(span);
        } else if (fn_sigs_.at(name).is_generic) {
            diag_.report_error(
                "S0022",
                std::format("generic function '{}' needs type arguments here",
                            name),
                span, std::format("write '{}![...]'", name));
            return error_expr(span);
        }
        const auto& sig = fn_sigs_.at(target);
        if (sig.ast != nullptr && sig.ast->is_extern)
            require_unsafe("using an 'extern' function", span);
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

    std::unique_ptr<HirExpr> lower_ident_expr(const ast::IdentExpr& id,
                                              source::SourceSpan span)
    {
        const std::string raw_name(id.name);
        if (auto* loc = lookup_local(raw_name)) {
            return std::make_unique<HirExpr>(HirExpr{
                .type = loc->type,
                .span = span,
                .kind = HirLocalRef{.local_id = loc->id, .name = loc->name},
            });
        }
        if (import_aliases_.contains(raw_name)) {
            return std::make_unique<HirExpr>(HirExpr{
                .type = mod_.types.void_ty(),
                .span = span,
                .kind = HirGlobalRef{.name = import_aliases_.at(raw_name),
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
            enum_name_to_id_.contains(name)) {
            return std::make_unique<HirExpr>(HirExpr{
                .type = mod_.types.void_ty(),
                .span = span,
                .kind = HirGlobalRef{.name = name, .is_const = false},
            });
        }

        diag_.report_error(
            "S0006", std::format("unresolved identifier '{}'", name), span);
        return std::make_unique<HirExpr>(HirExpr{
            .type = mod_.types.error_ty(),
            .span = span,
            .kind = HirGlobalRef{.name = name, .is_const = false},
        });
    }

    std::unique_ptr<HirExpr> lower_unary_expr(const ast::UnaryExpr& u,
                                              TypeId expected,
                                              source::SourceSpan span)
    {
        if (u.op == ast::UnaryOp::Cor) {
            if (const auto* call = std::get_if<ast::CallExpr>(&u.operand->kind))
                return lower_call_expr(*call, expected, span, true);
        }

        if (u.op == ast::UnaryOp::Move) {
            auto inner = lower_expr(u.operand, expected);
            reject_region(*inner);
            if (auto* lref = std::get_if<HirLocalRef>(&inner->kind)) {
                local_states_[lref->local_id].moved = true;
                lref->is_move = true;
                return inner;
            }
            return std::make_unique<HirExpr>(HirExpr{
                .type = inner->type,
                .span = span,
                .kind = HirUnary{.op = u.op, .operand = std::move(inner)},
            });
        }

        if (u.op == ast::UnaryOp::Wait) {
            cur_fn_->is_suspending = true;
            auto inner = lower_expr(u.operand, kInvalidTypeId);
            TypeId res_ty = inner->type;
            if (const auto* tt =
                    std::get_if<TaskType>(&mod_.types.get(inner->type).kind)) {
                res_ty = tt->result;
            }
            return std::make_unique<HirExpr>(HirExpr{
                .type = res_ty,
                .span = span,
                .kind = HirUnary{.op = u.op, .operand = std::move(inner)},
            });
        }

        if (u.op == ast::UnaryOp::ChanRecv) {
            cur_fn_->is_suspending = true;
            auto inner = lower_expr(u.operand, kInvalidTypeId);
            TypeId res_ty = mod_.types.error_ty();
            if (const auto* ct =
                    std::get_if<ChanType>(&mod_.types.get(inner->type).kind)) {
                res_ty = ct->elem;
            }
            return std::make_unique<HirExpr>(HirExpr{
                .type = res_ty,
                .span = span,
                .kind = HirUnary{.op = u.op, .operand = std::move(inner)},
            });
        }

        // Fold `-IntLit` directly so `-9223372036854775808` fits `i64` without false overflow!
        if (u.op == ast::UnaryOp::Neg) {
            if (const auto* il = std::get_if<ast::IntLitExpr>(&u.operand->kind)) {
                const BigInt neg_val = -(il->value);
                TypeId resolved = default_int_type_for_literal(neg_val);
                if (expected != kInvalidTypeId &&
                    (mod_.types.is_fixed_int(expected) ||
                     expected == mod_.types.bigint_ty() ||
                     expected == mod_.types.bigrat_ty() ||
                     expected == mod_.types.bigfloat_ty() ||
                     mod_.types.is_float(expected))) {
                    validate_int_fits_type(neg_val, expected, span);
                    resolved = expected;
                }
                return std::make_unique<HirExpr>(HirExpr{
                    .type = resolved,
                    .span = span,
                    .kind = HirIntLit{.value = neg_val},
                });
            }
        }

        auto inner =
            lower_expr(u.operand,
                       u.op == ast::UnaryOp::Not ? mod_.types.bool_ty() : expected);
        const TypeId out_ty =
            u.op == ast::UnaryOp::Not ? mod_.types.bool_ty() : inner->type;
        if ((u.op == ast::UnaryOp::Neg || u.op == ast::UnaryOp::Pos) &&
            is_type_param(inner->type) &&
            !has_bound(inner->type, Bound::Numeric)) {
            report_once("S0013",
                        std::format("cannot negate a value of type '{}'",
                                    mod_.types.to_string(inner->type)),
                        span,
                        std::format("declare '{}: Numeric'",
                                    mod_.types.to_string(inner->type)));
        }
        return std::make_unique<HirExpr>(HirExpr{
            .type = out_ty,
            .span = span,
            .kind = HirUnary{.op = u.op, .operand = std::move(inner)},
        });
    }

    /// @brief Reports operand types that have no built-in operators (`S0028`).
    /// @param op Operator.
    /// @param lhs Type of the left operand.
    /// @param rhs Type of the right operand.
    /// @param span Source span of the whole expression.
    void check_operands(ast::BinaryOp op, TypeId lhs, TypeId rhs,
                        source::SourceSpan span)
    {
        using enum ast::BinaryOp;
        const TypeId error = mod_.types.error_ty();
        if (lhs == error || rhs == error || op == And || op == Or)
            return;
        const auto is_pointer = [this](TypeId ty) {
            return std::holds_alternative<PointerType>(mod_.types.get(ty).kind);
        };
        const bool is_bit = op == BitAnd || op == BitOr || op == BitXor ||
                            op == Shl || op == Shr;
        const bool is_big = lhs == mod_.types.bigint_ty() ||
                            lhs == mod_.types.bigrat_ty() ||
                            lhs == mod_.types.bigfloat_ty();
        if (lhs == rhs && is_type_param(lhs)) {
            const Bound::Kind need = op == Eq || op == Ne ? Bound::Eq
                                     : op == Lt || op == Le || op == Gt ||
                                             op == Ge
                                         ? Bound::Ord
                                         : Bound::Numeric;
            if (is_bit || !has_bound(lhs, need)) {
                const std::string_view name = need == Bound::Eq    ? "Eq"
                                              : need == Bound::Ord ? "Ord"
                                                                   : "Numeric";
                report_once(
                    "S0028",
                    std::format("operator is not defined for '{}'",
                                mod_.types.to_string(lhs)),
                    span,
                    is_bit ? "no bound promises bit operators"
                           : std::format("declare '{}: {}'",
                                         mod_.types.to_string(lhs), name));
            }
            return;
        }
        bool ok = false;
        if (op == Eq || op == Ne || op == Lt || op == Le || op == Gt || op == Ge)
            ok = lhs == rhs ? !is_compound(lhs)
                            : is_pointer(lhs) && is_pointer(rhs);
        else if (is_bit)
            ok = lhs == rhs &&
                 (mod_.types.is_fixed_int(lhs) ||
                  lhs == mod_.types.bigint_ty() ||
                  (lhs == mod_.types.bool_ty() && op != Shl && op != Shr));
        else if (op == Pow && lhs == mod_.types.bigint_ty())
            ok = mod_.types.is_integer(rhs);
        else if ((op == Pow || op == Mod) && is_big)
            ok = op == Mod && lhs == rhs && lhs == mod_.types.bigint_ty();
        else
            ok = lhs == rhs && mod_.types.is_numeric(lhs);
        if (ok)
            return;
        const bool both_numbers =
            mod_.types.is_numeric(lhs) && mod_.types.is_numeric(rhs);
        diag_.report_error(
            "S0028",
            std::format("operator is not defined for '{}' and '{}'",
                        mod_.types.to_string(lhs), mod_.types.to_string(rhs)),
            span,
            both_numbers       ? "convert one side with 'as'"
            : is_compound(lhs) ? "compare the parts, or use 'match'"
                               : "");
    }

    /// @brief Reports whether values of @p ty consist of several parts, so that
    ///        the built-in operators cannot apply.
    /// @param ty Type to classify.
    /// @return True for structs, enums, tuples, arrays, slices, unions, and `Any`.
    [[nodiscard]] bool is_compound(TypeId ty) const
    {
        const auto& k = mod_.types.get(ty).kind;
        return std::holds_alternative<StructType>(k) ||
               std::holds_alternative<EnumType>(k) ||
               std::holds_alternative<TupleType>(k) ||
               std::holds_alternative<ArrayType>(k) ||
               std::holds_alternative<SliceType>(k) ||
               std::holds_alternative<UnionType>(k) ||
               std::holds_alternative<FunctionType>(k) ||
               std::holds_alternative<InterfaceType>(k) ||
               std::holds_alternative<VoidType>(k) ||
               std::holds_alternative<AnyType>(k);
    }

    std::unique_ptr<HirExpr> lower_binary_expr(const ast::BinaryExpr& b,
                                               TypeId expected,
                                               source::SourceSpan span)
    {
        const bool is_logic =
            (b.op == ast::BinaryOp::And || b.op == ast::BinaryOp::Or);
        const bool is_cmp =
            (b.op == ast::BinaryOp::Eq || b.op == ast::BinaryOp::Ne ||
             b.op == ast::BinaryOp::Lt || b.op == ast::BinaryOp::Le ||
             b.op == ast::BinaryOp::Gt || b.op == ast::BinaryOp::Ge);

        TypeId op_expected =
            is_logic ? mod_.types.bool_ty()
                     : (is_cmp ? kInvalidTypeId : expected);

        // A literal on the left takes the type of the right side.
        const bool lhs_is_lit =
            is_number_literal(b.lhs) && !is_number_literal(b.rhs);
        std::unique_ptr<HirExpr> lhs;
        std::unique_ptr<HirExpr> rhs;
        if (lhs_is_lit) {
            rhs = lower_expr(b.rhs, op_expected);
            lhs = lower_expr(b.lhs, rhs->type);
        } else {
            lhs = lower_expr(b.lhs, op_expected);
            rhs = lower_expr(b.rhs, lhs->type);
        }

        if (is_cmp) {
            lhs = lend_string(std::move(lhs));
            rhs = lend_string(std::move(rhs));
        }
        check_operands(b.op, lhs->type, rhs->type, span);
        const TypeId out_ty = (is_logic || is_cmp) ? mod_.types.bool_ty()
                                                   : lhs->type;
        return std::make_unique<HirExpr>(HirExpr{
            .type = out_ty,
            .span = span,
            .kind = HirBinary{.op = b.op,
                              .lhs = std::move(lhs),
                              .rhs = std::move(rhs)},
        });
    }

    /// @brief Resolves the `Enum` in `Enum.Variant`, including `mod.Enum![T]`
    ///        and type aliases.
    /// @param target Expression before the variant name.
    /// @param expected Type the context asks for, see `resolve_enum_name`.
    /// @param span Source span for diagnostics.
    /// @return Enum type, the error type after reporting, or nothing when
    ///         @p target does not name an enum.
    std::optional<TypeId> resolve_enum_target_type(const ast::Expr* target,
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
        const auto alias = import_aliases_.find(std::string(mod->name));
        if (alias == import_aliases_.end())
            return std::nullopt;
        return resolve_enum_name(
            std::format("{}.{}", alias->second, outer->field),
            outer->generic_args, expected, span);
    }

    /// @brief Resolves a canonical enum or type alias name to an enum type.
    /// @param name Canonical name.
    /// @param generic_args Explicit type arguments, possibly empty.
    /// @param expected Type the context asks for, used to infer missing type
    ///        arguments (`const r: Result![i64, E] = Result.Ok(1);`).
    /// @param span Source span for diagnostics.
    /// @return Enum type; the error type when type arguments are missing and
    ///         cannot be inferred (`S0022`); nothing when @p name is no enum.
    template <typename TypeNodes>
    std::optional<TypeId> resolve_enum_name(const std::string& name,
                                            const TypeNodes& generic_args,
                                            TypeId expected,
                                            source::SourceSpan span)
    {
        if (const auto it = alias_decls_.find(name);
            it != alias_decls_.end() &&
            it->second->generics.size() == generic_args.size()) {
            std::map<std::string, TypeId> env = *cur_type_env_;
            for (std::size_t i = 0; i < generic_args.size(); ++i) {
                env[std::string(it->second->generics[i].name)] = resolve_type(
                    generic_args[i], *cur_type_env_, cur_owner_struct_);
            }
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
            return instantiate_generic_enum(name, decl->second, generic_args,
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
        diag_.report_error(
            "S0022",
            std::format("cannot infer the type arguments of '{}' here", name),
            span, "write them out as '![...]', or annotate the expected type");
        return mod_.types.error_ty();
    }

    std::unique_ptr<HirExpr> lower_field_expr(const ast::FieldExpr& f,
                                              TypeId expected,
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
            const std::string raw_id(id->name);
            if (import_aliases_.contains(raw_id)) {
                const std::string qname = std::format(
                    "{}.{}", import_aliases_.at(raw_id), f.field);
                if (const_decls_.contains(qname)) {
                    resolve_top_const(qname, const_decls_.at(qname));
                    // The failure was reported at the declaration.
                    if (!resolved_consts_.contains(qname))
                        return error_expr(span);
                    return std::make_unique<HirExpr>(HirExpr{
                        .type = resolved_consts_.at(qname).first,
                        .span = span,
                        .kind = HirGlobalRef{.name = qname, .is_const = true},
                    });
                }
                if (fn_sigs_.contains(qname) && lookup_local(id->name) == nullptr)
                    return lower_function_ref(qname, f.generic_args, span);
                if (enum_name_to_id_.contains(qname) ||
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

        auto tgt = lower_expr(f.target, kInvalidTypeId);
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
            diag_.report_error(
                "S0030",
                std::format("'{}' has no field or method '{}'",
                            ref != nullptr ? ref->name
                                           : mod_.types.to_string(base_ty),
                            f.field),
                span);
        }
        return error_expr(span);
    }

    /// @brief Source-level pieces of a call shared by every call syntax.
    struct CallSite {
        std::span<const ast::Expr*> args = {};             ///< Argument expressions.
        std::span<const ast::TypeNode*> generic_args = {}; ///< Explicit `![...]` arguments.
        std::span<ast::CallOption> options = {};           ///< `@(...)` call options.
        source::SourceSpan span = {};                      ///< Call span.
        bool is_coro_spawn = false;                        ///< `true` for `cor f(...)`.
        /// Arguments already lowered during inference (`nullptr` = not yet).
        std::vector<std::unique_ptr<HirExpr>> lowered = {};
    };

    /// @brief Builds a placeholder for an expression that failed to lower.
    std::unique_ptr<HirExpr> error_expr(source::SourceSpan span)
    {
        return std::make_unique<HirExpr>(HirExpr{
            .type = mod_.types.error_ty(),
            .span = span,
            .kind = HirIntLit{.value = BigInt(0)},
        });
    }

    /// @brief Returns whether @p node mentions any of the type parameters in @p names.
    static bool mentions_generic(const ast::TypeNode* node,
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

    /// @brief Matches a parameter type pattern against an argument type, binding type parameters.
    /// @param pat Declared parameter type.
    /// @param actual Type of the argument.
    /// @param names Type parameters being inferred.
    /// @param out Bindings found so far; the first binding of a name wins.
    void unify_generic(const ast::TypeNode* pat, TypeId actual,
                       const std::set<std::string_view>& names,
                       std::map<std::string_view, TypeId>& out) const
    {
        if (pat == nullptr)
            return;
        const auto& kind = mod_.types.get(actual).kind;
        if (const auto* nt = std::get_if<ast::NamedType>(&pat->kind)) {
            if (nt->path.size() == 1 && names.contains(nt->path[0])) {
                out.try_emplace(nt->path[0], actual);
                return;
            }
            if (nt->generic_args.empty())
                return;
            if (const auto* task = std::get_if<TaskType>(&kind)) {
                unify_generic(nt->generic_args[0], task->result, names, out);
            } else if (const auto* chan = std::get_if<ChanType>(&kind)) {
                unify_generic(nt->generic_args[0], chan->elem, names, out);
            } else if (auto it = generic_origins_.find(actual);
                       it != generic_origins_.end()) {
                const auto& args = it->second.args;
                for (std::size_t i = 0;
                     i < args.size() && i < nt->generic_args.size(); ++i)
                    unify_generic(nt->generic_args[i], args[i], names, out);
            }
        } else if (const auto* pt = std::get_if<ast::PointerType>(&pat->kind)) {
            if (const auto* ap = std::get_if<PointerType>(&kind))
                unify_generic(pt->pointee, ap->pointee, names, out);
        } else if (const auto* st = std::get_if<ast::SliceType>(&pat->kind)) {
            if (const auto* as = std::get_if<SliceType>(&kind))
                unify_generic(st->elem, as->elem, names, out);
            else if (const auto* aa = std::get_if<ArrayType>(&kind))
                unify_generic(st->elem, aa->elem, names, out);
        } else if (const auto* at = std::get_if<ast::ArrayType>(&pat->kind)) {
            if (const auto* aa = std::get_if<ArrayType>(&kind))
                unify_generic(at->elem, aa->elem, names, out);
        } else if (const auto* ft = std::get_if<ast::FunType>(&pat->kind)) {
            if (const auto* af = std::get_if<FunctionType>(&kind)) {
                for (std::size_t i = 0;
                     i < ft->params.size() && i < af->params.size(); ++i)
                    unify_generic(ft->params[i], af->params[i], names, out);
                unify_generic(ft->ret, af->ret, names, out);
            }
        } else if (const auto* tt = std::get_if<ast::TupleType>(&pat->kind)) {
            if (const auto* ta = std::get_if<TupleType>(&kind)) {
                for (std::size_t i = 0;
                     i < tt->elems.size() && i < ta->elems.size(); ++i)
                    unify_generic(tt->elems[i], ta->elems[i], names, out);
            }
        }
    }

    /// @brief Infers type arguments for a generic callee from its call arguments.
    ///
    /// Arguments whose parameter type mentions a type parameter are lowered once
    /// here and kept in `site.lowered`. Bare literals are left for later so they
    /// can still adopt the inferred type; they only decide a parameter (through
    /// their default type) when nothing else does.
    /// @param generics Type parameters to infer.
    /// @param params Declared parameters of the callee.
    /// @param site Call being lowered.
    /// @param what Callee name for diagnostics.
    /// @return Type arguments in declaration order, or `std::nullopt` after a diagnostic.
    std::optional<std::vector<TypeId>>
    infer_generic_args(std::span<const ast::GenericParam> generics,
                       std::span<const ast::Param> params, CallSite& site,
                       std::string_view what)
    {
        std::set<std::string_view> names;
        for (const auto& g : generics)
            names.insert(g.name);
        std::map<std::string_view, TypeId> found;
        std::vector<const ast::Param*> formals;
        for (const auto& p : params) {
            if (!p.is_self)
                formals.push_back(&p);
        }

        site.lowered.resize(site.args.size());
        std::vector<std::size_t> literals;
        for (std::size_t i = 0; i < site.args.size() && i < formals.size(); ++i) {
            if (!mentions_generic(formals[i]->type, names))
                continue;
            const auto& ak = site.args[i]->kind;
            if (std::holds_alternative<ast::IntLitExpr>(ak) ||
                std::holds_alternative<ast::FloatLitExpr>(ak)) {
                literals.push_back(i);
                continue;
            }
            site.lowered[i] =
                to_plain_pointer(lower_expr(site.args[i], kInvalidTypeId));
            unify_generic(formals[i]->type, site.lowered[i]->type, names, found);
        }
        for (const std::size_t i : literals) {
            const bool is_int =
                std::holds_alternative<ast::IntLitExpr>(site.args[i]->kind);
            unify_generic(formals[i]->type,
                          is_int ? mod_.types.i64_ty() : mod_.types.f64_ty(),
                          names, found);
        }


        std::vector<TypeId> out;
        for (const auto& g : generics) {
            const auto it = found.find(g.name);
            if (it == found.end()) {
                // An argument that failed to lower has been reported.
                if (std::ranges::any_of(site.lowered, [this](const auto& a) {
                        return a != nullptr && a->type == mod_.types.error_ty();
                    }))
                    return std::nullopt;
                diag_.report_error(
                    "S0022",
                    std::format("cannot infer type parameter '{}' of '{}'",
                                g.name, what),
                    site.span,
                    std::format("pass it explicitly: `{}![...](...)`", what));
                return std::nullopt;
            }
            out.push_back(it->second);
        }
        return out;
    }

    /// @brief The active region, as the region argument of a constructor call.
    ///
    /// Constructors are the only calls that receive a region without asking:
    /// what is written in a region block is built in that region. The caller
    /// takes a region of its own only if @p ctor turns out to allocate.
    /// @param ctor Constructor being called.
    /// @param span Source span of the call.
    /// @return Expression reading the active region.
    std::unique_ptr<HirExpr> region_of_construction(const std::string& ctor,
                                                    source::SourceSpan span)
    {
        ctor_edges_[cur_fn_->name].insert(ctor);
        HirCall region;
        region.callee_name = "__slang_active_region";
        return std::make_unique<HirExpr>(HirExpr{
            // A plain pointer: the argument only borrows the region.
            .type = mod_.types.intern_pointer(
                *mod_.types.resolve_builtin("u8"), true),
            .span = span,
            .kind = std::move(region),
        });
    }

    /// @brief Lowers a call to the known function, method, or constructor @p target.
    ///
    /// Every direct call syntax ends here, so generic inference, default
    /// arguments, arity checks, and call options behave the same everywhere.
    /// @param target Canonical callee name in `fn_sigs_`.
    /// @param recv Lowered `self` argument, or `nullptr`.
    /// @param site Call being lowered.
    /// @return Typed call expression.
    std::unique_ptr<HirExpr> build_direct_call(std::string target,
                                               std::unique_ptr<HirExpr> recv,
                                               CallSite site)
    {
        if (const FnSig& tmpl = fn_sigs_.at(target); tmpl.is_generic) {
            std::vector<TypeId> gargs;
            if (!site.generic_args.empty()) {
                for (const ast::TypeNode* a : site.generic_args) {
                    gargs.push_back(
                        resolve_type(a, *cur_type_env_, cur_owner_struct_));
                }
            } else if (auto inferred = infer_generic_args(
                           tmpl.ast->generics, tmpl.ast->params, site,
                           tmpl.ast->name)) {
                gargs = std::move(*inferred);
            } else {
                return error_expr(site.span);
            }
            if (gargs.size() != tmpl.ast->generics.size()) {
                // Reports S0009.
                instantiate_generic_fun(target, gargs, site.span);
                return error_expr(site.span);
            }
            target = instantiate_generic_fun(target, gargs, site.span);
            if (target.empty())
                return error_expr(site.span);
        }

        const FnSig& sig = fn_sigs_.at(target); // std::map: stable reference
        if (sig.ast != nullptr && sig.ast->is_extern)
            require_unsafe("calling an 'extern' function", site.span);
        HirCall hc;
        hc.callee_name = target;
        hc.is_coro_spawn = site.is_coro_spawn;
        hc.returns_nothing = !site.is_coro_spawn && sig.ast != nullptr &&
                             sig.ast->ret_type == nullptr;
        for (const auto& opt : site.options) {
            if (opt.name == "region") {
                hc.region_override = lower_region_option(opt.value);
            }
        }
        // A constructor uses the region its call is written in.
        if (hc.region_override == nullptr && recv == nullptr &&
            !site.is_coro_spawn && target.ends_with(".new")) {
            hc.region_override = region_of_construction(target, site.span);
        }

        const std::size_t self_count = recv != nullptr ? 1 : 0;
        if (recv != nullptr)
            hc.args.push_back(pass_receiver(std::move(recv), sig));

        const std::size_t formal_count = sig.param_types.size();
        site.lowered.resize(site.args.size());
        for (std::size_t i = 0; i < site.args.size(); ++i) {
            const std::size_t pi = i + self_count;
            const TypeId pty =
                pi < formal_count ? sig.param_types[pi] : kInvalidTypeId;
            // Arguments lowered during inference had no expected type yet.
            hc.args.push_back(site.lowered[i] != nullptr
                                  ? wrap_implicit_conversion(
                                        std::move(site.lowered[i]), pty)
                                  : lower_expr(site.args[i], pty));
        }
        std::size_t missing = 0;
        for (std::size_t pi = site.args.size() + self_count; pi < formal_count;
             ++pi) {
            const ast::Expr* dflt =
                sig.ast != nullptr && pi < sig.ast->params.size()
                    ? sig.ast->params[pi].default_value
                    : nullptr;
            if (dflt != nullptr)
                hc.args.push_back(lower_expr(dflt, sig.param_types[pi]));
            else
                ++missing;
        }
        if (missing > 0 || site.args.size() + self_count > formal_count) {
            diag_.report_error(
                "S0016",
                std::format("'{}' expects {} argument(s), got {}", target,
                            formal_count - std::min(self_count, formal_count),
                            site.args.size()),
                site.span);
        }

        call_edges_[cur_fn_->name].insert(target);
        return std::make_unique<HirExpr>(HirExpr{
            .type = site.is_coro_spawn ? mod_.types.intern_task(sig.ret_type)
                                       : sig.ret_type,
            .span = site.span,
            .kind = std::move(hc),
        });
    }

    /// @brief Adapts a method receiver: takes its address when `self` is a pointer.
    std::unique_ptr<HirExpr> pass_receiver(std::unique_ptr<HirExpr> recv,
                                           const FnSig& sig)
    {
        if (sig.param_types.empty() ||
            std::holds_alternative<PointerType>(
                mod_.types.get(recv->type).kind)) {
            return recv;
        }
        const TypeId self_ty = sig.param_types[0];
        const auto* pt = std::get_if<PointerType>(&mod_.types.get(self_ty).kind);
        if (pt == nullptr)
            return recv;
        const bool is_mut = pt->is_mut;
        const auto span = recv->span;
        return std::make_unique<HirExpr>(HirExpr{
            .type = self_ty,
            .span = span,
            .kind = HirAddrOf{.target = std::move(recv), .is_mut = is_mut},
        });
    }

    /// @brief Lowers `Type(args...)` to `Type.new(args...)`, inferring type arguments if omitted.
    /// @param base Canonical struct name in `struct_decls_`.
    /// @param site Call being lowered; `generic_args` applies to the struct.
    /// @return Constructor call, or `nullptr` when the struct has no `new`.
    std::unique_ptr<HirExpr> lower_constructor_call(const std::string& base,
                                                    CallSite site)
    {
        const ast::StructDecl* decl = struct_decls_.at(base);
        std::string target = base;
        if (!decl->generics.empty()) {
            const auto ctor_it = std::ranges::find_if(
                decl->methods,
                [](const ast::FunDecl* m) { return m->name == "new"; });
            if (ctor_it == decl->methods.end())
                return nullptr;
            TypeId sty = kInvalidTypeId;
            if (!site.generic_args.empty()) {
                sty = instantiate_generic_struct(
                    base, decl, site.generic_args, *cur_type_env_,
                    cur_owner_struct_, site.span);
            } else if (auto inferred = infer_generic_args(
                           decl->generics, (*ctor_it)->params, site,
                           decl->name)) {
                sty = instantiate_generic_struct(base, decl, *inferred,
                                                 site.span);
            } else {
                return error_expr(site.span);
            }
            const auto* st = std::get_if<StructType>(&mod_.types.get(sty).kind);
            if (st == nullptr)
                return error_expr(site.span);
            target = st->name;
            site.generic_args = {};
        }
        const std::string ctor = std::format("{}.new", target);
        if (!fn_sigs_.contains(ctor))
            return nullptr;
        return build_direct_call(ctor, nullptr, std::move(site));
    }

    /// @brief Lowers `Enum.Variant(args...)`.
    /// @return Enum literal, or `nullptr` when @p variant does not exist.
    std::unique_ptr<HirExpr> lower_variant_call(TypeId ety,
                                                std::string_view variant,
                                                std::span<const ast::Expr*> args,
                                                source::SourceSpan span)
    {
        const auto* et = std::get_if<EnumType>(&mod_.types.get(ety).kind);
        if (et == nullptr)
            return nullptr;
        const std::uint32_t eid = et->enum_id;
        const auto& variants = mod_.enums[eid].variants;
        const auto it = std::ranges::find_if(
            variants,
            [variant](const HirEnumVariant& v) { return v.name == variant; });
        if (it == variants.end())
            return nullptr;
        // Copy: lowering arguments can instantiate enums and move this storage.
        const HirEnumVariant v = *it;
        if (args.size() != v.payload.size()) {
            diag_.report_error(
                "S0016",
                std::format("variant '{}' expects {} value(s), got {}", v.name,
                            v.payload.size(), args.size()),
                span);
        }
        HirEnumLit hel{.enum_id = eid, .variant_index = v.tag, .payload = {}};
        for (std::size_t i = 0; i < args.size() && i < v.payload.size(); ++i)
            hel.payload.push_back(lower_expr(args[i], v.payload[i]));
        return std::make_unique<HirExpr>(HirExpr{
            .type = ety,
            .span = span,
            .kind = std::move(hel),
        });
    }

    /// @brief Resolves `Type` or `mod.Type` used as the target of a static call.
    /// @return Canonical struct or enum name plus its explicit type arguments.
    std::optional<std::pair<std::string, std::span<const ast::TypeNode*>>>
    resolve_static_owner(const ast::Expr* target)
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
            const auto alias = import_aliases_.find(std::string(mod->name));
            if (alias == import_aliases_.end())
                return std::nullopt;
            const std::string name =
                std::format("{}.{}", alias->second, outer->field);
            if (struct_decls_.contains(name) || enum_decls_.contains(name))
                return std::pair{name, outer->generic_args};
        }
        return std::nullopt;
    }

    /// @brief Lowers `derive_to_json(writer, value)`, the body of
    ///        `JsonWriter.write`, for the type @p call sees in this instance.
    /// @param call Call with the writer and the value as plain names.
    /// @param span Span of the call.
    /// @return Block that writes the value and leaves the function on errors.
    std::unique_ptr<HirExpr> lower_derive_to_json(const ast::CallExpr& call,
                                                  source::SourceSpan span)
    {
        const TypeId type = lower_expr(call.args[1], kInvalidTypeId)->type;
        TypeId pointee = type;
        while (const auto* ptr =
                   std::get_if<PointerType>(&mod_.types.get(pointee).kind))
            pointee = ptr->pointee;
        // Errors were reported where they came from, and an unknown type is
        // derived in each instance.
        if (pointee == mod_.types.error_ty() || mentions_param(pointee))
            return error_expr(span);
        const JsonDeriveQueries queries{
            .generic_base = [this](TypeId id) -> std::string_view {
                const auto it = generic_origins_.find(id);
                return it == generic_origins_.end()
                           ? std::string_view{}
                           : std::string_view(it->second.base);
            },
            .first_arg = [this](TypeId id) {
                return generic_origins_.at(id).args.front();
            },
            .has_to_json = [this](std::string_view name) {
                return fn_sigs_.contains(std::format("{}.to_json", name));
            },
        };
        const auto derived = derive_json(derived_code_, mod_, queries,
                                         call.args[0], call.args[1], type, span);
        if (derived.code == nullptr) {
            diag_.report_error(
                "S0031",
                std::format("type '{}' cannot be written as JSON",
                            mod_.types.to_string(type)),
                span,
                "give it a method 'fun to_json![W: io.Writer](self: *Self, w: *mut json.JsonWriter![W]) -> Result![(), io.IoError]'");
            return error_expr(span);
        }
        auto env = *cur_type_env_;
        for (const auto& [name, id] : derived.type_names)
            env[name] = id;
        const auto* saved = std::exchange(cur_type_env_, &env);
        auto out = lower_expr(derived.code, kInvalidTypeId);
        cur_type_env_ = saved;
        return out;
    }

    std::unique_ptr<HirExpr> lower_call_expr(const ast::CallExpr& call,
                                             TypeId expected,
                                             source::SourceSpan span,
                                             bool is_coro_spawn)
    {
        // Struct constructor call `Type(args...)` / `Type![T](args...)` -> `<CanonicalStruct>.new(args...)`
        if (const auto* id = std::get_if<ast::IdentExpr>(&call.callee->kind)) {
            const std::string sname(id->name);
            if (sname == "Chan" && id->generic_args.size() == 1) {
                const TypeId elem_ty = resolve_type(
                    id->generic_args[0], *cur_type_env_, cur_owner_struct_);
                HirCall hc;
                hc.callee_name = "slang_rt_chan_new";
                if (!call.args.empty()) {
                    hc.args.push_back(
                        lower_expr(call.args[0], mod_.types.usize_ty()));
                }
                return std::make_unique<HirExpr>(HirExpr{
                    .type = mod_.types.intern_chan(elem_ty),
                    .span = span,
                    .kind = std::move(hc),
                });
            }
            if (sname == "String" && lookup_local(sname) == nullptr &&
                call.args.size() <= 1) {
                return string_call(
                    "new", mod_.types.string_ty(),
                    call.args.empty()
                        ? nullptr
                        : lower_expr(call.args[0], mod_.types.str_ty()),
                    span);
            }
            const std::string q_sname = resolve_local_or_qualified(sname);
            CallSite site{.args = call.args,
                          .generic_args = id->generic_args,
                          .options = call.options,
                          .span = span,
                          .is_coro_spawn = is_coro_spawn};
            if (lookup_local(sname) == nullptr) {
                if (struct_decls_.contains(q_sname)) {
                    if (auto ctor =
                            lower_constructor_call(q_sname, std::move(site)))
                        return ctor;
                } else if (fn_sigs_.contains(q_sname) &&
                           !resolved_consts_.contains(q_sname)) {
                    return build_direct_call(q_sname, nullptr, std::move(site));
                }
            }
        }

        // Built-in low-level pointer/slice/size intrinsics for pure-simple_lang std
        if (const auto* id = std::get_if<ast::IdentExpr>(&call.callee->kind)) {
            static constexpr std::array<std::string_view, 9> kRawMemory{
                "ptr_offset", "ptr_read",       "ptr_write",    "drop_in_place",
                "slice_from_raw", "str_from_raw", "slice_ptr", "str_ptr",
                "relocate_in_place"};
            if (std::ranges::find(kRawMemory, id->name) != kRawMemory.end())
                require_unsafe(std::format("'{}'", id->name), span);
            if (id->name == "size_of" && id->generic_args.size() == 1 &&
                call.args.empty()) {
                const TypeId target_ty = resolve_type(
                    id->generic_args[0], *cur_type_env_, cur_owner_struct_);
                HirCall hc;
                hc.callee_name = "__slang_size_of";
                hc.args.push_back(std::make_unique<HirExpr>(HirExpr{
                    .type = target_ty,
                    .span = span,
                    .kind = HirIntLit{.value = BigInt(0)},
                }));
                return std::make_unique<HirExpr>(HirExpr{
                    .type = mod_.types.usize_ty(),
                    .span = span,
                    .kind = std::move(hc),
                });
            }
            if (id->name == "active_region" && call.args.empty()) {
                cur_fn_->allocates = true;
                HirCall hc;
                hc.callee_name = "__slang_active_region";
                return std::make_unique<HirExpr>(HirExpr{
                    .type = mod_.types.intern_pointer(
                        *mod_.types.resolve_builtin("u8"), true),
                    .span = span,
                    .kind = std::move(hc),
                });
            }
            if (id->name == "derive_to_json" && call.args.size() == 2)
                return lower_derive_to_json(call, span);
            if (id->name == "hash_value" && call.args.size() == 1) {
                auto val =
                    lend_string(lower_expr(call.args[0], kInvalidTypeId));
                const auto& k = mod_.types.get(val->type).kind;
                if (val->type != mod_.types.error_ty() &&
                    !has_bound(val->type, Bound::Hash) &&
                    val->type != mod_.types.str_ty() &&
                    val->type != mod_.types.bool_ty() &&
                    !std::holds_alternative<SignedIntType>(k) &&
                    !std::holds_alternative<UnsignedIntType>(k)) {
                    diag_.report_error(
                        "S0028",
                        std::format("values of type '{}' cannot be hashed",
                                    mod_.types.to_string(val->type)),
                        span, "use str, bool, or a fixed-width integer as key");
                }
                HirCall hc;
                hc.callee_name = "__slang_hash_value";
                hc.args.push_back(std::move(val));
                return std::make_unique<HirExpr>(HirExpr{
                    .type = mod_.types.u64_ty(),
                    .span = span,
                    .kind = std::move(hc),
                });
            }
            if (id->name == "ptr_offset" && call.args.size() == 2) {
                auto p = lower_expr(call.args[0], kInvalidTypeId);
                auto off = lower_expr(call.args[1], mod_.types.usize_ty());
                const TypeId res_ty = p->type;
                HirCall hc;
                hc.callee_name = "__slang_ptr_offset";
                hc.args.push_back(std::move(p));
                hc.args.push_back(std::move(off));
                return std::make_unique<HirExpr>(HirExpr{
                    .type = res_ty,
                    .span = span,
                    .kind = std::move(hc),
                });
            }
            if (id->name == "ptr_read" && id->generic_args.size() == 1 &&
                call.args.size() == 1) {
                const TypeId target_ty = resolve_type(
                    id->generic_args[0], *cur_type_env_, cur_owner_struct_);
                HirCall hc;
                hc.callee_name = "__slang_ptr_read";
                hc.args.push_back(lower_expr(call.args[0], kInvalidTypeId));
                return std::make_unique<HirExpr>(HirExpr{
                    .type = target_ty,
                    .span = span,
                    .kind = std::move(hc),
                });
            }
            if (id->name == "ptr_write" && id->generic_args.size() == 1 &&
                call.args.size() == 2) {
                const TypeId target_ty = resolve_type(
                    id->generic_args[0], *cur_type_env_, cur_owner_struct_);
                HirCall hc;
                hc.callee_name = "__slang_ptr_write";
                hc.args.push_back(lower_expr(call.args[0], kInvalidTypeId));
                hc.args.push_back(lower_expr(call.args[1], target_ty));
                return std::make_unique<HirExpr>(HirExpr{
                    .type = mod_.types.void_ty(),
                    .span = span,
                    .kind = std::move(hc),
                });
            }
            if (id->name == "drop_in_place" && id->generic_args.size() == 1 &&
                call.args.size() == 1) {
                // The second operand only carries the type; it is never evaluated.
                HirCall hc;
                hc.callee_name = "__slang_drop_in_place";
                hc.args.push_back(lower_expr(call.args[0], kInvalidTypeId));
                hc.args.push_back(std::make_unique<HirExpr>(HirExpr{
                    .type = resolve_type(id->generic_args[0], *cur_type_env_,
                                         cur_owner_struct_),
                    .span = span,
                    .kind = HirIntLit{.value = BigInt(0)},
                }));
                return std::make_unique<HirExpr>(HirExpr{
                    .type = mod_.types.void_ty(),
                    .span = span,
                    .kind = std::move(hc),
                });
            }
            if (id->name == "relocate_in_place" &&
                id->generic_args.size() == 1 && call.args.size() == 3) {
                HirCall hc;
                hc.callee_name = "__slang_relocate_in_place";
                for (const ast::Expr* a : call.args)
                    hc.args.push_back(lower_expr(a, kInvalidTypeId));
                // The last operand only carries the type; it is never evaluated.
                hc.args.push_back(std::make_unique<HirExpr>(HirExpr{
                    .type = resolve_type(id->generic_args[0], *cur_type_env_,
                                         cur_owner_struct_),
                    .span = span,
                    .kind = HirIntLit{.value = BigInt(0)},
                }));
                return std::make_unique<HirExpr>(HirExpr{
                    .type = mod_.types.void_ty(),
                    .span = span,
                    .kind = std::move(hc),
                });
            }
            if (id->name == "slice_from_raw" && id->generic_args.size() == 1 &&
                call.args.size() == 2) {
                const TypeId elem_ty = resolve_type(
                    id->generic_args[0], *cur_type_env_, cur_owner_struct_);
                HirCall hc;
                hc.callee_name = "__slang_slice_from_raw";
                hc.args.push_back(lower_expr(call.args[0], kInvalidTypeId));
                hc.args.push_back(
                    lower_expr(call.args[1], mod_.types.usize_ty()));
                const auto* from = std::get_if<PointerType>(
                    &mod_.types.get(hc.args[0]->type).kind);
                const bool is_mut = from != nullptr && from->is_mut;
                return std::make_unique<HirExpr>(HirExpr{
                    .type = mod_.types.intern_slice(elem_ty, is_mut),
                    .span = span,
                    .kind = std::move(hc),
                });
            }
            if (id->name == "str_from_raw" && call.args.size() == 2) {
                HirCall hc;
                hc.callee_name = "__slang_slice_from_raw";
                hc.args.push_back(lower_expr(call.args[0], kInvalidTypeId));
                hc.args.push_back(
                    lower_expr(call.args[1], mod_.types.usize_ty()));
                return std::make_unique<HirExpr>(HirExpr{
                    .type = mod_.types.str_ty(),
                    .span = span,
                    .kind = std::move(hc),
                });
            }
            if ((id->name == "slice_ptr" || id->name == "str_ptr") &&
                call.args.size() == 1) {
                auto s = lower_expr(call.args[0], id->name == "str_ptr"
                                                      ? mod_.types.str_ty()
                                                      : kInvalidTypeId);
                TypeId elem_ty = mod_.types.intern_unsigned(8);
                bool is_mut = false;
                if (const auto* sl =
                        std::get_if<SliceType>(&mod_.types.get(s->type).kind)) {
                    elem_ty = sl->elem;
                    is_mut = sl->is_mut;
                }
                HirCall hc;
                hc.callee_name = "__slang_slice_ptr";
                hc.args.push_back(std::move(s));
                return std::make_unique<HirExpr>(HirExpr{
                    .type = mod_.types.intern_pointer(elem_ty, is_mut),
                    .span = span,
                    .kind = std::move(hc),
                });
            }
        }

        // Prelude `drop(move val)` compile-time Drop constraint verification.
        if (const auto* id = std::get_if<ast::IdentExpr>(&call.callee->kind)) {
            if (id->name == "drop" && call.args.size() == 1) {
                auto arg = lower_expr(call.args[0], kInvalidTypeId);
                if (arg->type != mod_.types.error_ty() &&
                    !is_type_param(arg->type) &&
                    !type_needs_drop(mod_, arg->type)) {
                    diag_.report_error(
                        "S0015",
                        std::format(
                            "cannot call drop() on trivial type '{}' (does not implement Drop)",
                            mod_.types.to_string(arg->type)),
                        span);
                }
                HirCall hc;
                hc.callee_name = "__slang_drop";
                hc.args.push_back(std::move(arg));
                return std::make_unique<HirExpr>(HirExpr{
                    .type = mod_.types.void_ty(),
                    .span = span,
                    .kind = std::move(hc),
                });
            }
        }

        // Method call syntax `recv.method(args...)` & enum variant `Enum.Variant(args...)`.
        if (const auto* fld = std::get_if<ast::FieldExpr>(&call.callee->kind)) {
            CallSite site{.args = call.args,
                          .generic_args = fld->generic_args,
                          .options = call.options,
                          .span = span,
                          .is_coro_spawn = is_coro_spawn};
            // Static struct method `Struct.method(...)` / `mod.Struct![T].method(...)`.
            if (auto st_ref = resolve_static_owner(fld->target)) {
                std::string owner = st_ref->first;
                if (const auto en = enum_decls_.find(owner);
                    en != enum_decls_.end()) {
                    if (!st_ref->second.empty()) {
                        const TypeId ety = instantiate_generic_enum(
                            owner, en->second, st_ref->second, *cur_type_env_,
                            cur_owner_struct_, span);
                        if (const auto* et = std::get_if<EnumType>(
                                &mod_.types.get(ety).kind))
                            owner = et->name;
                    }
                } else if (!st_ref->second.empty()) {
                    const TypeId sty = instantiate_generic_struct(
                        owner, struct_decls_.at(owner), st_ref->second,
                        *cur_type_env_, cur_owner_struct_, span);
                    if (const auto* st =
                            std::get_if<StructType>(&mod_.types.get(sty).kind))
                        owner = st->name;
                }
                const std::string target =
                    std::format("{}.{}", owner, fld->field);
                if (fn_sigs_.contains(target))
                    return build_direct_call(target, nullptr, std::move(site));
            }

            if (auto ety =
                    resolve_enum_target_type(fld->target, expected, span)) {
                if (*ety == mod_.types.error_ty())
                    return error_expr(span);
                if (auto lit =
                        lower_variant_call(*ety, fld->field, call.args, span))
                    return lit;
            }
            // `mod.fn(args...)` / `mod.Struct(args...)`
            if (const auto* id = std::get_if<ast::IdentExpr>(&fld->target->kind)) {
                const std::string raw_id(id->name);
                if (import_aliases_.contains(raw_id)) {
                    const std::string qname = std::format(
                        "{}.{}", import_aliases_.at(raw_id), fld->field);
                    if (struct_decls_.contains(qname)) {
                        if (auto ctor =
                                lower_constructor_call(qname, std::move(site)))
                            return ctor;
                    } else if (fn_sigs_.contains(qname)) {
                        return build_direct_call(qname, nullptr,
                                                 std::move(site));
                    }
                }
                const std::string ename = resolve_local_or_qualified(id->name);
                // Static Region.new() / Region.with_capacity(n)
                if (ename == "Region" &&
                    (fld->field == "new" || fld->field == "with_capacity")) {
                    cur_fn_->allocates = true;
                    HirCall hc;
                    hc.callee_name =
                        std::format("slang_rt_region_{}", fld->field);
                    for (const ast::Expr* a : call.args)
                        hc.args.push_back(lower_expr(a, mod_.types.usize_ty()));
                    return std::make_unique<HirExpr>(HirExpr{
                        .type = mod_.types.region_ty(),
                        .span = span,
                        .kind = std::move(hc),
                    });
                }
                if (ename == "bigrat" && fld->field == "from_i64" &&
                    call.args.size() == 2) {
                    HirCall hc;
                    hc.callee_name = "slang_rt_bigrat_from_i64";
                    hc.args.push_back(lower_expr(call.args[0], mod_.types.i64_ty()));
                    hc.args.push_back(lower_expr(call.args[1], mod_.types.i64_ty()));
                    return std::make_unique<HirExpr>(HirExpr{
                        .type = mod_.types.bigrat_ty(),
                        .span = span,
                        .kind = std::move(hc),
                    });
                }
                if (ename == "bigfloat" &&
                    (fld->field == "from_i64" || fld->field == "from_f64" ||
                     fld->field == "from_bigint") &&
                    call.args.size() == 2) {
                    HirCall hc;
                    hc.callee_name =
                        std::format("slang_rt_bigfloat_{}", fld->field);
                    TypeId arg0_ty = mod_.types.i64_ty();
                    if (fld->field == "from_f64")
                        arg0_ty = mod_.types.f64_ty();
                    else if (fld->field == "from_bigint")
                        arg0_ty = mod_.types.bigint_ty();
                    hc.args.push_back(lower_expr(call.args[0], arg0_ty));
                    hc.args.push_back(lower_expr(call.args[1], mod_.types.i64_ty()));
                    return std::make_unique<HirExpr>(HirExpr{
                        .type = mod_.types.bigfloat_ty(),
                        .span = span,
                        .kind = std::move(hc),
                    });
                }
            }

            // Receiver method call (`x.norm_sq()`, `t.wait()`, `r.absorb(move c)`)
            auto recv = lower_expr(fld->target, kInvalidTypeId);
            TypeId recv_ty = recv->type;
            if (const auto* pt =
                    std::get_if<PointerType>(&mod_.types.get(recv_ty).kind)) {
                recv_ty = pt->pointee;
            }
            if (recv_ty == mod_.types.string_ty()) {
                if (auto out = lower_string_method(fld->field, call.args, recv,
                                                   span))
                    return out;
            }
            if (recv_ty == mod_.types.region_ty() && fld->field == "alloc" &&
                call.args.size() == 1)
                return lower_region_alloc(std::move(recv), call.args[0], span);
            // Built-in `.len()` on slice / array / str
            if (fld->field == "len" && call.args.empty() &&
                (std::holds_alternative<SliceType>(mod_.types.get(recv_ty).kind) ||
                 std::holds_alternative<ArrayType>(mod_.types.get(recv_ty).kind) ||
                 std::holds_alternative<StrType>(mod_.types.get(recv_ty).kind))) {
                HirCall hc;
                hc.callee_name = "__slang_slice_len";
                hc.args.push_back(std::move(recv));
                return std::make_unique<HirExpr>(HirExpr{
                    .type = mod_.types.usize_ty(),
                    .span = span,
                    .kind = std::move(hc),
                });
            }
            // Built-in `.as_bytes()` on `str`
            if (fld->field == "as_bytes" && call.args.empty() &&
                std::holds_alternative<StrType>(mod_.types.get(recv_ty).kind)) {
                HirCall hc;
                hc.callee_name = "__slang_str_as_bytes";
                hc.args.push_back(std::move(recv));
                return std::make_unique<HirExpr>(HirExpr{
                    .type = mod_.types.intern_slice(mod_.types.intern_unsigned(8)),
                    .span = span,
                    .kind = std::move(hc),
                });
            }
            // Built-in `.sqrt()` on `bigfloat`
            if (fld->field == "sqrt" && call.args.empty() &&
                std::holds_alternative<BigFloatType>(mod_.types.get(recv_ty).kind)) {
                HirCall hc;
                hc.callee_name = "slang_rt_bigfloat_sqrt";
                hc.args.push_back(std::move(recv));
                return std::make_unique<HirExpr>(HirExpr{
                    .type = mod_.types.bigfloat_ty(),
                    .span = span,
                    .kind = std::move(hc),
                });
            }
            if (const auto* tt =
                    std::get_if<TaskType>(&mod_.types.get(recv_ty).kind)) {
                if (fld->field == "wait" || fld->field == "wait_timeout")
                    cur_fn_->is_suspending = true;
                HirCall hc;
                hc.callee_name = std::format("slang_rt_task_{}", fld->field);
                hc.args.push_back(std::move(recv));
                for (const ast::Expr* a : call.args)
                    hc.args.push_back(lower_expr(a, kInvalidTypeId));
                TypeId ret = fld->field == "wait"
                                 ? tt->result
                                 : (fld->field == "is_done" ? mod_.types.bool_ty()
                                                            : mod_.types.void_ty());
                return std::make_unique<HirExpr>(HirExpr{
                    .type = ret,
                    .span = span,
                    .kind = std::move(hc),
                });
            }
            // `buf.write_str(s)` on `*mut FmtBuf`
            if (fld->field == "write_str" && recv_ty == mod_.types.void_ty() &&
                call.args.size() == 1) {
                HirCall hc;
                hc.callee_name = "__slang_fmt_write_str";
                hc.args.push_back(std::move(recv));
                hc.args.push_back(lower_expr(call.args[0], mod_.types.str_ty()));
                return std::make_unique<HirExpr>(HirExpr{
                    .type = mod_.types.void_ty(),
                    .span = span,
                    .kind = std::move(hc),
                });
            }

            if (is_type_param(recv_ty))
                return lower_bound_call(recv_ty, std::move(recv), fld->field,
                                        call, span);

            const auto& recv_kind = mod_.types.get(recv_ty).kind;
            std::string owner;
            if (const auto* st = std::get_if<StructType>(&recv_kind))
                owner = st->name;
            else if (const auto* et = std::get_if<EnumType>(&recv_kind))
                owner = et->name;
            if (!owner.empty()) {
                const std::string mname =
                    std::format("{}.{}", owner, fld->field);
                if (fn_sigs_.contains(mname)) {
                    if (fld->field == "drop") {
                        // The owner would run the destructor a second time.
                        diag_.report_error(
                            "S0026",
                            "destructors cannot be called as methods", span,
                            "write 'drop(move value)'");
                        return error_expr(span);
                    }
                    return build_direct_call(mname, std::move(recv),
                                             std::move(site));
                }
            }
        }

        // Direct or indirect function call
        auto callee = lower_expr(call.callee, kInvalidTypeId);
        HirCall hc;
        hc.is_coro_spawn = is_coro_spawn;
        for (const auto& opt : call.options) {
            if (opt.name == "region") {
                hc.region_override = lower_region_option(opt.value);
            }
        }

        TypeId ret_ty = mod_.types.void_ty();
        if (callee->type == mod_.types.error_ty()) {
            for (const ast::Expr* a : call.args)
                lower_expr(a, kInvalidTypeId);
            return error_expr(span);
        }
        if (const auto* gref = std::get_if<HirGlobalRef>(&callee->kind)) {
            hc.callee_name = gref->name;
            if (gref->name == "dbg") {
                if (call.args.size() != 1) {
                    diag_.report_error(
                        "S0016", "dbg() expects exactly 1 argument", span);
                    return std::make_unique<HirExpr>(HirExpr{
                        .type = mod_.types.error_ty(),
                        .span = span,
                        .kind = std::move(hc),
                    });
                }
                auto arg = lower_expr(call.args[0], kInvalidTypeId);
                const TypeId arg_ty = arg->type;
                hc.args.push_back(std::move(arg));
                return std::make_unique<HirExpr>(HirExpr{
                    .type = arg_ty,
                    .span = span,
                    .kind = std::move(hc),
                });
            }
            for (const ast::Expr* a : call.args)
                hc.args.push_back(lower_expr(a, kInvalidTypeId));
            hc.returns_nothing =
                !is_coro_spawn &&
                (gref->name == "print" || gref->name == "println" ||
                 gref->name == "eprint" || gref->name == "eprintln");
        } else {
            if (const auto* ft =
                    std::get_if<FunctionType>(&mod_.types.get(callee->type).kind)) {
                ret_ty = ft->ret;
                // In a generic instance `()` may stand for a type parameter.
                hc.returns_nothing = !is_coro_spawn &&
                                     ret_ty == mod_.types.void_ty() &&
                                     !cur_fn_->is_monomorphized;
                for (std::size_t i = 0; i < call.args.size(); ++i) {
                    const TypeId pty = i < ft->params.size() ? ft->params[i]
                                                             : kInvalidTypeId;
                    hc.args.push_back(lower_expr(call.args[i], pty));
                }
            } else {
                for (const ast::Expr* a : call.args)
                    hc.args.push_back(lower_expr(a, kInvalidTypeId));
            }
            hc.callee_expr = std::move(callee);
        }

        if (is_coro_spawn)
            ret_ty = mod_.types.intern_task(ret_ty);

        return std::make_unique<HirExpr>(HirExpr{
            .type = ret_ty,
            .span = span,
            .kind = std::move(hc),
        });
    }

    /// @brief Lowers a method call on a value of a type parameter, which only a
    ///        bound can promise. The result is never turned into code.
    /// @param self Type parameter of the receiver.
    /// @param recv Lowered receiver.
    /// @param method Method name.
    /// @param call Call as written.
    /// @param span Span of the call.
    std::unique_ptr<HirExpr> lower_bound_call(TypeId self,
                                              std::unique_ptr<HirExpr> recv,
                                              std::string_view method,
                                              const ast::CallExpr& call,
                                              source::SourceSpan span)
    {
        const auto bounds = param_bounds_.find(self);
        const std::vector<Bound> declared =
            bounds == param_bounds_.end() ? std::vector<Bound>{}
                                          : bounds->second;
        for (const Bound& bound : declared) {
            if (bound.kind != Bound::Interface)
                continue;
            const std::uint32_t iface_id =
                std::get<InterfaceType>(mod_.types.get(bound.iface).kind)
                    .iface_id;
            const auto methods = mod_.interfaces[iface_id].methods;
            const auto found = std::ranges::find_if(
                methods, [method](const auto& m) { return m.name == method; });
            if (found == methods.end())
                continue;
            const auto env = interface_env(bound);
            HirCall hc;
            hc.callee_name = "__slang_bound_method";
            hc.args.push_back(std::move(recv));
            if (call.args.size() != found->params.size()) {
                report_once("S0016",
                            std::format("'{}' expects {} argument(s), got {}",
                                        method, found->params.size(),
                                        call.args.size()),
                            span);
            }
            for (std::size_t i = 0; i < call.args.size(); ++i) {
                const TypeId want =
                    i < found->params.size()
                        ? substitute(found->params[i], self, bound.iface, env)
                        : kInvalidTypeId;
                hc.args.push_back(lower_expr(call.args[i], want));
            }
            return std::make_unique<HirExpr>(HirExpr{
                .type = substitute(found->ret, self, bound.iface, env),
                .span = span,
                .kind = std::move(hc),
            });
        }
        report_once("S0030",
                    std::format("'{}' has no method '{}'",
                                mod_.types.to_string(self), method),
                    span, "only a bound on the type parameter can promise one");
        for (const ast::Expr* a : call.args)
            lower_expr(a, kInvalidTypeId);
        return error_expr(span);
    }

    std::unique_ptr<HirExpr> lower_struct_lit(const ast::StructLitExpr& sl,
                                              TypeId expected,
                                              source::SourceSpan span)
    {
        TypeId sty = sl.type != nullptr
                         ? resolve_type(sl.type, *cur_type_env_, cur_owner_struct_)
                         : expected;
        const auto* st =
            sty != kInvalidTypeId
                ? std::get_if<StructType>(&mod_.types.get(sty).kind)
                : nullptr;
        if (st == nullptr && sl.type == nullptr) {
            // Standalone inferred anonymous structural struct `.{ a: 1, b: "x" }`
            std::vector<std::unique_ptr<HirExpr>> lowered_vals;
            std::string anon_name = "__anon";
            for (const auto& f : sl.fields) {
                auto lv = lower_expr(f.value, kInvalidTypeId);
                if (lv->type == mod_.types.untyped_float_ty())
                    lv->type = mod_.types.f64_ty();
                anon_name += std::format("__{}_{}", f.name, lv->type);
                lowered_vals.push_back(std::move(lv));
            }
            if (!struct_name_to_type_.contains(anon_name)) {
                const auto sid =
                    static_cast<std::uint32_t>(mod_.structs.size());
                HirStruct hs{.id = sid, .name = anon_name, .is_pub = true};
                for (std::size_t i = 0; i < sl.fields.size(); ++i) {
                    hs.fields.push_back(HirStructField{
                        .name = std::string(sl.fields[i].name),
                        .type = lowered_vals[i]->type,
                        .is_pub = true,
                    });
                }
                mod_.structs.push_back(std::move(hs));
                struct_name_to_id_[anon_name] = sid;
                struct_name_to_type_[anon_name] =
                    mod_.types.intern_struct(sid, anon_name);
            }
            const TypeId anon_ty = struct_name_to_type_.at(anon_name);
            const auto& ast_st = std::get<StructType>(mod_.types.get(anon_ty).kind);
            HirStructLit hsl{.struct_id = ast_st.struct_id,
                             .fields = std::move(lowered_vals)};
            return std::make_unique<HirExpr>(HirExpr{
                .type = anon_ty,
                .span = span,
                .kind = std::move(hsl),
            });
        }
        if (st == nullptr) {
            diag_.report_error("S0016", "cannot infer struct type for struct literal",
                               span);
            return std::make_unique<HirExpr>(HirExpr{
                .type = mod_.types.error_ty(),
                .span = span,
                .kind = HirBoolLit{.value = false},
            });
        }

        const HirStruct hs = mod_.structs[st->struct_id];
        HirStructLit hsl{.struct_id = st->struct_id, .fields = {}};
        hsl.fields.resize(hs.fields.size());

        for (const auto& f : sl.fields) {
            bool found = false;
            for (std::size_t i = 0; i < hs.fields.size(); ++i) {
                if (hs.fields[i].name == f.name) {
                    if (hsl.fields[i] != nullptr)
                        diag_.report_error(
                            "S0017",
                            std::format("field '{}' is set twice", f.name),
                            f.span);
                    hsl.fields[i] = lower_expr(f.value, hs.fields[i].type);
                    found = true;
                    break;
                }
            }
            if (!found) {
                diag_.report_error(
                    "S0017",
                    std::format("struct '{}' has no field '{}'", hs.name, f.name),
                    f.span);
            }
        }
        for (std::size_t i = 0; i < hsl.fields.size(); ++i) {
            if (hsl.fields[i] == nullptr) {
                diag_.report_error(
                    "S0017",
                    std::format("field '{}' of '{}' is missing",
                                hs.fields[i].name, hs.name),
                    span);
                hsl.fields[i] = error_expr(span);
            }
        }
        return std::make_unique<HirExpr>(HirExpr{
            .type = sty,
            .span = span,
            .kind = std::move(hsl),
        });
    }

    std::unique_ptr<HirExpr> lower_closure(const ast::ClosureExpr& cl,
                                           source::SourceSpan span)
    {
        HirClosure hc;
        hc.lifted_fn_name =
            std::format("{}__closure_{}", cur_fn_->name, closure_counter_++);
        std::vector<std::string> cap_names;
        for (const auto& cap : cl.captures) {
            if (auto* loc = lookup_local(cap.name)) {
                if (cap.is_move) {
                    if (active_regions_.contains(loc->id))
                        report_active_region(cap.span);
                    loc->moved = true;
                }
                hc.capture_locals.push_back(loc->id);
                hc.capture_is_move.push_back(cap.is_move);
                hc.capture_types.push_back(loc->type);
                cap_names.emplace_back(cap.name);
            } else {
                diag_.report_error(
                    "S0006",
                    std::format("closure captures unresolved identifier '{}'",
                                cap.name),
                    cap.span);
            }
        }
        FunctionType ft;
        for (const auto& p : cl.params)
            ft.params.push_back(
                resolve_type(p.type, *cur_type_env_, cur_owner_struct_));
        ft.ret = cl.ret_type != nullptr
                     ? resolve_type(cl.ret_type, *cur_type_env_, cur_owner_struct_)
                     : mod_.types.void_ty();

        // Lift closure body into a real HirFunction taking `(__env: *u8, params...)`.
        HirFunction lifted;
        lifted.name = hc.lifted_fn_name;
        lifted.ret_type = ft.ret;
        lifted.span = span;
        lifted.is_closure_lifted = true;
        // Callers of a function value pass the region unconditionally.
        lifted.allocates = true;
        lifted.capture_unpack_types = hc.capture_types;
        lifted.capture_is_move = hc.capture_is_move;

        HirFunction* saved_fn = cur_fn_;
        auto saved_scopes = std::move(scopes_);
        auto saved_locals = std::move(local_states_);
        const std::size_t saved_reg_depth = cur_region_depth_;
        const bool saved_declares_return = cur_declares_return_;

        auto saved_active_regions = std::exchange(active_regions_, {});
        cur_fn_ = &lifted;
        cur_declares_return_ = cl.ret_type != nullptr;
        scopes_.clear();
        local_states_.clear();
        cur_region_depth_ = 0;

        push_scope({}, false, false, std::nullopt);
        const TypeId env_ptr_ty =
            mod_.types.intern_pointer(mod_.types.intern_unsigned(8), true);
        const LocalId env_lid =
            declare_local("__env", env_ptr_ty, true, true, span, std::nullopt,
                          std::nullopt, std::nullopt);
        lifted.params.push_back(env_lid);

        for (std::size_t i = 0; i < cl.params.size(); ++i) {
            const LocalId plid =
                declare_local(cl.params[i].name, ft.params[i], true, true,
                              cl.params[i].span, std::nullopt, std::nullopt,
                              std::nullopt);
            lifted.params.push_back(plid);
        }

        for (std::size_t i = 0; i < cap_names.size(); ++i) {
            const LocalId clid =
                declare_local(cap_names[i], hc.capture_types[i], false, false,
                              span, std::nullopt, std::nullopt, std::nullopt);
            lifted.capture_unpack_locals.push_back(clid);
        }

        lifted.body = lower_block(cl.body, {}, false, false, std::nullopt,
                                  nullptr);
        pop_scope();

        cur_fn_ = saved_fn;
        scopes_ = std::move(saved_scopes);
        local_states_ = std::move(saved_locals);
        cur_region_depth_ = saved_reg_depth;
        active_regions_ = std::move(saved_active_regions);
        cur_declares_return_ = saved_declares_return;

        mod_.functions.push_back(std::move(lifted));

        return std::make_unique<HirExpr>(HirExpr{
            .type = mod_.types.intern_function(std::move(ft)),
            .span = span,
            .kind = std::move(hc),
        });
    }

    /// @brief Returns whether codegen can switch on numbers of type @p type.
    ///        Others are compared with each pattern in turn.
    [[nodiscard]] bool has_word_tag(TypeId type) const
    {
        const auto& kind = mod_.types.get(type).kind;
        if (const auto* s = std::get_if<SignedIntType>(&kind))
            return s->bits <= 64;
        const auto* u = std::get_if<UnsignedIntType>(&kind);
        return u != nullptr && u->bits <= 64;
    }

    void bind_match_pattern(const ast::Pattern* pat, bool is_const,
                            TypeId scrut_ty, HirMatchArm& ha,
                            source::SourceSpan span)
    {
        if (pat == nullptr)
            return;
        const auto reject = [&](std::string message, std::string hint = {}) {
            if (scrut_ty != mod_.types.error_ty())
                diag_.report_error("S0027", std::move(message), pat->span,
                                   std::move(hint));
        };
        // A plain name matches everything and refers to the whole value.
        const auto bind_whole = [&](std::string_view name) {
            ha.is_wildcard = true;
            ha.bound_locals.push_back(
                declare_local(name, scrut_ty, is_const, false, span,
                              std::nullopt, std::nullopt, std::nullopt));
        };
        const auto reject_type = [&](std::string_view what) {
            reject(std::format("{} cannot match a value of type '{}'", what,
                               mod_.types.to_string(scrut_ty)));
        };
        std::visit(
            [&](const auto& p) {
                using P = std::decay_t<decltype(p)>;
                if constexpr (std::is_same_v<P, ast::WildcardPattern>) {
                    ha.is_wildcard = true;
                } else if constexpr (std::is_same_v<P, ast::IntPattern>) {
                    if (!mod_.types.is_numeric(scrut_ty)) {
                        reject_type("a number");
                        return;
                    }
                    validate_int_fits_type(p.value, scrut_ty, pat->span);
                    if (has_word_tag(scrut_ty)) {
                        // Values past the i64 range only occur for u64 and
                        // wrap around, like the tag that codegen compares.
                        const std::string digits = p.value.to_string();
                        ha.tag_value =
                            digits.starts_with('-')
                                ? std::strtoll(digits.c_str(), nullptr, 10)
                                : static_cast<std::int64_t>(std::strtoull(
                                      digits.c_str(), nullptr, 10));
                        return;
                    }
                    ha.literal = std::make_unique<HirExpr>(
                        HirExpr{.type = scrut_ty,
                                .span = pat->span,
                                .kind = HirIntLit{.value = p.value}});
                } else if constexpr (std::is_same_v<P, ast::StringPattern>) {
                    if (scrut_ty != mod_.types.str_ty()) {
                        reject_type("a string");
                        return;
                    }
                    ha.literal = std::make_unique<HirExpr>(HirExpr{
                        .type = scrut_ty,
                        .span = pat->span,
                        .kind = HirStringLit{.value = std::string(p.value)}});
                } else if constexpr (std::is_same_v<P, ast::CharPattern>) {
                    if (scrut_ty != mod_.types.char_ty())
                        reject_type("a character");
                    ha.tag_value = static_cast<std::int64_t>(p.codepoint);
                } else if constexpr (std::is_same_v<P, ast::BoolPattern>) {
                    if (scrut_ty != mod_.types.bool_ty())
                        reject_type("'true' or 'false'");
                    ha.tag_value = p.value ? 1 : 0;
                } else if constexpr (std::is_same_v<P, ast::TypePattern>) {
                    if (const auto* et = std::get_if<EnumType>(
                            &mod_.types.get(scrut_ty).kind)) {
                        const auto& he = mod_.enums[et->enum_id];
                        std::string_view vname;
                        if (const auto* nt =
                                std::get_if<ast::NamedType>(&p.type->kind);
                            nt != nullptr && !nt->path.empty()) {
                            vname = nt->path.back();
                        }
                        for (const auto& v : he.variants) {
                            if (v.name == vname) {
                                ha.tag_value =
                                    static_cast<std::int64_t>(v.tag);
                                if (!v.payload.empty()) {
                                    ha.bound_locals.push_back(declare_local(
                                        p.binding, v.payload[0], is_const,
                                        false, span, std::nullopt,
                                        std::nullopt, std::nullopt));
                                    ha.bound_payload_indices.push_back(0);
                                }
                                return;
                            }
                        }
                        reject(std::format("'{}' has no variant '{}'", he.name,
                                           vname));
                        return;
                    }
                    const TypeId target_ty = resolve_type(
                        p.type, *cur_type_env_, cur_owner_struct_);
                    ha.is_type_match = true;
                    ha.match_type = target_ty;
                    if (const auto* ut = std::get_if<UnionType>(
                            &mod_.types.get(scrut_ty).kind)) {
                        for (std::size_t i = 0; i < ut->members.size(); ++i) {
                            if (ut->members[i] == target_ty) {
                                ha.tag_value = static_cast<std::int64_t>(i);
                                break;
                            }
                        }
                        if (!ha.tag_value)
                            reject_type(std::format(
                                "type '{}'", mod_.types.to_string(target_ty)));
                    } else if (scrut_ty != mod_.types.any_ty()) {
                        reject_type("a type pattern");
                    }
                    ha.bound_locals.push_back(declare_local(
                        p.binding, target_ty, is_const, false, span,
                        std::nullopt, std::nullopt, std::nullopt));
                } else if constexpr (std::is_same_v<P, ast::PathPattern>) {
                    if (const auto* et = std::get_if<EnumType>(
                            &mod_.types.get(scrut_ty).kind)) {
                        const auto& he = mod_.enums[et->enum_id];
                        const std::string_view vname = p.path.back();
                        const bool is_variant = std::ranges::any_of(
                            he.variants,
                            [&](const auto& v) { return v.name == vname; });
                        if (!is_variant) {
                            if (p.path.size() == 1 && !p.has_parens)
                                bind_whole(p.path[0]);
                            else
                                reject(std::format("'{}' has no variant '{}'",
                                                   he.name, vname));
                            return;
                        }
                        for (const auto& v : he.variants) {
                            if (v.name == vname) {
                                if (p.has_parens &&
                                    p.subpatterns.size() != v.payload.size()) {
                                    reject(std::format(
                                        "'{}' holds {} value(s), but the pattern names {}",
                                        vname, v.payload.size(),
                                        p.subpatterns.size()));
                                    return;
                                }
                                ha.tag_value =
                                    static_cast<std::int64_t>(v.tag);
                                for (std::size_t i = 0;
                                     i < p.subpatterns.size() &&
                                     i < v.payload.size();
                                     ++i) {
                                    if (const auto* sub =
                                            std::get_if<ast::PathPattern>(
                                                &p.subpatterns[i]->kind)) {
                                        if (sub->path.size() == 1 &&
                                            !sub->has_parens) {
                                            ha.bound_locals.push_back(
                                                declare_local(
                                                    sub->path[0],
                                                    v.payload[i], is_const,
                                                    false, span, std::nullopt,
                                                    std::nullopt,
                                                    std::nullopt));
                                            ha.bound_payload_indices.push_back(
                                                static_cast<std::uint32_t>(i));
                                            continue;
                                        }
                                    }
                                    if (!std::holds_alternative<
                                            ast::WildcardPattern>(
                                            p.subpatterns[i]->kind)) {
                                        diag_.report_error(
                                            "S0027",
                                            "a variant payload pattern must be a name or '_'",
                                            span,
                                            "bind the payload and match on it separately");
                                    }
                                }
                            }
                        }
                    } else if (p.path.size() == 1 && !p.has_parens) {
                        bind_whole(p.path[0]);
                    } else {
                        reject_type("a variant pattern");
                    }
                }
            },
            pat->kind);
    }

    /// @brief Lowers an `if` chain with at least one `if const pattern = value`.
    /// @param ie Whole chain.
    /// @param idx First branch to lower; the ones before it did not match.
    /// @param yields Receives the type of the chain.
    /// @param span Span of the chain.
    /// @return Nested `match` and `if` expressions.
    std::unique_ptr<HirExpr> lower_pattern_if_expr(const ast::IfExpr& ie,
                                                   std::size_t idx,
                                                   YieldInfo& yields,
                                                   source::SourceSpan span)
    {
        if (idx >= ie.branches.size()) {
            auto blk = ie.else_block != nullptr
                           ? lower_block(ie.else_block, ie.label, false, false,
                                         std::nullopt, &yields)
                           : std::make_unique<HirBlock>();
            return std::make_unique<HirExpr>(HirExpr{
                .type = result_type(yields),
                .span = span,
                .kind = HirBlockExpr{.label = std::string(ie.label),
                                     .body = std::move(blk)},
            });
        }

        // Runs when branch `idx` is not taken.
        const auto lower_rest = [&] {
            auto rest = lower_pattern_if_expr(ie, idx + 1, yields, span);
            auto blk = std::make_unique<HirBlock>();
            blk->span = span;
            HirStmt stmt{.span = span, .kind = HirExprStmt{}};
            if (rest->type != mod_.types.void_ty())
                stmt.kind = HirYield{.label = std::string(ie.label),
                                     .value = std::move(rest)};
            else
                stmt.kind = HirExprStmt{.expr = std::move(rest)};
            blk->stmts.push_back(std::make_unique<HirStmt>(std::move(stmt)));
            return blk;
        };

        const auto& br = ie.branches[idx];
        if (br.is_pattern_branch) {
            HirMatch hm;
            hm.label = std::string(ie.label);
            hm.scrutinee = lend_string(lower_expr(br.scrutinee, kInvalidTypeId));

            HirMatchArm then_arm;
            then_arm.ast_pattern = br.pattern;
            push_scope(ie.label, false, false, std::nullopt, &yields);
            bind_match_pattern(br.pattern, !br.is_mut, hm.scrutinee->type,
                               then_arm, br.span);
            then_arm.body = lower_block(br.body, ie.label, false, false,
                                        std::nullopt, &yields);
            pop_scope();
            hm.arms.push_back(std::move(then_arm));

            HirMatchArm else_arm;
            else_arm.is_wildcard = true;
            else_arm.body = lower_rest();
            hm.arms.push_back(std::move(else_arm));

            return std::make_unique<HirExpr>(HirExpr{
                .type = result_type(yields),
                .span = span,
                .kind = std::move(hm),
            });
        }

        HirIf hi;
        hi.label = std::string(ie.label);
        auto cond = lower_expr(br.condition, mod_.types.bool_ty());
        auto body = lower_block(br.body, ie.label, false, false, std::nullopt,
                                &yields);
        hi.branches.push_back(HirIfBranch{
            .condition = std::move(cond),
            .body = std::move(body),
        });
        hi.else_block = lower_rest();
        return std::make_unique<HirExpr>(HirExpr{
            .type = result_type(yields),
            .span = span,
            .kind = std::move(hi),
        });
    }

    std::unique_ptr<HirExpr> lower_select_expr(const ast::SelectExpr& se,
                                               TypeId expected,
                                               source::SourceSpan span)
    {
        HirSelect hs;
        YieldInfo yields{.type = expected};
        for (const auto& arm : se.arms) {
            HirSelectArm hsa;
            bool is_recv = (arm.kind == ast::SelectArmKind::Recv);
            const ast::Expr* recv_chan_expr = arm.chan;
            if (arm.kind == ast::SelectArmKind::Send && arm.chan != nullptr) {
                if (const auto* id =
                        std::get_if<ast::IdentExpr>(&arm.chan->kind)) {
                    const auto* loc = lookup_local(id->name);
                    const bool lhs_is_chan =
                        loc != nullptr &&
                        std::holds_alternative<ChanType>(
                            mod_.types.get(loc->type).kind);
                    if (!lhs_is_chan) {
                        is_recv = true;
                        recv_chan_expr = arm.send_val;
                    }
                }
            }
            if (arm.kind == ast::SelectArmKind::Default) {
                hsa.kind = HirSelectArmKind::Default;
                hsa.body = lower_block(arm.body, {}, false, false, std::nullopt,
                                       &yields);
            } else if (is_recv) {
                hsa.kind = HirSelectArmKind::Recv;
                hsa.chan = lower_expr(recv_chan_expr, kInvalidTypeId);
                TypeId elem_ty = mod_.types.i64_ty();
                if (const auto* ct = std::get_if<ChanType>(
                        &mod_.types.get(hsa.chan->type).kind)) {
                    elem_ty = ct->elem;
                }
                hsa.elem_type = elem_ty;
                push_scope({}, false, false, std::nullopt, &yields);
                hsa.recv_local = declare_local(
                    arm.recv_name, elem_ty, true, false, arm.span,
                    std::nullopt, std::nullopt, std::nullopt);
                if (!arm.ok_name.empty()) {
                    hsa.ok_local = declare_local(
                        arm.ok_name, mod_.types.bool_ty(), true, false,
                        arm.span, std::nullopt, std::nullopt, std::nullopt);
                }
                hsa.body = lower_block(arm.body, {}, false, false, std::nullopt,
                                       &yields);
                pop_scope();
            } else {
                hsa.kind = HirSelectArmKind::Send;
                hsa.chan = lower_expr(arm.chan, kInvalidTypeId);
                TypeId elem_ty = mod_.types.i64_ty();
                if (const auto* ct = std::get_if<ChanType>(
                        &mod_.types.get(hsa.chan->type).kind)) {
                    elem_ty = ct->elem;
                }
                hsa.elem_type = elem_ty;
                hsa.send_val = lower_expr(arm.send_val, elem_ty);
                hsa.body = lower_block(arm.body, {}, false, false, std::nullopt,
                                       &yields);
            }
            hs.arms.push_back(std::move(hsa));
        }
        return std::make_unique<HirExpr>(HirExpr{
            .type = result_type(yields),
            .span = span,
            .kind = std::move(hs),
        });
    }

    /// @brief Reports values that no arm of @p hm handles (`S0033`).
    /// @param hm Lowered match.
    /// @param span Span of the match.
    void check_match_arms(const HirMatch& hm, source::SourceSpan span)
    {
        const TypeId type = hm.scrutinee->type;
        if (type == mod_.types.error_ty())
            return;
        std::set<std::int64_t> seen;
        bool catch_all = false;
        for (const auto& arm : hm.arms) {
            if (catch_all ||
                (arm.tag_value && !seen.insert(*arm.tag_value).second)) {
                diag_.report_error("S0033", "an earlier arm already matches this",
                                   arm.ast_pattern->span);
            }
            catch_all = catch_all || arm.is_wildcard;
        }
        if (catch_all)
            return;

        std::vector<std::string> names;
        const auto& kind = mod_.types.get(type).kind;
        if (const auto* et = std::get_if<EnumType>(&kind)) {
            for (const auto& v : mod_.enums[et->enum_id].variants)
                names.push_back(v.name);
        } else if (const auto* ut = std::get_if<UnionType>(&kind)) {
            for (const TypeId m : ut->members)
                names.push_back(mod_.types.to_string(m));
        } else if (type == mod_.types.bool_ty()) {
            names = {"false", "true"};
        }
        std::string missing;
        for (std::size_t i = 0; i < names.size(); ++i) {
            if (!seen.contains(static_cast<std::int64_t>(i)))
                missing += std::format("{}'{}'", missing.empty() ? "" : ", ",
                                       names[i]);
        }
        if (names.empty())
            missing = std::format("all values of type '{}'",
                                  mod_.types.to_string(type));
        if (!missing.empty()) {
            diag_.report_error(
                "S0033", std::format("'match' does not handle {}", missing), span,
                "add the missing arms, or '_' for everything else");
        }
    }

    /// @brief Lowers a `match` expression or statement.
    /// @param me Source expression.
    /// @param expected Type required by the context, if known.
    /// @param span Span of the expression.
    /// @param discarded `true` for a statement; arms written as `=> value` may
    ///        then have unrelated types.
    /// @return Lowered expression.
    std::unique_ptr<HirExpr> lower_match_expr(const ast::MatchExpr& me,
                                              TypeId expected,
                                              source::SourceSpan span,
                                              bool discarded = false)
    {
        HirMatch hm;
        hm.label = std::string(me.label);
        hm.scrutinee = lend_string(lower_expr(me.scrutinee, kInvalidTypeId));
        YieldInfo yields{.type = expected};

        for (const auto& arm : me.arms) {
            HirMatchArm ha;
            ha.ast_pattern = arm.pattern;
            push_scope(me.label, false, false, std::nullopt, &yields);
            bind_match_pattern(arm.pattern, true, hm.scrutinee->type, ha,
                               arm.span);

            if (arm.block_body != nullptr) {
                ha.body = lower_block(arm.block_body, me.label, false, false,
                                      std::nullopt, &yields);
            } else if (arm.expr_body != nullptr) {
                HirStmt stmt{.span = arm.span, .kind = HirExprStmt{}};
                if (discarded) {
                    auto value = lower_expr(arm.expr_body, kInvalidTypeId);
                    check_used_result(*value);
                    stmt.kind = HirExprStmt{.expr = std::move(value)};
                } else
                    stmt.kind =
                        HirYield{.label = std::string(me.label),
                                 .value = lower_yielded(arm.expr_body, yields)};
                ha.body = std::make_unique<HirBlock>();
                ha.body->span = arm.span;
                ha.body->stmts.push_back(
                    std::make_unique<HirStmt>(std::move(stmt)));
            }
            pop_scope();
            hm.arms.push_back(std::move(ha));
        }
        check_match_arms(hm, span);

        return std::make_unique<HirExpr>(HirExpr{
            .type = result_type(yields),
            .span = span,
            .kind = std::move(hm),
        });
    }

    // ========================================================================
    // Call-Graph Fixed-Point Propagation (`allocates` & `is_suspending`)
    // ========================================================================

    void propagate_call_graph_effects()
    {
        std::unordered_map<std::string, std::size_t> name_to_idx;
        for (std::size_t i = 0; i < mod_.functions.size(); ++i)
            name_to_idx[mod_.functions[i].name] = i;

        const auto spread = [&](const auto& edges, bool HirFunction::*effect) {
            bool changed = true;
            while (changed) {
                changed = false;
                for (auto& fn : mod_.functions) {
                    const auto it = edges.find(fn.name);
                    if (fn.*effect || it == edges.end())
                        continue;
                    for (const std::string& callee : it->second) {
                        const auto cit = name_to_idx.find(callee);
                        if (cit != name_to_idx.end() &&
                            mod_.functions[cit->second].*effect) {
                            fn.*effect = true;
                            changed = true;
                            break;
                        }
                    }
                }
            }
        };
        spread(ctor_edges_, &HirFunction::allocates);
        spread(call_edges_, &HirFunction::is_suspending);
    }

    diag::DiagnosticEngine& diag_;
    support::Logger* logger_;
    HirModule mod_;

    std::set<std::string> top_symbols_;
    std::map<std::string, const ast::StructDecl*> struct_decls_;
    std::map<std::string, const ast::EnumDecl*> enum_decls_;
    std::map<std::string, const ast::InterfaceDecl*> interface_decls_;
    std::map<std::string, const ast::TypeAliasDecl*> alias_decls_;
    std::map<std::string, const ast::ConstDecl*> const_decls_;
    std::map<std::string, FnSig> fn_sigs_;
    std::map<std::string, std::map<std::string, TypeId>> method_type_envs_;
    ast::BumpArena derived_code_; ///< Syntax built by the analyzer itself.
    /// @brief Generic declaration and arguments an instantiated type came from.
    struct GenericOrigin {
        std::string base;
        std::vector<TypeId> args;
    };
    std::unordered_map<TypeId, GenericOrigin> generic_origins_;
    /// Bounds of the type parameters of the generic being checked.
    std::map<TypeId, std::vector<Bound>> param_bounds_;

    std::map<std::string, std::uint32_t> struct_name_to_id_;
    std::map<std::string, TypeId> struct_name_to_type_;
    std::map<std::string, std::uint32_t> enum_name_to_id_;
    std::map<std::string, TypeId> enum_name_to_type_;
    std::map<std::string, std::uint32_t> interface_name_to_id_;
    std::map<std::string, TypeId> interface_name_to_type_;
    std::map<std::string, std::pair<TypeId, ConstValue>> resolved_consts_;
    std::set<std::string> resolving_consts_;
    std::set<std::string> resolving_aliases_;
    std::vector<PendingMonoFun> pending_mono_funs_;
    std::unordered_map<std::string, std::set<std::string>> call_edges_;
    /// Locals naming the region of a `region` block in the current function.
    std::set<LocalId> active_regions_;
    /// Constructor calls, through which the need for a region spreads.
    std::unordered_map<std::string, std::set<std::string>> ctor_edges_;

    HirFunction* cur_fn_ = nullptr;
    /// Whether the function being lowered writes a return type.
    bool cur_declares_return_ = false;
    /// Whether it is marked `@[unsafe]`; its closures count as part of it.
    bool cur_unsafe_ = false;
    std::set<std::tuple<std::uint32_t, std::size_t, std::size_t, std::string>>
        reported_;
    std::string cur_owner_struct_;
    std::string cur_module_prefix_;
    std::map<std::string, std::string> import_aliases_;
    const std::map<std::string, TypeId>* cur_type_env_ = nullptr;
    std::vector<ScopeFrame> scopes_;
    std::vector<ScopeLocal> local_states_;
    std::size_t cur_region_depth_ = 0;
    /// Set while lowering `const p = x.&` in a region: only such a binding
    /// remembers the region, every other address is a plain pointer.
    bool track_address_ = false;
    std::size_t closure_counter_ = 0;
};

} // namespace

SemanticAnalyzer::SemanticAnalyzer(diag::DiagnosticEngine& diag,
                                   support::Logger* logger) noexcept
    : diag_(diag), logger_(logger)
{
}

hir::HirModule SemanticAnalyzer::analyze(std::string_view module_name,
                                         const ast::Program& program)
{
    const ast::Program* ptr = &program;
    return analyze_module(module_name, std::span<const ast::Program* const>(&ptr, 1));
}

hir::HirModule SemanticAnalyzer::analyze_module(
    std::string_view module_name,
    std::span<const ast::Program* const> programs)
{
    return analyze_with_imports(module_name, programs, {});
}

hir::HirModule SemanticAnalyzer::analyze_with_imports(
    std::string_view module_name,
    std::span<const ast::Program* const> programs,
    std::span<const ImportedModule> imports)
{
    ModuleAnalyzer analyzer(module_name, diag_, logger_);
    hir::HirModule module = analyzer.run(programs, imports);

    diag::DiagnosticEngine generic_diag;
    ModuleAnalyzer(module_name, generic_diag, nullptr)
        .check_generics(programs, imports);
    // An instance may already have reported the same place.
    std::set<std::pair<std::uint32_t, std::size_t>> seen;
    for (const auto& d : diag_.diagnostics())
        seen.emplace(d.span.start.file, d.span.start.offset);
    for (const auto& d : generic_diag.diagnostics()) {
        if (seen.emplace(d.span.start.file, d.span.start.offset).second)
            diag_.report(d);
    }
    return module;
}

} // namespace slang::sema
