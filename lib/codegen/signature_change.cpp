/// @file
/// @brief Implementation of the change of signatures.

#include "signature_change.hpp"

#include <llvm/ADT/STLExtras.h>
#include <llvm/IR/BasicBlock.h>
#include <llvm/IR/DataLayout.h>
#include <llvm/IR/Function.h>
#include <llvm/IR/IRBuilder.h>
#include <llvm/IR/InstIterator.h>
#include <llvm/IR/Instructions.h>
#include <llvm/Support/Casting.h>

#include <algorithm>
#include <cassert>
#include <vector>

namespace slang::codegen {
namespace {

using Way = PassedValue::Way;

constexpr std::uint64_t kPieceBytes = 8;

/// @brief What becomes of the parameters, in their new order.
struct NewParameters {
  llvm::SmallVector<llvm::Type*, 8> types;             ///< their types
  llvm::SmallVector<llvm::AttributeSet, 8> attributes; ///< what is known about each
  llvm::SmallVector<unsigned, 8> first;                ///< the first new one for each old one
  unsigned result_address = 0; ///< which one is the address for the result, if there is one
};

/// @brief Lists the new parameters.
/// @param changed The signature.
/// @param before The attributes of the old parameters.
/// @param context Owner of the types.
/// @return The list.
NewParameters new_parameters(const ChangedSignature& changed, const llvm::AttributeList& before,
                             llvm::LLVMContext& context) {
  NewParameters made;
  const auto add = [&](llvm::Type* type, llvm::AttributeSet attributes) {
    made.types.push_back(type);
    made.attributes.push_back(attributes);
  };
  const auto add_result = [&] {
    made.result_address = static_cast<unsigned>(made.types.size());
    add(llvm::PointerType::getUnqual(context), changed.result.attributes);
  };
  const bool has_result_address = changed.result.way == Way::InMemory;
  if (has_result_address && changed.is_result_first)
    add_result();
  for (const auto [index, param] : llvm::enumerate(changed.params)) {
    made.first.push_back(static_cast<unsigned>(made.types.size()));
    switch (param.way) {
    case Way::AsItIs:
      add(param.type, before.getParamAttrs(static_cast<unsigned>(index)));
      break;
    case Way::InMemory:
      add(llvm::PointerType::getUnqual(context), param.attributes);
      break;
    case Way::InRegisters:
      for (llvm::Type* piece : param.pieces)
        add(piece, param.attributes);
      break;
    }
  }
  if (has_result_address && !changed.is_result_first)
    add_result();
  return made;
}

/// @brief Returns the type that a function gives back after the change.
/// @param result The result.
/// @return The type of the value, of its pieces, or `void`.
llvm::Type* new_result_type(const PassedValue& result) {
  switch (result.way) {
  case Way::AsItIs:
    return result.type;
  case Way::InMemory:
    return llvm::Type::getVoidTy(result.type->getContext());
  case Way::InRegisters:
    break;
  }
  return result.pieces.size() == 1
             ? result.pieces.front()
             : llvm::StructType::get(result.type->getContext(), result.pieces);
}

/// @brief Moves the attributes of a function or a call to its new signature.
/// @param before The attributes.
/// @param changed The signature.
/// @param made Its new parameters.
/// @return Those of the parts that stay, and those of the addresses.
llvm::AttributeList new_attributes(const llvm::AttributeList& before,
                                   const ChangedSignature& changed, const NewParameters& made) {
  return llvm::AttributeList::get(changed.result.type->getContext(), before.getFnAttrs(),
                                  changed.result.way == Way::AsItIs ? before.getRetAttrs()
                                                                    : llvm::AttributeSet(),
                                  made.attributes);
}

/// @brief Returns the place behind the variables at the start of a function.
/// @param function A function with a body.
/// @return Where values that the whole body may use can be made.
llvm::BasicBlock::iterator behind_variables(llvm::Function& function) {
  return std::ranges::find_if_not(function.getEntryBlock(), [](const llvm::Instruction& each) {
    return llvm::isa<llvm::AllocaInst>(each);
  });
}

/// @brief Lets the body of a function find its arguments, and leave its result, in their new
/// places.
/// @param old The function before, whose arguments the body still uses.
/// @param function The function with the body.
/// @param changed The signature.
/// @param made Its new parameters.
void change_body(llvm::Function& old, llvm::Function& function, const ChangedSignature& changed,
                 const NewParameters& made) {
  const llvm::DataLayout& layout = function.getParent()->getDataLayout();
  llvm::IRBuilder<> builder(function.getContext());
  builder.SetInsertPoint(&function.getEntryBlock(), behind_variables(function));
  for (llvm::Argument& before : old.args()) {
    const PassedValue& param = changed.params[before.getArgNo()];
    assert(param.way != Way::InRegisters && "only functions without a body take pieces");
    llvm::Value* value = function.getArg(made.first[before.getArgNo()]);
    if (param.way == Way::InMemory)
      value = builder.CreateAlignedLoad(param.type, value, layout.getABITypeAlign(param.type));
    before.replaceAllUsesWith(value);
  }
  assert(changed.result.way != Way::InRegisters && "only functions without a body give pieces");
  if (changed.result.way != Way::InMemory)
    return;
  llvm::Argument* place = function.getArg(made.result_address);
  place->setName("result");
  for (llvm::BasicBlock& block : function) {
    auto* leaves = llvm::dyn_cast<llvm::ReturnInst>(block.getTerminator());
    if (leaves == nullptr)
      continue;
    builder.SetInsertPoint(leaves);
    builder.CreateAlignedStore(leaves->getReturnValue(), place,
                               layout.getABITypeAlign(changed.result.type));
    builder.CreateRetVoid();
    leaves->eraseFromParent();
  }
}

/// @brief Gives a function its new signature.
/// @param old The function; it is gone afterwards.
/// @param changed The signature.
void change_function(llvm::Function& old, const ChangedSignature& changed) {
  const NewParameters made = new_parameters(changed, old.getAttributes(), old.getContext());
  auto* type = llvm::FunctionType::get(new_result_type(changed.result), made.types, old.isVarArg());
  auto* function = llvm::Function::Create(type, old.getLinkage(), old.getAddressSpace());
  function->copyAttributesFrom(&old);
  function->setAttributes(new_attributes(old.getAttributes(), changed, made));
  function->setComdat(old.getComdat());
  function->copyMetadata(&old, 0);
  old.getParent()->getFunctionList().insert(old.getIterator(), function);
  function->takeName(&old);
  for (llvm::Argument& before : old.args()) {
    if (made.first[before.getArgNo()] < function->arg_size())
      function->getArg(made.first[before.getArgNo()])->takeName(&before);
  }
  if (!old.isDeclaration()) {
    function->splice(function->begin(), &old);
    change_body(old, *function, changed, made);
  }
  old.replaceAllUsesWith(function);
  old.eraseFromParent();
}

/// @brief Returns the type of a function that names every argument of a call as a parameter, also
///        those for a `...`.
/// @param call The call.
/// @return The type, from which the way of each argument follows.
llvm::FunctionType& type_of_arguments(const llvm::CallInst& call) {
  llvm::FunctionType& type = *call.getFunctionType();
  if (!type.isVarArg())
    return type;
  llvm::SmallVector<llvm::Type*, 8> types;
  for (const llvm::Use& arg : call.args())
    types.push_back(arg->getType());
  return *llvm::FunctionType::get(type.getReturnType(), types, false);
}

/// @brief Makes the arguments and takes the result of one call.
class CallChange {
public:
  /// @brief Prepares the change.
  /// @param call The call.
  /// @param changed Its signature after the change.
  CallChange(llvm::CallInst& call, const ChangedSignature& changed)
      : old_(call), changed_(changed), layout_(call.getModule()->getDataLayout()), builder_(&call) {
  }

