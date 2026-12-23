/// @file
/// @brief Statements, assignment, and jumps.

#include "cleanup.hpp"
#include "channel_emitter.hpp"
#include "coroutine_frame.hpp"
#include "formatting.hpp"
#include "relocation.hpp"
#include "packed.hpp"
#include "ir_emitter_impl.hpp"

#include "slang/hir/drop_info.hpp"
#include "slang/hir/packed.hpp"

#include <llvm/IR/BasicBlock.h>
#include <llvm/IR/Constants.h>
#include <llvm/IR/DebugInfoMetadata.h>
#include <llvm/IR/GlobalVariable.h>
#include <llvm/IR/Instructions.h>

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <variant>
#include "slang/diag/codes.hpp"
#include "slang/ast/operators.hpp"
#include "slang/ast/types.hpp"
#include "slang/hir/expressions.hpp"
#include "slang/hir/items.hpp"

namespace slang::codegen {

using namespace slang::hir;

void IrEmitter::emit_block(const HirBlock& blk)
{
    const std::size_t depth = cleanups_.size();
    for (const auto& s : blk.stmts) {
        if (is_terminated())
            break;
        if (s != nullptr)
            emit_stmt(*s);
    }
    if (blk.is_scope)
        CleanupEmitter(*this).pop_cleanups(depth);
}

void IrEmitter::emit_stmt(const HirStmt& stmt)
{
    if (cur_di_sp_ != nullptr) {
        const unsigned line =
            stmt.span.start.line > 0 ? stmt.span.start.line : 1;
        const unsigned col =
            stmt.span.start.column > 0 ? stmt.span.start.column : 1;
        builder_.SetCurrentDebugLocation(
            llvm::DILocation::get(ctx_, line, col, cur_di_sp_));
    }
    const std::size_t depth = cleanups_.size();
    // A check that the statement makes itself, such as the overflow of `+=`,
    // is reported where the statement is; expressions inside narrow it.
    const source::SourceSpan outer = std::exchange(cur_span_, stmt.span);
    std::visit([this](const auto& s) { emit_stmt_kind(s); }, stmt.kind);
    cur_span_ = outer;
    CleanupEmitter(*this).end_statement(depth);
}

void IrEmitter::emit_stmt_kind(const HirLocalInit& s)
{
    local_region_depth_[s.local_id] = Relocation(*this).open_region_count();
    if (s.init == nullptr) {
        if (!lower_type(cur_hir_fn_->locals[s.local_id].type)->isVoidTy()) {
            // One store of a large array would become one per element.
            builder_.CreateMemSet(
                local_slots_[s.local_id], builder_.getInt8(0),
                mod_.getDataLayout().getTypeAllocSize(
                    local_types_[s.local_id]),
                local_slots_[s.local_id]->getAlign());
        }
        CleanupEmitter(*this).own_local(s.local_id);
        return;
    }
    // Filled in place; a large array is not built as a value first.
    if (const auto* lit = std::get_if<HirArrayLit>(&s.init->kind);
        lit != nullptr && lit->repeat != 0) {
        fill_array(local_slots_[s.local_id], *lit->elements.front(),
                   lit->repeat, lit->each_anew);
        CleanupEmitter(*this).own_local(s.local_id);
        return;
    }
    if (const HirConst* array = const_array(*s.init)) {
        llvm::GlobalVariable* source = const_array_global(*array);
        const llvm::DataLayout& layout = mod_.getDataLayout();
        builder_.CreateMemCpy(
            local_slots_[s.local_id], llvm::MaybeAlign(), source,
            llvm::MaybeAlign(),
            layout.getTypeAllocSize(source->getValueType()));
        CleanupEmitter(*this).own_local(s.local_id);
        return;
    }
    // `var p = make().&;` keeps the pointee alive as long as `p`.
    const HirExpr* const saved = block_lived_;
    if (const auto* ao = std::get_if<HirAddrOf>(&s.init->kind))
        block_lived_ = ao->target.get();
    else if (const auto* sl = std::get_if<HirSlice>(&s.init->kind))
        block_lived_ = sl->target.get();
    // `const s: str = make();` keeps the String as long as `s`.
    if (const HirExpr* owner = Formatting(*this).viewed_string(*s.init))
        block_lived_ = owner;
    llvm::Value* val = emit_expr(s.init.get());
    block_lived_ = saved;
    if (is_terminated())
        return;
    if (val != nullptr && !val->getType()->isVoidTy())
        builder_.CreateStore(val, local_slots_[s.local_id]);
    CleanupEmitter(*this).own_local(s.local_id);
}

void IrEmitter::emit_stmt_kind(const HirAssign& s)
{
    emit_assign(s);
}

void IrEmitter::emit_stmt_kind(const HirChanSend& s)
{
    llvm::Value* channel = emit_borrow(s.channel.get());
    llvm::Value* value = emit_expr(s.value.get());
    if (!is_terminated())
        ChannelEmitter(*this).emit_send(channel, value, s.value->type);
}

void IrEmitter::emit_stmt_kind(const HirFor& s)
{
    emit_for(s);
}

void IrEmitter::emit_stmt_kind(const HirReturn& s)
{
    llvm::Value* val = s.value ? emit_expr(s.value.get()) : nullptr;
    if (s.value != nullptr && val != nullptr && !is_terminated())
        val = Relocation(*this).relocate_for_exit(val, s.value->type, 0);
    emit_return(val);
}

void IrEmitter::emit_stmt_kind(const HirBreak& s)
{
    if (const auto* tgt = find_control_target(s.label, true))
        emit_jump(tgt->break_bb, tgt->cleanup_depth);
}

void IrEmitter::emit_stmt_kind(const HirContinue& s)
{
    if (const auto* tgt = find_control_target(s.label, true))
        emit_jump(tgt->continue_bb, tgt->cleanup_depth);
}

void IrEmitter::emit_stmt_kind(const HirYield& s)
{
    llvm::Value* val = emit_expr(s.value.get());
    const auto* tgt = find_control_target(s.label, false);
    if (tgt == nullptr || is_terminated())
        return;
    if (tgt->result_slot != nullptr && val != nullptr &&
        !val->getType()->isVoidTy()) {
        builder_.CreateStore(
            Relocation(*this).relocate_for_exit(val, s.value->type, tgt->cleanup_depth),
            tgt->result_slot);
    }
    emit_jump(tgt->yield_bb, tgt->cleanup_depth);
}

void IrEmitter::emit_stmt_kind(const HirExprStmt& s)
{
    const auto* call =
        s.expr != nullptr ? std::get_if<HirCall>(&s.expr->kind) : nullptr;
    // A bare `cor f();` has no handle left to wait on, so it runs detached
    // and transfers ownership directly to `slang_rt_task_detach`.
    if (call != nullptr && call->is_coro_spawn) {
        if (llvm::Value* val = emit_expr(s.expr.get()))
            builder_.CreateCall(
                rt_fn("slang_rt_task_detach", void_ty_, {ptr_ty_}), {val});
        return;
    }
    (void)emit_borrow(s.expr.get());
}

void IrEmitter::emit_stmt_kind(const HirBlock& s)
{
    emit_block(s);
}

void IrEmitter::emit_return(llvm::Value* val)
{
    if (is_terminated())
        return;
    CleanupEmitter(*this).emit_cleanups_for_jump(0);
    if (is_terminated())
        return;
    if (in_coro_) {
        // The value of a `()` takes a byte here, but the caller gives no place for it.
        const bool has_result = !lower_type(cur_hir_fn_->ret_type)->isVoidTy();
        CoroutineFrame(*this).emit_return(has_result ? val : nullptr);
        return;
    }
    llvm::Type* ret_ty = cur_llvm_fn_->getReturnType();
    if (ret_ty->isVoidTy())
        builder_.CreateRetVoid();
    else if (val != nullptr)
        builder_.CreateRet(val);
    else
        builder_.CreateRet(llvm::Constant::getNullValue(ret_ty));
}

void IrEmitter::emit_jump(llvm::BasicBlock* bb, std::size_t cleanup_depth)
{
    if (is_terminated())
        return;
    CleanupEmitter(*this).emit_cleanups_for_jump(cleanup_depth);
    if (!is_terminated())
        builder_.CreateBr(bb);
}

ControlTarget* IrEmitter::find_control_target(std::string_view label,
                                              bool must_be_loop) noexcept
{
    for (std::size_t i = control_stack_.size(); i > 0; --i) {
        auto& t = control_stack_[i - 1];
        if (!label.empty()) {
            if (t.label == label)
                return &t;
        } else if (t.is_loop == must_be_loop) {
            return &t;
        }
    }
    return nullptr;
}

llvm::Value* IrEmitter::emit_lvalue_ptr(const HirExpr* expr)
{
    if (expr == nullptr)
        return nullptr;
    if (const auto* lr = std::get_if<HirLocalRef>(&expr->kind))
        return lr->is_move ? nullptr : CleanupEmitter(*this).local_ptr(lr->local_id);
    if (const auto* fld = std::get_if<HirField>(&expr->kind)) {
        // It may start inside a byte, so it has no address.
        if (packed_owner(hir_, *expr) != nullptr)
            return nullptr;
        TypeId owner = fld->target->type;
        if (const auto* pt =
                std::get_if<PointerType>(&hir_.types.get(owner).kind);
            pt != nullptr && fld->auto_deref)
            owner = pt->pointee;
        const auto& kind = hir_.types.get(owner).kind;
        if (std::holds_alternative<StructType>(kind) ||
            std::holds_alternative<TupleType>(kind)) {
            if (llvm::Value* base = field_base(*fld))
                return builder_.CreateStructGEP(
                    lower_type(owner), base, member_slot(owner, fld->field_index));
        }
    }
    // Indexed and sliced where it is, without a copy.
    if (const HirConst* array = const_array(*expr))
        return const_array_global(*array);
    if (const auto* idx = std::get_if<HirIndex>(&expr->kind)) {
        const auto checked = [&](llvm::Value* length) {
            // Extended by its own type; GEP would read a `u8` as signed.
            llvm::Value* i_val =
                widen_index(emit_expr(idx->index.get()), idx->index->type);
            emit_trap_if(emit_past(i_val, length, false), diag::Code::RT0010,
                         "index out of bounds");
            return builder_.CreateTrunc(i_val, i64_ty_);
        };
        const auto& tk = hir_.types.get(idx->target->type).kind;
        if (const auto* ar = std::get_if<ArrayType>(&tk)) {
            llvm::Value* arr_ptr = emit_lvalue_ptr(idx->target.get());
            if (arr_ptr == nullptr)
                arr_ptr = spill(emit_borrow(idx->target.get()), "idx.arr");
            llvm::Type* arr_ty = lower_type(idx->target->type);
            return builder_.CreateGEP(
                arr_ty, arr_ptr,
                {llvm::ConstantInt::get(i64_ty_, 0),
                 checked(llvm::ConstantInt::get(i64_ty_, ar->length))});
        }
        if (const auto* sl = std::get_if<SliceType>(&tk)) {
            llvm::Value* slice_val = emit_borrow(idx->target.get());
            llvm::Value* data_ptr = builder_.CreateExtractValue(slice_val, 0);
            llvm::Value* at =
                checked(builder_.CreateExtractValue(slice_val, 1));
            return builder_.CreateGEP(storage_type(sl->elem), data_ptr, {at});
        }
    }
    if (const auto* dr = std::get_if<HirDeref>(&expr->kind)) {
        llvm::Value* pval = emit_borrow(dr->target.get());
        if (const auto* pt = std::get_if<PointerType>(
                &hir_.types.get(dr->target->type).kind)) {
            if (pt->is_region_fat)
                return emit_checked_fat_ptr(pval, dr->check_gen_required);
        }
        return pval;
    }
    return nullptr;
}

llvm::Value* IrEmitter::field_base(const HirField& field)
{
    if (!field.auto_deref)
        return emit_lvalue_ptr(field.target.get());
    llvm::Value* base = emit_borrow(field.target.get());
    const auto* pt =
        std::get_if<PointerType>(&hir_.types.get(field.target->type).kind);
    return pt != nullptr && pt->is_region_fat
               ? builder_.CreateExtractValue(base, 0)
               : base;
}

void IrEmitter::emit_assign(const HirAssign& a)
{
    if (packed_owner(hir_, *a.target) != nullptr) {
        PackedEmitter(*this).emit_packed_assign(a);
        return;
    }
    // The value first: making it may move what the place is in.
    if (a.op == ast::AssignOp::Assign) {
        llvm::Value* val = emit_expr(a.value.get());
        llvm::Value* ptr = emit_lvalue_ptr(a.target.get());
        if (ptr == nullptr || val == nullptr)
            return;
        val = Relocation(*this).relocate_for_store(val, a.value->type, *a.target);
        emit_replace(*a.target, ptr, val);
        return;
    }
    llvm::Value* rhs = emit_borrow(a.value.get());
    llvm::Value* ptr = emit_lvalue_ptr(a.target.get());
    if (ptr == nullptr || rhs == nullptr)
        return;

    llvm::Type* elem_ty = lower_type(a.target->type);
    llvm::Value* lhs = builder_.CreateLoad(elem_ty, ptr);
    emit_replace(*a.target, ptr,
                 emit_binary_values(ast::compound_operator(a.op),
                                    a.target->type, lhs, rhs));
}

void IrEmitter::emit_replace(const HirExpr& target, llvm::Value* ptr,
                             llvm::Value* val)
{
    if (type_needs_drop(hir_, target.type)) {
        const auto* lref = std::get_if<HirLocalRef>(&target.kind);
        llvm::AllocaInst* flag =
            lref != nullptr ? local_flags_[lref->local_id] : nullptr;
        CleanupEmitter(*this).emit_cleanup(Cleanup{.kind = Cleanup::Kind::Drop,
                             .type = target.type,
                             .ptr = ptr,
                             .flag = flag});
        CleanupEmitter(*this).set_flag(flag, true);
    }
    builder_.CreateStore(val, ptr);
}

void IrEmitter::fill_array(llvm::Value* slot, const HirExpr& value,
                           std::uint64_t count, bool each_anew)
{
    llvm::Value* item = each_anew ? nullptr : emit_expr(&value);
    llvm::BasicBlock* entry = builder_.GetInsertBlock();
    auto* loop = llvm::BasicBlock::Create(ctx_, "fill", cur_llvm_fn_);
    auto* done = llvm::BasicBlock::Create(ctx_, "fill.end", cur_llvm_fn_);
    builder_.CreateBr(loop);
    builder_.SetInsertPoint(loop);
    llvm::PHINode* at = builder_.CreatePHI(i64_ty_, 2);
    at->addIncoming(llvm::ConstantInt::get(i64_ty_, 0), entry);
    if (each_anew)
        item = emit_expr(&value);
    builder_.CreateStore(item,
                         builder_.CreateGEP(item->getType(), slot, {at}));
    llvm::Value* next =
        builder_.CreateAdd(at, llvm::ConstantInt::get(i64_ty_, 1));
    at->addIncoming(next, builder_.GetInsertBlock());
    builder_.CreateCondBr(
        builder_.CreateICmpULT(next,
                               llvm::ConstantInt::get(i64_ty_, count)),
        loop, done);
    builder_.SetInsertPoint(done);
}

} // namespace slang::codegen
