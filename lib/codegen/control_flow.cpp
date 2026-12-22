/// @file
/// @brief Loops, `if`, `match`, and blocks.

#include "cleanup.hpp"
#include "relocation.hpp"
#include "ir_emitter_impl.hpp"

#include "slang/hir/drop_info.hpp"

#include <llvm/IR/BasicBlock.h>
#include <llvm/IR/Constants.h>
#include <llvm/IR/DerivedTypes.h>
#include <llvm/IR/Instructions.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <set>
#include <string>
#include <string_view>
#include <variant>
#include "slang/diag/codes.hpp"
#include "slang/ast/operators.hpp"
#include "slang/ast/types.hpp"
#include "slang/hir/expressions.hpp"
#include "slang/hir/statements.hpp"

namespace slang::codegen {

using namespace slang::hir;

void IrEmitter::emit_for(const HirFor& f)
{
    // Scope of the loop header: init variables and iterable temporaries.
    const std::size_t scope_depth = cleanups_.size();
    auto* header_bb = llvm::BasicBlock::Create(ctx_, "for.hdr", cur_llvm_fn_);
    auto* body_bb = llvm::BasicBlock::Create(ctx_, "for.body", cur_llvm_fn_);
    auto* step_bb = llvm::BasicBlock::Create(ctx_, "for.step", cur_llvm_fn_);
    auto* normal_exit_bb =
        llvm::BasicBlock::Create(ctx_, "for.then", cur_llvm_fn_);
    auto* finally_bb =
        llvm::BasicBlock::Create(ctx_, "for.finally", cur_llvm_fn_);
    auto* after_bb = llvm::BasicBlock::Create(ctx_, "for.end", cur_llvm_fn_);

    llvm::AllocaInst* range_idx = nullptr;
    llvm::Value* range_len = nullptr;
    llvm::Value* range_base_ptr = nullptr;
    llvm::Type* range_elem_ty = nullptr;
    llvm::Value* chan_hdl = nullptr;
    llvm::Value* chan_word = nullptr;

    // `start..end` counts in the item variable's own type.
    llvm::AllocaInst* counter = nullptr;
    llvm::Value* limit = nullptr;
    // `(start..end).by(step)`: the step, and whether it counts down.
    llvm::Value* step = nullptr;
    llvm::Value* down = nullptr;

    if (f.mode == HirFor::Mode::ThreeClause && f.init != nullptr) {
        if (f.init_lasts)
            std::visit([this](const auto& s) { emit_stmt_kind(s); },
                       f.init->kind);
        else
            emit_stmt(*f.init);
    } else if (f.range_end != nullptr) {
        llvm::Value* first = emit_expr(f.iterable.get());
        limit = emit_expr(f.range_end.get());
        counter = create_entry_alloca(first->getType(), "range.n");
        builder_.CreateStore(first, counter);
        if (f.range_step != nullptr) {
            step = emit_expr(f.range_step.get());
            llvm::Value* zero = llvm::ConstantInt::get(step->getType(), 0);
            emit_trap_if(builder_.CreateICmpEQ(step, zero), diag::Code::RT0022,
                         "a range with a step of 0 never ends");
            down = is_unsigned_type(f.iterable->type)
                       ? llvm::ConstantInt::getFalse(ctx_)
                       : builder_.CreateICmpSLT(step, zero);
        }
    } else if (f.mode == HirFor::Mode::Range && f.iterable != nullptr) {
        if (f.iterable_is_channel) {
            chan_hdl = emit_borrow(f.iterable.get());
        } else {
            range_idx = create_entry_alloca(i64_ty_, "range.i");
            builder_.CreateStore(llvm::ConstantInt::get(i64_ty_, 0),
                                 range_idx);
            const auto& ik = hir_.types.get(f.iterable->type).kind;
            if (const auto* ar = std::get_if<ArrayType>(&ik)) {
                range_elem_ty = storage_type(ar->elem);
                range_len = llvm::ConstantInt::get(i64_ty_, ar->length);
                if (llvm::Value* lv = emit_lvalue_ptr(f.iterable.get())) {
                    range_base_ptr = lv;
                } else {
                    range_base_ptr =
                        spill(emit_borrow(f.iterable.get()), "range.arr");
                }
            } else if (const auto* sl = std::get_if<SliceType>(&ik)) {
                range_elem_ty = storage_type(sl->elem);
                llvm::Value* sval = emit_borrow(f.iterable.get());
                range_base_ptr = builder_.CreateExtractValue(sval, 0);
                range_len = builder_.CreateExtractValue(sval, 1);
            }
        }
    }

    if (f.finally_block != nullptr) {
        cleanups_.push_back(
            Cleanup{.kind = Cleanup::Kind::Finally,
                    .loop = &f,
                    .control_depth = control_stack_.size()});
    }
    const std::size_t loop_depth = cleanups_.size();

    llvm::BasicBlock* pre_hdr_bb = builder_.GetInsertBlock();
    builder_.CreateBr(header_bb);
    builder_.SetInsertPoint(header_bb);

    if (f.mode == HirFor::Mode::Infinite) {
        builder_.CreateBr(body_bb);
    } else if (f.mode == HirFor::Mode::Condition ||
               f.mode == HirFor::Mode::ThreeClause) {
        if (f.condition != nullptr) {
            llvm::Value* cond = emit_condition(f.condition.get());
            builder_.CreateCondBr(cond, body_bb, normal_exit_bb);
        } else {
            builder_.CreateBr(body_bb);
        }
    } else if (counter != nullptr) {
        llvm::Value* at =
            builder_.CreateLoad(counter->getAllocatedType(), counter);
        llvm::Value* more = is_unsigned_type(f.iterable->type)
                                ? builder_.CreateICmpULT(at, limit)
                                : builder_.CreateICmpSLT(at, limit);
        if (down != nullptr)
            more = builder_.CreateSelect(down, builder_.CreateICmpSGT(at, limit),
                                         more);
        builder_.CreateCondBr(more, body_bb, normal_exit_bb);
    } else if (f.mode == HirFor::Mode::Range) {
        if (f.iterable_is_channel && chan_hdl != nullptr) {
            auto* ok_slot = create_entry_alloca(i32_ty_, "chan.ok");
            chan_word = builder_.CreateCall(
                rt_fn("slang_rt_chan_recv", i64_ty_, {ptr_ty_, ptr_ty_}),
                {chan_hdl, ok_slot});
            llvm::Value* ok = builder_.CreateICmpNE(
                builder_.CreateLoad(i32_ty_, ok_slot),
                llvm::ConstantInt::get(i32_ty_, 0));
            builder_.CreateCondBr(ok, body_bb, normal_exit_bb);
        } else if (range_idx != nullptr && range_len != nullptr) {
            llvm::Value* i_val = builder_.CreateLoad(i64_ty_, range_idx);
            llvm::Value* cond = builder_.CreateICmpULT(i_val, range_len);
            builder_.CreateCondBr(cond, body_bb, normal_exit_bb);
        } else {
            builder_.CreateBr(normal_exit_bb);
        }
    }

    builder_.SetInsertPoint(body_bb);
    if (chan_word != nullptr && f.item_local.has_value()) {
        const TypeId ity = cur_hir_fn_->locals[*f.item_local].type;
        if (llvm::Value* item = decode_word(chan_word, ity))
            builder_.CreateStore(item, local_slots_[*f.item_local]);
        CleanupEmitter(*this).own_local(*f.item_local);
    }
    if (counter != nullptr && f.item_local.has_value()) {
        // A copy, so that the body cannot change the count.
        builder_.CreateStore(
            builder_.CreateLoad(counter->getAllocatedType(), counter),
            local_slots_[*f.item_local]);
    }
    if (f.mode == HirFor::Mode::Range && !f.iterable_is_channel &&
        range_idx != nullptr && range_base_ptr != nullptr) {
        llvm::Value* i_val = builder_.CreateLoad(i64_ty_, range_idx);
        if (f.index_local.has_value())
            builder_.CreateStore(i_val, local_slots_[*f.index_local]);
        if (f.item_local.has_value()) {
            llvm::Value* elem_ptr =
                builder_.CreateGEP(range_elem_ty, range_base_ptr, {i_val});
            CleanupEmitter(*this).bind_borrowed(
                *f.item_local, elem_ptr,
                mod_.getDataLayout().getABITypeAlign(range_elem_ty));
        }
    }

    control_stack_.push_back(ControlTarget{
        .label = f.label,
        .is_loop = true,
        .break_bb = finally_bb,
        .continue_bb = step_bb,
        .yield_bb = nullptr,
        .result_slot = nullptr,
        .result_ty = nullptr,
        .cleanup_depth = loop_depth,
    });

    if (f.body != nullptr)
        emit_block(*f.body);
    control_stack_.pop_back();
    CleanupEmitter(*this).pop_cleanups(loop_depth);

    if (builder_.GetInsertBlock()->getTerminator() == nullptr)
        builder_.CreateBr(step_bb);

    builder_.SetInsertPoint(step_bb);
    if (counter != nullptr && step != nullptr) {
        // Stop before the step would pass the end, so that it never wraps:
        // the distance left and the size of the step are compared unsigned.
        llvm::Value* at =
            builder_.CreateLoad(counter->getAllocatedType(), counter);
        llvm::Value* left = builder_.CreateSelect(down, builder_.CreateSub(at, limit),
                                                  builder_.CreateSub(limit, at));
        llvm::Value* size =
            builder_.CreateSelect(down, builder_.CreateNeg(step), step);
        auto* advance_bb =
            llvm::BasicBlock::Create(ctx_, "for.advance", cur_llvm_fn_);
        builder_.CreateCondBr(builder_.CreateICmpULE(left, size), normal_exit_bb,
                              advance_bb);
        builder_.SetInsertPoint(advance_bb);
        builder_.CreateStore(builder_.CreateAdd(at, step), counter);
    } else if (counter != nullptr) {
        llvm::Value* at =
            builder_.CreateLoad(counter->getAllocatedType(), counter);
        builder_.CreateStore(
            builder_.CreateAdd(at, llvm::ConstantInt::get(at->getType(), 1)),
            counter);
    } else if (f.mode == HirFor::Mode::ThreeClause && f.post != nullptr) {
        emit_stmt(*f.post);
    } else if (f.mode == HirFor::Mode::Range && range_idx != nullptr) {
        llvm::Value* next_i = builder_.CreateAdd(
            builder_.CreateLoad(i64_ty_, range_idx),
            llvm::ConstantInt::get(i64_ty_, 1));
        builder_.CreateStore(next_i, range_idx);
    }
    if (builder_.GetInsertBlock()->getTerminator() == nullptr)
        builder_.CreateBr(header_bb);

    if (in_coro_ && header_bb->getTerminator() != nullptr &&
        coro_promise_ != nullptr && coro_final_bb_ != nullptr) {
        auto* cancel_bb =
            llvm::BasicBlock::Create(ctx_, "for.coro_cancel", cur_llvm_fn_);
        const auto saved_ip = builder_.saveIP();
        builder_.SetInsertPoint(cancel_bb);
        builder_.CreateCall(
            rt_fn("slang_rt_coro_drop_enter", void_ty_, {ptr_ty_}),
            {coro_promise_});
        CleanupEmitter(*this).emit_cleanups_for_jump(0);
        if (!is_terminated()) {
            if (opts_.instrument_functions && cur_hir_fn_ != nullptr &&
                !cur_hir_fn_->is_no_profile && !cur_hir_fn_->is_extern) {
                builder_.CreateCall(
                    rt_fn("slang_rt_trace_exit", void_ty_, {ptr_ty_}),
                    {make_global_cstr(cur_hir_fn_->name)});
            }
            builder_.CreateCall(
                rt_fn("slang_rt_coro_drop_exit", void_ty_, {ptr_ty_}),
                {coro_promise_});
            builder_.CreateBr(coro_final_bb_);
        }
        builder_.restoreIP(saved_ip);
        // Keep `cancel_bb` CFG-reachable during pre-coro `PromotePass()` so
        // drop flags and locals are not promoted to `poison`.
        if (pre_hdr_bb != nullptr && pre_hdr_bb->getTerminator() != nullptr) {
            pre_hdr_bb->getTerminator()->eraseFromParent();
            llvm::IRBuilder<> pb(pre_hdr_bb);
            pb.CreateCondBr(llvm::ConstantInt::getFalse(ctx_), cancel_bb,
                            header_bb);
        }
        header_bb->getTerminator()->setMetadata(
            "slang.coro_cancel",
            llvm::MDNode::get(
                ctx_, {llvm::ConstantAsMetadata::get(
                          llvm::BlockAddress::get(cur_llvm_fn_, cancel_bb))}));
    }

    builder_.SetInsertPoint(normal_exit_bb);
    if (f.then_block != nullptr)
        emit_block(*f.then_block);
    if (builder_.GetInsertBlock()->getTerminator() == nullptr)
        builder_.CreateBr(finally_bb);

    builder_.SetInsertPoint(finally_bb);
    CleanupEmitter(*this).pop_cleanups(scope_depth);
    if (builder_.GetInsertBlock()->getTerminator() == nullptr)
        builder_.CreateBr(after_bb);

    builder_.SetInsertPoint(after_bb);
}

llvm::Value* IrEmitter::emit_if(const HirIf& hi, TypeId res_ty)
{
    llvm::Type* rty = lower_type(res_ty);
    llvm::AllocaInst* result_slot =
        !rty->isVoidTy() ? create_entry_alloca(rty, "if.res") : nullptr;
    auto* merge_bb = llvm::BasicBlock::Create(ctx_, "if.end", cur_llvm_fn_);

    control_stack_.push_back(ControlTarget{
        .label = hi.label,
        .is_loop = false,
        .break_bb = nullptr,
        .continue_bb = nullptr,
        .yield_bb = merge_bb,
        .result_slot = result_slot,
        .result_ty = rty,
        .cleanup_depth = cleanups_.size(),
    });

    for (std::size_t i = 0; i < hi.branches.size(); ++i) {
        llvm::Value* cond = emit_condition(hi.branches[i].condition.get());
        auto* then_bb =
            llvm::BasicBlock::Create(ctx_, "if.then", cur_llvm_fn_);
        auto* next_bb =
            (i + 1 < hi.branches.size() || hi.else_block != nullptr)
                ? llvm::BasicBlock::Create(ctx_, "if.next", cur_llvm_fn_)
                : merge_bb;
        builder_.CreateCondBr(cond, then_bb, next_bb);

        builder_.SetInsertPoint(then_bb);
        if (hi.branches[i].body != nullptr)
            emit_block(*hi.branches[i].body);
        if (builder_.GetInsertBlock()->getTerminator() == nullptr)
            builder_.CreateBr(merge_bb);

        if (next_bb != merge_bb)
            builder_.SetInsertPoint(next_bb);
    }

    if (hi.else_block != nullptr) {
        emit_block(*hi.else_block);
        if (builder_.GetInsertBlock()->getTerminator() == nullptr)
            builder_.CreateBr(merge_bb);
    }

    control_stack_.pop_back();
    builder_.SetInsertPoint(merge_bb);
    return result_slot != nullptr ? builder_.CreateLoad(rty, result_slot)
                                  : nullptr;
}

void IrEmitter::bind_matched(LocalId id, llvm::Value* ptr, bool owned)
{
    llvm::Type* ty = lower_type(cur_hir_fn_->locals[id].type);
    if (ty->isVoidTy())
        return;
    if (!owned) {
        CleanupEmitter(*this).bind_borrowed(id, ptr, payload_align(ty));
        return;
    }
    builder_.CreateStore(
        builder_.CreateAlignedLoad(ty, ptr, payload_align(ty)),
        local_slots_[id]);
    CleanupEmitter(*this).own_local(id);
}

void IrEmitter::own_unbound_payload(const HirMatch& hm, const HirMatchArm& arm,
                                    llvm::Value* place)
{
    const TypeId type = hm.scrutinee->type;
    const auto* et = std::get_if<EnumType>(&hir_.types.get(type).kind);
    if (et == nullptr || !arm.tag_value.has_value()) {
        // An interface arm only lends the value, which ends with the arm.
        if (arm.bound_locals.empty() || arm.by_interface != kInvalidTypeId)
            CleanupEmitter(*this).push_drop(type, place, nullptr);
        return;
    }
    const auto variant = static_cast<std::uint32_t>(*arm.tag_value);
    const auto& payload = hir_.enums[et->enum_id].variants[variant].payload;
    for (std::uint32_t i = 0; i < payload.size(); ++i) {
        if (type_needs_drop(hir_, payload[i]) &&
            std::ranges::find(arm.bound_payload_indices, i) ==
                arm.bound_payload_indices.end()) {
            CleanupEmitter(*this).push_drop(payload[i],
                      enum_payload_ptr(place, et->enum_id, variant, i),
                      nullptr);
        }
    }
}

llvm::Value* IrEmitter::emit_match(const HirMatch& hm, TypeId res_ty)
{
    // A fresh value is owned by the chosen arm. Owning values that live
    // elsewhere are matched in place so bindings can refer to them.
    const bool owning = type_needs_drop(hir_, hm.scrutinee->type);
    const bool owned = owning && !is_borrowed_value(*hm.scrutinee);
    llvm::Value* place = owning && !owned
                             ? emit_lvalue_ptr(hm.scrutinee.get())
                             : nullptr;
    llvm::Value* scrut =
        place != nullptr
            ? builder_.CreateLoad(lower_type(hm.scrutinee->type), place)
            : emit_expr(hm.scrutinee.get());
    if (place == nullptr)
        place = spill(scrut, "match.scrut");
    llvm::Value* tag_val = nullptr;
    const bool is_enum = std::holds_alternative<EnumType>(
        hir_.types.get(hm.scrutinee->type).kind);
    const bool is_any = std::holds_alternative<AnyType>(
        hir_.types.get(hm.scrutinee->type).kind);
    const bool is_union = std::holds_alternative<UnionType>(
        hir_.types.get(hm.scrutinee->type).kind);

    llvm::Value* any_data_ptr = nullptr;
    if (is_enum) {
        tag_val = builder_.CreateExtractValue(scrut, 0, "enum.tag");
    } else if (is_any) {
        llvm::Value* desc_ptr =
            builder_.CreateExtractValue(scrut, 0, "any.desc");
        any_data_ptr = builder_.CreateExtractValue(scrut, 1, "any.data");
        tag_val = builder_.CreateLoad(i64_ty_, desc_ptr, "any.tid");
    } else if (is_union) {
        tag_val = builder_.CreateExtractValue(scrut, 0, "union.tag");
    } else if (std::ranges::any_of(hm.arms, [](const auto& arm) {
                   return arm.tag_value.has_value();
               })) {
        tag_val = coerce_to_i64(scrut, hm.scrutinee->type);
    }

    llvm::Type* rty = lower_type(res_ty);
    llvm::AllocaInst* result_slot =
        !rty->isVoidTy() ? create_entry_alloca(rty, "match.res") : nullptr;
    auto* merge_bb =
        llvm::BasicBlock::Create(ctx_, "match.end", cur_llvm_fn_);
    auto* default_bb =
        llvm::BasicBlock::Create(ctx_, "match.def", cur_llvm_fn_);

    // Values without a tag, such as strings, are compared with one pattern
    // after the other. These tests branch to `default_bb` in the end.
    llvm::SwitchInst* sw = nullptr;
    llvm::BasicBlock* compare_bb = nullptr;
    if (tag_val != nullptr)
        sw = builder_.CreateSwitch(tag_val, default_bb,
                                   static_cast<unsigned>(hm.arms.size()));
    else
        compare_bb = builder_.GetInsertBlock();

    control_stack_.push_back(ControlTarget{
        .label = hm.label,
        .is_loop = false,
        .break_bb = nullptr,
        .continue_bb = nullptr,
        .yield_bb = merge_bb,
        .result_slot = result_slot,
        .result_ty = rty,
        .cleanup_depth = cleanups_.size(),
    });

    bool default_used = false;
    // An interface arm adds a case for each type that fits and that no
    // earlier arm took; a switch takes each value once.
    std::set<std::uint64_t> cases;
    for (const auto& arm : hm.arms) {
        llvm::BasicBlock* arm_bb = nullptr;
        llvm::Value* iface_slot = nullptr;
        if (arm.by_interface != kInvalidTypeId) {
            arm_bb = llvm::BasicBlock::Create(ctx_, "match.iface", cur_llvm_fn_);
            llvm::Type* fat = lower_type(arm.match_type);
            iface_slot = create_entry_alloca(fat, "match.iface.val");
            std::vector<std::pair<std::uint64_t, TypeId>> options;
            if (is_any) {
                if (const auto it = hir_.any_fits.find(arm.by_interface);
                    it != hir_.any_fits.end())
                    for (const TypeId t : it->second)
                        options.emplace_back(fnv1a64(hir_.types.to_string(t)), t);
            } else {
                for (const auto& [tag, t] : arm.fitting)
                    options.emplace_back(static_cast<std::uint64_t>(tag), t);
            }
            for (const auto& [value, type] : options) {
                if (!cases.insert(value).second)
                    continue;
                auto* case_bb =
                    llvm::BasicBlock::Create(ctx_, "match.fits", cur_llvm_fn_);
                sw->addCase(llvm::ConstantInt::get(
                                llvm::cast<llvm::IntegerType>(tag_val->getType()),
                                value, !is_any),
                            case_bb);
                builder_.SetInsertPoint(case_bb);
                // The value stays where it is: in the box, or in the word of
                // the `Any` itself, or in the union's payload.
                llvm::Value* at =
                    !is_any ? builder_.CreateStructGEP(scrut->getType(), place, 1)
                    : is_boxed_in_any(type)
                        ? any_data_ptr
                        : spill(builder_.CreatePtrToInt(any_data_ptr, i64_ty_),
                                "any.inline");
                llvm::Value* value_of = llvm::PoisonValue::get(fat);
                value_of = builder_.CreateInsertValue(value_of, at, 0);
                value_of = builder_.CreateInsertValue(
                    value_of, interface_table(type, arm.by_interface), 1);
                builder_.CreateStore(value_of, iface_slot);
                builder_.CreateBr(arm_bb);
            }
        } else if (arm.literal != nullptr) {
            builder_.SetInsertPoint(compare_bb);
            llvm::Value* is_equal = emit_binary_values(
                ast::BinaryOp::Eq, hm.scrutinee->type, scrut,
                emit_borrow(arm.literal.get()));
            arm_bb =
                llvm::BasicBlock::Create(ctx_, "match.arm", cur_llvm_fn_);
            compare_bb =
                llvm::BasicBlock::Create(ctx_, "match.next", cur_llvm_fn_);
            builder_.CreateCondBr(is_equal, arm_bb, compare_bb);
        } else if (arm.is_wildcard ||
            (!arm.tag_value.has_value() && !arm.is_type_match)) {
            arm_bb = default_used ? llvm::BasicBlock::Create(
                                        ctx_, "match.arm", cur_llvm_fn_)
                                  : default_bb;
            default_used = true;
        } else {
            arm_bb =
                llvm::BasicBlock::Create(ctx_, "match.arm", cur_llvm_fn_);
            const std::uint64_t case_val =
                (is_any && arm.is_type_match)
                    ? fnv1a64(hir_.types.to_string(arm.match_type))
                    : static_cast<std::uint64_t>(*arm.tag_value);
            if (cases.insert(case_val).second)
                sw->addCase(
                llvm::ConstantInt::get(
                    llvm::cast<llvm::IntegerType>(tag_val->getType()),
                    case_val, !is_any),
                arm_bb);
        }

        builder_.SetInsertPoint(arm_bb);
        const std::size_t arm_depth = cleanups_.size();
        if (owned)
            own_unbound_payload(hm, arm, place);
        // Bind destructured enum/Any/Union payload locals or wildcard binding.
        for (std::uint32_t i = 0; i < arm.bound_locals.size(); ++i) {
            const LocalId lid = arm.bound_locals[i];
            if (iface_slot != nullptr) {
                bind_matched(lid, iface_slot, false);
            } else if (is_enum && arm.tag_value.has_value()) {
                const auto eid =
                    std::get<EnumType>(
                        hir_.types.get(hm.scrutinee->type).kind)
                        .enum_id;
                bind_matched(
                    lid,
                    enum_payload_ptr(
                        place, eid,
                        static_cast<std::uint32_t>(*arm.tag_value),
                        arm.bound_payload_indices[i]),
                    owned);
            } else if (is_any && arm.is_type_match) {
                // Other copies of the Any may share the box.
                llvm::Value* payload =
                    is_boxed_in_any(cur_hir_fn_->locals[lid].type)
                        ? any_data_ptr
                        : spill(builder_.CreatePtrToInt(any_data_ptr, i64_ty_),
                                "any.inline");
                bind_matched(lid, payload, false);
            } else if (is_union && arm.is_type_match) {
                bind_matched(lid,
                             builder_.CreateStructGEP(scrut->getType(),
                                                      place, 1, "union.pay"),
                             owned);
            } else {
                bind_matched(lid, place, owned);
            }
        }
        if (arm.body != nullptr)
            emit_block(*arm.body);
        CleanupEmitter(*this).pop_cleanups(arm_depth);
        if (builder_.GetInsertBlock()->getTerminator() == nullptr)
            builder_.CreateBr(merge_bb);
    }

    if (!default_used) {
        // Sema made sure that some arm matches.
        builder_.SetInsertPoint(default_bb);
        builder_.CreateUnreachable();
    }
    if (compare_bb != nullptr) {
        builder_.SetInsertPoint(compare_bb);
        builder_.CreateBr(default_bb);
    }

    control_stack_.pop_back();
    builder_.SetInsertPoint(merge_bb);
    return result_slot != nullptr ? builder_.CreateLoad(rty, result_slot)
                                  : nullptr;
}

llvm::Value* IrEmitter::emit_block_expr(std::string_view label,
                                        const HirBlock* blk, TypeId res_ty)
{
    llvm::Type* rty = lower_type(res_ty);
    llvm::AllocaInst* result_slot =
        !rty->isVoidTy() ? create_entry_alloca(rty, "blk.res") : nullptr;
    auto* merge_bb =
        llvm::BasicBlock::Create(ctx_, "blk.end", cur_llvm_fn_);

    control_stack_.push_back(ControlTarget{
        .label = std::string(label),
        .is_loop = false,
        .break_bb = nullptr,
        .continue_bb = nullptr,
        .yield_bb = merge_bb,
        .result_slot = result_slot,
        .result_ty = rty,
        .cleanup_depth = cleanups_.size(),
    });

    if (blk != nullptr)
        emit_block(*blk);
    control_stack_.pop_back();

    if (builder_.GetInsertBlock()->getTerminator() == nullptr)
        builder_.CreateBr(merge_bb);

    builder_.SetInsertPoint(merge_bb);
    return result_slot != nullptr ? builder_.CreateLoad(rty, result_slot)
                                  : nullptr;
}

llvm::Value* IrEmitter::emit_region_expr(const HirRegionExpr& re, TypeId res_ty)
{
    const std::size_t depth = cleanups_.size();
    llvm::AllocaInst* prev_slot = spill(
        builder_.CreateLoad(ptr_ty_, active_region_slot_), "prev_region");
    llvm::Value* reg = nullptr;
    if (re.from != nullptr) {
        // A stored `Region`: the block borrows it and empties it at the end.
        reg = builder_.CreateLoad(ptr_ty_, emit_borrow(re.from.get()),
                                  "pool");
    } else if (re.cap != nullptr) {
        reg = builder_.CreateCall(
            rt_fn("slang_rt_region_with_cap", ptr_ty_, {i64_ty_}),
            {coerce_to_i64(emit_expr(re.cap.get()), re.cap->type)});
    } else {
        reg = builder_.CreateCall(
            rt_fn("slang_rt_region_new", ptr_ty_, {}), {});
    }
    builder_.CreateStore(reg, active_region_slot_);
    llvm::AllocaInst* reg_slot = spill(reg, "region.own");
    cleanups_.push_back(Cleanup{.kind = Cleanup::Kind::RestoreRegion,
                                .ptr = prev_slot,
                                .region = reg_slot});
    // `r` is a `*mut Region` lending the block's region.
    if (re.region_local.has_value())
        builder_.CreateStore(reg_slot, local_slots_[*re.region_local]);
    if (re.from != nullptr) {
        cleanups_.push_back(
            Cleanup{.kind = Cleanup::Kind::ResetRegion, .ptr = reg_slot});
    } else {
        CleanupEmitter(*this).push_drop(hir_.types.region_ty(), reg_slot, nullptr);
    }

    llvm::Value* res = emit_block_expr(re.label, re.body.get(), res_ty);
    // The block's own value leaves this region too.
    if (res != nullptr && !is_terminated() &&
        type_needs_relocate(hir_, res_ty)) {
        res = Relocation(*this).relocate_value(res, res_ty, {cleanups_[depth].region},
                             builder_.CreateLoad(ptr_ty_, prev_slot));
    }

    CleanupEmitter(*this).pop_cleanups(depth);
    return res;
}

} // namespace slang::codegen