  /// @brief Puts the new call in place of the old one, which is gone afterwards.
  void run() {
    const NewParameters made = new_parameters(changed_, old_.getAttributes(), old_.getContext());
    llvm::AllocaInst* result = nullptr;
    if (changed_.result.way == Way::InMemory)
      result = borrow_place(changed_.result.type, "result.place");
    if (result != nullptr && changed_.is_result_first)
      args_.push_back(result);
    for (const auto [index, value] : llvm::enumerate(old_.args())) {
      add_argument(value, changed_.params[index]);
    }
    if (result != nullptr && !changed_.is_result_first)
      args_.push_back(result);

    llvm::SmallVector<llvm::OperandBundleDef, 1> bundles;
    old_.getOperandBundlesAsDefs(bundles);
    // The type of a function with `...` ends before the first argument for that
    const unsigned declared = old_.getFunctionType()->getNumParams();
    llvm::ArrayRef<llvm::Type*> types = made.types;
    if (declared < made.first.size()) {
      assert((result == nullptr || changed_.is_result_first) && "no result behind the '...'");
      types = types.take_front(made.first[declared]);
    }
    auto* type = llvm::FunctionType::get(new_result_type(changed_.result), types,
                                         old_.getFunctionType()->isVarArg());
    llvm::CallInst* call = builder_.CreateCall(type, old_.getCalledOperand(), args_, bundles);
    call->setCallingConv(old_.getCallingConv());
    call->setAttributes(new_attributes(old_.getAttributes(), changed_, made));
    call->copyMetadata(old_);

    llvm::Value* value = call;
    if (changed_.result.way == Way::InRegisters) {
      result = borrow_place(changed_.result.type, "result.place");
      builder_.CreateStore(call, result);
    }
    if (result != nullptr)
      value = builder_.CreateLoad(changed_.result.type, result);
    for (llvm::AllocaInst* place : places_)
      builder_.CreateLifetimeEnd(place, bytes_of(*place));
    if (!old_.getType()->isVoidTy()) {
      value->takeName(&old_);
      old_.replaceAllUsesWith(value);
    }
    old_.eraseFromParent();
  }

private:
  llvm::ConstantInt* bytes_of(const llvm::AllocaInst& place) {
    return builder_.getInt64(layout_.getTypeAllocSize(place.getAllocatedType()));
  }

