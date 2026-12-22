/// @file
/// @brief Text: format strings, printing, and `String`.

#include "packed.hpp"
#include "formatting.hpp"
#include "cleanup.hpp"
#include "comparison.hpp"
#include "ir_emitter_impl.hpp"

#include "slang/hir/drop_info.hpp"
#include "slang/hir/packed.hpp"
#include "slang/hir/walk.hpp"
#include "slang/support/format.hpp"

#include <llvm/IR/BasicBlock.h>
#include <llvm/IR/Constants.h>
#include <llvm/IR/Instructions.h>

#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>
#include "slang/diag/codes.hpp"
#include "slang/ast/operators.hpp"
#include "slang/ast/types.hpp"
#include "slang/hir/expressions.hpp"

namespace slang::codegen {

using namespace slang::hir;

void Formatting::emit_buf_call(std::string_view method,
                              std::initializer_list<llvm::Value*> args)
{
    e_.builder_.CreateCall(
        e_.fn_map_.at(support::format("std.core.FmtBuf.{}", method)), args);
}

void Formatting::emit_append_cstr(llvm::Value* buf, std::string_view text)
{
    if (!text.empty())
        emit_buf_call("write_str", {buf, e_.make_slang_str(text)});
}

llvm::Constant* Formatting::format_spec(const ast::FormatSpec* spec)
{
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
        e_.ctx_,
        {llvm::ConstantInt::get(e_.i32_ty_, spec->fill),
         llvm::ConstantInt::get(e_.i32_ty_, spec->width.value_or(0)),
         // None is -1.
         llvm::ConstantInt::get(e_.i32_ty_, spec->precision.value_or(~0U)),
         letter(spec->align), letter(spec->sign), letter(spec->type),
         byte(spec->alternate ? 1 : 0), byte(spec->zero_pad ? 1 : 0)});
    auto* global = new llvm::GlobalVariable(
        e_.mod_, value->getType(), true, llvm::GlobalValue::PrivateLinkage, value,
        "fmt.spec");
    global->setUnnamedAddr(llvm::GlobalValue::UnnamedAddr::Global);
    return global;
}

