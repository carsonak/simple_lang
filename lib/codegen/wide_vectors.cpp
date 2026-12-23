/// @file
/// @brief Implementation of how values with wide vectors travel between functions.

#include "wide_vectors.hpp"

#include <llvm/ADT/STLExtras.h>
#include <llvm/ADT/SmallVector.h>
#include <llvm/IR/Attributes.h>
#include <llvm/IR/BasicBlock.h>
#include <llvm/IR/DataLayout.h>
#include <llvm/IR/DerivedTypes.h>
#include <llvm/IR/Function.h>
#include <llvm/IR/IRBuilder.h>
#include <llvm/IR/InstIterator.h>
#include <llvm/IR/Instructions.h>
#include <llvm/IR/Module.h>
#include <llvm/Support/Casting.h>
#include <llvm/Support/ModRef.h>

#include <algorithm>
#include <cstdint>
#include <vector>

namespace slang::codegen {
namespace {

constexpr const char* kCFunction = "slang-c-function";

/// @brief A signature after the change, and what became of each part of the old one.
struct MemorySignature {
  llvm::FunctionType* type = nullptr;       ///< the new signature
  llvm::Type* result = nullptr;             ///< type of a result that goes through memory, or null
  llvm::SmallVector<bool, 8> is_in_memory;  ///< for each parameter of the old signature
  llvm::SmallVector<llvm::Type*, 8> before; ///< the old parameters
};

/// @brief Changes one signature.
/// @param old The signature.
/// @param baseline_bits As for holds_wide_vector().
/// @return The new one, or `std::nullopt` when nothing changes.
std::optional<MemorySignature> in_memory(llvm::FunctionType& old, unsigned baseline_bits) {
  auto* address = llvm::PointerType::getUnqual(old.getContext());
  MemorySignature changed;
  llvm::SmallVector<llvm::Type*, 8> params;
  for (llvm::Type* param : old.params()) {
    const bool is_wide = holds_wide_vector(*param, baseline_bits);
    changed.is_in_memory.push_back(is_wide);
    changed.before.push_back(param);
    params.push_back(is_wide ? address : param);
  }
  llvm::Type* result = old.getReturnType();
  if (holds_wide_vector(*result, baseline_bits)) {
    changed.result = result;
    result = llvm::Type::getVoidTy(old.getContext());
    params.push_back(address);
  }
  if (changed.result == nullptr && !llvm::is_contained(changed.is_in_memory, true))
    return std::nullopt;
  changed.type = llvm::FunctionType::get(result, params, old.isVarArg());
  return changed;
}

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

/// @brief Moves the attributes of a function or call to its new signature.
/// @param old The attributes.
/// @param changed The new signature.
/// @param layout Layout of the target.
/// @return Those of the parts that stay, and new ones for the addresses.
llvm::AttributeList moved_attributes(const llvm::AttributeList& old, const MemorySignature& changed,
                                     const llvm::DataLayout& layout) {
  llvm::SmallVector<llvm::AttributeSet, 8> params;
  for (const auto& [index, type] : llvm::enumerate(changed.before)) {
    params.push_back(changed.is_in_memory[index] ? address_attributes(layout, type, false)
                                                 : old.getParamAttrs(static_cast<unsigned>(index)));
  }
  if (changed.result != nullptr)
    params.push_back(address_attributes(layout, changed.result, true));
  const llvm::AttributeSet result =
      changed.result != nullptr ? llvm::AttributeSet() : old.getRetAttrs();
  return llvm::AttributeList::get(changed.type->getContext(), old.getFnAttrs(), result, params);
}

/// @brief Returns the place behind the variables at the start of a function.
/// @param function A function with a body.
/// @return Where values that the whole body may use can be made.
llvm::BasicBlock::iterator behind_variables(llvm::Function& function) {
  llvm::BasicBlock& entry = function.getEntryBlock();
  return std::ranges::find_if_not(
      entry, [](const llvm::Instruction& each) { return llvm::isa<llvm::AllocaInst>(each); });
}

/// @brief Gives a function its new signature.
/// @param old The function; it is gone afterwards.
/// @param changed The new signature.
void change_function(llvm::Function& old, const MemorySignature& changed) {
  llvm::Module& module = *old.getParent();
  const llvm::DataLayout& layout = module.getDataLayout();
  auto* function = llvm::Function::Create(changed.type, old.getLinkage(), old.getAddressSpace());
  function->copyAttributesFrom(&old);
  function->setAttributes(moved_attributes(old.getAttributes(), changed, layout));
  function->setComdat(old.getComdat());
  function->copyMetadata(&old, 0);
  module.getFunctionList().insert(old.getIterator(), function);
  function->takeName(&old);
  function->splice(function->begin(), &old);

  llvm::IRBuilder<> builder(module.getContext());
  const bool has_body = !function->isDeclaration();
  if (has_body)
    builder.SetInsertPoint(&function->getEntryBlock(), behind_variables(*function));
  for (llvm::Argument& before : old.args()) {
    llvm::Argument* after = function->getArg(before.getArgNo());
    after->takeName(&before);
    if (!has_body)
      continue;
    llvm::Value* value = after;
    if (changed.is_in_memory[before.getArgNo()]) {
      value = builder.CreateAlignedLoad(before.getType(), after,
                                        layout.getABITypeAlign(before.getType()));
    }
    before.replaceAllUsesWith(value);
  }
  if (changed.result != nullptr && has_body) {
    llvm::Argument* place = function->getArg(function->arg_size() - 1);
    place->setName("result");
    for (llvm::BasicBlock& block : *function) {
      auto* leaves = llvm::dyn_cast<llvm::ReturnInst>(block.getTerminator());
      if (leaves == nullptr)
        continue;
      builder.SetInsertPoint(leaves);
      builder.CreateAlignedStore(leaves->getReturnValue(), place,
                                 layout.getABITypeAlign(changed.result));
      builder.CreateRetVoid();
      leaves->eraseFromParent();
    }
  }
  old.replaceAllUsesWith(function);
  old.eraseFromParent();
}

/// @brief Gives a call the new signature of what it calls.
/// @param old The call; it is gone afterwards.
/// @param changed The new signature.
void change_call(llvm::CallInst& old, const MemorySignature& changed) {
  llvm::Function& caller = *old.getFunction();
  const llvm::DataLayout& layout = caller.getParent()->getDataLayout();
  // One place for each value in the caller, which a call in a loop uses again
  const auto make_place = [&](llvm::Type* type, const llvm::Twine& name) {
    llvm::BasicBlock& entry = caller.getEntryBlock();
    llvm::IRBuilder<> at_start(&entry, entry.begin());
    llvm::AllocaInst* place = at_start.CreateAlloca(type, nullptr, name);
    place->setAlignment(layout.getPrefTypeAlign(type));
    return place;
  };

  llvm::IRBuilder<> builder(&old);
  llvm::SmallVector<llvm::AllocaInst*, 4> places;
  llvm::SmallVector<llvm::Value*, 8> args;
  const auto add_place = [&](llvm::Type* type, const llvm::Twine& name) {
    llvm::AllocaInst* place = make_place(type, name);
    builder.CreateLifetimeStart(place, builder.getInt64(layout.getTypeAllocSize(type)));
    places.push_back(place);
    args.push_back(place);
    return place;
  };
  for (const auto& [index, value] : llvm::enumerate(old.args())) {
    if (index < changed.is_in_memory.size() && changed.is_in_memory[index])
      builder.CreateStore(value, add_place(value->getType(), "vector.arg"));
    else
      args.push_back(value);
  }
  llvm::AllocaInst* result =
      changed.result != nullptr ? add_place(changed.result, "vector.result") : nullptr;

  llvm::SmallVector<llvm::OperandBundleDef, 1> bundles;
  old.getOperandBundlesAsDefs(bundles);
  llvm::CallInst* call = builder.CreateCall(changed.type, old.getCalledOperand(), args, bundles);
  call->setCallingConv(old.getCallingConv());
  call->setAttributes(moved_attributes(old.getAttributes(), changed, layout));
  call->copyMetadata(old);
  llvm::Value* value = call;
  if (result != nullptr)
    value = builder.CreateLoad(changed.result, result);
  for (llvm::AllocaInst* place : places) {
    builder.CreateLifetimeEnd(place,
                              builder.getInt64(layout.getTypeAllocSize(place->getAllocatedType())));
  }
  if (!old.getType()->isVoidTy()) {
    value->takeName(&old);
    old.replaceAllUsesWith(value);
  }
  old.eraseFromParent();
}

/// @brief Tells whether the rule leaves a function alone.
/// @param function The function, or null when a call does not name one.
/// @return `true` for C functions and for what LLVM itself knows.
bool has_own_rules(const llvm::Function* function) {
  return function != nullptr && (function->isIntrinsic() || function->hasFnAttribute(kCFunction));
}

/// @brief Lists the calls whose signature the rule covers.
/// @param module The module.
/// @return Every call but those of C functions, of LLVM's intrinsics and of assembly.
std::vector<llvm::CallInst*> covered_calls(llvm::Module& module) {
  std::vector<llvm::CallInst*> calls;
  for (llvm::Function& function : module) {
    for (llvm::Instruction& each : llvm::instructions(function)) {
      auto* call = llvm::dyn_cast<llvm::CallInst>(&each);
      if (call != nullptr && !call->isInlineAsm() && !has_own_rules(call->getCalledFunction()))
        calls.push_back(call);
    }
  }
  return calls;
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

void mark_as_c_function(llvm::Function& function) {
  function.addFnAttr(kCFunction);
}

void pass_wide_vectors_in_memory(llvm::Module& module, unsigned baseline_bits) {
  // Calls first: afterwards a call to a changed function names a type that is not its own, and
  // LLVM no longer says which function it calls.
  for (llvm::CallInst* call : covered_calls(module)) {
    if (const auto changed = in_memory(*call->getFunctionType(), baseline_bits))
      change_call(*call, *changed);
  }
  for (llvm::Function& function : llvm::make_early_inc_range(module)) {
    if (has_own_rules(&function))
      continue;
    if (const auto changed = in_memory(*function.getFunctionType(), baseline_bits))
      change_function(function, *changed);
  }
}

std::optional<std::string> find_wide_vector_in_signature(const llvm::Module& module,
                                                         unsigned baseline_bits) {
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
