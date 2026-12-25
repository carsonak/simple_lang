/// @file
/// @brief Implementation of the rules for small integers in C functions.

#include "c_integers.hpp"

#include "slang/codegen/target_cpu.hpp"
#include "slang/hir/expressions.hpp"
#include "slang/hir/module.hpp"

#include <llvm/Analysis/TargetLibraryInfo.h>
#include <llvm/IR/Function.h>
#include <llvm/IR/Instructions.h>
#include <llvm/IR/Type.h>
#include <llvm/TargetParser/Triple.h>

namespace slang::codegen {

llvm::Attribute::AttrKind c_extension(const llvm::Triple& triple, const llvm::Type* type,
                                      bool is_signed) {
  if (!type->isIntegerTy() || type->getIntegerBitWidth() > 32)
    return llvm::Attribute::None;
  if (type->getIntegerBitWidth() == 32)
    return llvm::TargetLibraryInfo::getExtAttrForI32Param(triple, is_signed);
  if (triple.isAArch64() && !triple.isOSDarwin())
    return llvm::Attribute::None;
  return is_signed ? llvm::Attribute::SExt : llvm::Attribute::ZExt;
}

void add_c_extensions(llvm::Function& lfn, const hir::HirFunction& fn,
                      const std::function<bool(hir::TypeId)>& is_signed) {
  const llvm::Triple triple(target_triple());
  for (unsigned i = 0; i < fn.params.size(); ++i) {
    const auto extension =
        c_extension(triple, lfn.getArg(i)->getType(), is_signed(fn.locals[fn.params[i]].type));
    if (extension != llvm::Attribute::None)
      lfn.addParamAttr(i, extension);
  }
  const auto extension = c_extension(triple, lfn.getReturnType(), is_signed(fn.ret_type));
  if (extension != llvm::Attribute::None)
    lfn.addRetAttr(extension);
}

void add_c_extensions(llvm::CallInst& made, const hir::HirCall& call,
                      const std::function<bool(hir::TypeId)>& is_signed) {
  if (!made.getFunctionType()->isVarArg())
    return;
  const llvm::Triple triple(target_triple());
  for (unsigned i = made.getFunctionType()->getNumParams(); i < made.arg_size(); ++i) {
    const auto extension =
        c_extension(triple, made.getArgOperand(i)->getType(), is_signed(call.args[i]->type));
    if (extension != llvm::Attribute::None)
      made.addParamAttr(i, extension);
  }
}

} // namespace slang::codegen
