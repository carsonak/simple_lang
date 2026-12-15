/// @file
/// @brief Closures and the environments that they capture.

#include "ir_emitter_impl.hpp"

#include "slang/hir/drop_info.hpp"

#include <llvm/IR/Constants.h>
#include <llvm/IR/DerivedTypes.h>
#include <llvm/IR/Function.h>

#include <cstddef>
#include <string>
#include <vector>

namespace slang::codegen {

using namespace slang::hir;

llvm::StructType* IrEmitter::capture_env_type(const std::vector<TypeId>& types,
                                              const std::vector<bool>& is_move)
{
    std::vector<llvm::Type*> fields;
    fields.reserve(types.size());
    for (std::size_t i = 0; i < types.size(); ++i) {
        fields.push_back(is_capture_by_ref(hir_, types[i], is_move[i])
                             ? ptr_ty_
                             : storage_type(types[i]));
    }
    return llvm::StructType::get(ctx_, fields);
}

void IrEmitter::emit_capture_unpack(const HirFunction& fn)
{
    auto* env_ty =
        capture_env_type(fn.capture_unpack_types, fn.capture_is_move);
    llvm::Value* env_ptr = cur_llvm_fn_->getArg(0);
    for (std::size_t i = 0; i < fn.capture_unpack_locals.size(); ++i) {
        llvm::Value* field = builder_.CreateStructGEP(
            env_ty, env_ptr, static_cast<unsigned>(i));
        const LocalId id = fn.capture_unpack_locals[i];
        if (is_capture_by_ref(hir_, fn.capture_unpack_types[i],
                              fn.capture_is_move[i])) {
            alias_local(id, builder_.CreateLoad(ptr_ty_, field));
        } else {
            bind_borrowed(id, field,
                          mod_.getDataLayout().getABITypeAlign(
                              env_ty->getElementType(
                                  static_cast<unsigned>(i))));
        }
    }
}

llvm::Value* IrEmitter::emit_shared_new(llvm::Type* type,
                                        llvm::Function* destroy)
{
    llvm::Value* dtor = destroy;
    if (dtor == nullptr)
        dtor = llvm::ConstantPointerNull::get(ptr_ty_);
    return builder_.CreateCall(
        rt_fn("slang_rt_shared_new", ptr_ty_, {i64_ty_, ptr_ty_}),
        {llvm::ConstantInt::get(
             i64_ty_, mod_.getDataLayout().getTypeAllocSize(type)),
         dtor});
}

llvm::Function* IrEmitter::capture_env_dtor(const HirClosure& e,
                                            llvm::StructType* env_ty)
{
    const auto is_owned = [&](std::size_t i) {
        return type_needs_drop(hir_, e.capture_types[i]) &&
               !is_capture_by_ref(hir_, e.capture_types[i],
                                  e.capture_is_move[i]);
    };
    bool owns_any = false;
    for (std::size_t i = 0; i < e.capture_types.size(); ++i)
        owns_any = owns_any || is_owned(i);
    if (!owns_any)
        return nullptr;
    const std::string name = e.lifted_fn_name + ".env.drop";
    if (llvm::Function* existing = mod_.getFunction(name))
        return existing;
    return emit_helper_fn(name, void_ty_, {ptr_ty_}, [&](llvm::Function* fn) {
        for (std::size_t i = 0; i < e.capture_types.size(); ++i) {
            if (is_owned(i)) {
                emit_drop_at(
                    builder_.CreateStructGEP(env_ty, fn->getArg(0),
                                             static_cast<unsigned>(i)),
                    e.capture_types[i],
                    llvm::ConstantPointerNull::get(ptr_ty_));
            }
        }
        builder_.CreateRetVoid();
    });
}

llvm::Value* IrEmitter::emit_closure(const HirClosure& e)
{
    llvm::Value* env_ptr = llvm::ConstantPointerNull::get(ptr_ty_);
    if (!e.capture_locals.empty()) {
        auto* env_ty = capture_env_type(e.capture_types, e.capture_is_move);
        env_ptr = emit_shared_new(env_ty, capture_env_dtor(e, env_ty));
        for (std::size_t i = 0; i < e.capture_locals.size(); ++i) {
            const LocalId lid = e.capture_locals[i];
            const TypeId type = e.capture_types[i];
            llvm::Value* field = builder_.CreateStructGEP(
                env_ty, env_ptr, static_cast<unsigned>(i));
            if (is_capture_by_ref(hir_, type, e.capture_is_move[i])) {
                builder_.CreateStore(local_ptr(lid), field);
                continue;
            }
            if (lower_type(type)->isVoidTy())
                continue;
            llvm::Value* val =
                builder_.CreateLoad(local_types_[lid], local_ptr(lid));
            if (type_needs_drop(hir_, type)) {
                if (e.capture_is_move[i])
                    set_flag(local_flags_[lid], false);
                else
                    val = emit_clone(val, type);
            }
            builder_.CreateStore(val, field);
        }
    }
    llvm::Value* agg = llvm::Constant::getNullValue(closure_ty_);
    agg = builder_.CreateInsertValue(agg, fn_map_.at(e.lifted_fn_name), 0);
    return builder_.CreateInsertValue(agg, env_ptr, 1);
}

} // namespace slang::codegen
