/// @file
/// @brief Closures and the environments that they capture.

#include "cleanup.hpp"
#include "coroutine_calls.hpp"
#include "ir_emitter_impl.hpp"

#include "slang/hir/drop_info.hpp"

#include <llvm/IR/Constants.h>
#include <llvm/IR/DerivedTypes.h>
#include <llvm/IR/Function.h>

#include <algorithm>
#include <cstddef>
#include <string>
#include <vector>
#include "slang/hir/expressions.hpp"
#include "slang/hir/items.hpp"

namespace slang::codegen {

using namespace slang::hir;

void IrEmitter::emit_capture_unpack(const HirFunction& fn)
{
    std::vector<llvm::Type*> fields;
    for (const LocalId id : fn.capture_unpack_locals)
        fields.push_back(storage_type(fn.locals[id].type));
    auto* env_ty = llvm::StructType::get(ctx_, fields);
    llvm::Value* env_ptr = cur_llvm_fn_->getArg(0);
    for (std::size_t i = 0; i < fields.size(); ++i) {
        llvm::Value* field = builder_.CreateStructGEP(
            env_ty, env_ptr, static_cast<unsigned>(i));
        // A `Cell` changes although its name is `const`: name it in place.
        if (fields[i]->isAggregateType())
            CleanupEmitter(*this).alias_local(fn.capture_unpack_locals[i], field);
        else
            CleanupEmitter(*this).bind_borrowed(fn.capture_unpack_locals[i], field,
                          mod_.getDataLayout().getABITypeAlign(fields[i]));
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
    const auto is_owned = [&](const auto& capture) {
        return type_needs_drop(hir_, capture->type);
    };
    if (std::ranges::none_of(e.captures, is_owned))
        return nullptr;
    const std::string name = e.lifted_fn_name + ".env.drop";
    if (llvm::Function* existing = mod_.getFunction(name))
        return existing;
    return emit_helper_fn(name, void_ty_, {ptr_ty_}, [&](llvm::Function* fn) {
        for (std::size_t i = 0; i < e.captures.size(); ++i) {
            if (is_owned(e.captures[i])) {
                CleanupEmitter(*this).emit_drop_at(
                    builder_.CreateStructGEP(env_ty, fn->getArg(0),
                                             static_cast<unsigned>(i)),
                    e.captures[i]->type,
                    llvm::ConstantPointerNull::get(ptr_ty_));
            }
        }
        builder_.CreateRetVoid();
    });
}

llvm::Value* IrEmitter::emit_closure(const HirClosure& e)
{
    llvm::Value* env_ptr = llvm::ConstantPointerNull::get(ptr_ty_);
    if (!e.captures.empty()) {
        const auto values = emit_operands(e.captures);
        std::vector<llvm::Type*> fields;
        for (const auto& capture : e.captures)
            fields.push_back(storage_type(capture->type));
        auto* env_ty = llvm::StructType::get(ctx_, fields);
        env_ptr = emit_shared_new(env_ty, capture_env_dtor(e, env_ty));
        for (std::size_t i = 0; i < values.size(); ++i) {
            if (values[i] != nullptr)
                builder_.CreateStore(
                    values[i], builder_.CreateStructGEP(
                                   env_ty, env_ptr, static_cast<unsigned>(i)));
        }
    }
    llvm::Function* plain_fn = fn_map_.at(e.lifted_fn_name);
    const HirFunction& lifted = *fn_meta_.at(e.lifted_fn_name);
    llvm::Function* coro_fn =
        has_coro_copy(lifted) ? coro_fn_map_.at(e.lifted_fn_name) : nullptr;
    llvm::GlobalVariable* desc = CoroutineCalls(*this).fn_descriptor(
        e.lifted_fn_name, plain_fn, coro_fn, lifted.is_suspending);
    llvm::Value* agg = llvm::Constant::getNullValue(closure_ty_);
    agg = builder_.CreateInsertValue(agg, desc, 0);
    return builder_.CreateInsertValue(agg, env_ptr, 1);
}

} // namespace slang::codegen
