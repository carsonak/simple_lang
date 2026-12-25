/// @file
/// @brief Moving values out of the region that they were made in.

#include "relocation.hpp"

#include "cleanup.hpp"
#include "ir_emitter_impl.hpp"

#include "slang/hir/drop_info.hpp"
#include "slang/hir/expressions.hpp"
#include "slang/support/format.hpp"

#include <llvm/IR/Constants.h>
#include <llvm/IR/Function.h>
#include <llvm/IR/Instructions.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <variant>
#include <vector>

namespace slang::codegen {

using namespace slang::hir;

std::size_t Relocation::open_region_count() const {
  return static_cast<std::size_t>(
      std::ranges::count(e_.cleanups_, Cleanup::Kind::RestoreRegion, &Cleanup::kind));
}

llvm::Value* Relocation::relocate_value(llvm::Value* val, TypeId type,
                                        const std::vector<llvm::Value*>& leaving, llvm::Value* to) {
  llvm::AllocaInst* slot = e_.spill(val, "reloc");
  for (llvm::Value* region : leaving) {
    emit_relocate_at(slot, type, e_.builder_.CreateLoad(e_.ptr_ty_, region), to);
  }
  return e_.builder_.CreateLoad(val->getType(), slot);
}

llvm::Value* Relocation::relocate_for_exit(llvm::Value* val, TypeId type, std::size_t depth) {
  if (!type_needs_relocate(e_.hir_, type))
    return val;
  std::vector<llvm::Value*> leaving;
  llvm::Value* target = nullptr;
  for (std::size_t i = e_.cleanups_.size(); i > depth; --i) {
    const Cleanup& c = e_.cleanups_[i - 1];
    if (c.kind == Cleanup::Kind::RestoreRegion) {
      leaving.push_back(c.region);
      target = c.ptr;
    }
  }
  if (leaving.empty())
    return val;
  return relocate_value(val, type, leaving, e_.builder_.CreateLoad(e_.ptr_ty_, target));
}

llvm::Value* Relocation::relocate_for_store(llvm::Value* val, TypeId type, const HirExpr& target) {
  if (!type_needs_relocate(e_.hir_, type))
    return val;
  const std::optional<std::size_t> depth = place_region_depth(target);

  // Region blocks, outermost first.
  std::vector<const Cleanup*> open;
  for (const Cleanup& c : e_.cleanups_) {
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
    to = e_.builder_.CreateLoad(e_.ptr_ty_, open[*depth]->ptr);
  } else {
    // The region the caller handed in may end before the place does.
    if (e_.cur_hir_fn_->allocates && e_.cur_hir_fn_->name != "main") {
      leaving.push_back(open.empty() ? e_.active_region_slot_ : open.front()->ptr);
    }
    if (leaving.empty())
      return val;
    to = llvm::ConstantPointerNull::get(e_.ptr_ty_);
  }
  return relocate_value(val, type, leaving, to);
}

llvm::Value* Relocation::relocate_for_other_task(llvm::Value* val, TypeId type) {
  if (val == nullptr)
    return val;
  const bool owns = type_needs_relocate(e_.hir_, type);
  const bool lends = type_lends_owners(e_.hir_, type);
  if (!owns && !lends)
    return val;
  llvm::IRBuilder<>& b = e_.builder_;
  llvm::AllocaInst* slot = e_.spill(val, "shared");
  llvm::Function* fn = b.GetInsertBlock()->getParent();
  auto* search = llvm::BasicBlock::Create(e_.ctx_, "regions.leave", fn);
  auto* done = llvm::BasicBlock::Create(e_.ctx_, "regions.left", fn);
  b.CreateCondBr(b.CreateIsNotNull(b.CreateCall(e_.rt_fn("slang_rt_region_was_used"), {})), search,
                 done);
  b.SetInsertPoint(search);
  // The same number as `every_region()` in std.core.
  auto* every_region =
      llvm::ConstantExpr::getIntToPtr(llvm::Constant::getAllOnesValue(e_.size_ty_), e_.ptr_ty_);
  if (owns)
    emit_relocate_at(slot, type, every_region, llvm::ConstantPointerNull::get(e_.ptr_ty_));
  if (lends)
    b.CreateCall(relocate_lent_glue(type), {slot, every_region});
  b.CreateBr(done);
  b.SetInsertPoint(done);
  return b.CreateLoad(val->getType(), slot);
}

std::optional<std::size_t> Relocation::outermost_place(const HirCall& call,
                                                       std::size_t open) const {
  // What a closure captured is not known here.
  if (call.callee_expr != nullptr)
    return std::nullopt;
  return outermost_place(call.args, open);
}

std::optional<std::size_t>
Relocation::outermost_place(std::span<const std::unique_ptr<HirExpr>> values,
                            std::size_t open) const {
  const auto& types = e_.hir_.types;
  std::size_t outermost = open;
  for (const auto& arg : values) {
    if (arg == nullptr)
      continue;
    // A closure written here leads where its captures lead, and a named function nowhere.
    if (const auto* closure = std::get_if<HirClosure>(&arg->kind)) {
      const std::optional<std::size_t> depth = outermost_place(closure->captures, outermost);
      if (!depth.has_value())
        return std::nullopt;
      outermost = *depth;
      continue;
    }
    const auto& kind = types.get(arg->type).kind;
    if (const auto* global = std::get_if<HirGlobalRef>(&arg->kind);
        global != nullptr && !global->is_const)
      continue;
    // A RawPtr may lead anywhere.
    if (arg->type == types.raw_ptr_ty())
      return std::nullopt;
    if (!type_leads_to_places(e_.hir_, arg->type))
      continue;
    // Only `x.&mut` says which place it is, and only if nothing in `x` leads on to others.
    const auto* pointer = std::get_if<PointerType>(&kind);
    const auto* address = std::get_if<HirAddrOf>(&arg->kind);
    if (pointer == nullptr || address == nullptr || address->target == nullptr ||
        type_leads_to_places(e_.hir_, pointer->pointee))
      return std::nullopt;
    const std::optional<std::size_t> depth = place_region_depth(*address->target);
    if (!depth.has_value())
      return std::nullopt;
    outermost = std::min(outermost, *depth);
  }
  return outermost;
}

void Relocation::relocate_call_args(const HirCall& call, std::vector<llvm::Value*>& vals) {
  const std::size_t open = open_region_count();
  const auto may_move = [this](const std::unique_ptr<HirExpr>& arg) {
    return arg != nullptr && type_needs_relocate(e_.hir_, arg->type);
  };
  if (open == 0 || std::ranges::none_of(call.args, may_move))
    return;
  const std::optional<std::size_t> dest = outermost_place(call, open);
  if (dest == open)
    return;
  for (std::size_t i = 0; i < call.args.size() && i < vals.size(); ++i) {
    if (vals[i] != nullptr && may_move(call.args[i]))
      vals[i] = relocate_out_of_open(vals[i], call.args[i]->type, dest);
  }
}

std::optional<std::size_t> Relocation::place_region_depth(const HirExpr& target) const {
  const HirExpr* place = &target;
  for (;;) {
    if (const auto* ref = std::get_if<HirLocalRef>(&place->kind))
      return e_.local_region_depth_[ref->local_id];
    const HirExpr* base = nullptr;
    if (const auto* field = std::get_if<HirField>(&place->kind))
      base = field->target.get();
    else if (const auto* index = std::get_if<HirIndex>(&place->kind))
      base = index->target.get();
    if (base == nullptr)
      return std::nullopt;
    const auto& kind = e_.hir_.types.get(base->type).kind;
    if (std::holds_alternative<PointerType>(kind) || std::holds_alternative<SliceType>(kind))
      return std::nullopt;
    place = base;
  }
}

llvm::Value* Relocation::relocate_out_of_open(llvm::Value* val, TypeId type,
                                              std::optional<std::size_t> depth) {
  std::vector<const Cleanup*> open;
  for (const Cleanup& c : e_.cleanups_) {
    if (c.kind == Cleanup::Kind::RestoreRegion)
      open.push_back(&c);
  }
  std::vector<llvm::Value*> leaving;
  for (std::size_t i = open.size(); i > depth.value_or(0); --i)
    leaving.push_back(open[i - 1]->region);
  if (leaving.empty())
    return val;
  llvm::Value* to = llvm::ConstantPointerNull::get(e_.ptr_ty_);
  if (depth.has_value())
    to = e_.builder_.CreateLoad(e_.ptr_ty_, open[*depth]->ptr);
  return relocate_value(val, type, leaving, to);
}

void Relocation::emit_relocate_at(llvm::Value* ptr, TypeId type, llvm::Value* from,
                                  llvm::Value* to) {
  e_.builder_.CreateCall(relocate_glue(type), {ptr, from, to});
}

llvm::Function* Relocation::relocate_glue(TypeId type) {
  if (const auto it = e_.relocate_glue_.find(type); it != e_.relocate_glue_.end())
    return it->second;
  return e_.emit_helper_fn(
      support::format("__slang_relocate_glue_{}", e_.hir_.types.to_string(type)), e_.void_ty_,
      {e_.ptr_ty_, e_.ptr_ty_, e_.ptr_ty_}, [&](llvm::Function* fn) {
        e_.relocate_glue_[type] = fn;
        emit_relocate_members(type, fn->getArg(0), fn->getArg(1), fn->getArg(2));
        e_.builder_.CreateRetVoid();
      });
}

void Relocation::emit_relocate_members(TypeId type, llvm::Value* ptr, llvm::Value* from,
                                       llvm::Value* to) {
  const auto member = [&](llvm::Value* at, TypeId t) {
    if (type_needs_relocate(e_.hir_, t))
      emit_relocate_at(at, t, from, to);
  };
  const auto& kind = e_.hir_.types.get(type).kind;
  if (const auto* st = std::get_if<StructType>(&kind)) {
    const auto& hs = e_.hir_.structs[st->struct_id];
    if (!hs.relocate_fn_name.empty()) {
      const auto it = e_.fn_map_.find(hs.relocate_fn_name);
      if (it == e_.fn_map_.end()) {
        e_.report_internal_error(
            support::format("internal error: method '{}' was not lowered", hs.relocate_fn_name));
        return;
      }
      std::vector<llvm::Value*> args{ptr, from, to};
      if (e_.fn_meta_.at(hs.relocate_fn_name)->allocates)
        args.push_back(llvm::ConstantPointerNull::get(e_.ptr_ty_));
      e_.builder_.CreateCall(it->second, args);
      return;
    }
    for (unsigned i = 0; i < hs.fields.size(); ++i) {
      member(e_.builder_.CreateStructGEP(e_.struct_types_[st->struct_id], ptr,
                                         e_.member_slot(type, i)),
             hs.fields[i].type);
    }
  } else if (const auto* tt = std::get_if<TupleType>(&kind)) {
    for (unsigned i = 0; i < tt->elems.size(); ++i) {
      member(e_.builder_.CreateStructGEP(e_.lower_type(type), ptr, i), tt->elems[i]);
    }
  } else if (const auto* at = std::get_if<ArrayType>(&kind)) {
    for (std::uint64_t i = 0; i < at->length; ++i) {
      member(e_.builder_.CreateGEP(e_.lower_type(at->elem), ptr,
                                   {llvm::ConstantInt::get(e_.size_ty_, i)}),
             at->elem);
    }
  } else if (const auto* et = std::get_if<EnumType>(&kind)) {
    const auto& variants = e_.hir_.enums[et->enum_id].variants;
    e_.emit_drop_variants(ptr, e_.lower_type(type), variants.size(), [&](std::size_t v) {
      const auto& payload = variants[v].payload;
      for (std::uint32_t i = 0; i < payload.size(); ++i) {
        member(e_.enum_payload_ptr(ptr, et->enum_id, static_cast<std::uint32_t>(v), i), payload[i]);
      }
    });
  } else if (const auto* ut = std::get_if<UnionType>(&kind)) {
    e_.emit_drop_variants(ptr, e_.lower_type(type), ut->members.size(), [&](std::size_t m) {
      member(e_.builder_.CreateStructGEP(e_.lower_type(type), ptr, 1), ut->members[m]);
    });
  }
}

llvm::Function* Relocation::relocate_lent_glue(TypeId type) {
  if (const auto it = e_.relocate_lent_glue_.find(type); it != e_.relocate_lent_glue_.end())
    return it->second;
  return e_.emit_helper_fn(
      support::format("__slang_relocate_lent_{}", e_.hir_.types.to_string(type)), e_.void_ty_,
      {e_.ptr_ty_, e_.ptr_ty_}, [&](llvm::Function* fn) {
        e_.relocate_lent_glue_[type] = fn;
        emit_relocate_lent(type, fn->getArg(0), fn->getArg(1));
        e_.builder_.CreateRetVoid();
      });
}

void Relocation::relocate_target(TypeId type, llvm::Value* at, llvm::Value* from) {
  if (type_needs_relocate(e_.hir_, type))
    emit_relocate_at(at, type, from, llvm::ConstantPointerNull::get(e_.ptr_ty_));
  if (type_lends_owners(e_.hir_, type))
    e_.builder_.CreateCall(relocate_lent_glue(type), {at, from});
}

void Relocation::emit_relocate_lent(TypeId type, llvm::Value* ptr, llvm::Value* from) {
  llvm::IRBuilder<>& b = e_.builder_;
  const auto member = [&](llvm::Value* at, TypeId t) {
    if (type_lends_owners(e_.hir_, t))
      b.CreateCall(relocate_lent_glue(t), {at, from});
  };
  const auto each = [&](llvm::Value* first, llvm::Value* count, TypeId elem, const auto& visit) {
    llvm::Function* fn = b.GetInsertBlock()->getParent();
    llvm::BasicBlock* before = b.GetInsertBlock();
    auto* body = llvm::BasicBlock::Create(e_.ctx_, "each", fn);
    auto* done = llvm::BasicBlock::Create(e_.ctx_, "each.done", fn);
    llvm::Value* zero = llvm::ConstantInt::get(e_.size_ty_, 0);
    b.CreateCondBr(b.CreateICmpEQ(count, zero), done, body);
    b.SetInsertPoint(body);
    llvm::PHINode* i = b.CreatePHI(e_.size_ty_, 2, "i");
    i->addIncoming(zero, before);
    visit(b.CreateGEP(e_.storage_type(elem), first, {i}));
    llvm::Value* next = b.CreateAdd(i, llvm::ConstantInt::get(e_.size_ty_, 1));
    i->addIncoming(next, b.GetInsertBlock());
    b.CreateCondBr(b.CreateICmpEQ(next, count), done, body);
    b.SetInsertPoint(done);
  };
  const auto& kind = e_.hir_.types.get(type).kind;
  if (const auto* pointer = std::get_if<PointerType>(&kind)) {
    llvm::Value* lent = b.CreateLoad(e_.lower_type(type), ptr);
    if (std::holds_alternative<InterfaceType>(e_.hir_.types.get(pointer->pointee).kind)) {
      b.CreateCall(e_.rt_fn("slang_rt_object_relocate"),
                   {b.CreateExtractValue(lent, 1), b.CreateExtractValue(lent, 0), from,
                    llvm::ConstantPointerNull::get(e_.ptr_ty_)});
      return;
    }
    if (pointer->is_region_fat)
      lent = b.CreateExtractValue(lent, 0);
    relocate_target(pointer->pointee, lent, from);
  } else if (const auto* slice = std::get_if<SliceType>(&kind)) {
    llvm::Value* lent = b.CreateLoad(e_.lower_type(type), ptr);
    each(b.CreateExtractValue(lent, 0), b.CreateExtractValue(lent, 1), slice->elem,
         [&](llvm::Value* at) { relocate_target(slice->elem, at, from); });
  } else if (const auto* st = std::get_if<StructType>(&kind)) {
    const auto& fields = e_.hir_.structs[st->struct_id].fields;
    for (unsigned i = 0; i < fields.size(); ++i)
      member(b.CreateStructGEP(e_.struct_types_[st->struct_id], ptr, e_.member_slot(type, i)),
             fields[i].type);
  } else if (const auto* tuple = std::get_if<TupleType>(&kind)) {
    for (unsigned i = 0; i < tuple->elems.size(); ++i)
      member(b.CreateStructGEP(e_.lower_type(type), ptr, i), tuple->elems[i]);
  } else if (const auto* array = std::get_if<ArrayType>(&kind)) {
    each(ptr, llvm::ConstantInt::get(e_.size_ty_, array->length), array->elem,
         [&](llvm::Value* at) { member(at, array->elem); });
  } else if (const auto* en = std::get_if<EnumType>(&kind)) {
    const auto& variants = e_.hir_.enums[en->enum_id].variants;
    e_.emit_drop_variants(ptr, e_.lower_type(type), variants.size(), [&](std::size_t v) {
      const auto& payload = variants[v].payload;
      for (std::uint32_t i = 0; i < payload.size(); ++i)
        member(e_.enum_payload_ptr(ptr, en->enum_id, static_cast<std::uint32_t>(v), i), payload[i]);
    });
  } else if (const auto* un = std::get_if<UnionType>(&kind)) {
    e_.emit_drop_variants(ptr, e_.lower_type(type), un->members.size(), [&](std::size_t m) {
      member(b.CreateStructGEP(e_.lower_type(type), ptr, 1), un->members[m]);
    });
  }
}

llvm::Value* Relocation::emit_region_alloc(const HirCall& call) {
  const auto vals = e_.emit_operands(call.args);
  // `r` points at the slot that holds the region's handle.
  llvm::Value* region = e_.builder_.CreateLoad(e_.ptr_ty_, vals[0]);
  const TypeId type = call.args[1]->type;
  llvm::Type* ty = e_.storage_type(type);
  const auto [size, align] = e_.size_and_align(ty);
  llvm::Value* mem = e_.builder_.CreateCall(e_.rt_fn("slang_rt_region_alloc"),
                                            {region, llvm::ConstantInt::get(e_.i64_ty_, size),
                                             llvm::ConstantInt::get(e_.i64_ty_, align)});
  if (vals[1] != nullptr && !vals[1]->getType()->isVoidTy() && vals[1]->getType() == ty)
    e_.builder_.CreateStore(vals[1], mem);
  if (type_needs_drop(e_.hir_, type)) {
    e_.builder_.CreateCall(e_.rt_fn("slang_rt_region_defer_drop"),
                           {region, mem, CleanupEmitter(e_).region_dtor(type)});
  }
  return mem;
}

} // namespace slang::codegen
