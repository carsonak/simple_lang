/// @file
/// @brief The runtime functions that compiled code may call, with their signatures.
///
/// Purpose: compiled code, the standard library, and the runtime meet only in the linker, which
/// does not notice when they disagree about parameters. So a signature is written once, in the C
/// header. The table here takes it from there while the compiler itself is compiled, and the names
/// are in runtime_functions.def. What the standard library declares with `extern "C"` is compared
/// with the table by describe_mismatch().
///
/// What this cannot see, since LLVM has one type for all pointers: which struct a pointer means,
/// arguments of the same type in the wrong order, signed or unsigned, and who frees what. Programs
/// run with `--asan` and `--race` are the check for those.
#ifndef SLANG_LIB_CODEGEN_RUNTIME_FUNCTIONS_HPP
#define SLANG_LIB_CODEGEN_RUNTIME_FUNCTIONS_HPP

#include <cstdint>
#include <span>
#include <string>
#include <string_view>

namespace llvm {
class FunctionType;
class LLVMContext;
class Type;
} // namespace llvm

namespace slang::codegen {

/// @brief How a parameter or result travels between compiled code and the runtime.
enum class AbiType : std::uint8_t {
  Nothing, ///< `void`
  Int32,   ///< a 32-bit integer with a sign
  UInt32,  ///< a 32-bit integer without a sign, which some systems widen differently
  Int64,   ///< a 64-bit integer, signed or not
  Float32, ///< `float`
  Float64, ///< `double`
  Pointer, ///< any pointer
};

/// @brief One function of the runtime.
struct RuntimeFunction {
  std::string_view name;           ///< as the linker knows it
  void* address;                   ///< where it is in this process, for the JIT
  AbiType result;                  ///< what it returns
  std::span<const AbiType> params; ///< what it takes
};

/// @brief All functions of runtime_functions.def.
/// @return The table, in the order of that file.
[[nodiscard]] std::span<const RuntimeFunction> runtime_functions();

/// @brief Finds a function by name.
/// @param name Its full name.
/// @return The entry, or null when there is none.
[[nodiscard]] const RuntimeFunction* find_runtime_function(std::string_view name);

/// @brief LLVM's type of a runtime function.
/// @param context Where the types live.
/// @param function Entry of the table.
/// @return The function type.
[[nodiscard]] llvm::FunctionType* llvm_type_of(llvm::LLVMContext& context,
                                               const RuntimeFunction& function);

/// @brief Compares a declaration in the language with the function it means.
/// @param name Name of the `extern "C"` function.
/// @param declared The type it was given.
/// @return What differs, or an empty string. Only names with `slang_rt_` are looked at.
[[nodiscard]] std::string describe_mismatch(std::string_view name, llvm::FunctionType* declared);

/// @brief Name of a runtime function that is in the table, checked while compiling.
class RuntimeName {
public:
  /// @brief Takes a literal; one that is not in runtime_functions.def does not compile.
  /// @param name Its full name.
  // NOLINTNEXTLINE(google-explicit-constructor): so that a call can name the function directly
  consteval RuntimeName(const char* name) : name_(name) {
    if (!is_listed(name_))
      no_such_runtime_function();
  }

  /// @brief The name itself.
  /// @return As it was given.
  [[nodiscard]] constexpr std::string_view text() const {
    return name_;
  }

private:
  static consteval bool is_listed(std::string_view name) {
// Used only for the list, and undefined at its end.
/// @cond
#define SLANG_RUNTIME_FUNCTION(listed)                                                             \
  if (name == #listed)                                                                             \
    return true;
#include "runtime_functions.def"
    /// @endcond
    return false;
  }

  /// Not usable while compiling, which is the point: the error names it.
  static void no_such_runtime_function();

  std::string_view name_;
};

} // namespace slang::codegen

#endif // SLANG_LIB_CODEGEN_RUNTIME_FUNCTIONS_HPP
