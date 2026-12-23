/// @file
/// @brief The report of `slangc build --emit=layout`: how large each type and each stack frame is.

#ifndef SLANG_CODEGEN_LAYOUT_REPORT_HPP
#define SLANG_CODEGEN_LAYOUT_REPORT_HPP

#include "slang/hir/fwd.hpp"

#include <functional>
#include <map>
#include <ostream>
#include <string>
#include <string_view>

// Documented where they are defined.
/// @cond
namespace llvm {
class Module;
} // namespace llvm

/// @endcond

namespace slang::codegen {

/// @brief Reads the stack usage that LLVM wrote (`TargetOptions::StackUsageOutput`).
/// @param text Lines of `file:line:column:function<TAB>bytes<TAB>kind`.
/// @return Bytes of the frame of each function, by its symbol.
[[nodiscard]] std::map<std::string, std::uint64_t> read_stack_usage(std::string_view text);

/// @brief Writes the size, alignment, field offsets and unused bytes of each struct and enum, and
///        the stack frame of each function.
/// @param hir The program.
/// @param module Its IR, with the data layout of the target.
/// @param frames Bytes of each frame, by symbol, from read_stack_usage().
/// @param shown Tells whether a declaration of this name belongs in the report.
/// @param out Receives the report.
void print_layout(const hir::HirModule& hir, const llvm::Module& module,
                  const std::map<std::string, std::uint64_t>& frames,
                  const std::function<bool(std::string_view name)>& shown, std::ostream& out);

} // namespace slang::codegen

#endif // SLANG_CODEGEN_LAYOUT_REPORT_HPP
