/// @file
/// @brief Implementation of the rules for structs of C functions.

#include "c_signatures.hpp"

#include "signature_change.hpp"

#include "slang/support/format.hpp"

#include <llvm/ADT/STLExtras.h>
#include <llvm/IR/Attributes.h>
#include <llvm/IR/DataLayout.h>
#include <llvm/IR/DerivedTypes.h>
#include <llvm/IR/Function.h>
#include <llvm/IR/Instructions.h>
#include <llvm/IR/Module.h>
#include <llvm/Support/Casting.h>
#include <llvm/TargetParser/Triple.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <optional>

namespace slang::codegen {
namespace {

using Way = PassedValue::Way;

constexpr const char* kCFunction = "slang-c-function";
constexpr std::uint64_t kWordBytes = 8;
constexpr std::uint64_t kMostBytesInRegisters = 16; ///< on both systems

/// @brief A number or pointer inside of a struct.
struct Leaf {
  llvm::Type* type;     ///< its type
  std::uint64_t offset; ///< bytes from the start of the struct
};

/// @brief Lists the numbers and pointers of a value in the order of memory.
/// @param type Type of the value.
/// @param layout Layout of the target.
/// @param offset Where the value starts.
/// @param leaves Receives them.
void add_leaves(llvm::Type* type, const llvm::DataLayout& layout, std::uint64_t offset,
                llvm::SmallVectorImpl<Leaf>& leaves) {
  if (auto* structure = llvm::dyn_cast<llvm::StructType>(type)) {
    const llvm::StructLayout& places = *layout.getStructLayout(structure);
    for (unsigned i = 0; i < structure->getNumElements(); ++i) {
      add_leaves(structure->getElementType(i), layout,
                 offset + places.getElementOffset(i).getFixedValue(), leaves);
    }
  } else if (auto* array = llvm::dyn_cast<llvm::ArrayType>(type)) {
    const std::uint64_t step = layout.getTypeAllocSize(array->getElementType()).getFixedValue();
    for (std::uint64_t i = 0; i < array->getNumElements(); ++i)
      add_leaves(array->getElementType(), layout, offset + i * step, leaves);
  } else {
    leaves.push_back({.type = type, .offset = offset});
  }
}

/// @brief Marks an address through which a value goes.
/// @param type The value's type.
/// @param layout Layout of the target.
/// @param kind `ByVal` for a copy on the stack, `StructRet` for a result, or `None` for an address
///        like any other.
/// @return The attributes of the parameter.
llvm::AttributeSet address_attributes(llvm::Type* type, const llvm::DataLayout& layout,
                                      llvm::Attribute::AttrKind kind) {
  llvm::AttrBuilder known(type->getContext());
  known.addAttribute(llvm::Attribute::NoUndef);
  llvm::Align align = layout.getABITypeAlign(type);
  if (kind == llvm::Attribute::ByVal) {
    known.addByValAttr(type);
    align = std::max(align, llvm::Align(kWordBytes));
  } else if (kind == llvm::Attribute::StructRet) {
    known.addStructRetAttr(type);
    known.addAttribute(llvm::Attribute::NoAlias);
  }
  known.addAlignmentAttr(align);
  return llvm::AttributeSet::get(type->getContext(), known);
}

/// @brief Sends a result through an address that comes before all parameters.
/// @param changed The signature.
/// @param layout Layout of the target.
void return_in_memory(ChangedSignature& changed, const llvm::DataLayout& layout) {
  changed.result.way = Way::InMemory;
  changed.result.attributes =
      address_attributes(changed.result.type, layout, llvm::Attribute::StructRet);
  changed.is_result_first = true;
}

/// @brief The rules of System V for x86-64.
class SystemV {
public:
  /// @brief Takes the layout of the target.
  /// @param layout Its data layout.
  explicit SystemV(const llvm::DataLayout& layout) : layout_(layout) {}

  /// @brief Applies the rules to one signature.
  /// @param type The signature.
  /// @return How its values go.
  ChangedSignature operator()(llvm::FunctionType& type) {
    ChangedSignature changed = describe_signature(type);
    integers_left_ = 6;
    floats_left_ = 8;
    if (changed.result.type->isAggregateType()) {
      if (const auto pieces = cut(changed.result.type)) {
        set_pieces(changed.result, *pieces);
      } else {
        return_in_memory(changed, layout_);
        --integers_left_;
      }
    }
    for (PassedValue& param : changed.params) {
      if (param.type->isAggregateType())
        pass_struct(param);
      else
        take_registers(param.type);
    }
    return changed;
  }

private:
  /// @brief The registers for a struct: whether each 8 bytes go into one for floats.
  using Pieces = llvm::SmallVector<bool, 2>;

