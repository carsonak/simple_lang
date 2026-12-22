/// @file
/// @brief Per-function body lowering state (scopes, locals, regions, active function).

#ifndef SLANG_LIB_SEMA_STATE_BODY_HPP
#define SLANG_LIB_SEMA_STATE_BODY_HPP

#include "analyzer_types.hpp"
#include "slang/ast/fwd.hpp"
#include "slang/hir/fwd.hpp"
#include "slang/hir/types.hpp"
#include "slang/support/target_features.hpp"

#include <cstddef>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace slang::sema {

using namespace slang::hir;

/// @brief Active function lowering context: scopes, locals, regions, and `Self`.
struct BodyState {
    /// Locals naming the region of a `region` block in the current function.
    std::set<LocalId> active_regions_;
    /// The function being lowered.
    HirFunction* cur_fn_ = nullptr;
    /// Its declaration, whose parameters say which values have a type parameter's type.
    const ast::FunDecl* cur_decl_ = nullptr;
    /// Whether the function being lowered writes a return type.
    bool cur_declares_return_ = false;
    /// Whether it is marked `@[unsafe]`; its closures count as part of it.
    bool cur_unsafe_ = false;
    /// Type whose method is being lowered, which `Self` names; empty in a function.
    std::string cur_owner_struct_;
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
    /// @brief Set while lowering a body when an `if T fits I` branch was left
    ///        out, so its parameters are not reported as unused there.
    bool left_out_branch_ = false;
    /// @brief Target architecture and compile-time enabled CPU features.
    support::TargetInfo target_info_ = support::default_host_target_info();
    /// @brief Canonical CPU features active inside the current function
    ///        (`target_info_.features` union `@[target_feature("...")]`).
    std::set<std::string> cur_target_features_;
};

} // namespace slang::sema

#endif // SLANG_LIB_SEMA_STATE_BODY_HPP
