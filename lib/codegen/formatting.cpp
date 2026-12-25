/// @file
/// @brief Turns values into text, as `fmt` and string interpolation do.

#include "formatting.hpp"

#include "cleanup.hpp"
#include "comparison.hpp"
#include "ir_emitter_impl.hpp"
#include "packed.hpp"

#include "slang/ast/operators.hpp"
#include "slang/hir/expressions.hpp"
#include "slang/hir/packed.hpp"
#include "slang/support/format.hpp"

#include <llvm/IR/BasicBlock.h>
#include <llvm/IR/Constants.h>
#include <llvm/IR/Instructions.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

namespace slang::codegen {

using namespace slang::hir;

namespace {

/// @brief Returns the canonical name of a struct or an enum, which its methods start with.
/// @param kind Type.
/// @return Empty for other types.
std::string nominal_name(const Type::Kind& kind) {
  if (const auto* st = std::get_if<StructType>(&kind))
    return st->name;
  if (const auto* et = std::get_if<EnumType>(&kind))
    return et->name;
  return {};
}

} // namespace

void Formatting::emit_buf_call(std::string_view method, std::initializer_list<llvm::Value*> args) {
  e_.builder_.CreateCall(e_.fn_map_.at(support::format("std.core.FmtBuf.{}", method)), args);
}

void Formatting::emit_append_cstr(llvm::Value* buf, std::string_view text) {
  if (!text.empty())
    emit_buf_call("write_str", {buf, e_.make_slang_str(text)});
}

llvm::Constant* Formatting::format_spec(const ast::FormatSpec* spec) {
  if (spec == nullptr)
    return llvm::ConstantPointerNull::get(e_.ptr_ty_);
  // As SlangFmtSpec in the runtime.
  const auto byte = [this](unsigned char value) {
    return llvm::ConstantInt::get(e_.i8_ty_, value);
  };
  const auto letter = [&](char value) {
    return byte(static_cast<unsigned char>(value));
  };
  auto* value = llvm::ConstantStruct::getAnon(
      e_.ctx_, {llvm::ConstantInt::get(e_.i32_ty_, spec->fill),
                llvm::ConstantInt::get(e_.i32_ty_, spec->width.value_or(0)),
                // None is -1.
                llvm::ConstantInt::get(e_.i32_ty_, spec->precision.value_or(~0U)),
                letter(spec->align), letter(spec->sign), letter(spec->type),
                byte(spec->alternate ? 1 : 0), byte(spec->zero_pad ? 1 : 0)});
  auto* global = new llvm::GlobalVariable(e_.mod_, value->getType(), true,
                                          llvm::GlobalValue::PrivateLinkage, value, "fmt.spec");
  global->setUnnamedAddr(llvm::GlobalValue::UnnamedAddr::Global);
  return global;
}

bool Formatting::emit_number_fmt(llvm::Value* buf, llvm::Value* val, TypeId ty,
                                 const ast::FormatSpec* spec) {
  const auto& kind = e_.hir_.types.get(ty).kind;
  const auto call = [&](const char* name, llvm::Value* number) {
    e_.builder_.CreateCall(e_.rt_fn_named(name), {buf, number, format_spec(spec)});
  };
  if (std::holds_alternative<FloatType>(kind)) {
    call(val->getType()->isFloatTy() ? "slang_rt_fmt_f32" : "slang_rt_fmt_f64", val);
  } else if (std::holds_alternative<BigIntType>(kind)) {
    call("slang_rt_fmt_bigint", val);
  } else if (std::holds_alternative<BigRatType>(kind)) {
    call("slang_rt_fmt_bigrat", val);
  } else if (std::holds_alternative<BigFloatType>(kind)) {
    call("slang_rt_fmt_bigfloat", val);
  } else if (!e_.hir_.types.is_integer(ty)) {
    return false;
  } else if (val->getType()->getIntegerBitWidth() > 64) {
    llvm::Value* big = e_.emit_big_cast(val, ty, e_.hir_.types.bigint_ty());
    call("slang_rt_fmt_bigint", big);
    e_.builder_.CreateCall(e_.rt_fn("slang_rt_bigint_drop"), {big});
  } else {
    const bool is_unsigned = e_.is_unsigned_type(ty);
    llvm::Value* word = e_.coerce_to_i64(val, ty);
    if (spec == nullptr)
      emit_buf_call(is_unsigned ? "write_u64" : "write_i64", {buf, word});
    else
      call(is_unsigned ? "slang_rt_fmt_u64" : "slang_rt_fmt_i64", word);
  }
  return true;
}

void Formatting::emit_format_part(llvm::Value* buf, llvm::Value* val, TypeId ty,
                                  const ast::FormatSpec* spec) {
  if (spec == nullptr)
    return emit_value_to_fmt_buf(buf, val, ty, Shown::Plain);
  if (spec->type == 'p')
    return emit_address_fmt(buf, val, ty);
  if (emit_number_fmt(buf, val, ty, spec))
    return;
  // The `String` in the buffer holds its length after its address.
  llvm::Value* length =
      e_.builder_.CreateStructGEP(e_.lower_type(e_.hir_.types.string_ty()), buf, 1);
  llvm::Value* start = e_.builder_.CreateLoad(e_.size_ty_, length);
  emit_value_to_fmt_buf(buf, val, ty, spec->type == 'r' ? Shown::AsCode : Shown::Plain);
  if (spec->width.has_value())
    e_.builder_.CreateCall(e_.rt_fn("slang_rt_fmt_pad"),
                           {buf, e_.for_runtime(start), format_spec(spec)});
}

void Formatting::emit_value_to_fmt_buf(llvm::Value* buf, llvm::Value* val, TypeId ty, Shown shown) {
  emit_value_to_fmt_buf(buf, val, ty, shown_as(shown));
}

void Formatting::emit_value_to_fmt_buf(llvm::Value* buf, llvm::Value* val, TypeId ty,
                                       llvm::Value* shown) {
  if (is_formatted_in_parts(ty)) {
    e_.builder_.CreateCall(formatter(ty), {e_.spill(val, "fmt.value"), buf, shown});
    return;
  }
  const auto& kind = e_.hir_.types.get(ty).kind;
  if (std::holds_alternative<FloatType>(kind)) {
    // Inside another value and as code, a float has a point: `3.0`.
    static constexpr ast::FormatSpec kWithPoint{.raw = {}, .span = {}, .type = 'r'};
    emit_if_shown(
        shown, {Shown::Part, Shown::AsCode}, [&] { emit_number_fmt(buf, val, ty, &kWithPoint); },
        [&] { emit_number_fmt(buf, val, ty, nullptr); });
    return;
  }
  if (emit_number_fmt(buf, val, ty, nullptr))
    return;
  if (std::holds_alternative<StrType>(kind)) {
    emit_text_fmt(buf, val, shown);
  } else if (ty == e_.hir_.types.string_ty()) {
    llvm::Value* text = emit_string_view(e_.spill(val, "text"));
    emit_if_shown(
        shown, {Shown::AsCode},
        [&] {
          emit_append_cstr(buf, "String(");
          emit_text_fmt(buf, text, shown);
          emit_append_cstr(buf, ")");
        },
        [&] { emit_text_fmt(buf, text, shown); });
  } else if (std::holds_alternative<BoolType>(kind)) {
    emit_buf_call("write_str", {buf, e_.builder_.CreateSelect(val, e_.make_slang_str("true"),
                                                              e_.make_slang_str("false"))});
  } else if (std::holds_alternative<CharType>(kind)) {
    emit_if_shown(
        shown, {Shown::Part, Shown::AsCode},
        [&] { e_.builder_.CreateCall(e_.rt_fn("slang_rt_fmt_char_repr"), {buf, val}); },
        [&] { emit_buf_call("write_char", {buf, val}); });
  } else if (std::holds_alternative<RawPtrType>(kind)) {
    e_.builder_.CreateCall(e_.rt_fn("slang_rt_fmt_ptr"), {buf, val});
  } else if (const auto* ptr = std::get_if<PointerType>(&kind)) {
    emit_target_fmt(buf, val, ptr->pointee, shown);
  } else if (std::holds_alternative<VoidType>(kind)) {
    emit_append_cstr(buf, "()");
  } else {
    // Functions, tasks, channels, and regions have nothing to show.
    emit_append_cstr(buf, support::format("<{}>", e_.hir_.types.to_string(ty)));
  }
}

void Formatting::emit_text_fmt(llvm::Value* buf, llvm::Value* text, llvm::Value* shown) {
  emit_if_shown(
      shown, {Shown::Part, Shown::AsCode},
      [&] {
        e_.builder_.CreateCall(e_.rt_fn("slang_rt_fmt_str_repr"),
                               {buf, e_.builder_.CreateExtractValue(text, 0),
                                e_.for_runtime(e_.builder_.CreateExtractValue(text, 1))});
      },
      [&] { emit_buf_call("write_str", {buf, text}); });
}

void Formatting::emit_target_fmt(llvm::Value* buf, llvm::Value* pointer, TypeId pointee,
                                 llvm::Value* shown) {
  // Only the table beside the address knows what an interface stands for.
  const bool is_object = pointer->getType()->isStructTy();
  llvm::Value* address = is_object ? e_.builder_.CreateExtractValue(pointer, 0) : pointer;
  const auto show_address = [&] {
    e_.builder_.CreateCall(e_.rt_fn("slang_rt_fmt_ptr"), {buf, address});
  };
  if (is_object)
    return show_address();
  const auto show_value = [&] {
    emit_place_fmt(buf, address, pointee, shown);
  };
  // `next: *Node` in a `Node` may lead back to where printing began.
  if (leads_back(pointee))
    emit_if_shown(shown, {Shown::Part}, show_address, show_value);
  else
    show_value();
}

void Formatting::emit_address_fmt(llvm::Value* buf, llvm::Value* val, TypeId ty) {
  const auto& kind = e_.hir_.types.get(ty).kind;
  llvm::Value* pointer = val;
  TypeId pointee = kInvalidTypeId;
  if (const auto* ptr = std::get_if<PointerType>(&kind)) {
    pointee = ptr->pointee;
  } else if (const auto holder = holder_of(ty)) {
    pointer = emit_method_call(holder->deref, {e_.spill(val, "fmt.value")});
    pointee = holder->pointee;
  }
  const bool is_object = pointer->getType()->isStructTy();
  llvm::Value* address = is_object ? e_.builder_.CreateExtractValue(pointer, 0) : pointer;
  e_.builder_.CreateCall(e_.rt_fn("slang_rt_fmt_ptr"), {buf, address});
  if (is_object || pointee == kInvalidTypeId)
    return;
  emit_append_cstr(buf, " -> ");
  emit_place_fmt(buf, address, pointee, shown_as(Shown::Part));
}

llvm::Constant* Formatting::shown_as(Shown shown) const {
  return llvm::ConstantInt::get(e_.i32_ty_, static_cast<std::uint32_t>(shown));
}

llvm::Value* Formatting::shown_as_part(llvm::Value* shown) {
  return e_.builder_.CreateOr(shown, shown_as(Shown::Part));
}

void Formatting::emit_if_shown(llvm::Value* shown, std::initializer_list<Shown> ways,
                               llvm::function_ref<void()> then,
                               llvm::function_ref<void()> otherwise) {
  std::uint32_t mask = 0;
  for (const Shown way : ways)
    mask |= static_cast<std::uint32_t>(way);
  if (const auto* known = llvm::dyn_cast<llvm::ConstantInt>(shown)) {
    (known->getZExtValue() & mask) != 0 ? then() : otherwise();
    return;
  }
  auto* then_bb = llvm::BasicBlock::Create(e_.ctx_, "shown.so", e_.cur_llvm_fn_);
  auto* else_bb = llvm::BasicBlock::Create(e_.ctx_, "shown.else", e_.cur_llvm_fn_);
  auto* done = llvm::BasicBlock::Create(e_.ctx_, "shown.end", e_.cur_llvm_fn_);
  llvm::Value* bits = e_.builder_.CreateAnd(shown, llvm::ConstantInt::get(e_.i32_ty_, mask));
  e_.builder_.CreateCondBr(e_.builder_.CreateIsNotNull(bits), then_bb, else_bb);
  e_.builder_.SetInsertPoint(then_bb);
  then();
  e_.builder_.CreateBr(done);
  e_.builder_.SetInsertPoint(else_bb);
  otherwise();
  e_.builder_.CreateBr(done);
  e_.builder_.SetInsertPoint(done);
}

bool Formatting::is_formatted_in_parts(TypeId ty) const {
  if (ty == e_.hir_.types.string_ty())
    return false;
  const auto& kind = e_.hir_.types.get(ty).kind;
  return std::holds_alternative<StructType>(kind) || std::holds_alternative<EnumType>(kind) ||
         std::holds_alternative<ArrayType>(kind) || std::holds_alternative<SimdType>(kind) ||
         std::holds_alternative<SliceType>(kind) || std::holds_alternative<TupleType>(kind) ||
         std::holds_alternative<UnionType>(kind) || std::holds_alternative<AnyType>(kind);
}

llvm::Function* Formatting::formatter(TypeId ty) {
  const std::string name = support::format("__slang_fmt_{}", e_.hir_.types.to_string(ty));
  if (llvm::Function* existing = e_.mod_.getFunction(name))
    return existing;
  return e_.emit_helper_fn(
      name, e_.void_ty_, {e_.ptr_ty_, e_.ptr_ty_, e_.i32_ty_}, [&](llvm::Function* fn) {
        llvm::Value* place = fn->getArg(0);
        llvm::Value* buf = fn->getArg(1);
        llvm::Value* shown = fn->getArg(2);
        const auto load = [&](llvm::Type* type) {
          return e_.builder_.CreateLoad(type, place);
        };
        const auto& kind = e_.hir_.types.get(ty).kind;
        if (std::holds_alternative<StructType>(kind) || std::holds_alternative<EnumType>(kind)) {
          emit_nominal_fmt(place, buf, shown, ty);
        } else if (const auto* at = std::get_if<ArrayType>(&kind)) {
          emit_elements_fmt(buf, place, llvm::ConstantInt::get(e_.size_ty_, at->length), at->elem,
                            shown);
        } else if (const auto* sv = std::get_if<SimdType>(&kind)) {
          emit_elements_fmt(buf, place, llvm::ConstantInt::get(e_.size_ty_, sv->lanes), sv->elem,
                            shown);
        } else if (const auto* sl = std::get_if<SliceType>(&kind)) {
          llvm::Value* slice = load(e_.lower_type(ty));
          emit_elements_fmt(buf, e_.builder_.CreateExtractValue(slice, 0),
                            e_.builder_.CreateExtractValue(slice, 1), sl->elem, shown);
        } else if (const auto* tt = std::get_if<TupleType>(&kind)) {
          llvm::Value* tuple = load(e_.lower_type(ty));
          emit_append_cstr(buf, "(");
          for (std::size_t i = 0; i < tt->elems.size(); ++i) {
            if (i > 0)
              emit_append_cstr(buf, ", ");
            emit_value_to_fmt_buf(buf,
                                  e_.builder_.CreateExtractValue(tuple, static_cast<unsigned>(i)),
                                  tt->elems[i], shown_as_part(shown));
          }
          emit_append_cstr(buf, ")");
        } else if (const auto* ut = std::get_if<UnionType>(&kind)) {
          emit_union_fmt(buf, place, ty, *ut, shown);
        } else {
          llvm::Value* any = load(e_.any_ty_);
          e_.builder_.CreateCall(e_.rt_fn("slang_rt_fmt_any"),
                                 {buf, e_.builder_.CreateExtractValue(any, 0),
                                  e_.builder_.CreateExtractValue(any, 1), shown});
        }
        e_.builder_.CreateRetVoid();
      });
}

llvm::Value* Formatting::emit_method_call(const std::string& name, std::vector<llvm::Value*> args) {
  if (e_.fn_meta_.at(name)->allocates)
    args.push_back(llvm::ConstantPointerNull::get(e_.ptr_ty_));
  return e_.builder_.CreateCall(e_.fn_map_.at(name), args);
}

std::optional<Formatting::Holder> Formatting::holder_of(TypeId ty) const {
  const auto& kind = e_.hir_.types.get(ty).kind;
  std::string deref = support::format("{}.op deref", nominal_name(kind));
  const auto found = e_.fn_meta_.find(deref);
  if (found == e_.fn_meta_.end() || !e_.fn_map_.contains(deref))
    return std::nullopt;
  const auto* ptr = std::get_if<PointerType>(&e_.hir_.types.get(found->second->ret_type).kind);
  if (ptr == nullptr)
    return std::nullopt;
  const auto* st = std::get_if<StructType>(&kind);
  return Holder{.deref = std::move(deref),
                .pointee = ptr->pointee,
                .is_shared = st == nullptr || st->origin.base != "std.core.Owned"};
}

bool Formatting::leads_back(TypeId start) const {
  // Each type once for a way that only its owner can go, and once for a shared one.
  using Step = std::pair<TypeId, bool>;
  std::set<Step> seen;
  std::vector<Step> open{{start, false}};
  while (!open.empty()) {
    const auto [type, was_shared] = open.back();
    open.pop_back();
    bool found = false;
    const auto visit = [&](TypeId part, bool is_shared) {
      const Step step{part, was_shared || is_shared};
      found = found || step == Step{start, true};
      if (seen.insert(step).second)
        open.push_back(step);
    };
    const auto visit_all = [&](const std::vector<TypeId>& parts, bool is_shared) {
      for (const TypeId part : parts)
        visit(part, is_shared);
    };
    std::visit(
        [&]<typename K>(const K& kind) {
          if constexpr (std::is_same_v<K, AnyType> || std::is_same_v<K, InterfaceType>) {
            found = true; // Nobody knows what is behind it.
          } else if constexpr (std::is_same_v<K, PointerType>) {
            visit(kind.pointee, true);
          } else if constexpr (std::is_same_v<K, SliceType> || std::is_same_v<K, ArrayType>) {
            visit(kind.elem, false);
          } else if constexpr (std::is_same_v<K, TupleType>) {
            visit_all(kind.elems, false);
          } else if constexpr (std::is_same_v<K, UnionType>) {
            visit_all(kind.members, false);
          } else if constexpr (std::is_same_v<K, StructType>) {
            for (const auto& field : e_.hir_.structs[kind.struct_id].fields)
              visit(field.type, false);
            // Only its arguments say what a container has behind its address.
            const auto holder = holder_of(type);
            visit_all(kind.origin.args, holder.has_value() && holder->is_shared);
          } else if constexpr (std::is_same_v<K, EnumType>) {
            for (const auto& variant : e_.hir_.enums[kind.enum_id].variants)
              visit_all(variant.payload, false);
          }
        },
        e_.hir_.types.get(type).kind);
    if (found)
      return true;
  }
  return false;
}

void Formatting::emit_nominal_fmt(llvm::Value* place, llvm::Value* buf, llvm::Value* shown,
                                  TypeId ty) {
  const auto& kind = e_.hir_.types.get(ty).kind;
  const std::string type_name = nominal_name(kind);
  const std::string fmt = support::format("{}.fmt", type_name);
  const std::string repr = support::format("{}.repr", type_name);
  const bool has_fmt = e_.fn_map_.contains(fmt);
  const bool has_repr = e_.fn_map_.contains(repr);
  const auto holder = holder_of(ty);
  const auto show_parts = [&] {
    if (const auto* st = std::get_if<StructType>(&kind))
      emit_struct_fmt(buf, place, *st, ty, shown);
    else
      emit_enum_fmt(buf, place, std::get<EnumType>(kind), ty, shown);
  };
  const auto show_target = [&] {
    llvm::Value* target = emit_method_call(holder->deref, {place});
    if (holder->is_shared || target->getType()->isStructTy())
      emit_target_fmt(buf, target, holder->pointee, shown);
    else
      emit_place_fmt(buf, target, holder->pointee, shown);
  };
  const auto show = [&] {
    if (!has_fmt && !has_repr)
      return holder ? show_target() : show_parts();
    emit_if_shown(
        shown, {Shown::AsCode},
        [&] {
          if (has_repr)
            emit_method_call(repr, {place, buf});
          else
            holder ? show_target() : show_parts();
        },
        [&] {
          if (has_fmt)
            emit_method_call(fmt, {place, buf});
          else if (holder)
            show_target();
          else
            emit_method_call(repr, {place, buf});
        });
  };
  // Owners in a cycle, such as an `Rc![Node]` in a `Node`, lead back like pointers.
  if ((has_fmt || has_repr) && holder && holder->is_shared && leads_back(holder->pointee))
    emit_if_shown(shown, {Shown::Part}, show_target, show);
  else
    show();
}

void Formatting::emit_elements_fmt(llvm::Value* buf, llvm::Value* first, llvm::Value* count,
                                   TypeId elem, llvm::Value* shown) {
  shown = shown_as_part(shown);
  emit_append_cstr(buf, "[");
  llvm::Type* elem_ty = e_.lower_type(elem);
  llvm::Value* zero = llvm::ConstantInt::get(e_.size_ty_, 0);
  auto* entry = e_.builder_.GetInsertBlock();
  auto* loop = llvm::BasicBlock::Create(e_.ctx_, "elem.loop", e_.cur_llvm_fn_);
  auto* comma = llvm::BasicBlock::Create(e_.ctx_, "elem.comma", e_.cur_llvm_fn_);
  auto* body = llvm::BasicBlock::Create(e_.ctx_, "elem.body", e_.cur_llvm_fn_);
  auto* done = llvm::BasicBlock::Create(e_.ctx_, "elem.done", e_.cur_llvm_fn_);
  auto* check = llvm::BasicBlock::Create(e_.ctx_, "elem.check", e_.cur_llvm_fn_);
  e_.builder_.CreateBr(loop);
  e_.builder_.SetInsertPoint(loop);
  auto* index = e_.builder_.CreatePHI(e_.size_ty_, 2, "index");
  index->addIncoming(zero, entry);
  e_.builder_.CreateCondBr(e_.builder_.CreateICmpEQ(index, count), done, check);
  e_.builder_.SetInsertPoint(check);
  e_.builder_.CreateCondBr(e_.builder_.CreateICmpEQ(index, zero), body, comma);
  e_.builder_.SetInsertPoint(comma);
  emit_append_cstr(buf, ", ");
  e_.builder_.CreateBr(body);
  e_.builder_.SetInsertPoint(body);
  emit_place_fmt(buf, elem_ty->isVoidTy() ? first : e_.builder_.CreateGEP(elem_ty, first, index),
                 elem, shown);
  index->addIncoming(e_.builder_.CreateAdd(index, llvm::ConstantInt::get(e_.size_ty_, 1)),
                     e_.builder_.GetInsertBlock());
  e_.builder_.CreateBr(loop);
  e_.builder_.SetInsertPoint(done);
  emit_append_cstr(buf, "]");
}

void Formatting::emit_union_fmt(llvm::Value* buf, llvm::Value* place, TypeId ty,
                                const UnionType& type, llvm::Value* shown) {
  llvm::Type* union_ty = e_.lower_type(ty);
  llvm::Value* tag =
      e_.builder_.CreateLoad(e_.i32_ty_, e_.builder_.CreateStructGEP(union_ty, place, 0));
  auto* done = llvm::BasicBlock::Create(e_.ctx_, "union.end", e_.cur_llvm_fn_);
  auto* sw = e_.builder_.CreateSwitch(tag, done, static_cast<unsigned>(type.members.size()));
  for (std::size_t i = 0; i < type.members.size(); ++i) {
    const TypeId member = type.members[i];
    auto* bb = llvm::BasicBlock::Create(e_.ctx_, "union.member", e_.cur_llvm_fn_);
    sw->addCase(llvm::ConstantInt::get(e_.i32_ty_, i), bb);
    e_.builder_.SetInsertPoint(bb);
    emit_place_fmt(buf, e_.builder_.CreateStructGEP(union_ty, place, 1), member, shown);
    e_.builder_.CreateBr(done);
  }
  e_.builder_.SetInsertPoint(done);
}

void Formatting::emit_place_fmt(llvm::Value* buf, llvm::Value* place, TypeId ty,
                                llvm::Value* shown) {
  if (is_formatted_in_parts(ty)) {
    e_.builder_.CreateCall(formatter(ty), {place, buf, shown});
    return;
  }
  llvm::Type* type = e_.lower_type(ty);
  llvm::Value* value = type->isVoidTy() ? nullptr : e_.builder_.CreateLoad(type, place);
  emit_value_to_fmt_buf(buf, value, ty, shown);
}

llvm::Function* Formatting::any_formatter(TypeId ty) {
  return e_.emit_helper_fn(support::format("__slang_any_fmt_{}", e_.hir_.types.to_string(ty)),
                           e_.void_ty_, {e_.ptr_ty_, e_.ptr_ty_, e_.i32_ty_},
                           [&](llvm::Function* fn) {
                             emit_place_fmt(fn->getArg(1), fn->getArg(0), ty, fn->getArg(2));
                             e_.builder_.CreateRetVoid();
                           });
}

void Formatting::emit_type_name(llvm::Value* buf, TypeId ty, llvm::Value* shown) {
  const std::string code = e_.hir_.types.to_code(ty);
  // For people, `Option` says enough for `Option![i64]`.
  std::string_view name = std::string_view(code).substr(0, code.find("!["));
  name.remove_prefix(name.rfind('.') + 1);
  if (name == code)
    return emit_append_cstr(buf, code);
  emit_if_shown(
      shown, {Shown::AsCode}, [&] { emit_append_cstr(buf, code); },
      [&] { emit_append_cstr(buf, name); });
}

void Formatting::emit_struct_fmt(llvm::Value* buf, llvm::Value* place, const StructType& st,
                                 TypeId type_id, llvm::Value* shown) {
  const auto& hs = e_.hir_.structs[st.struct_id];
  emit_type_name(buf, type_id, shown);
  if (hs.fields.empty())
    return emit_append_cstr(buf, ".{}");
  llvm::StructType* type = e_.struct_types_[st.struct_id];
  llvm::Value* packed =
      hs.is_packed ? e_.builder_.CreateAlignedLoad(PackedEmitter(e_).packed_word_type(type), place,
                                                   llvm::Align(1))
                   : nullptr;
  emit_append_cstr(buf, ".{ ");
  for (std::size_t i = 0; i < hs.fields.size(); ++i) {
    const auto at = static_cast<unsigned>(i);
    if (i > 0)
      emit_append_cstr(buf, ", ");
    emit_append_cstr(buf, support::format("{}: ", hs.fields[i].name));
    if (packed != nullptr) {
      emit_value_to_fmt_buf(buf,
                            PackedEmitter(e_).field_of_word(packed, packed_offset(e_.hir_, hs, at),
                                                            hs.fields[i].type),
                            hs.fields[i].type, shown_as_part(shown));
    } else {
      emit_place_fmt(buf, e_.builder_.CreateStructGEP(type, place, e_.member_slot(type_id, at)),
                     hs.fields[i].type, shown_as_part(shown));
    }
  }
  emit_append_cstr(buf, " }");
}

void Formatting::emit_enum_fmt(llvm::Value* buf, llvm::Value* place, const EnumType& et,
                               TypeId type_id, llvm::Value* shown) {
  const auto& he = e_.hir_.enums[et.enum_id];
  emit_type_name(buf, type_id, shown);
  llvm::Value* tag = e_.builder_.CreateLoad(
      e_.i32_ty_, e_.builder_.CreateStructGEP(e_.enum_types_[et.enum_id], place, 0));
  auto* done = llvm::BasicBlock::Create(e_.ctx_, "enum.end", e_.cur_llvm_fn_);
  auto* sw = e_.builder_.CreateSwitch(tag, done, static_cast<unsigned>(he.variants.size()));
  for (const auto& v : he.variants) {
    auto* vbb =
        llvm::BasicBlock::Create(e_.ctx_, support::format("enum.{}", v.name), e_.cur_llvm_fn_);
    sw->addCase(llvm::ConstantInt::get(e_.i32_ty_, v.tag), vbb);
    e_.builder_.SetInsertPoint(vbb);
    emit_append_cstr(buf, support::format(".{}", v.name));
    if (!v.payload.empty()) {
      emit_append_cstr(buf, "(");
      for (std::size_t pi = 0; pi < v.payload.size(); ++pi) {
        if (pi > 0)
          emit_append_cstr(buf, ", ");
        llvm::Value* pv =
            e_.load_enum_payload(place, et.enum_id, v.tag, static_cast<std::uint32_t>(pi));
        emit_value_to_fmt_buf(buf, pv, v.payload[pi], shown_as_part(shown));
      }
      emit_append_cstr(buf, ")");
    }
    e_.builder_.CreateBr(done);
  }
  e_.builder_.SetInsertPoint(done);
}

void Formatting::emit_format_parts(llvm::Value* buf, const HirFormatExpr& f) {
  for (const auto& part : f.parts) {
    if (part.is_expr)
      emit_format_part(buf, e_.emit_borrow(part.expr.get()), part.expr->type,
                       part.spec.has_value() ? &*part.spec : nullptr);
    else
      emit_append_cstr(buf, part.text);
  }
}

llvm::Value* Formatting::emit_format_expr(const HirFormatExpr& f) {
  // Most values are short. Text that is too long for this moves once or twice.
  constexpr std::size_t kValueSize = 8;
  std::size_t size = 0;
  for (const auto& part : f.parts)
    size += part.is_expr ? kValueSize : part.text.size();
  const TypeId string = e_.hir_.types.string_ty();
  llvm::Value* empty = e_.builder_.CreateCall(
      e_.fn_map_.at("std.core.String.new"),
      {llvm::ConstantInt::get(e_.size_ty_, size),
       e_.builder_.CreateLoad(e_.ptr_ty_, e_.active_region_slot_, "fmt_reg")});
  // A value that leaves the function, as in `f"{read()?}"`, destroys it.
  const auto [buf, is_owned] = CleanupEmitter(e_).hold_temporary(empty, string);
  emit_format_parts(buf, f);
  CleanupEmitter(e_).set_flag(is_owned, false);
  return e_.builder_.CreateLoad(e_.lower_type(string), buf);
}

const HirExpr* Formatting::viewed_string(const HirExpr& expr) {
  if (const auto* slice = std::get_if<HirSlice>(&expr.kind))
    return viewed_string(*slice->target);
  const auto* call = std::get_if<HirCall>(&expr.kind);
  if (call == nullptr || call->args.size() != 1)
    return nullptr;
  if (call->callee_name == "$slang_string_view")
    return call->args.front().get();
  if (call->callee_name == "$slang_str_as_bytes")
    return viewed_string(*call->args.front());
  return nullptr;
}

llvm::Value* Formatting::emit_string_view(llvm::Value* place) {
  return e_.builder_.CreateCall(e_.fn_map_.at("std.core.String.view"), {place});
}

llvm::Value* Formatting::emit_string_lend(const HirExpr& string) {
  llvm::Value* place = e_.emit_lvalue_ptr(&string);
  return emit_string_view(place != nullptr ? place : e_.emit_referent(&string));
}

} // namespace slang::codegen