  /// @brief Makes a place in the caller that is in use until the call has returned.
  /// @param type Type of the value for it. Whole pieces fit too.
  /// @param name Name in the IR.
  /// @return The place, one for all turns of a loop.
  llvm::AllocaInst* borrow_place(llvm::Type* type, const llvm::Twine& name) {
    llvm::BasicBlock& entry = old_.getFunction()->getEntryBlock();
    llvm::IRBuilder<> at_start(&entry, entry.begin());
    const std::uint64_t size = layout_.getTypeAllocSize(type);
    const std::uint64_t whole = llvm::alignTo(size, kPieceBytes);
    llvm::Type* room =
        whole == size ? type : llvm::ArrayType::get(builder_.getInt64Ty(), whole / kPieceBytes);
    llvm::AllocaInst* place = at_start.CreateAlloca(room, nullptr, name);
    place->setAlignment(std::max(layout_.getPrefTypeAlign(type), llvm::Align(kPieceBytes)));
    builder_.CreateLifetimeStart(place, bytes_of(*place));
    places_.push_back(place);
    return place;
  }

  /// @brief Adds what the function gets for one argument.
  /// @param value The argument.
  /// @param param The way it goes.
  void add_argument(llvm::Value* value, const PassedValue& param) {
    if (param.way == Way::AsItIs) {
      args_.push_back(value);
      return;
    }
    llvm::AllocaInst* place = borrow_place(param.type, "arg.place");
    builder_.CreateStore(value, place);
    if (param.way == Way::InMemory) {
      args_.push_back(place);
      return;
    }
    for (const auto [index, piece] : llvm::enumerate(param.pieces)) {
      llvm::Value* at =
          builder_.CreateConstInBoundsGEP1_64(builder_.getInt8Ty(), place, index * kPieceBytes);
      args_.push_back(builder_.CreateAlignedLoad(piece, at, llvm::Align(kPieceBytes)));
    }
  }

  llvm::CallInst& old_;
  const ChangedSignature& changed_;
  const llvm::DataLayout& layout_;
  llvm::IRBuilder<> builder_;
  llvm::SmallVector<llvm::AllocaInst*, 4> places_;
  llvm::SmallVector<llvm::Value*, 8> args_;
};

} // namespace

bool ChangedSignature::changes_anything() const {
  return result.way != Way::AsItIs || std::ranges::any_of(params, [](const PassedValue& param) {
           return param.way != Way::AsItIs;
         });
}

ChangedSignature describe_signature(llvm::FunctionType& type) {
  ChangedSignature same;
  for (llvm::Type* param : type.params())
    same.params.emplace_back().type = param;
  same.result.type = type.getReturnType();
  return same;
}

void change_signatures(llvm::Module& module, CoveredFunctions is_covered, SignatureRule rule) {
  // Calls first: afterwards a call to a changed function names a type that is not its own, and
  // LLVM no longer says which function it calls.
  std::vector<llvm::CallInst*> calls;
  for (llvm::Function& function : module) {
    for (llvm::Instruction& each : llvm::instructions(function)) {
      auto* call = llvm::dyn_cast<llvm::CallInst>(&each);
      if (call == nullptr || call->isInlineAsm())
        continue;
      const llvm::Function* callee = call->getCalledFunction();
      if ((callee == nullptr || !callee->isIntrinsic()) && is_covered(callee))
        calls.push_back(call);
    }
  }
  for (llvm::CallInst* call : calls) {
    const ChangedSignature changed = rule(type_of_arguments(*call));
    if (changed.changes_anything())
      CallChange(*call, changed).run();
  }
  for (llvm::Function& function : llvm::make_early_inc_range(module)) {
    if (function.isIntrinsic() || !is_covered(&function))
      continue;
    const ChangedSignature changed = rule(*function.getFunctionType());
    if (changed.changes_anything())
      change_function(function, changed);
  }
}

} // namespace slang::codegen