  /// @brief Decides which kind of register each 8 bytes of a struct need.
  /// @param type The struct.
  /// @return The kinds, or `std::nullopt` for a struct that has to be in memory.
  std::optional<Pieces> cut(llvm::Type* type) const {
    const std::uint64_t size = layout_.getTypeAllocSize(type).getFixedValue();
    if (size > kMostBytesInRegisters)
      return std::nullopt;
    llvm::SmallVector<Leaf, 8> leaves;
    add_leaves(type, layout_, 0, leaves);
    // A word with only floats in it, or nothing at all, goes into a register for floats
    Pieces pieces(llvm::divideCeil(size, kWordBytes), true);
    for (const Leaf& leaf : leaves) {
      if (!llvm::isAligned(layout_.getABITypeAlign(leaf.type), leaf.offset))
        return std::nullopt;
      if (leaf.type->isFloatingPointTy())
        continue;
      const std::uint64_t end = leaf.offset + layout_.getTypeStoreSize(leaf.type).getFixedValue();
      for (std::uint64_t word = leaf.offset / kWordBytes; word * kWordBytes < end; ++word)
        pieces[word] = false;
    }
    return pieces;
  }

  /// @brief Sends a value in registers.
  /// @param value The value.
  /// @param pieces The kinds of its registers.
  static void set_pieces(PassedValue& value, const Pieces& pieces) {
    if (pieces.empty())
      return;
    llvm::LLVMContext& context = value.type->getContext();
    value.way = Way::InRegisters;
    for (const bool is_float : pieces) {
      value.pieces.push_back(is_float ? llvm::Type::getDoubleTy(context)
                                      : llvm::Type::getInt64Ty(context));
    }
  }

  /// @brief Decides about a struct as a parameter. It goes into registers as a whole or not at all.
  /// @param param The parameter.
  void pass_struct(PassedValue& param) {
    if (const auto pieces = cut(param.type)) {
      const auto floats = static_cast<int>(llvm::count(*pieces, true));
      const int integers = static_cast<int>(pieces->size()) - floats;
      if (integers <= integers_left_ && floats <= floats_left_) {
        integers_left_ -= integers;
        floats_left_ -= floats;
        set_pieces(param, *pieces);
        return;
      }
    }
    param.way = Way::InMemory;
    param.attributes = address_attributes(param.type, layout_, llvm::Attribute::ByVal);
  }

  /// @brief Counts the registers of a number or a pointer.
  /// @param type Its type.
  void take_registers(llvm::Type* type) {
    if (type->isFloatingPointTy() || type->isVectorTy()) {
      floats_left_ = std::max(floats_left_ - 1, 0);
      return;
    }
    const auto needed = static_cast<int>(
        llvm::divideCeil(layout_.getTypeStoreSize(type).getFixedValue(), kWordBytes));
    if (needed <= integers_left_)
      integers_left_ -= needed;
  }

  const llvm::DataLayout& layout_;
  int integers_left_ = 0; ///< registers for integers and pointers that are free
  int floats_left_ = 0;   ///< registers for floats that are free
};

/// @brief The rules of AAPCS64, for 64-bit ARM.
class Aapcs64 {
public:
  /// @brief Takes the layout of the target.
  /// @param layout Its data layout.
  /// @param is_apple Whether floats of a struct lie on the stack without gaps, as Apple has it.
  Aapcs64(const llvm::DataLayout& layout, bool is_apple) : layout_(layout), is_apple_(is_apple) {}

