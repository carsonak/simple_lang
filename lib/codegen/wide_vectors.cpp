/// @file
/// @brief Implementation of how values with wide vectors travel between functions.

#include "wide_vectors.hpp"

#include "c_signatures.hpp"
#include "signature_change.hpp"

#include <llvm/IR/Attributes.h>
#include <llvm/IR/DataLayout.h>
#include <llvm/IR/DerivedTypes.h>
#include <llvm/IR/Function.h>
#include <llvm/IR/InstIterator.h>
#include <llvm/IR/InstrTypes.h>
#include <llvm/IR/Module.h>
#include <llvm/Support/Casting.h>
#include <llvm/Support/ModRef.h>

#include <algorithm>
#include <cstdint>

namespace slang::codegen {
namespace {

/// @brief What is known about the address of a value that goes through memory.
/// @param layout Layout of the target.
/// @param type The value's type.
/// @param is_result Whether the called function writes there instead of reading.
/// @return The attributes of the parameter.
llvm::AttributeSet address_attributes(const llvm::DataLayout& layout, llvm::Type* type,
                                      bool is_result) {
  llvm::AttrBuilder known(type->getContext());
  known.addAttribute(llvm::Attribute::NoAlias);
  known.addAttribute(llvm::Attribute::NoUndef);
  known.addAttribute(is_result ? llvm::Attribute::WriteOnly : llvm::Attribute::ReadOnly);
  known.addCapturesAttr(llvm::CaptureInfo::none());
  known.addDereferenceableAttr(layout.getTypeAllocSize(type).getFixedValue());
  known.addAlignmentAttr(layout.getABITypeAlign(type));
  return llvm::AttributeSet::get(type->getContext(), known);
}

} // namespace

bool holds_wide_vector(const llvm::Type& type, unsigned baseline_bits) {
  if (const auto* vector = llvm::dyn_cast<llvm::FixedVectorType>(&type)) {
    // The lanes of a mask are widened to a byte or more.
    const std::uint64_t lane_bits = std::max(vector->getScalarSizeInBits(), 8U);
    return lane_bits * vector->getNumElements() > baseline_bits;
  }
  return std::ranges::any_of(type.subtypes(), [&](const llvm::Type* part) {
    return holds_wide_vector(*part, baseline_bits);
  });
}

void pass_wide_vectors_in_memory(llvm::Module& module, unsigned baseline_bits) {
  const llvm::DataLayout& layout = module.getDataLayout();
  change_signatures(
      module, [](const llvm::Function* function) { return !is_c_function(function); },
      [&](llvm::FunctionType& type) {
        ChangedSignature changed = describe_signature(type);
        const auto change = [&](PassedValue& value, bool is_result) {
          if (!holds_wide_vector(*value.type, baseline_bits))
            return;
          value.way = PassedValue::Way::InMemory;
          value.attributes = address_attributes(layout, value.type, is_result);
        };
        for (PassedValue& param : changed.params)
          change(param, false);
        change(changed.result, true);
        return changed;
      });
}

std::optional<std::string> find_wide_vector_in_signature(const llvm::Module& module,
                                                         unsigned baseline_bits) {
  const auto has_own_rules = [](const llvm::Function* function) {
    return is_c_function(function) || (function != nullptr && function->isIntrinsic());
  };
  const auto is_wide = [&](const llvm::FunctionType& type) {
    return holds_wide_vector(*type.getReturnType(), baseline_bits) ||
           std::ranges::any_of(type.params(), [&](const llvm::Type* param) {
             return holds_wide_vector(*param, baseline_bits);
           });
  };
  for (const llvm::Function& function : module) {
    if (!has_own_rules(&function) && is_wide(*function.getFunctionType()))
      return function.getName().str();
    for (const llvm::Instruction& each : llvm::instructions(function)) {
      const auto* call = llvm::dyn_cast<llvm::CallBase>(&each);
      if (call != nullptr && !call->isInlineAsm() && !has_own_rules(call->getCalledFunction()) &&
          is_wide(*call->getFunctionType()))
        return function.getName().str();
    }
  }
  return std::nullopt;
}

} // namespace slang::codegen
