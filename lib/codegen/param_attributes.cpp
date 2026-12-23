/// @file
/// @brief Implementation of the pointer parameter attributes.

#include "param_attributes.hpp"

#include "alignment.hpp"

#include "slang/hir/module.hpp"

#include <llvm/IR/Attributes.h>
#include <llvm/IR/DataLayout.h>
#include <llvm/IR/Module.h>

#include <set>
#include <variant>
#include <vector>

namespace slang::codegen {

namespace {

/// @brief Tells whether a value of @p id may be changed through a `*T`, because a cell lies in it
///        (not behind another pointer).
/// @param hir The module.
/// @param id The type.
/// @return True when a part is a `@[cell]` struct, or may be one.
bool holds_cell(const hir::HirModule& hir, hir::TypeId id) {
  std::vector<hir::TypeId> parts{id};
  std::set<hir::TypeId> seen;
  while (!parts.empty()) {
    const hir::TypeId part = parts.back();
    parts.pop_back();
    if (part == hir::kInvalidTypeId || !seen.insert(part).second)
      continue;
    const auto& kind = hir.types.get(part).kind;
    if (const auto* st = std::get_if<hir::StructType>(&kind)) {
      const auto& hs = hir.structs[st->struct_id];
      if (hs.is_cell)
        return true;
      // Type arguments too, as the borrow checker does: a struct may keep its `T` behind a RawPtr
      // where the fields do not show it.
      parts.insert(parts.end(), hs.type_args.begin(), hs.type_args.end());
      for (const auto& f : hs.fields)
        parts.push_back(f.type);
    } else if (const auto* et = std::get_if<hir::EnumType>(&kind)) {
      for (const auto& v : hir.enums[et->enum_id].variants)
        parts.insert(parts.end(), v.payload.begin(), v.payload.end());
    } else if (const auto* tuple = std::get_if<hir::TupleType>(&kind)) {
      parts.insert(parts.end(), tuple->elems.begin(), tuple->elems.end());
    } else if (const auto* sum = std::get_if<hir::UnionType>(&kind)) {
      parts.insert(parts.end(), sum->members.begin(), sum->members.end());
    } else if (const auto* array = std::get_if<hir::ArrayType>(&kind)) {
      parts.push_back(array->elem);
    } else if (std::holds_alternative<hir::AnyType>(kind) ||
               std::holds_alternative<hir::TypeParamType>(kind)) {
      return true; // What is inside is not known here.
    }
  }
  return false;
}

} // namespace

void add_param_attributes(llvm::Function& lfn, const hir::HirFunction& fn,
                          const hir::HirModule& hir,
                          const std::function<llvm::Type*(hir::TypeId)>& lower) {
  if (fn.is_extern || fn.is_suspending)
    return;
  const llvm::DataLayout& layout = lfn.getParent()->getDataLayout();
  for (unsigned i = 0; i < fn.params.size() && i < lfn.arg_size(); ++i) {
    const hir::TypeId type = fn.locals[fn.params[i]].type;
    const auto* ptr = std::get_if<hir::PointerType>(&hir.types.get(type).kind);
    if (ptr == nullptr || ptr->is_region_fat || !lfn.getArg(i)->getType()->isPointerTy())
      continue;
    llvm::Type* target = lower(ptr->pointee);
    if (target == nullptr || !target->isSized())
      continue;
    const std::uint64_t size = layout.getTypeAllocSize(target).getFixedValue();
    if (size == 0)
      continue;
    lfn.addParamAttr(i, llvm::Attribute::NonNull);
    lfn.addParamAttr(i, llvm::Attribute::NoUndef);
    lfn.addDereferenceableParamAttr(i, size);
    lfn.addParamAttr(
        i, llvm::Attribute::getWithAlignment(lfn.getContext(), storage_alignment(layout, target)));
    if (ptr->is_mut) {
      lfn.addParamAttr(i, llvm::Attribute::NoAlias);
    } else if (!holds_cell(hir, ptr->pointee)) {
      lfn.addParamAttr(i, llvm::Attribute::NoAlias);
      lfn.addParamAttr(i, llvm::Attribute::ReadOnly);
    }
  }
}

void add_c_extensions(llvm::Function& lfn, const hir::HirFunction& fn,
                      const std::function<bool(hir::TypeId)>& is_signed) {
  const auto extension = [&](hir::TypeId type) {
    return is_signed(type) ? llvm::Attribute::SExt : llvm::Attribute::ZExt;
  };
  const auto is_small = [](const llvm::Type* type) {
    return type->isIntegerTy() && type->getIntegerBitWidth() < 32;
  };
  for (unsigned i = 0; i < fn.params.size(); ++i) {
    if (is_small(lfn.getArg(i)->getType()))
      lfn.addParamAttr(i, extension(fn.locals[fn.params[i]].type));
  }
  if (is_small(lfn.getReturnType()))
    lfn.addRetAttr(extension(fn.ret_type));
}

} // namespace slang::codegen
