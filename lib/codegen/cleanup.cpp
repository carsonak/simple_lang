/// @file
/// @brief Ownership of locals, destructors, and what runs when a scope ends.

#include "cleanup.hpp"
#include "coroutine_calls.hpp"
#include "task_emitter.hpp"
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

llvm::Value* CleanupEmitter::local_ptr(LocalId id)
{
    if (e_.alias_slots_[id] != nullptr)
        return e_.builder_.CreateLoad(e_.ptr_ty_, e_.alias_slots_[id]);
    return e_.local_slots_[id];
}

void CleanupEmitter::alias_local(LocalId id, llvm::Value* ptr)
{
    if (e_.alias_slots_[id] == nullptr)
        e_.alias_slots_[id] = e_.create_entry_alloca(e_.ptr_ty_, "alias");
    e_.builder_.CreateStore(ptr, e_.alias_slots_[id]);
}

llvm::AllocaInst* CleanupEmitter::create_flag()
{
    llvm::IRBuilder<> tmp(&e_.cur_llvm_fn_->getEntryBlock(),
                          e_.cur_llvm_fn_->getEntryBlock().begin());
    auto* flag = tmp.CreateAlloca(e_.i1_ty_, nullptr, "owned");
    // What a coroutine stores before its frame exists does not reach the frame.
    if (e_.in_coro_ && e_.coro_handle_ != nullptr)
        tmp.SetInsertPoint(llvm::cast<llvm::Instruction>(e_.coro_handle_)->getNextNode());
    tmp.CreateStore(llvm::ConstantInt::getFalse(e_.ctx_), flag);
    return flag;
}

void CleanupEmitter::set_flag(llvm::AllocaInst* flag, bool value)
{
    if (flag != nullptr)
        e_.builder_.CreateStore(value ? llvm::ConstantInt::getTrue(e_.ctx_)
                                   : llvm::ConstantInt::getFalse(e_.ctx_),
                             flag);
}

void CleanupEmitter::push_drop(TypeId type, llvm::Value* ptr, llvm::AllocaInst* flag,
                          bool is_temporary)
{
    e_.cleanups_.push_back(Cleanup{.kind = Cleanup::Kind::Drop,
                                .is_temporary = is_temporary,
                                .type = type,
                                .ptr = ptr,
                                .flag = flag});
}

void CleanupEmitter::own_local(LocalId id, llvm::Value* is_present)
{
    const HirLocal& loc = e_.cur_hir_fn_->locals[id];
    if (!loc.needs_drop)
        return;
    if (e_.local_flags_[id] == nullptr)
        e_.local_flags_[id] = create_flag();
    if (is_present != nullptr)
        e_.builder_.CreateStore(is_present, e_.local_flags_[id]);
    else
        set_flag(e_.local_flags_[id], true);
    push_drop(loc.type, e_.local_slots_[id], e_.local_flags_[id]);
}

void CleanupEmitter::bind_borrowed(LocalId id, llvm::Value* ptr, llvm::Align align)
{
    const HirLocal& loc = e_.cur_hir_fn_->locals[id];
    llvm::Type* ty = e_.lower_type(loc.type);
    if (ty->isVoidTy())
        return;
    if (!loc.needs_drop && type_needs_drop(e_.hir_, loc.type)) {
        alias_local(id, ptr);
        return;
    }
    llvm::Value* val = e_.builder_.CreateAlignedLoad(ty, ptr, align);
    if (loc.needs_drop)
        val = emit_clone(val, loc.type);
    e_.builder_.CreateStore(val, e_.local_slots_[id]);
    own_local(id);
}

