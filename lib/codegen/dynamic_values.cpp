/// @file
/// @brief Values of type `Any` and of unions.

#include "cleanup.hpp"
#include "formatting.hpp"
#include "ir_emitter_impl.hpp"

#include "slang/hir/drop_info.hpp"
#include "slang/support/format.hpp"

#include <llvm/IR/Constants.h>
#include <llvm/IR/DerivedTypes.h>
#include <llvm/IR/Function.h>
#include <llvm/IR/GlobalVariable.h>
#include <llvm/IR/Instructions.h>

#include <cstdint>
#include <string>
#include <string_view>
#include "slang/hir/expressions.hpp"

namespace slang::codegen {

using namespace slang::hir;

std::uint64_t IrEmitter::fnv1a64(std::string_view s) noexcept
{
    std::uint64_t h = 14695981039346656037ULL;
    for (unsigned char c : s) {
        h ^= static_cast<std::uint64_t>(c);
        h *= 1099511628211ULL;
    }
    return h;
}

llvm::Value* IrEmitter::get_type_desc(TypeId ty)
{
    const std::string tname = hir_.types.to_string(ty);
    if (auto it = type_desc_cache_.find(tname); it != type_desc_cache_.end())
        return it->second;
    const std::uint64_t tid = fnv1a64(tname);
    llvm::Type* ll_ty = lower_type(ty);
    const auto& dl = mod_.getDataLayout();
    const std::uint64_t sz =
        ll_ty->isVoidTy() ? 0 : dl.getTypeAllocSize(ll_ty);
    const std::uint64_t align =
        ll_ty->isVoidTy() ? 1 : dl.getABITypeAlign(ll_ty).value();

    auto* desc_ty = llvm::StructType::get(
        ctx_, {i64_ty_, ptr_ty_, i64_ty_, i64_ty_, i64_ty_, ptr_ty_});
    llvm::Value* name_ptr = make_global_cstr(tname);
    auto* init = llvm::ConstantStruct::get(
        desc_ty,
        {llvm::ConstantInt::get(i64_ty_, tid),
         llvm::cast<llvm::Constant>(name_ptr),
         llvm::ConstantInt::get(i64_ty_, sz),
         llvm::ConstantInt::get(i64_ty_, align),
         llvm::ConstantInt::get(i64_ty_, is_boxed_in_any(ty) ? 1 : 0),
         Formatting(*this).any_formatter(ty)});
    auto* gv = new llvm::GlobalVariable(
        mod_, desc_ty, true, llvm::GlobalValue::InternalLinkage, init,
        support::format("__slang_td_{:016x}", tid));
    type_desc_cache_[tname] = gv;
    return gv;
}

bool IrEmitter::is_boxed_in_any(TypeId id)
{
    llvm::Type* ty = lower_type(id);
    return type_needs_drop(hir_, id) ||
           (!ty->isVoidTy() &&
            mod_.getDataLayout().getTypeAllocSize(ty) > 8);
}

llvm::Value* IrEmitter::emit_box_any(const HirBoxAny& box)
{
    llvm::Value* val = emit_expr(box.value.get());
    llvm::Value* desc = get_type_desc(box.source_type);
    llvm::Value* data_ptr = nullptr;
    if (is_boxed_in_any(box.source_type)) {
        llvm::Function* destroy = nullptr;
        if (type_needs_drop(hir_, box.source_type)) {
            const std::string name =
                support::format("__slang_any_drop {}",
                                hir_.types.to_string(box.source_type));
            destroy = mod_.getFunction(name);
            if (destroy == nullptr) {
                destroy = emit_helper_fn(
                    name, void_ty_, {ptr_ty_}, [&](llvm::Function* fn) {
                        CleanupEmitter(*this).emit_drop_at(fn->getArg(0), box.source_type,
                                     llvm::ConstantPointerNull::get(ptr_ty_));
                        builder_.CreateRetVoid();
                    });
            }
        }
        data_ptr = emit_shared_new(val->getType(), destroy);
        builder_.CreateStore(val, data_ptr);
    } else {
        llvm::AllocaInst* tmp = create_entry_alloca(i64_ty_, "any.inline");
        builder_.CreateStore(llvm::ConstantInt::get(i64_ty_, 0), tmp);
        builder_.CreateStore(val, tmp);
        data_ptr = builder_.CreateIntToPtr(
            builder_.CreateLoad(i64_ty_, tmp), ptr_ty_);
    }
    llvm::Value* agg = llvm::UndefValue::get(any_ty_);
    agg = builder_.CreateInsertValue(agg, desc, 0);
    agg = builder_.CreateInsertValue(agg, data_ptr, 1);
    return agg;
}

llvm::Value* IrEmitter::emit_union_wrap(const HirUnionWrap& uw, TypeId union_ty)
{
    llvm::Value* payload = emit_expr(uw.value.get());
    llvm::Type* u_ll = lower_type(union_ty);
    llvm::AllocaInst* slot = create_entry_alloca(u_ll, "union.wrap");
    llvm::Value* tag_ptr = builder_.CreateStructGEP(u_ll, slot, 0);
    builder_.CreateStore(llvm::ConstantInt::get(i32_ty_, uw.member_index),
                         tag_ptr);
    llvm::Value* pay_ptr = builder_.CreateStructGEP(u_ll, slot, 1);
    builder_.CreateAlignedStore(payload, pay_ptr, llvm::Align(8));
    return builder_.CreateLoad(u_ll, slot);
}

} // namespace slang::codegen
