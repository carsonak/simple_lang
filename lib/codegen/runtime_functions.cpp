/// @file
/// @brief Reads the signatures of the runtime's functions off its C headers.

#include "runtime_functions.hpp"

#include "slang/runtime/runtime_abi.h"
#include "slang/support/format.hpp"

#include <llvm/ADT/SmallVector.h>
#include <llvm/IR/DerivedTypes.h>
#include <llvm/IR/LLVMContext.h>
#include <llvm/IR/Type.h>
#include <llvm/Support/raw_ostream.h>

#include <algorithm>
#include <array>
#include <type_traits>
#include <vector>

namespace slang::codegen {

namespace {

/// @brief How a C type travels.
/// @tparam T Type of a parameter or result.
/// @return The matching AbiType. Other types do not compile: a smaller integer would also need to
///         say how it is extended, and a struct how it is spread over registers.
template <typename T> consteval AbiType abi_type() {
  if constexpr (std::is_void_v<T>) {
    return AbiType::Nothing;
  } else if constexpr (std::is_pointer_v<T>) {
    return AbiType::Pointer;
  } else if constexpr (std::is_same_v<T, float>) {
    return AbiType::Float32;
  } else if constexpr (std::is_same_v<T, double>) {
    return AbiType::Float64;
  } else if constexpr (std::is_same_v<T, SlangStr>) {
    return AbiType::Text;
  } else {
    static_assert(std::is_integral_v<T> && (sizeof(T) == 4 || sizeof(T) == 8),
                  "pass integers of 32 or 64 bits, floats, pointers, or SlangStr");
    return sizeof(T) == 4 ? AbiType::Int32 : AbiType::Int64;
  }
}

/// Parameters of a function, kept for as long as the compiler runs.
template <typename... Params>
constexpr std::array<AbiType, sizeof...(Params)> kParams{abi_type<Params>()...};

/// @brief Describes a function by its C declaration.
/// @param name Its name.
/// @param function Its address, whose type is the signature.
/// @return Entry of the table.
template <typename Result, typename... Params>
RuntimeFunction describe(std::string_view name, Result (*function)(Params...)) {
  return {.name = name,
          .address = reinterpret_cast<void*>(function),
          .result = abi_type<Result>(),
          .params = kParams<Params...>};
}

/// @brief LLVM's type for a parameter or result.
llvm::Type* llvm_type_of(llvm::LLVMContext& context, AbiType type) {
  switch (type) {
  case AbiType::Nothing:
    return llvm::Type::getVoidTy(context);
  case AbiType::Int32:
    return llvm::Type::getInt32Ty(context);
  case AbiType::Int64:
    return llvm::Type::getInt64Ty(context);
  case AbiType::Float32:
    return llvm::Type::getFloatTy(context);
  case AbiType::Float64:
    return llvm::Type::getDoubleTy(context);
  case AbiType::Pointer:
    return llvm::PointerType::getUnqual(context);
  case AbiType::Text:
    return llvm::StructType::get(
        context, {llvm::PointerType::getUnqual(context), llvm::Type::getInt64Ty(context)});
  }
  return nullptr;
}

/// @brief Writes a type as LLVM does.
std::string to_text(const llvm::Type& type) {
  std::string text;
  llvm::raw_string_ostream(text) << type;
  return text;
}

} // namespace

std::span<const RuntimeFunction> runtime_functions() {
  static const auto kTable = std::to_array<RuntimeFunction>({
// Used only for the list, and undefined at its end.
/// @cond
#define SLANG_RUNTIME_FUNCTION(name) describe(#name, &(name)),
#include "runtime_functions.def"
      /// @endcond
  });
  return kTable;
}

const RuntimeFunction* find_runtime_function(std::string_view name) {
  static const auto kByName = [] {
    std::vector<const RuntimeFunction*> sorted;
    for (const RuntimeFunction& function : runtime_functions())
      sorted.push_back(&function);
    std::ranges::sort(sorted, {}, &RuntimeFunction::name);
    return sorted;
  }();
  const auto at = std::ranges::lower_bound(kByName, name, {}, &RuntimeFunction::name);
  return at != kByName.end() && (*at)->name == name ? *at : nullptr;
}

llvm::FunctionType* llvm_type_of(llvm::LLVMContext& context, const RuntimeFunction& function) {
  llvm::SmallVector<llvm::Type*, 8> params;
  for (const AbiType type : function.params)
    params.push_back(llvm_type_of(context, type));
  return llvm::FunctionType::get(llvm_type_of(context, function.result), params, false);
}

std::string describe_mismatch(std::string_view name, llvm::FunctionType* declared) {
  if (!name.starts_with("slang_rt_"))
    return {};
  const RuntimeFunction* const function = find_runtime_function(name);
  if (function == nullptr)
    return support::format("the runtime has no function '{}'", name);
  // LLVM makes each type once, so equal types are the same object.
  const llvm::FunctionType* const actual = llvm_type_of(declared->getContext(), *function);
  if (actual == declared)
    return {};
  return support::format("'{}' is declared as '{}', but the runtime has '{}'", name,
                         to_text(*declared), to_text(*actual));
}

void RuntimeName::no_such_runtime_function() {}

} // namespace slang::codegen