void CleanupEmitter::emit_handle_call(std::string_view fn, llvm::Value* val,
                                 TypeId type)
{
    std::vector<llvm::Value*> args{val};
    const auto& kind = e_.hir_.types.get(type).kind;
    if (std::holds_alternative<FunctionType>(kind))
        args = {e_.builder_.CreateExtractValue(val, 1)};
    else if (std::holds_alternative<AnyType>(kind))
        args = {e_.builder_.CreateExtractValue(val, 0),
                e_.builder_.CreateExtractValue(val, 1)};
    const std::vector<llvm::Type*> params(args.size(), e_.ptr_ty_);
    e_.builder_.CreateCall(e_.rt_fn(fn, e_.void_ty_, params), args);
}

llvm::Value* CleanupEmitter::emit_clone(llvm::Value* val, TypeId type)
{
    const std::string_view fn = handle_clone_fn(e_.hir_.types, type);
    if (fn.ends_with("_retain")) {
        emit_handle_call(fn, val, type);
        return val;
    }
    return e_.builder_.CreateCall(e_.rt_fn(fn, e_.ptr_ty_, {e_.ptr_ty_}), {val});
}

void CleanupEmitter::emit_drop_at(llvm::Value* ptr, TypeId type, llvm::Value* region)
{
    if (!type_needs_drop(e_.hir_, type))
        return;
    if (e_.in_coro_ &&
        std::holds_alternative<TaskType>(e_.hir_.types.get(type).kind)) {
        TaskEmitter(e_).emit_cancel(e_.builder_.CreateLoad(e_.lower_type(type), ptr));
        return;
    }
    const auto may_wait = [this](const std::string& name) {
        const auto found = e_.fn_meta_.find(name);
        return found != e_.fn_meta_.end() && found->second->is_suspending;
    };
    if (e_.in_coro_ && dropping_may_wait(e_.hir_, type, may_wait)) {
        const auto tell_runtime = [&](const char* what) {
            e_.builder_.CreateCall(e_.rt_fn(what, e_.void_ty_, {e_.ptr_ty_}),
                                   {e_.coro_header_});
        };
        tell_runtime("slang_rt_coro_cleanup_enter");
        emit_drop_members(type, ptr, region);
        tell_runtime("slang_rt_coro_cleanup_leave");
        return;
    }
    if (const auto fn = handle_drop_fn(e_.hir_.types, type); !fn.empty()) {
        emit_handle_call(fn, e_.builder_.CreateLoad(e_.lower_type(type), ptr),
                         type);
        return;
    }
    e_.builder_.CreateCall(drop_glue(type), {ptr, region});
}

llvm::Function* CleanupEmitter::region_dtor(TypeId type)
{
    const std::string name =
        support::format("__slang_region_dtor_{}", e_.hir_.types.to_string(type));
    if (llvm::Function* fn = e_.mod_.getFunction(name))
        return fn;
    return e_.emit_helper_fn(name, e_.void_ty_, {e_.ptr_ty_},
                          [&](llvm::Function* fn) {
                              emit_drop_at(
                                  fn->getArg(0), type,
                                  llvm::ConstantPointerNull::get(e_.ptr_ty_));
                              e_.builder_.CreateRetVoid();
                          });
}

llvm::Function* CleanupEmitter::drop_glue(TypeId type)
{
    if (const auto it = e_.drop_glue_.find(type); it != e_.drop_glue_.end())
        return it->second;
    return e_.emit_helper_fn(
        support::format("__slang_drop_glue_{}", e_.hir_.types.to_string(type)), e_.void_ty_,
        {e_.ptr_ty_, e_.ptr_ty_}, [&](llvm::Function* fn) {
            // Registered first: a destructor may reach its own type again.
            e_.drop_glue_[type] = fn;
            emit_drop_members(type, fn->getArg(0), fn->getArg(1));
            e_.builder_.CreateRetVoid();
        });
}