bool Formatting::emit_number_fmt(llvm::Value* buf, llvm::Value* val, TypeId ty,
                                const ast::FormatSpec* spec)
{
    const auto& kind = e_.hir_.types.get(ty).kind;
    const auto call = [&](const char* name, llvm::Value* number) {
        e_.builder_.CreateCall(
            e_.rt_fn(name, e_.void_ty_, {e_.ptr_ty_, number->getType(), e_.ptr_ty_}),
            {buf, number, format_spec(spec)});
    };
    if (std::holds_alternative<FloatType>(kind)) {
        call("slang_rt_fmt_f64", val->getType()->isFloatTy()
                                     ? e_.builder_.CreateFPExt(val, e_.f64_ty_)
                                     : val);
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
        e_.builder_.CreateCall(e_.rt_fn("slang_rt_bigint_drop", e_.void_ty_, {e_.ptr_ty_}),
                            {big});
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
                                 const ast::FormatSpec* spec)
{
    if (spec == nullptr)
        return emit_value_to_fmt_buf(buf, val, ty, false);
    if (emit_number_fmt(buf, val, ty, spec))
        return;
    // The `String` in the buffer holds its length after its address.
    llvm::Value* length = e_.builder_.CreateStructGEP(
        e_.lower_type(e_.hir_.types.string_ty()), buf, 1);
    llvm::Value* start = e_.builder_.CreateLoad(e_.i64_ty_, length);
    emit_value_to_fmt_buf(buf, val, ty, spec->type == 'r');
    if (spec->width.has_value())
        e_.builder_.CreateCall(e_.rt_fn("slang_rt_fmt_pad", e_.void_ty_,
                                  {e_.ptr_ty_, e_.i64_ty_, e_.ptr_ty_}),
                            {buf, start, format_spec(spec)});
}

void Formatting::emit_value_to_fmt_buf(llvm::Value* buf, llvm::Value* val,
                                      TypeId ty, bool as_code)
{
    if (emit_number_fmt(buf, val, ty, nullptr))
        return;
    if (ty == e_.hir_.types.string_ty()) {
        val = emit_string_view(e_.spill(val, "text"));
        ty = e_.hir_.types.str_ty();
    }
    const auto& kind = e_.hir_.types.get(ty).kind;

    if (std::holds_alternative<StrType>(kind)) {
        if (as_code) {
            e_.builder_.CreateCall(
                e_.rt_fn("slang_rt_fmt_str_repr", e_.void_ty_,
                      {e_.ptr_ty_, e_.ptr_ty_, e_.i64_ty_}),
                {buf, e_.builder_.CreateExtractValue(val, 0),
                 e_.builder_.CreateExtractValue(val, 1)});
        } else {
            emit_buf_call("write_str", {buf, val});
        }
        return;
    }
    if (std::holds_alternative<BoolType>(kind)) {
        emit_buf_call("write_str",
                      {buf, e_.builder_.CreateSelect(val, e_.make_slang_str("true"),
                                                  e_.make_slang_str("false"))});
        return;
    }
    if (std::holds_alternative<CharType>(kind)) {
        if (as_code)
            e_.builder_.CreateCall(e_.rt_fn("slang_rt_fmt_char_repr", e_.void_ty_,
                                      {e_.ptr_ty_, e_.i32_ty_}),
                                {buf, val});
        else
            emit_buf_call("write_char", {buf, val});
        return;
    }
    if (std::holds_alternative<PointerType>(kind) ||
        std::holds_alternative<RawPtrType>(kind)) {
        llvm::Value* raw_ptr =
            val->getType()->isStructTy()
                ? e_.builder_.CreateExtractValue(val, 0)
                : val;
        e_.builder_.CreateCall(
            e_.rt_fn("slang_rt_fmt_ptr", e_.void_ty_, {e_.ptr_ty_, e_.ptr_ty_}),
            {buf, raw_ptr});
        return;
    }
    if (std::holds_alternative<VoidType>(kind)) {
        emit_append_cstr(buf, "()");
        return;
    }
    if (is_formatted_in_parts(ty)) {
        e_.builder_.CreateCall(formatter(ty),
                            {e_.spill(val, "fmt.value"), buf,
                             llvm::ConstantInt::get(e_.i32_ty_, as_code)});
        return;
    }
    // Functions, tasks, channels, and regions have nothing to show.
    emit_append_cstr(buf, support::format("<{}>", e_.hir_.types.to_string(ty)));
}

bool Formatting::is_formatted_in_parts(TypeId ty) const
{
    if (ty == e_.hir_.types.string_ty())
        return false;
    const auto& kind = e_.hir_.types.get(ty).kind;
    return std::holds_alternative<StructType>(kind) ||
           std::holds_alternative<EnumType>(kind) ||
           std::holds_alternative<ArrayType>(kind) ||
           std::holds_alternative<SimdType>(kind) ||
           std::holds_alternative<SliceType>(kind) ||
           std::holds_alternative<TupleType>(kind) ||
           std::holds_alternative<UnionType>(kind) ||
           std::holds_alternative<AnyType>(kind);
}

llvm::Function* Formatting::formatter(TypeId ty)
{
    const std::string name =
        support::format("__slang_fmt_{}", e_.hir_.types.to_string(ty));
    if (llvm::Function* existing = e_.mod_.getFunction(name))
        return existing;
    return e_.emit_helper_fn(
        name, e_.void_ty_, {e_.ptr_ty_, e_.ptr_ty_, e_.i32_ty_}, [&](llvm::Function* fn) {
            llvm::Value* place = fn->getArg(0);
            llvm::Value* buf = fn->getArg(1);
            llvm::Value* repr = fn->getArg(2);
            // A value inside a union or an enum is aligned to 8 at most.
            const auto load = [&](llvm::Type* type) {
                return e_.builder_.CreateAlignedLoad(type, place,
                                                  e_.payload_align(type));
            };
            const auto& kind = e_.hir_.types.get(ty).kind;
            if (const auto* st = std::get_if<StructType>(&kind)) {
                if (!emit_custom_fmt(place, buf, repr, st->name))
                    emit_struct_fmt(buf, place, *st, ty);
            } else if (const auto* et = std::get_if<EnumType>(&kind)) {
                if (!emit_custom_fmt(place, buf, repr, et->name))
                    emit_enum_fmt(buf, place, *et, ty);
            } else if (const auto* at = std::get_if<ArrayType>(&kind)) {
                emit_elements_fmt(
                    buf, place, llvm::ConstantInt::get(e_.i64_ty_, at->length),
                    at->elem);
            } else if (const auto* sv = std::get_if<SimdType>(&kind)) {
                emit_elements_fmt(
                    buf, place, llvm::ConstantInt::get(e_.i64_ty_, sv->lanes),
                    sv->elem);
            } else if (const auto* sl = std::get_if<SliceType>(&kind)) {
                llvm::Value* slice = load(e_.lower_type(ty));
                emit_elements_fmt(buf, e_.builder_.CreateExtractValue(slice, 0),
                                  e_.builder_.CreateExtractValue(slice, 1),
                                  sl->elem);
            } else if (const auto* tt = std::get_if<TupleType>(&kind)) {
                llvm::Value* tuple = load(e_.lower_type(ty));
                emit_append_cstr(buf, "(");
                for (std::size_t i = 0; i < tt->elems.size(); ++i) {
                    if (i > 0)
                        emit_append_cstr(buf, ", ");
                    emit_value_to_fmt_buf(
                        buf,
                        e_.builder_.CreateExtractValue(tuple,
                                                    static_cast<unsigned>(i)),
                        tt->elems[i], true);
                }
                emit_append_cstr(buf, ")");
            } else if (const auto* ut = std::get_if<UnionType>(&kind)) {
                emit_union_fmt(buf, place, ty, *ut, repr);
            } else {
                llvm::Value* any = load(e_.any_ty_);
                e_.builder_.CreateCall(
                    e_.rt_fn("slang_rt_fmt_any", e_.void_ty_,
                          {e_.ptr_ty_, e_.ptr_ty_, e_.ptr_ty_, e_.i32_ty_}),
                    {buf, e_.builder_.CreateExtractValue(any, 0),
                     e_.builder_.CreateExtractValue(any, 1), repr});
            }
            e_.builder_.CreateRetVoid();
        });
}

bool Formatting::emit_custom_fmt(llvm::Value* place, llvm::Value* buf,
                                llvm::Value* repr, const std::string& type_name)
{
    const std::string fmt_name = support::format("{}.fmt", type_name);
    const std::string repr_name = support::format("{}.repr", type_name);
    const bool has_repr = e_.fn_map_.contains(repr_name);
    const auto call = [&](const std::string& name) {
        std::vector<llvm::Value*> args{place, buf};
        if (e_.fn_meta_.at(name)->allocates)
            args.push_back(llvm::ConstantPointerNull::get(e_.ptr_ty_));
        e_.builder_.CreateCall(e_.fn_map_.at(name), args);
    };
    if (!e_.fn_map_.contains(fmt_name)) {
        if (has_repr)
            call(repr_name);
        return has_repr;
    }
    auto* fmt_bb = llvm::BasicBlock::Create(e_.ctx_, "fmt.text", e_.cur_llvm_fn_);
    auto* repr_bb = llvm::BasicBlock::Create(e_.ctx_, "fmt.repr", e_.cur_llvm_fn_);
    e_.builder_.CreateCondBr(
        e_.builder_.CreateICmpEQ(repr, llvm::ConstantInt::get(e_.i32_ty_, 0)), fmt_bb,
        repr_bb);
    e_.builder_.SetInsertPoint(fmt_bb);
    call(fmt_name);
    if (!has_repr) {
        // The caller writes the fields, and ends the function.
        e_.builder_.CreateRetVoid();
        e_.builder_.SetInsertPoint(repr_bb);
        return false;
    }
    auto* done = llvm::BasicBlock::Create(e_.ctx_, "fmt.done", e_.cur_llvm_fn_);
    e_.builder_.CreateBr(done);
    e_.builder_.SetInsertPoint(repr_bb);
    call(repr_name);
    e_.builder_.CreateBr(done);
    e_.builder_.SetInsertPoint(done);
    return true;
}

void Formatting::emit_elements_fmt(llvm::Value* buf, llvm::Value* first,
                                  llvm::Value* count, TypeId elem)
{
    emit_append_cstr(buf, "[");
    llvm::Type* elem_ty = e_.lower_type(elem);
    llvm::Value* zero = llvm::ConstantInt::get(e_.i64_ty_, 0);
    auto* entry = e_.builder_.GetInsertBlock();
    auto* loop = llvm::BasicBlock::Create(e_.ctx_, "elem.loop", e_.cur_llvm_fn_);
    auto* comma = llvm::BasicBlock::Create(e_.ctx_, "elem.comma", e_.cur_llvm_fn_);
    auto* body = llvm::BasicBlock::Create(e_.ctx_, "elem.body", e_.cur_llvm_fn_);
    auto* done = llvm::BasicBlock::Create(e_.ctx_, "elem.done", e_.cur_llvm_fn_);
    auto* check = llvm::BasicBlock::Create(e_.ctx_, "elem.check", e_.cur_llvm_fn_);
    e_.builder_.CreateBr(loop);
    e_.builder_.SetInsertPoint(loop);
    auto* index = e_.builder_.CreatePHI(e_.i64_ty_, 2, "index");
    index->addIncoming(zero, entry);
    e_.builder_.CreateCondBr(e_.builder_.CreateICmpEQ(index, count), done, check);
    e_.builder_.SetInsertPoint(check);
    e_.builder_.CreateCondBr(e_.builder_.CreateICmpEQ(index, zero), body, comma);
    e_.builder_.SetInsertPoint(comma);
    emit_append_cstr(buf, ", ");
    e_.builder_.CreateBr(body);
    e_.builder_.SetInsertPoint(body);
    llvm::Value* value =
        elem_ty->isVoidTy()
            ? nullptr
            : e_.builder_.CreateAlignedLoad(
                  elem_ty, e_.builder_.CreateGEP(elem_ty, first, index),
                  e_.payload_align(elem_ty));
    emit_value_to_fmt_buf(buf, value, elem, true);
    index->addIncoming(
        e_.builder_.CreateAdd(index, llvm::ConstantInt::get(e_.i64_ty_, 1)),
        e_.builder_.GetInsertBlock());
    e_.builder_.CreateBr(loop);
    e_.builder_.SetInsertPoint(done);
    emit_append_cstr(buf, "]");
}

void Formatting::emit_union_fmt(llvm::Value* buf, llvm::Value* place, TypeId ty,
                               const UnionType& type, llvm::Value* repr)
{
    llvm::Type* union_ty = e_.lower_type(ty);
    llvm::Value* tag = e_.builder_.CreateLoad(
        e_.i32_ty_, e_.builder_.CreateStructGEP(union_ty, place, 0));
    auto* done = llvm::BasicBlock::Create(e_.ctx_, "union.end", e_.cur_llvm_fn_);
    auto* sw = e_.builder_.CreateSwitch(tag, done,
                                     static_cast<unsigned>(type.members.size()));
    for (std::size_t i = 0; i < type.members.size(); ++i) {
        const TypeId member = type.members[i];
        auto* bb = llvm::BasicBlock::Create(e_.ctx_, "union.member", e_.cur_llvm_fn_);
        sw->addCase(llvm::ConstantInt::get(e_.i32_ty_, i), bb);
        e_.builder_.SetInsertPoint(bb);
        emit_place_fmt(buf, e_.builder_.CreateStructGEP(union_ty, place, 1),
                       member, repr);
        e_.builder_.CreateBr(done);
    }
    e_.builder_.SetInsertPoint(done);
}

void Formatting::emit_place_fmt(llvm::Value* buf, llvm::Value* place, TypeId ty,
                               llvm::Value* repr)
{
    if (is_formatted_in_parts(ty)) {
        e_.builder_.CreateCall(formatter(ty), {place, buf, repr});
        return;
    }
    llvm::Type* value_ty = e_.lower_type(ty);
    llvm::Value* value = value_ty->isVoidTy()
                             ? nullptr
                             : e_.builder_.CreateAlignedLoad(
                                   value_ty, place, e_.payload_align(value_ty));
    // Only text looks different when it is shown as code.
    if (ty != e_.hir_.types.str_ty() && ty != e_.hir_.types.string_ty() &&
        ty != e_.hir_.types.char_ty()) {
        emit_value_to_fmt_buf(buf, value, ty, false);
        return;
    }
    auto* text = llvm::BasicBlock::Create(e_.ctx_, "text.plain", e_.cur_llvm_fn_);
    auto* code = llvm::BasicBlock::Create(e_.ctx_, "text.code", e_.cur_llvm_fn_);
    auto* done = llvm::BasicBlock::Create(e_.ctx_, "text.end", e_.cur_llvm_fn_);
    e_.builder_.CreateCondBr(
        e_.builder_.CreateICmpEQ(repr, llvm::ConstantInt::get(e_.i32_ty_, 0)), text,
        code);
    e_.builder_.SetInsertPoint(text);
    emit_value_to_fmt_buf(buf, value, ty, false);
    e_.builder_.CreateBr(done);
    e_.builder_.SetInsertPoint(code);
    emit_value_to_fmt_buf(buf, value, ty, true);
    e_.builder_.CreateBr(done);
    e_.builder_.SetInsertPoint(done);
}

llvm::Function* Formatting::any_formatter(TypeId ty)
{
    return e_.emit_helper_fn(
        support::format("__slang_any_fmt_{}", e_.hir_.types.to_string(ty)), e_.void_ty_,
        {e_.ptr_ty_, e_.ptr_ty_, e_.i32_ty_}, [&](llvm::Function* fn) {
            emit_place_fmt(fn->getArg(1), fn->getArg(0), ty, fn->getArg(2));
            e_.builder_.CreateRetVoid();
        });
}

void Formatting::emit_struct_fmt(llvm::Value* buf, llvm::Value* place,
                                const StructType& st, TypeId type_id)
{
    const auto& hs = e_.hir_.structs[st.struct_id];
    const std::string name = e_.hir_.types.to_code(type_id);
    if (hs.fields.empty()) {
        emit_append_cstr(buf, support::format("{}.{{}}", name));
        return;
    }
    llvm::StructType* type = e_.struct_types_[st.struct_id];
    llvm::Value* packed =
        hs.is_packed ? e_.builder_.CreateAlignedLoad(PackedEmitter(e_).packed_word_type(type), place,
                                                  llvm::Align(1))
                     : nullptr;
    emit_append_cstr(buf, support::format("{}.{{ ", name));
    for (std::size_t i = 0; i < hs.fields.size(); ++i) {
        const auto at = static_cast<unsigned>(i);
        if (i > 0)
            emit_append_cstr(buf, ", ");
        emit_append_cstr(buf, support::format("{}: ", hs.fields[i].name));
        if (packed != nullptr) {
            emit_value_to_fmt_buf(
                buf,
                PackedEmitter(e_).field_of_word(packed, packed_offset(e_.hir_, hs, at),
                              hs.fields[i].type),
                hs.fields[i].type, true);
        } else {
            emit_place_fmt(buf,
                           e_.builder_.CreateStructGEP(type, place,
                                                    e_.member_slot(type_id, at)),
                           hs.fields[i].type,
                           llvm::ConstantInt::get(e_.i32_ty_, 1));
        }
    }
    emit_append_cstr(buf, " }");
}

void Formatting::emit_enum_fmt(llvm::Value* buf, llvm::Value* place,
                              const EnumType& et, TypeId type_id)
{
    const auto& he = e_.hir_.enums[et.enum_id];
    const std::string name = e_.hir_.types.to_code(type_id);
    llvm::Value* tag = e_.builder_.CreateLoad(
        e_.i32_ty_,
        e_.builder_.CreateStructGEP(e_.enum_types_[et.enum_id], place, 0));
    auto* done = llvm::BasicBlock::Create(e_.ctx_, "enum.end", e_.cur_llvm_fn_);
    auto* sw = e_.builder_.CreateSwitch(tag, done,
                                     static_cast<unsigned>(he.variants.size()));
    for (const auto& v : he.variants) {
        auto* vbb = llvm::BasicBlock::Create(
            e_.ctx_, support::format("enum.{}", v.name), e_.cur_llvm_fn_);
        sw->addCase(llvm::ConstantInt::get(e_.i32_ty_, v.tag), vbb);
        e_.builder_.SetInsertPoint(vbb);
        emit_append_cstr(buf, support::format("{}.{}", name, v.name));
        if (!v.payload.empty()) {
            emit_append_cstr(buf, "(");
            for (std::size_t pi = 0; pi < v.payload.size(); ++pi) {
                if (pi > 0)
                    emit_append_cstr(buf, ", ");
                llvm::Value* pv = e_.load_enum_payload(
                    place, et.enum_id, v.tag, static_cast<std::uint32_t>(pi));
                emit_value_to_fmt_buf(buf, pv, v.payload[pi], true);
            }
            emit_append_cstr(buf, ")");
        }
        e_.builder_.CreateBr(done);
    }
    e_.builder_.SetInsertPoint(done);
}

void Formatting::emit_format_parts(llvm::Value* buf, const HirFormatExpr& f)
{
    for (const auto& part : f.parts) {
        if (part.is_expr)
            emit_format_part(buf, e_.emit_borrow(part.expr.get()), part.expr->type,
                             part.spec.has_value() ? &*part.spec : nullptr);
        else
            emit_append_cstr(buf, part.text);
    }
}

llvm::Value* Formatting::emit_format_expr(const HirFormatExpr& f)
{
    // Most values are short. Text that is too long for this moves once or twice.
    constexpr std::size_t kValueSize = 8;
    std::size_t size = 0;
    for (const auto& part : f.parts)
        size += part.is_expr ? kValueSize : part.text.size();
    const TypeId string = e_.hir_.types.string_ty();
    llvm::Value* empty = e_.builder_.CreateCall(
        e_.fn_map_.at("std.core.String.new"),
        {llvm::ConstantInt::get(e_.i64_ty_, size),
         e_.builder_.CreateLoad(e_.ptr_ty_, e_.active_region_slot_, "fmt_reg")});
    // A value that leaves the function, as in `f"{read()?}"`, destroys it.
    const auto [buf, is_owned] = CleanupEmitter(e_).hold_temporary(empty, string);
    emit_format_parts(buf, f);
    CleanupEmitter(e_).set_flag(is_owned, false);
    return e_.builder_.CreateLoad(e_.lower_type(string), buf);
}

llvm::AllocaInst* Formatting::begin_print()
{
    const TypeId string = e_.hir_.types.string_ty();
    llvm::AllocaInst* buf = e_.create_entry_alloca(e_.lower_type(string), "print.buf");
    e_.builder_.CreateCall(e_.rt_fn("slang_rt_print_begin", e_.void_ty_, {e_.ptr_ty_}),
                        {buf});
    llvm::AllocaInst* flag = CleanupEmitter(e_).create_flag();
    CleanupEmitter(e_).set_flag(flag, true);
    CleanupEmitter(e_).push_drop(string, buf, flag, true);
    return buf;
}

void Formatting::end_print(llvm::Value* buf, bool newline, bool to_stderr)
{
    // It is left without memory, so destroying it afterwards does nothing.
    e_.builder_.CreateCall(
        e_.rt_fn("slang_rt_print_end", e_.void_ty_, {e_.ptr_ty_, e_.i32_ty_, e_.i32_ty_}),
        {buf, llvm::ConstantInt::get(e_.i32_ty_, newline),
         llvm::ConstantInt::get(e_.i32_ty_, to_stderr)});
}

bool Formatting::uses_buffer(const HirFormatExpr& f) const
{
    bool found = false;
    const TypeId buffer = e_.fn_meta_.at("std.core.FmtBuf.write_str")->locals[0].type;
    for (const auto& part : f.parts) {
        for_each_expression(part.expr.get(), [&](const HirExpr& e) {
            found = found || e.type == buffer;
        });
    }
    return found;
}

std::optional<llvm::Value*> Formatting::emit_print_call(const HirCall& call)
{
    // `buf.write_str(f"...")` needs no String, unless a value of the text writes
    // to the buffer as well.
    if (call.callee_name == "std.core.FmtBuf.write_str") {
        const auto* view = std::get_if<HirCall>(&call.args[1]->kind);
        const auto* text =
            view != nullptr && view->callee_name == "__slang_string_view"
                ? std::get_if<HirFormatExpr>(&view->args[0]->kind)
                : nullptr;
        if (text == nullptr || uses_buffer(*text))
            return std::nullopt;
        emit_format_parts(e_.emit_borrow(call.args[0].get()), *text);
        return nullptr;
    }

    // Built-in print / println / eprint / eprintln helpers.
    if (call.callee_name == "println" || call.callee_name == "print" ||
        call.callee_name == "eprintln" || call.callee_name == "eprint") {
        llvm::Value* buf = begin_print();
        for (std::size_t i = 0; i < call.args.size(); ++i) {
            if (i > 0)
                emit_append_cstr(buf, " ");
            const HirExpr& arg = *call.args[i];
            if (const auto* text = std::get_if<HirFormatExpr>(&arg.kind))
                emit_format_parts(buf, *text);
            else
                emit_value_to_fmt_buf(buf, e_.emit_borrow(&arg), arg.type, false);
        }
        end_print(buf, call.callee_name.ends_with("ln"),
                  call.callee_name.starts_with("e"));
        return nullptr;
    }

    if (call.callee_name == "dbg" && call.args.size() == 1) {
        llvm::Value* v = e_.emit_expr(call.args[0].get());
        llvm::Value* buf = begin_print();
        emit_append_cstr(buf, "[dbg] ");
        emit_value_to_fmt_buf(buf, v, call.args[0]->type, true);
        end_print(buf, true, true);
        return v;
    }
    return std::nullopt;
}

void Formatting::emit_panic_call(const HirCall& call)
{
    llvm::Value* message = e_.emit_borrow(call.args.front().get());
    llvm::Value* buf = begin_print();
    emit_value_to_fmt_buf(buf, message, call.args.front()->type, false);
    e_.emit_panic(buf, diag::Code::RT0014);
}

void Formatting::emit_assert_call(const HirCall& call)
{
    const bool goes_on = call.callee_name == "__slang_check";
    const HirExpr& condition = *call.args.front();
    const auto* binary = std::get_if<HirBinary>(&condition.kind);
    const bool compares = binary != nullptr &&
                          binary->op != ast::BinaryOp::And &&
                          binary->op != ast::BinaryOp::Or &&
                          binary->lhs->type != e_.hir_.types.bool_ty();
    llvm::Value* lhs = nullptr;
    llvm::Value* rhs = nullptr;
    llvm::Value* holds = nullptr;
    const bool has_parts =
        compares && Comparison(e_).is_compared_by_parts(binary->lhs->type);
    if (has_parts) {
        // Compared where they are, and loaded only to show them.
        const auto place_of = [&](const HirExpr* expr) {
            llvm::Value* place = e_.emit_lvalue_ptr(expr);
            return place != nullptr ? place : e_.emit_referent(expr);
        };
        lhs = place_of(binary->lhs.get());
        rhs = place_of(binary->rhs.get());
        const bool is_order = binary->op != ast::BinaryOp::Eq &&
                              binary->op != ast::BinaryOp::Ne;
        holds = e_.emit_ordering(
            binary->op,
            Comparison(e_).emit_compare_at(binary->lhs->type, lhs, rhs, is_order));
    } else if (compares) {
        lhs = e_.emit_borrow(binary->lhs.get());
        rhs = e_.emit_borrow(binary->rhs.get());
        holds = e_.emit_binary_values(binary->op, binary->lhs->type, lhs, rhs);
    } else {
        holds = e_.emit_expr(&condition);
    }

    auto* fails = llvm::BasicBlock::Create(e_.ctx_, "assert.fails", e_.cur_llvm_fn_);
    auto* ok = llvm::BasicBlock::Create(e_.ctx_, "assert.ok", e_.cur_llvm_fn_);
    e_.builder_.CreateCondBr(holds, ok, fails);
    e_.builder_.SetInsertPoint(fails);
    const std::size_t depth = e_.cleanups_.size();
    llvm::Value* buf = begin_print();
    emit_append_cstr(buf, support::format("{} failed: {}",
                                          goes_on ? "check" : "assertion",
                                          e_.source_text(condition.span)));
    if (has_parts) {
        llvm::Type* loaded = e_.lower_type(binary->lhs->type);
        lhs = e_.builder_.CreateLoad(loaded, lhs);
        rhs = e_.builder_.CreateLoad(loaded, rhs);
    }
    if (compares) {
        emit_append_cstr(buf, "\n  left:  ");
        emit_value_to_fmt_buf(buf, lhs, binary->lhs->type, true);
        emit_append_cstr(buf, "\n  right: ");
        emit_value_to_fmt_buf(buf, rhs, binary->rhs->type, true);
    }
    if (call.args.size() > 1) {
        // Last, since it may change what the condition compared.
        llvm::Value* message = e_.emit_borrow(call.args[1].get());
        emit_append_cstr(buf, "\n  ");
        emit_value_to_fmt_buf(buf, message, call.args[1]->type, false);
    }
    if (goes_on) {
        emit_append_cstr(buf, e_.place_line());
        e_.builder_.CreateCall(
            e_.rt_fn("slang_rt_test_check_failed", e_.void_ty_, {e_.ptr_ty_}), {buf});
        CleanupEmitter(e_).end_statement(depth);
    } else {
        e_.emit_panic(buf, diag::Code::RT0015);
    }
    e_.builder_.CreateBr(ok);
    e_.builder_.SetInsertPoint(ok);
}

const HirExpr* Formatting::viewed_string(const HirExpr& expr)
{
    if (const auto* slice = std::get_if<HirSlice>(&expr.kind))
        return viewed_string(*slice->target);
    const auto* call = std::get_if<HirCall>(&expr.kind);
    if (call == nullptr || call->args.size() != 1)
        return nullptr;
    if (call->callee_name == "__slang_string_view")
        return call->args.front().get();
    if (call->callee_name == "__slang_str_as_bytes")
        return viewed_string(*call->args.front());
    return nullptr;
}

llvm::Value* Formatting::emit_string_view(llvm::Value* place)
{
    return e_.builder_.CreateCall(e_.fn_map_.at("std.core.String.view"), {place});
}

llvm::Value* Formatting::emit_string_lend(const HirExpr& string)
{
    llvm::Value* place = e_.emit_lvalue_ptr(&string);
    return emit_string_view(place != nullptr ? place
                                             : e_.emit_referent(&string));
}

} // namespace slang::codegen
