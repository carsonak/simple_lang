/// @file
/// @brief How values with wide vectors travel between functions.
///
/// LLVM passes a vector in the widest registers that the function's own processor features allow. A
/// function with `@[target_feature("avx2")]` therefore looks for a `Simd![u64, 4]` in one register,
/// and its caller, compiled for any x86-64 processor, puts it into two. Neither LLVM nor the linker
/// notices.
///
/// So these values go through memory. The rule looks only at the type and at what every processor
/// of the target has, never at a function's features: a function value or a method of an interface
/// is called without knowing what is behind it. Rust passes its vectors in memory for the same
/// reason. Where LLVM sees both functions, it turns the memory back into registers.

#ifndef SLANG_LIB_CODEGEN_WIDE_VECTORS_HPP
#define SLANG_LIB_CODEGEN_WIDE_VECTORS_HPP

#include <optional>
#include <string>

// Documented where they are defined.
/// @cond
namespace llvm {
class Function;
class Module;
class Type;
} // namespace llvm

/// @endcond

namespace slang::codegen {

/// @brief Tells whether a value has a vector that not every processor of the target can take whole.
/// @param type The value's type; structs and arrays are searched.
/// @param baseline_bits Width of the vector registers that every processor of the target has, 0
///        when some have none.
/// @return `true` when it has to go through memory.
[[nodiscard]] bool holds_wide_vector(const llvm::Type& type, unsigned baseline_bits);

/// @brief Marks a C function: its signature is the business of C, not of this file.
/// @param function The function.
void mark_as_c_function(llvm::Function& function);

/// @brief Changes every function and every call of @p module to pass such values through memory.
///
/// Runs once, when the module is complete. That way it reaches direct and indirect calls, wrappers
/// and coroutines alike, and none of the code that makes them has to know the rule.
///
/// An argument becomes the address of a copy that the caller keeps until the call returns. A
/// coroutine reads it before it first waits. A result becomes one more argument, the last one: the
/// address of a place for it.
/// @param module The module.
/// @param baseline_bits As for holds_wide_vector().
void pass_wide_vectors_in_memory(llvm::Module& module, unsigned baseline_bits);

/// @brief Looks for a signature that still has such a value.
/// @param module The module.
/// @param baseline_bits As for holds_wide_vector().
/// @return Name of the function that has it, or that has a call with it; empty when all is well.
[[nodiscard]] std::optional<std::string> find_wide_vector_in_signature(const llvm::Module& module,
                                                                       unsigned baseline_bits);

} // namespace slang::codegen

#endif // SLANG_LIB_CODEGEN_WIDE_VECTORS_HPP