void CleanupEmitter::emit_drop_members(TypeId type, llvm::Value* ptr,
                                  llvm::Value* region)
{
    const auto& kind = e_.hir_.types.get(type).kind;
    if (const auto* st = std::get_if<StructType>(&kind)) {
        const auto& hs = e_.hir_.structs[st->struct_id];
        if (hs.implements_drop) {
            const auto it = e_.fn_map_.find(hs.drop_fn_name);
            if (it == e_.fn_map_.end()) {
                e_.report_internal_error(
                    support::format("internal error: destructor '{}' was not lowered",
                                hs.drop_fn_name));
                return;
            }
            std::vector<llvm::Value*> args{ptr};
            const auto* drop_meta = e_.fn_meta_.at(hs.drop_fn_name);
            if (drop_meta->allocates)
                args.push_back(region);
            if (e_.in_coro_ && drop_meta->is_suspending) {
                (void)CoroutineCalls(e_).emit_call(hs.drop_fn_name, args,
                                                   drop_meta->ret_type,
                                                   Cancel::Impossible);
            } else {
                e_.builder_.CreateCall(it->second, args);
            }
        }
        for (unsigned i = 0; i < hs.fields.size(); ++i) {
            if (type_needs_drop(e_.hir_, hs.fields[i].type)) {
                emit_drop_at(e_.builder_.CreateStructGEP(
                                 e_.struct_types_[st->struct_id], ptr,
                                 e_.member_slot(type, i)),
                             hs.fields[i].type, region);
            }
        }
    } else if (const auto* tt = std::get_if<TupleType>(&kind)) {
        for (unsigned i = 0; i < tt->elems.size(); ++i) {
            if (type_needs_drop(e_.hir_, tt->elems[i])) {
                emit_drop_at(
                    e_.builder_.CreateStructGEP(e_.lower_type(type), ptr, i),
                    tt->elems[i], region);
            }
        }
    } else if (const auto* at = std::get_if<ArrayType>(&kind)) {
        emit_drop_array(*at, ptr, region);
    } else if (const auto* et = std::get_if<EnumType>(&kind)) {
        const auto& variants = e_.hir_.enums[et->enum_id].variants;
        e_.emit_drop_variants(
            ptr, e_.lower_type(type), variants.size(), [&](std::size_t v) {
                const auto& payload = variants[v].payload;
                for (std::uint32_t i = 0; i < payload.size(); ++i) {
                    if (type_needs_drop(e_.hir_, payload[i])) {
                        emit_drop_at(
                            e_.enum_payload_ptr(ptr, et->enum_id,
                                             static_cast<std::uint32_t>(v),
                                             i),
                            payload[i], region);
                    }
                }
            });
    } else if (const auto* ut = std::get_if<UnionType>(&kind)) {
        e_.emit_drop_variants(
            ptr, e_.lower_type(type), ut->members.size(), [&](std::size_t m) {
                emit_drop_at(
                    e_.builder_.CreateStructGEP(e_.lower_type(type), ptr, 1),
                    ut->members[m], region);
            });
    }
}

void CleanupEmitter::emit_drop_array(const ArrayType& at, llvm::Value* ptr,
                                llvm::Value* region)
{
    llvm::AllocaInst* idx = e_.create_entry_alloca(e_.i64_ty_, "i");
    e_.builder_.CreateStore(llvm::ConstantInt::get(e_.i64_ty_, 0), idx);
    auto* head = llvm::BasicBlock::Create(e_.ctx_, "arr.hdr", e_.cur_llvm_fn_);
    auto* body = llvm::BasicBlock::Create(e_.ctx_, "arr.body", e_.cur_llvm_fn_);
    auto* done = llvm::BasicBlock::Create(e_.ctx_, "arr.end", e_.cur_llvm_fn_);
    e_.builder_.CreateBr(head);
    e_.builder_.SetInsertPoint(head);
    llvm::Value* i = e_.builder_.CreateLoad(e_.i64_ty_, idx);
    e_.builder_.CreateCondBr(
        e_.builder_.CreateICmpULT(i, llvm::ConstantInt::get(e_.i64_ty_, at.length)),
        body, done);
    e_.builder_.SetInsertPoint(body);
    emit_drop_at(e_.builder_.CreateGEP(e_.storage_type(at.elem), ptr, {i}), at.elem,
                 region);
    e_.builder_.CreateStore(
        e_.builder_.CreateAdd(i, llvm::ConstantInt::get(e_.i64_ty_, 1)), idx);
    e_.builder_.CreateBr(head);
    e_.builder_.SetInsertPoint(done);
}

