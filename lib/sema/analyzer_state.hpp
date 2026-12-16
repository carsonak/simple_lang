/// @file
/// @brief What the analysis of a module has found out so far.

#ifndef SLANG_LIB_SEMA_ANALYZER_STATE_HPP
#define SLANG_LIB_SEMA_ANALYZER_STATE_HPP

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
    /// Type parameters in reach of each method, by its canonical name.
    std::map<std::string, std::map<std::string, TypeId>> method_type_envs_;
    /// Methods written outside the body of their type, by that type's name.
    std::map<std::string, std::vector<const ast::FunDecl*>> outside_methods_;
    ast::BumpArena derived_code_; ///< Syntax built by the analyzer itself.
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
    /// The constant being evaluated uses one that has an error of its own.
    bool const_failed_ = false;
    std::set<std::string> resolving_aliases_;
    std::vector<PendingMonoFun> pending_mono_funs_;
    /// Where the program asked for the instance being lowered.
    std::optional<source::SourceSpan> requested_at_;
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
    /// Module that each imported name stands for, by file (`SourceLocation::file`).
    std::map<std::uint32_t, std::map<std::string, std::string>>
        import_aliases_;
    const std::map<std::string, TypeId>* cur_type_env_ = nullptr;
    std::vector<ScopeFrame> scopes_;
    std::vector<ScopeLocal> local_states_;
    std::size_t cur_region_depth_ = 0;
    /// Set while lowering `const p = x.&` in a region: only such a binding
    /// remembers the region, every other address is a plain pointer.
    bool track_address_ = false;
    std::size_t closure_counter_ = 0;
};

} // namespace slang::sema

#endif // SLANG_LIB_SEMA_ANALYZER_STATE_HPP
