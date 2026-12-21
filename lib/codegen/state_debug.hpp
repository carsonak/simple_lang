/// @file
/// @brief Debug info builder and active DWARF scope state.

#ifndef SLANG_LIB_CODEGEN_STATE_DEBUG_HPP
#define SLANG_LIB_CODEGEN_STATE_DEBUG_HPP

#include "slang/source/source_buffer.hpp"

#include <llvm/IR/DIBuilder.h>
#include <llvm/IR/DebugInfoMetadata.h>

#include <memory>
#include <vector>

namespace slang::codegen {

/// @brief DWARF debug-info builder, compile unit, files, and active subprogram.
struct DebugState {
    /// Makes debug info; null without it.
    std::unique_ptr<llvm::DIBuilder> dib_;
    std::vector<llvm::DIFile*> di_files_; ///< Indexed by `SourceLocation::file`.
    source::SourceSpan cur_span_{};       ///< Innermost expression being emitted.
    /// Debug info of the module.
    llvm::DICompileUnit* di_cu_ = nullptr;
    /// Debug info of the function.
    llvm::DISubprogram* cur_di_sp_ = nullptr;
};

} // namespace slang::codegen

#endif // SLANG_LIB_CODEGEN_STATE_DEBUG_HPP