  /// @brief Applies the rules to one signature.
  /// @param type The signature.
  /// @return How its values go. LLVM itself counts the registers here.
  ChangedSignature operator()(llvm::FunctionType& type) const {
    ChangedSignature changed = describe_signature(type);
    if (changed.result.type->isAggregateType() && !cut(changed.result))
      return_in_memory(changed, layout_);
    for (PassedValue& param : changed.params) {
      if (param.type->isAggregateType() && !cut(param)) {
        param.way = Way::InMemory;
        param.attributes = address_attributes(param.type, layout_, llvm::Attribute::None);
      }
    }
    return changed;
  }

private:
  /// @brief Sends a struct in registers if the rules allow it.
  /// @param value The struct.
  /// @return `false` when it has to be in memory.
  bool cut(PassedValue& value) const {
    llvm::LLVMContext& context = value.type->getContext();
    llvm::SmallVector<Leaf, 8> leaves;
    add_leaves(value.type, layout_, 0, leaves);
    if (leaves.empty())
      return true;
    // Up to four floats of one kind and nothing else: a register for each
    const bool is_all_of_one_kind =
        leaves.size() <= 4 && leaves.front().type->isFloatingPointTy() &&
        llvm::all_of(leaves, [&](const Leaf& leaf) { return leaf.type == leaves.front().type; });
    if (is_all_of_one_kind) {
      value.way = Way::InRegisters;
      value.pieces.push_back(llvm::ArrayType::get(leaves.front().type, leaves.size()));
      if (!is_apple_) {
        // Without a register left, the struct starts at a multiple of 8 bytes on the stack
        const auto align = llvm::Attribute::getWithStackAlignment(context, llvm::Align(kWordBytes));
        value.attributes = llvm::AttributeSet::get(context, align);
      }
      return true;
    }
    const std::uint64_t size = layout_.getTypeAllocSize(value.type).getFixedValue();
    if (size > kMostBytesInRegisters)
      return false;
    llvm::Type* word = llvm::Type::getInt64Ty(context);
    value.way = Way::InRegisters;
    if (layout_.getABITypeAlign(value.type).value() == kMostBytesInRegisters)
      value.pieces.push_back(llvm::Type::getInt128Ty(context));
    else if (size > kWordBytes)
      value.pieces.push_back(llvm::ArrayType::get(word, 2));
    else
      value.pieces.push_back(word);
    return true;
  }

  const llvm::DataLayout& layout_;
  bool is_apple_;
};

/// @brief Tells whether a function takes or gives a struct by value.
/// @param function The function.
/// @return `true` when the rules of the system matter.
bool has_struct(const llvm::Function& function) {
  const llvm::FunctionType& type = *function.getFunctionType();
  return type.getReturnType()->isAggregateType() ||
         llvm::any_of(type.params(),
                      [](const llvm::Type* param) { return param->isAggregateType(); });
}

/// @brief Looks for a struct by value behind the parameters of a C function, for its `...`.
/// @param module The complete module.
/// @return The function that gets one, or null.
const llvm::Function* function_with_extra_struct(const llvm::Module& module) {
  for (const llvm::Function& function : module) {
    if (!function.isVarArg() || !is_c_function(&function))
      continue;
    for (const llvm::User* user : function.users()) {
      const auto* call = llvm::dyn_cast<llvm::CallInst>(user);
      if (call != nullptr && llvm::any_of(call->args(), [](const llvm::Use& arg) {
            return arg->getType()->isAggregateType();
          }))
        return &function;
    }
  }
  return nullptr;
}

/// @brief Says that a program needs what is not known about a system.
/// @param function The C function.
/// @param triple The system.
/// @return The message.
std::unexpected<std::string> unknown_rule(const llvm::Function& function,
                                          const llvm::Triple& triple) {
  return std::unexpected(support::format(
      "the C function '{}' takes or gives a struct by value, and how '{}' does that is not "
      "known; pass a pointer to it instead",
      function.getName().str(), triple.str()));
}

} // namespace

void mark_as_c_function(llvm::Function& function) {
  function.addFnAttr(kCFunction);
}

bool is_c_function(const llvm::Function* function) {
  return function != nullptr && function->hasFnAttribute(kCFunction);
}

std::expected<void, std::string> pass_structs_as_c(llvm::Module& module,
                                                   const llvm::Triple& triple) {
  const llvm::DataLayout& layout = module.getDataLayout();
  if (triple.getArch() == llvm::Triple::x86_64 && !triple.isOSWindows()) {
    change_signatures(module, is_c_function, SystemV(layout));
    return {};
  }
  // Apple has a rule of its own for `...`, which nobody has tried
  if (const llvm::Function* function = function_with_extra_struct(module))
    if (triple.getArch() != llvm::Triple::aarch64 || triple.isOSDarwin() || triple.isOSWindows())
      return unknown_rule(*function, triple);
  if (triple.getArch() == llvm::Triple::aarch64 && !triple.isOSWindows()) {
    change_signatures(module, is_c_function, Aapcs64(layout, triple.isOSDarwin()));
    return {};
  }
  for (const llvm::Function& function : module) {
    if (is_c_function(&function) && has_struct(function))
      return unknown_rule(function, triple);
  }
  return {};
}

} // namespace slang::codegen