void CleanupEmitter::emit_cleanup(const Cleanup& c)
{
    switch (c.kind) {
    case Cleanup::Kind::RestoreRegion:
        e_.builder_.CreateStore(e_.builder_.CreateLoad(e_.ptr_ty_, c.ptr),
                             e_.active_region_slot_);
        return;
    case Cleanup::Kind::ResetRegion:
        e_.builder_.CreateCall(e_.rt_fn("slang_rt_region_reset", e_.void_ty_, {e_.ptr_ty_}),
                            {e_.builder_.CreateLoad(e_.ptr_ty_, c.ptr)});
        return;
    case Cleanup::Kind::Finally: {
        // The block sees only the control targets outside its loop.
        const auto saved = e_.control_stack_;
        e_.control_stack_.erase(e_.control_stack_.begin() +
                                 static_cast<std::ptrdiff_t>(c.control_depth),
                             e_.control_stack_.end());
        e_.emit_block(*c.loop->finally_block);
        e_.control_stack_ = saved;
        return;
    }
    case Cleanup::Kind::Drop: {
        llvm::BasicBlock* done = nullptr;
        if (c.flag != nullptr) {
            auto* drop_bb =
                llvm::BasicBlock::Create(e_.ctx_, "drop", e_.cur_llvm_fn_);
            done = llvm::BasicBlock::Create(e_.ctx_, "drop.end", e_.cur_llvm_fn_);
            e_.builder_.CreateCondBr(e_.builder_.CreateLoad(e_.i1_ty_, c.flag),
                                  drop_bb, done);
            e_.builder_.SetInsertPoint(drop_bb);
            set_flag(c.flag, false);
        }
        emit_drop_at(c.ptr, c.type,
                     e_.builder_.CreateLoad(e_.ptr_ty_, e_.active_region_slot_));
        if (done != nullptr) {
            e_.builder_.CreateBr(done);
            e_.builder_.SetInsertPoint(done);
        }
        return;
    }
    }
}

void CleanupEmitter::emit_cleanups_for_jump(std::size_t depth)
{
    const auto saved = e_.cleanups_;
    while (e_.cleanups_.size() > depth && !e_.is_terminated()) {
        const Cleanup c = e_.cleanups_.back();
        e_.cleanups_.pop_back();
        emit_cleanup(c);
    }
    e_.cleanups_ = saved;
}

void CleanupEmitter::pop_cleanups(std::size_t depth)
{
    emit_cleanups_for_jump(depth);
    e_.cleanups_.resize(depth);
}

void CleanupEmitter::end_statement(std::size_t depth)
{
    for (std::size_t i = e_.cleanups_.size(); i > depth; --i) {
        if (!e_.cleanups_[i - 1].is_temporary)
            continue;
        if (!e_.is_terminated())
            emit_cleanup(Cleanup(e_.cleanups_[i - 1]));
        e_.cleanups_.erase(e_.cleanups_.begin() + static_cast<std::ptrdiff_t>(i - 1));
    }
}

std::pair<llvm::AllocaInst*, llvm::AllocaInst*>
CleanupEmitter::hold_temporary(llvm::Value* val, TypeId type, bool is_temporary)
{
    llvm::AllocaInst* slot = e_.spill(val, "tmp");
    llvm::AllocaInst* flag = create_flag();
    set_flag(flag, true);
    push_drop(type, slot, flag, is_temporary);
    return {slot, flag};
}

} // namespace slang::codegen
