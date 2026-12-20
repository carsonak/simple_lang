/// @file
/// @brief What the analysis of a module has found out so far.

#ifndef SLANG_LIB_SEMA_ANALYZER_STATE_HPP
#define SLANG_LIB_SEMA_ANALYZER_STATE_HPP

#include "slang/hir/module.hpp"
#include "slang/sema/sema.hpp"

#include "analyzer_types.hpp"
#include "slang/ast/arena.hpp"

#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <tuple>
#include <unordered_map>
#include <utility>
#include <vector>

namespace slang::sema {

using namespace slang::hir;

/// @brief Data that all parts of `ModuleAnalyzer` share.
struct AnalyzerState {
    /// @brief Starts with nothing known.
    /// @param diag Receives the errors.
    /// @param logger Receives trace messages; may be null.
    AnalyzerState(diag::DiagnosticEngine& diag, support::Logger* logger)
        : diag_(diag), logger_(logger)
    {
    }

    /// Receives the errors.
    diag::DiagnosticEngine& diag_;
    /// Receives trace messages; may be null.
    support::Logger* logger_;
    /// The module being built.
    HirModule mod_;
    /// Names declared at the top level, to find one declared twice.
    std::set<std::string> top_symbols_;
    std::set<std::uint32_t> test_files_; ///< Files named `*_test.sl`.
    /// Structs as written, by qualified name; generic ones have no type until used.
    std::map<std::string, const ast::StructDecl*> struct_decls_;
    /// Enums as written, by qualified name.
    std::map<std::string, const ast::EnumDecl*> enum_decls_;
    /// Interfaces as written, by qualified name.
    std::map<std::string, const ast::InterfaceDecl*> interface_decls_;
    /// `type` aliases as written, by qualified name; resolved at each use.
    std::map<std::string, const ast::TypeAliasDecl*> alias_decls_;
    /// Constants of the top level as written, by qualified name.
    std::map<std::string, const ast::ConstDecl*> const_decls_;
    /// Signatures of all functions and methods, by canonical name.
    std::map<std::string, FnSig> fn_sigs_;
    /// Functions used as values, whose signature the receiving type fixes.
    std::set<std::string> fn_values_;
    /// Parameters that their function never reads: function, name, place.
    std::vector<std::tuple<std::string, std::string, source::SourceSpan>>
        unused_params_;
    /// Type parameters in reach of each method, by its canonical name.
    std::map<std::string, std::map<std::string, TypeId>> method_type_envs_;
    /// Methods written outside the body of their type, by that type's name.
    std::map<std::string, std::vector<const ast::FunDecl*>> outside_methods_;
    ast::BumpArena derived_code_; ///< Syntax built by the analyzer itself.
    /// Functions whose defaults check_defaults() has seen.
    std::set<const ast::FunDecl*> checked_defaults_;
    /// For each instance of a generic type, what it was made from.
    std::unordered_map<TypeId, GenericOrigin> generic_origins_;
    /// What is being found out about types (OperatorMethods), to end in a type
    /// that contains itself.
    std::set<std::pair<TypeId, int>> deciding_;
    /// Bounds of the type parameters of the generic being checked.
    std::map<TypeId, std::vector<Bound>> param_bounds_;
    /// Index in `mod_` of each struct that has a type, by qualified name.
    std::map<std::string, std::uint32_t> struct_name_to_id_;
    /// Type of each struct in `struct_name_to_id_`.
    std::map<std::string, TypeId> struct_name_to_type_;
    /// Index in `mod_` of each enum that has a type, by qualified name.
    std::map<std::string, std::uint32_t> enum_name_to_id_;
    /// Type of each enum in `enum_name_to_id_`.
    std::map<std::string, TypeId> enum_name_to_type_;
    /// Index in `mod_` of each interface, by qualified name.
    std::map<std::string, std::uint32_t> interface_name_to_id_;
    /// What the next type that is resolved may be an interface for.
    InterfaceUse interface_use_ = InterfaceUse::None;
    /// What `Self` is in each interface in `interface_name_to_id_`.
    std::map<std::string, TypeId> interface_name_to_type_;
    /// Type and value of each constant evaluated so far.
    std::map<std::string, std::pair<TypeId, ConstValue>> resolved_consts_;
    /// Constants being evaluated, to find one that needs itself.
    std::set<std::string> resolving_consts_;
    /// The constant being evaluated uses one that has an error of its own.
    bool const_failed_ = false;
    /// Aliases being resolved, to find one that names itself.
    std::set<std::string> resolving_aliases_;
    /// Instances of generic functions whose bodies are still to be lowered.
    std::vector<PendingMonoFun> pending_mono_funs_;
    /// Where the program asked for the instance being lowered.
    std::optional<source::SourceSpan> requested_at_;
    /// Who calls whom, by name, through which the need to suspend spreads.
    std::unordered_map<std::string, std::set<std::string>> call_edges_;
    /// Locals naming the region of a `region` block in the current function.
    std::set<LocalId> active_regions_;
    /// Constructor calls, through which the need for a region spreads.
    std::unordered_map<std::string, std::set<std::string>> ctor_edges_;
    /// The function being lowered.
    HirFunction* cur_fn_ = nullptr;
    /// Its declaration, whose parameters say which values have a type parameter's type.
    const ast::FunDecl* cur_decl_ = nullptr;
    /// Whether the function being lowered writes a return type.
    bool cur_declares_return_ = false;
    /// Whether it is marked `@[unsafe]`; its closures count as part of it.
    bool cur_unsafe_ = false;
    /// Place and message of each error that `report_once` has reported.
    std::set<std::tuple<std::uint32_t, std::size_t, std::string>> reported_;
    /// Places where `require_unsafe` has reported an error.
    std::set<std::tuple<std::uint32_t, std::size_t, std::size_t>>
        unsafe_reported_;
    /// Type whose method is being lowered, which `Self` names; empty in a function.
    std::string cur_owner_struct_;
    /// Name of the module of the declaration being looked at; empty for none.
    std::string cur_module_prefix_;
    /// Module that each imported name stands for, by file (`SourceLocation::file`).
    std::map<std::uint32_t, std::map<std::string, std::string>>
        import_aliases_;
    /// What the type parameters in reach stand for.
    const std::map<std::string, TypeId>* cur_type_env_ = nullptr;
    /// Open scopes of the function being lowered, innermost last.
    std::vector<ScopeFrame> scopes_;
    /// What is known about each local of the function being lowered, by its id.
    std::vector<ScopeLocal> local_states_;
    /// How many `region` blocks are open at the statement being lowered.
    std::size_t cur_region_depth_ = 0;
    /// Set while lowering `const p = x.&` in a region: only such a binding
    /// remembers the region, every other address is a plain pointer.
    bool track_address_ = false;
    /// Closures made so far in each function, by its name. Counting within
    /// the function keeps a closure's name the same whichever module is
    /// compiled, and in whatever order.
    std::map<std::string, std::size_t, std::less<>> closure_counts_;
    /// Types that the program puts in an `Any`.
    std::set<TypeId> any_sources_;
    /// Interfaces that a `*I` pattern names on an `Any`.
    std::set<TypeId> matched_ifaces_;
    /// Pairs of interface and type already decided for `HirModule::any_fits`.
    std::set<std::pair<TypeId, TypeId>> any_fits_decided_;
    /// @brief Set while lowering a body when an `if T fits I` branch was left
    ///        out, so its parameters are not reported as unused there.
    bool left_out_branch_ = false;
};

} // namespace slang::sema

#endif // SLANG_LIB_SEMA_ANALYZER_STATE_HPP
