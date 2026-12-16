/// @file
/// @brief Moving values out of the region that they were made in.

#include "ir_emitter_impl.hpp"

#include "slang/hir/drop_info.hpp"
#include "slang/support/format.hpp"

#include <llvm/IR/Constants.h>
#include <llvm/IR/Function.h>
#include <llvm/IR/Instructions.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <variant>
#include <vector>

namespace slang::codegen {

using namespace slang::hir;

std::size_t IrEmitter::open_region_count() const
{
    return static_cast<std::size_t>(
        std::ranges::count(cleanups_, Cleanup::Kind::RestoreRegion,
                           &Cleanup::kind));
}

llvm::Value* IrEmitter::relocate_value(llvm::Value* val, TypeId type,
                                       const std::vector<llvm::Value*>& leaving,
                                       llvm::Value* to)
{
    llvm::AllocaInst* slot = spill(val, "reloc");
    for (llvm::Value* region : leaving) {
        emit_relocate_at(slot, type, builder_.CreateLoad(ptr_ty_, region),
                         to);
    }
    return builder_.CreateLoad(val->getType(), slot);
}

llvm::Value* IrEmitter::relocate_for_exit(llvm::Value* val, TypeId type,
                                          std::size_t depth)
{
    if (!type_needs_relocate(hir_, type))
        return val;
    std::vector<llvm::Value*> leaving;
    llvm::Value* target = nullptr;
    for (std::size_t i = cleanups_.size(); i > depth; --i) {
        const Cleanup& c = cleanups_[i - 1];
        if (c.kind == Cleanup::Kind::RestoreRegion) {
            leaving.push_back(c.region);
            target = c.ptr;
        }
    }
    if (leaving.empty())
        return val;
    return relocate_value(val, type, leaving,
                          builder_.CreateLoad(ptr_ty_, target));
}

llvm::Value* IrEmitter::relocate_for_store(llvm::Value* val, TypeId type,
                                           const HirExpr& target)
{
    if (!type_needs_relocate(hir_, type))
        return val;
    const std::optional<std::size_t> depth = place_region_depth(target);

    // Region blocks, outermost first.
    std::vector<const Cleanup*> open;
    for (const Cleanup& c : cleanups_) {
        if (c.kind == Cleanup::Kind::RestoreRegion)
            open.push_back(&c);
    }
    std::vector<llvm::Value*> leaving;
    for (std::size_t i = open.size(); i > depth.value_or(0); --i)
        leaving.push_back(open[i - 1]->region);
    llvm::Value* to = nullptr;
    if (depth.has_value()) {
        if (leaving.empty())
            return val;
        to = builder_.CreateLoad(ptr_ty_, open[*depth]->ptr);
    } else {
        // The region the caller handed in may end before the place does.
        if (cur_hir_fn_->allocates && cur_hir_fn_->name != "main") {
            leaving.push_back(open.empty() ? active_region_slot_
                                           : open.front()->ptr);
        }
        if (leaving.empty())
            return val;
        to = llvm::ConstantPointerNull::get(ptr_ty_);
    }
    return relocate_value(val, type, leaving, to);
}

void
IrEmitter::relocate_call_args(
    const std::vector<std::unique_ptr<HirExpr>>& exprs,
    std::vector<llvm::Value*>& vals)
{
    const std::size_t open = open_region_count();
    if (open == 0)
        return;
    // Outermost region depth among the places the callee may write to.
    std::optional<std::size_t> dest = open;
    bool any_place = false;
    for (const auto& e : exprs) {
        if (e == nullptr)
            continue;
        const auto* ptr = std::get_if<PointerType>(&hir_.types.get(e->type).kind);
        // A RawPtr may lead anywhere.
        if (e->type != hir_.types.raw_ptr_ty() &&
            (ptr == nullptr || !ptr->is_mut))
            continue;
        any_place = true;
        const auto* addr = std::get_if<HirAddrOf>(&e->kind);
        const std::optional<std::size_t> d =
            addr != nullptr && addr->target != nullptr
                ? place_region_depth(*addr->target)
                : std::nullopt;
        if (!d.has_value() || !dest.has_value())
            dest = std::nullopt;
        else
            dest = std::min(*dest, *d);
    }
    if (!any_place || dest == open)
        return;
    for (std::size_t i = 0; i < exprs.size() && i < vals.size(); ++i) {
        if (exprs[i] == nullptr || vals[i] == nullptr ||
            !type_needs_relocate(hir_, exprs[i]->type))
            continue;
        vals[i] = relocate_out_of_open(vals[i], exprs[i]->type, dest);
    }
}

std::optional<std::size_t>
IrEmitter::place_region_depth(const HirExpr& target) const
{
    const HirExpr* place = &target;
    for (;;) {
        if (const auto* ref = std::get_if<HirLocalRef>(&place->kind))
            return local_region_depth_[ref->local_id];
        const HirExpr* base = nullptr;
        if (const auto* field = std::get_if<HirField>(&place->kind))
            base = field->target.get();
        else if (const auto* index = std::get_if<HirIndex>(&place->kind))
            base = index->target.get();
        if (base == nullptr)
            return std::nullopt;
        const auto& kind = hir_.types.get(base->type).kind;
        if (std::holds_alternative<PointerType>(kind) ||
            std::holds_alternative<SliceType>(kind))
            return std::nullopt;
        place = base;
    }
}

llvm::Value* IrEmitter::relocate_out_of_open(llvm::Value* val, TypeId type,
                                             std::optional<std::size_t> depth)
{
    std::vector<const Cleanup*> open;
    for (const Cleanup& c : cleanups_) {
        if (c.kind == Cleanup::Kind::RestoreRegion)
            open.push_back(&c);
    }
    std::vector<llvm::Value*> leaving;
    for (std::size_t i = open.size(); i > depth.value_or(0); --i)
        leaving.push_back(open[i - 1]->region);
    if (leaving.empty())
        return val;
    llvm::Value* to = llvm::ConstantPointerNull::get(ptr_ty_);
    if (depth.has_value())
        to = builder_.CreateLoad(ptr_ty_, open[*depth]->ptr);
    return relocate_value(val, type, leaving, to);
}

void IrEmitter::emit_relocate_at(llvm::Value* ptr, TypeId type,
                                 llvm::Value* from, llvm::Value* to)
{
    if (std::holds_alternative<StringType>(hir_.types.get(type).kind)) {
        builder_.CreateCall(rt_fn("slang_rt_string_relocate", void_ty_,
                                  {ptr_ty_, ptr_ty_, ptr_ty_}),
                            {ptr, from, to});
        return;
    }
    builder_.CreateCall(relocate_glue(type), {ptr, from, to});
}

llvm::Function* IrEmitter::relocate_glue(TypeId type)
{
    if (const auto it = relocate_glue_.find(type);
        it != relocate_glue_.end())
        return it->second;
    return emit_helper_fn(
        support::format("__slang_relocate_glue_{}", type), void_ty_,
        {ptr_ty_, ptr_ty_, ptr_ty_}, [&](llvm::Function* fn) {
            relocate_glue_[type] = fn;
            emit_relocate_members(type, fn->getArg(0), fn->getArg(1),
                                  fn->getArg(2));
            builder_.CreateRetVoid();
        });
}

void IrEmitter::emit_relocate_members(TypeId type, llvm::Value* ptr,
                                      llvm::Value* from, llvm::Value* to)
{
    const auto member = [&](llvm::Value* at, TypeId t) {
        if (type_needs_relocate(hir_, t))
            emit_relocate_at(at, t, from, to);
    };
    const auto& kind = hir_.types.get(type).kind;
    if (const auto* st = std::get_if<StructType>(&kind)) {
        const auto& hs = hir_.structs[st->struct_id];
        if (!hs.relocate_fn_name.empty()) {
            const auto it = fn_map_.find(hs.relocate_fn_name);
            if (it == fn_map_.end()) {
                report_internal_error(support::format(
                    "internal error: method '{}' was not lowered",
                    hs.relocate_fn_name));
                return;
            }
            std::vector<llvm::Value*> args{ptr, from, to};
            if (fn_meta_.at(hs.relocate_fn_name)->allocates)
                args.push_back(llvm::ConstantPointerNull::get(ptr_ty_));
            builder_.CreateCall(it->second, args);
            return;
        }
        for (unsigned i = 0; i < hs.fields.size(); ++i) {
            member(builder_.CreateStructGEP(struct_types_[st->struct_id],
                                            ptr, i),
                   hs.fields[i].type);
        }
    } else if (const auto* tt = std::get_if<TupleType>(&kind)) {
        for (unsigned i = 0; i < tt->elems.size(); ++i) {
            member(builder_.CreateStructGEP(lower_type(type), ptr, i),
                   tt->elems[i]);
        }
    } else if (const auto* at = std::get_if<ArrayType>(&kind)) {
        for (std::uint64_t i = 0; i < at->length; ++i) {
            member(builder_.CreateGEP(
                       lower_type(at->elem), ptr,
                       {llvm::ConstantInt::get(i64_ty_, i)}),
                   at->elem);
        }
    } else if (const auto* et = std::get_if<EnumType>(&kind)) {
        const auto& variants = hir_.enums[et->enum_id].variants;
        emit_drop_variants(
            ptr, lower_type(type), variants.size(), [&](std::size_t v) {
                const auto& payload = variants[v].payload;
                for (std::uint32_t i = 0; i < payload.size(); ++i) {
                    member(enum_payload_ptr(ptr, et->enum_id,
                                            static_cast<std::uint32_t>(v),
                                            i),
                           payload[i]);
                }
            });
    } else if (const auto* ut = std::get_if<UnionType>(&kind)) {
        emit_drop_variants(
            ptr, lower_type(type), ut->members.size(), [&](std::size_t m) {
                member(builder_.CreateStructGEP(lower_type(type), ptr, 1),
                       ut->members[m]);
            });
    }
}

llvm::Value* IrEmitter::emit_region_alloc(const HirCall& call)
{
    const auto vals = emit_operands(call.args);
    // `r` points at the slot that holds the region's handle.
    llvm::Value* region = builder_.CreateLoad(ptr_ty_, vals[0]);
    const TypeId type = call.args[1]->type;
    llvm::Type* ty = lower_type(type);
    if (ty->isVoidTy())
        ty = i8_ty_;
    const auto& dl = mod_.getDataLayout();
    llvm::Value* mem = builder_.CreateCall(
        rt_fn("slang_rt_region_alloc", ptr_ty_, {ptr_ty_, i64_ty_, i64_ty_}),
        {region,
         llvm::ConstantInt::get(i64_ty_, dl.getTypeAllocSize(ty)),
         llvm::ConstantInt::get(i64_ty_, dl.getABITypeAlign(ty).value())});
    if (vals[1] != nullptr && !vals[1]->getType()->isVoidTy() &&
        vals[1]->getType() == ty)
        builder_.CreateStore(vals[1], mem);
    if (type_needs_drop(hir_, type)) {
        builder_.CreateCall(rt_fn("slang_rt_region_defer_drop", void_ty_,
                                  {ptr_ty_, ptr_ty_, ptr_ty_}),
                            {region, mem, region_dtor(type)});
    }
    return mem;
}

} // namespace slang::codegen
