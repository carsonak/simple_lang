/// @file
/// @brief Gives functions another signature, and their calls with them.
///
/// Code is made as if every value could be handed over as it is. Where that is wrong, a rule such
/// as wide_vectors.hpp or c_signatures.hpp describes the right signature, and the functions here
/// carry it out in the finished module: arguments and results are taken apart and put together
/// again on both sides.

#ifndef SLANG_LIB_CODEGEN_SIGNATURE_CHANGE_HPP
#define SLANG_LIB_CODEGEN_SIGNATURE_CHANGE_HPP

#include <llvm/ADT/STLFunctionalExtras.h>
#include <llvm/ADT/SmallVector.h>
#include <llvm/IR/Attributes.h>
#include <llvm/IR/DerivedTypes.h>
#include <llvm/IR/Module.h>

#include <cstdint>
#include <optional>

namespace slang::codegen {

/// @brief How one value goes from caller to function, or back.
struct PassedValue {
  /// @brief The ways.
  enum class Way : std::uint8_t {
    AsItIs,      ///< LLVM decides
    InMemory,    ///< the address of a place that the caller owns
    InRegisters, ///< the bytes of the value, cut into the types of `pieces`
  };

  llvm::Type* type = nullptr;               ///< type of the value
  Way way = Way::AsItIs;                    ///< how it goes
  llvm::SmallVector<llvm::Type*, 2> pieces; ///< for InRegisters; all but the last have 8 bytes
  llvm::AttributeSet attributes;            ///< of the address or the pieces
};

/// @brief A signature with the way that each value takes.
struct ChangedSignature {
  llvm::SmallVector<PassedValue, 8> params; ///< the parameters before the change
  PassedValue result;                       ///< the result before the change
  bool is_result_first = false; ///< whether the address for a result comes before the parameters

  /// @brief Tells whether anything is different from before.
  /// @return `false` when every value goes as it is.
  [[nodiscard]] bool changes_anything() const;
};

/// @brief Says how the values of a signature have to go.
/// @param before The signature; its values are all AsItIs.
using SignatureRule = llvm::function_ref<ChangedSignature(llvm::FunctionType& before)>;

/// @brief Tells which functions a rule is for.
/// @param function The function, or null for a call that does not name one.
using CoveredFunctions = llvm::function_ref<bool(const llvm::Function* function)>;

/// @brief Describes a signature in which every value goes as it is.
/// @param type The signature.
/// @return The description, for a rule to change.
[[nodiscard]] ChangedSignature describe_signature(llvm::FunctionType& type);

/// @brief Applies a rule to all functions of a module that it covers, and to all their calls.
///
/// LLVM's intrinsics and assembly are never covered. A value goes in registers only to and from
/// functions without a body.
/// @param module The complete module.
/// @param is_covered Which functions the rule is for.
/// @param rule The rule. It has to give the same answer for the same type.
void change_signatures(llvm::Module& module, CoveredFunctions is_covered, SignatureRule rule);

} // namespace slang::codegen

#endif // SLANG_LIB_CODEGEN_SIGNATURE_CHANGE_HPP
