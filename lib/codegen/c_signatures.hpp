/// @file
/// @brief How structs travel to and from C functions.
///
/// C has rules for structs by value that differ between systems: some fields share a register, some
/// structs are copied onto the stack, and a large result is written to an address that the caller
/// passes. LLVM leaves this to the compiler. Without it, each field would get a register of its
/// own, and the C function would read others.
///
/// Covered are the rules of System V for x86-64 and of AAPCS64 for 64-bit ARM.

#ifndef SLANG_LIB_CODEGEN_C_SIGNATURES_HPP
#define SLANG_LIB_CODEGEN_C_SIGNATURES_HPP

#include <expected>
#include <string>

// Documented where they are defined.
/// @cond
namespace llvm {
class Function;
class Module;
class Triple;
} // namespace llvm

/// @endcond

namespace slang::codegen {

/// @brief Notes that a function is written in C, or follows its rules.
/// @param function The function.
void mark_as_c_function(llvm::Function& function);

/// @brief Tells whether mark_as_c_function() was called.
/// @param function The function, or null for a call that does not name one.
/// @return `false` for null: only functions of the language are called through values.
[[nodiscard]] bool is_c_function(const llvm::Function* function);

/// @brief Changes every C function of @p module, and all calls of them, to pass structs as C does.
/// @param module The complete module.
/// @param triple The system, whose rules apply.
/// @return Nothing, or a message about a function that takes or gives a struct on a system whose
///         rules are not known here.
[[nodiscard]] std::expected<void, std::string> pass_structs_as_c(llvm::Module& module,
                                                                 const llvm::Triple& triple);

} // namespace slang::codegen

#endif // SLANG_LIB_CODEGEN_C_SIGNATURES_HPP
