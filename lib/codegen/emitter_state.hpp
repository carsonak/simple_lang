/// @file
/// @brief What the lowering of a module to LLVM IR knows at a point, composed
///        from subject-specific state structs.

#ifndef SLANG_LIB_CODEGEN_EMITTER_STATE_HPP
#define SLANG_LIB_CODEGEN_EMITTER_STATE_HPP

#include "state_debug.hpp"
#include "state_decls.hpp"
#include "state_fn.hpp"
#include "state_layout.hpp"
#include "state_llvm.hpp"

#include <llvm/Support/Alignment.h>

#include <functional>
#include <vector>

namespace slang::codegen {

/// @brief What to do with each part of the values that emit_each_part() is given.
struct PartVisitor {
    /// A member, payload or element: its type, its address in each value, and how
    /// it is aligned.
    std::function<void(TypeId, const std::vector<llvm::Value*>&, llvm::MaybeAlign)>
        part;
    /// Which variant each enum is, or how many elements each slice has. Parts
    /// follow only where these are equal, or up to the smaller number.
    std::function<void(const std::vector<llvm::Value*>&)> count;
    bool is_count_last = false; ///< Elements come before their number.
};

/// @brief The module being emitted, the types and functions made for it so far,
///        and the place in the function being emitted.
struct EmitterState : LlvmState,
                      LayoutState,
                      DeclState,
                      FnState,
                      DebugState {
    /// @brief Starts with an empty module.
    /// @param ctx LLVM context that owns the types.
    /// @param mod Module that receives the IR.
    /// @param hir Checked module to lower.
    /// @param opts Emission options.
    EmitterState(llvm::LLVMContext& ctx, llvm::Module& mod, const HirModule& hir,
                 const EmitOptions& opts)
        : LlvmState(ctx, mod, hir, opts)
    {
    }
};

} // namespace slang::codegen

#endif // SLANG_LIB_CODEGEN_EMITTER_STATE_HPP
