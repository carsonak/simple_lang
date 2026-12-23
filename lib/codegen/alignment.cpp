/// @file
/// @brief Limits the alignment that compiled code expects of memory.

#include "alignment.hpp"

#include <llvm/IR/DataLayout.h>
#include <llvm/IR/InstIterator.h>
#include <llvm/IR/Instructions.h>
#include <llvm/IR/IntrinsicInst.h>
#include <llvm/IR/Module.h>

#include <algorithm>

namespace slang::codegen {

llvm::Align storage_alignment(const llvm::DataLayout& layout, llvm::Type* type) {
  return std::min(layout.getABITypeAlign(type), kMostAlignment);
}

void limit_expected_alignment(llvm::Module& module) {
  for (llvm::Function& fn : module) {
    for (llvm::Instruction& inst : llvm::instructions(fn)) {
      if (auto* load = llvm::dyn_cast<llvm::LoadInst>(&inst)) {
        load->setAlignment(std::min(load->getAlign(), kMostAlignment));
      } else if (auto* store = llvm::dyn_cast<llvm::StoreInst>(&inst)) {
        store->setAlignment(std::min(store->getAlign(), kMostAlignment));
      } else if (auto* set = llvm::dyn_cast<llvm::MemIntrinsic>(&inst)) {
        set->setDestAlignment(std::min(set->getDestAlign().valueOrOne(), kMostAlignment));
        if (auto* copy = llvm::dyn_cast<llvm::MemTransferInst>(set))
          copy->setSourceAlignment(std::min(copy->getSourceAlign().valueOrOne(), kMostAlignment));
      }
    }
  }
}

} // namespace slang::codegen
