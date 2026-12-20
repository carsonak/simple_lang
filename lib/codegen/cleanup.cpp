/// @file
/// @brief Ownership of locals, destructors, and what runs when a scope ends.

#include "ir_emitter_impl.hpp"

#include "slang/hir/drop_info.hpp"
#include "slang/support/format.hpp"

#include <llvm/IR/BasicBlock.h>
#include <llvm/IR/Constants.h>
#include <llvm/IR/Function.h>
#include <llvm/IR/Instructions.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>
#include "slang/hir/items.hpp"

namespace slang::codegen {

using namespace slang::hir;

llvm::Value* IrEmitter::local_ptr(LocalId id)
{
    if (alias_slots_[id] != nullptr)
        return builder_.CreateLoad(ptr_ty_, alias_slots_[id]);
    return local_slots_[id];
}

void IrEmitter::alias_local(LocalId id, llvm::Value* ptr)
{
    if (alias_slots_[id] == nullptr)
        alias_slots_[id] = create_entry_alloca(ptr_ty_, "alias");
    builder_.CreateStore(ptr, alias_slots_[id]);
}

llvm::AllocaInst* IrEmitter::create_flag()
{
    llvm::IRBuilder<> tmp(&cur_llvm_fn_->getEntryBlock(),
                          cur_llvm_fn_->getEntryBlock().begin());
    auto* flag = tmp.CreateAlloca(i1_ty_, nullptr, "owned");
    tmp.CreateStore(llvm::ConstantInt::getFalse(ctx_), flag);
    return flag;
}

void IrEmitter::set_flag(llvm::AllocaInst* flag, bool value)
{
    if (flag != nullptr)
        builder_.CreateStore(value ? llvm::ConstantInt::getTrue(ctx_)
                                   : llvm::ConstantInt::getFalse(ctx_),
                             flag);
}

void IrEmitter::push_drop(TypeId type, llvm::Value* ptr, llvm::AllocaInst* flag,
                          bool is_temporary)
{
    cleanups_.push_back(Cleanup{.kind = Cleanup::Kind::Drop,
                                .is_temporary = is_temporary,
                                .type = type,
                                .ptr = ptr,
                                .flag = flag});
}

void IrEmitter::own_local(LocalId id, llvm::Value* is_present)
{
    const HirLocal& loc = cur_hir_fn_->locals[id];
    if (!loc.needs_drop)
        return;
    if (local_flags_[id] == nullptr)
        local_flags_[id] = create_flag();
    if (is_present != nullptr)
        builder_.CreateStore(is_present, local_flags_[id]);
    else
        set_flag(local_flags_[id], true);
    push_drop(loc.type, local_slots_[id], local_flags_[id]);
}

void IrEmitter::bind_borrowed(LocalId id, llvm::Value* ptr, llvm::Align align)
{
    const HirLocal& loc = cur_hir_fn_->locals[id];
    llvm::Type* ty = lower_type(loc.type);
    if (ty->isVoidTy())
        return;
    if (!loc.needs_drop && type_needs_drop(hir_, loc.type)) {
        alias_local(id, ptr);
        return;
    }
    llvm::Value* val = builder_.CreateAlignedLoad(ty, ptr, align);
    if (loc.needs_drop)
        val = emit_clone(val, loc.type);
    builder_.CreateStore(val, local_slots_[id]);
    own_local(id);
}

void IrEmitter::emit_handle_call(std::string_view fn, llvm::Value* val,
                                 TypeId type)
{
    std::vector<llvm::Value*> args{val};
    const auto& kind = hir_.types.get(type).kind;
    if (std::holds_alternative<FunctionType>(kind))
        args = {builder_.CreateExtractValue(val, 1)};
    else if (std::holds_alternative<AnyType>(kind))
        args = {builder_.CreateExtractValue(val, 0),
                builder_.CreateExtractValue(val, 1)};
    const std::vector<llvm::Type*> params(args.size(), ptr_ty_);
    builder_.CreateCall(rt_fn(fn, void_ty_, params), args);
}

llvm::Value* IrEmitter::emit_clone(llvm::Value* val, TypeId type)
{
    const std::string_view fn = handle_clone_fn(hir_.types, type);
    if (fn.ends_with("_retain")) {
        emit_handle_call(fn, val, type);
        return val;
    }
    return builder_.CreateCall(rt_fn(fn, ptr_ty_, {ptr_ty_}), {val});
}

void IrEmitter::emit_drop_at(llvm::Value* ptr, TypeId type, llvm::Value* region)
{
    if (!type_needs_drop(hir_, type))
        return;
    if (const auto fn = handle_drop_fn(hir_.types, type); !fn.empty()) {
        emit_handle_call(fn, builder_.CreateLoad(lower_type(type), ptr),
                         type);
        return;
    }
    builder_.CreateCall(drop_glue(type), {ptr, region});
}

llvm::Function* IrEmitter::region_dtor(TypeId type)
{
    const std::string name = support::format("__slang_region_dtor_{}", type);
    if (llvm::Function* fn = mod_.getFunction(name))
        return fn;
    return emit_helper_fn(name, void_ty_, {ptr_ty_},
                          [&](llvm::Function* fn) {
                              emit_drop_at(
                                  fn->getArg(0), type,
                                  llvm::ConstantPointerNull::get(ptr_ty_));
                              builder_.CreateRetVoid();
                          });
}

llvm::Function* IrEmitter::drop_glue(TypeId type)
{
    if (const auto it = drop_glue_.find(type); it != drop_glue_.end())
        return it->second;
    return emit_helper_fn(
        support::format("__slang_drop_glue_{}", type), void_ty_,
        {ptr_ty_, ptr_ty_}, [&](llvm::Function* fn) {
            // Registered first: a destructor may reach its own type again.
            drop_glue_[type] = fn;
            emit_drop_members(type, fn->getArg(0), fn->getArg(1));
            builder_.CreateRetVoid();
        });
}

void IrEmitter::emit_drop_members(TypeId type, llvm::Value* ptr,
                                  llvm::Value* region)
{
    const auto& kind = hir_.types.get(type).kind;
    if (const auto* st = std::get_if<StructType>(&kind)) {
        const auto& hs = hir_.structs[st->struct_id];
        if (hs.implements_drop) {
            const auto it = fn_map_.find(hs.drop_fn_name);
            if (it == fn_map_.end()) {
                report_internal_error(
                    support::format("internal error: destructor '{}' was not lowered",
                                hs.drop_fn_name));
                return;
            }
            std::vector<llvm::Value*> args{ptr};
            if (fn_meta_.at(hs.drop_fn_name)->allocates)
                args.push_back(region);
            builder_.CreateCall(it->second, args);
        }
        for (unsigned i = 0; i < hs.fields.size(); ++i) {
            if (type_needs_drop(hir_, hs.fields[i].type)) {
                emit_drop_at(builder_.CreateStructGEP(
                                 struct_types_[st->struct_id], ptr,
                                 member_slot(type, i)),
                             hs.fields[i].type, region);
            }
        }
    } else if (const auto* tt = std::get_if<TupleType>(&kind)) {
        for (unsigned i = 0; i < tt->elems.size(); ++i) {
            if (type_needs_drop(hir_, tt->elems[i])) {
                emit_drop_at(
                    builder_.CreateStructGEP(lower_type(type), ptr, i),
                    tt->elems[i], region);
            }
        }
    } else if (const auto* at = std::get_if<ArrayType>(&kind)) {
        emit_drop_array(*at, ptr, region);
    } else if (const auto* et = std::get_if<EnumType>(&kind)) {
        const auto& variants = hir_.enums[et->enum_id].variants;
        emit_drop_variants(
            ptr, lower_type(type), variants.size(), [&](std::size_t v) {
                const auto& payload = variants[v].payload;
                for (std::uint32_t i = 0; i < payload.size(); ++i) {
                    if (type_needs_drop(hir_, payload[i])) {
                        emit_drop_at(
                            enum_payload_ptr(ptr, et->enum_id,
                                             static_cast<std::uint32_t>(v),
                                             i),
                            payload[i], region);
                    }
                }
            });
    } else if (const auto* ut = std::get_if<UnionType>(&kind)) {
        emit_drop_variants(
            ptr, lower_type(type), ut->members.size(), [&](std::size_t m) {
                emit_drop_at(
                    builder_.CreateStructGEP(lower_type(type), ptr, 1),
                    ut->members[m], region);
            });
    }
}

void IrEmitter::emit_drop_array(const ArrayType& at, llvm::Value* ptr,
                                llvm::Value* region)
{
    llvm::AllocaInst* idx = create_entry_alloca(i64_ty_, "i");
    builder_.CreateStore(llvm::ConstantInt::get(i64_ty_, 0), idx);
    auto* head = llvm::BasicBlock::Create(ctx_, "arr.hdr", cur_llvm_fn_);
    auto* body = llvm::BasicBlock::Create(ctx_, "arr.body", cur_llvm_fn_);
    auto* done = llvm::BasicBlock::Create(ctx_, "arr.end", cur_llvm_fn_);
    builder_.CreateBr(head);
    builder_.SetInsertPoint(head);
    llvm::Value* i = builder_.CreateLoad(i64_ty_, idx);
    builder_.CreateCondBr(
        builder_.CreateICmpULT(i, llvm::ConstantInt::get(i64_ty_, at.length)),
        body, done);
    builder_.SetInsertPoint(body);
    emit_drop_at(builder_.CreateGEP(storage_type(at.elem), ptr, {i}), at.elem,
                 region);
    builder_.CreateStore(
        builder_.CreateAdd(i, llvm::ConstantInt::get(i64_ty_, 1)), idx);
    builder_.CreateBr(head);
    builder_.SetInsertPoint(done);
}

void IrEmitter::emit_cleanup(const Cleanup& c)
{
    switch (c.kind) {
    case Cleanup::Kind::RestoreRegion:
        builder_.CreateStore(builder_.CreateLoad(ptr_ty_, c.ptr),
                             active_region_slot_);
        return;
    case Cleanup::Kind::ResetRegion:
        builder_.CreateCall(rt_fn("slang_rt_region_reset", void_ty_, {ptr_ty_}),
                            {builder_.CreateLoad(ptr_ty_, c.ptr)});
        return;
    case Cleanup::Kind::Finally: {
        // The block sees only the control targets outside its loop.
        const auto saved = control_stack_;
        control_stack_.erase(control_stack_.begin() +
                                 static_cast<std::ptrdiff_t>(c.control_depth),
                             control_stack_.end());
        emit_block(*c.loop->finally_block);
        control_stack_ = saved;
        return;
    }
    case Cleanup::Kind::Drop: {
        llvm::BasicBlock* done = nullptr;
        if (c.flag != nullptr) {
            auto* drop_bb =
                llvm::BasicBlock::Create(ctx_, "drop", cur_llvm_fn_);
            done = llvm::BasicBlock::Create(ctx_, "drop.end", cur_llvm_fn_);
            builder_.CreateCondBr(builder_.CreateLoad(i1_ty_, c.flag),
                                  drop_bb, done);
            builder_.SetInsertPoint(drop_bb);
            set_flag(c.flag, false);
        }
        emit_drop_at(c.ptr, c.type,
                     builder_.CreateLoad(ptr_ty_, active_region_slot_));
        if (done != nullptr) {
            builder_.CreateBr(done);
            builder_.SetInsertPoint(done);
        }
        return;
    }
    }
}

void IrEmitter::emit_cleanups_for_jump(std::size_t depth)
{
    const auto saved = cleanups_;
    while (cleanups_.size() > depth && !is_terminated()) {
        const Cleanup c = cleanups_.back();
        cleanups_.pop_back();
        emit_cleanup(c);
    }
    cleanups_ = saved;
}

void IrEmitter::pop_cleanups(std::size_t depth)
{
    emit_cleanups_for_jump(depth);
    cleanups_.resize(depth);
}

void IrEmitter::end_statement(std::size_t depth)
{
    for (std::size_t i = cleanups_.size(); i > depth; --i) {
        if (!cleanups_[i - 1].is_temporary)
            continue;
        if (!is_terminated())
            emit_cleanup(Cleanup(cleanups_[i - 1]));
        cleanups_.erase(cleanups_.begin() + static_cast<std::ptrdiff_t>(i - 1));
    }
}

std::pair<llvm::AllocaInst*, llvm::AllocaInst*>
IrEmitter::hold_temporary(llvm::Value* val, TypeId type, bool is_temporary)
{
    llvm::AllocaInst* slot = spill(val, "tmp");
    llvm::AllocaInst* flag = create_flag();
    set_flag(flag, true);
    push_drop(type, slot, flag, is_temporary);
    return {slot, flag};
}

} // namespace slang::codegen
