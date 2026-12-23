/// @file
/// @brief How far compiled code may trust the alignment of memory.
///
/// Purpose: LLVM wants a wide vector such as `Simd![u64, 8]` aligned to its whole size and picks
/// instructions that stop the program otherwise. Memory comes from many places (`malloc`, regions,
/// tasks, channels, the buffers of collections), which all give 16 bytes. So one rule holds for the
/// whole language: no value is taken to be aligned to more than kMostAlignment. Whoever gives out
/// memory then never has to ask what it is for.
///
/// Coroutine frames are the exception. LLVM itself stores vectors in them, so their memory is asked
/// for with the alignment that `llvm.coro.align` names.
#ifndef SLANG_LIB_CODEGEN_ALIGNMENT_HPP
#define SLANG_LIB_CODEGEN_ALIGNMENT_HPP

#include <llvm/Support/Alignment.h>

namespace llvm {
class DataLayout;
class Module;
class Type;
} // namespace llvm

namespace slang::codegen {

/// What every allocator gives, and all that a load or store may expect.
inline constexpr llvm::Align kMostAlignment = llvm::Align::Constant<16>();

/// @brief The alignment of a type in the memory of a program, as `align_of` gives it.
/// @param layout Layout of the module.
/// @param type A type with a size.
/// @return The alignment of its kind, at most kMostAlignment.
[[nodiscard]] llvm::Align storage_alignment(const llvm::DataLayout& layout, llvm::Type* type);

/// @brief Takes back what loads, stores, and copies expect beyond kMostAlignment.
///
/// Runs once on a finished module, before any optimization. So the code that emits them need not
/// think of it.
/// @param module Module to change.
void limit_expected_alignment(llvm::Module& module);

} // namespace slang::codegen

#endif // SLANG_LIB_CODEGEN_ALIGNMENT_HPP
