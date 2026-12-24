/// @file
/// @brief What the compiler tells LLVM about the functions of the runtime.

#include "runtime_attributes.hpp"

#include "c_integers.hpp"
#include "runtime_functions.hpp"

#include "slang/codegen/target_cpu.hpp"

#include <llvm/IR/Attributes.h>
#include <llvm/IR/Function.h>
#include <llvm/TargetParser/Triple.h>

#include <string_view>

namespace slang::codegen {

void apply_runtime_attributes(llvm::Function& fn) {
  const llvm::StringRef name = fn.getName();
  if (!name.starts_with("slang_rt_"))
    return;
  fn.addFnAttr(llvm::Attribute::NoUnwind);
  if (name == "slang_rt_panic" || name == "slang_rt_fmt_panic" ||
      name == "slang_rt_trap_stale_ref") {
    fn.addFnAttr(llvm::Attribute::NoReturn);
    fn.addFnAttr(llvm::Attribute::Cold);
  }

  const RuntimeFunction* const function = find_runtime_function(name);
  if (function == nullptr)
    return;
  const llvm::Triple triple(target_triple());
  const auto extension = [&](AbiType type, const llvm::Type* llvm_type) {
    return c_extension(triple, llvm_type, type == AbiType::Int32);
  };
  for (unsigned i = 0; i < function->params.size(); ++i) {
    const auto kind = extension(function->params[i], fn.getArg(i)->getType());
    if (kind != llvm::Attribute::None)
      fn.addParamAttr(i, kind);
  }
  const auto kind = extension(function->result, fn.getReturnType());
  if (kind != llvm::Attribute::None)
    fn.addRetAttr(kind);
}

} // namespace slang::codegen
