/// @file
/// @brief Text: format strings, printing, and `String`.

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

void IrEmitter::emit_buf_call(std::string_view method,
                              std::initializer_list<llvm::Value*> args)
{
    builder_.CreateCall(
        fn_map_.at(support::format("std.core.FmtBuf.{}", method)), args);
}

void IrEmitter::emit_append_cstr(llvm::Value* buf, std::string_view text)
{
    if (!text.empty())
        emit_buf_call("write_str", {buf, make_slang_str(text)});
}

llvm::Constant* IrEmitter::format_spec(const ast::FormatSpec* spec)
{
    if (spec == nullptr)
        return llvm::ConstantPointerNull::get(ptr_ty_);
    // As SlangFmtSpec in the runtime.
    const auto byte = [this](unsigned char value) {
        return llvm::ConstantInt::get(i8_ty_, value);
    };
    const auto letter = [&](char value) {
        return byte(static_cast<unsigned char>(value));
    };
    auto* value = llvm::ConstantStruct::getAnon(
        ctx_,
        {llvm::ConstantInt::get(i32_ty_, spec->fill),
         llvm::ConstantInt::get(i32_ty_, spec->width.value_or(0)),
         // None is -1.
         llvm::ConstantInt::get(i32_ty_, spec->precision.value_or(~0U)),
         letter(spec->align), letter(spec->sign), letter(spec->type),
         byte(spec->alternate ? 1 : 0), byte(spec->zero_pad ? 1 : 0)});
    auto* global = new llvm::GlobalVariable(
        mod_, value->getType(), true, llvm::GlobalValue::PrivateLinkage, value,
        "fmt.spec");
    global->setUnnamedAddr(llvm::GlobalValue::UnnamedAddr::Global);
    return global;
}

bool IrEmitter::emit_number_fmt(llvm::Value* buf, llvm::Value* val, TypeId ty,
                                const ast::FormatSpec* spec)
{
    const auto& kind = hir_.types.get(ty).kind;
    const auto call = [&](const char* name, llvm::Value* number) {
        builder_.CreateCall(
            rt_fn(name, void_ty_, {ptr_ty_, number->getType(), ptr_ty_}),
            {buf, number, format_spec(spec)});
    };
    if (std::holds_alternative<FloatType>(kind)) {
        call("slang_rt_fmt_f64", val->getType()->isFloatTy()
                                     ? builder_.CreateFPExt(val, f64_ty_)
                                     : val);
    } else if (std::holds_alternative<BigIntType>(kind)) {
        call("slang_rt_fmt_bigint", val);
    } else if (std::holds_alternative<BigRatType>(kind)) {
        call("slang_rt_fmt_bigrat", val);
    } else if (std::holds_alternative<BigFloatType>(kind)) {
        call("slang_rt_fmt_bigfloat", val);
    } else if (!hir_.types.is_integer(ty)) {
        return false;
    } else if (val->getType()->getIntegerBitWidth() > 64) {
        llvm::Value* big = emit_big_cast(val, ty, hir_.types.bigint_ty());
        call("slang_rt_fmt_bigint", big);
        builder_.CreateCall(rt_fn("slang_rt_bigint_drop", void_ty_, {ptr_ty_}),
                            {big});
    } else {
        const bool is_unsigned = is_unsigned_type(ty);
        llvm::Value* word = coerce_to_i64(val, ty);
        if (spec == nullptr)
            emit_buf_call(is_unsigned ? "write_u64" : "write_i64", {buf, word});
        else
            call(is_unsigned ? "slang_rt_fmt_u64" : "slang_rt_fmt_i64", word);
    }
    return true;
}

void IrEmitter::emit_format_part(llvm::Value* buf, llvm::Value* val, TypeId ty,
                                 const ast::FormatSpec* spec)
{
    if (spec == nullptr)
        return emit_value_to_fmt_buf(buf, val, ty, false);
    if (emit_number_fmt(buf, val, ty, spec))
        return;
    // The `String` in the buffer holds its length after its address.
    llvm::Value* length = builder_.CreateStructGEP(
        lower_type(hir_.types.string_ty()), buf, 1);
    llvm::Value* start = builder_.CreateLoad(i64_ty_, length);
    emit_value_to_fmt_buf(buf, val, ty, spec->type == 'r');
    if (spec->width.has_value())
        builder_.CreateCall(rt_fn("slang_rt_fmt_pad", void_ty_,
                                  {ptr_ty_, i64_ty_, ptr_ty_}),
                            {buf, start, format_spec(spec)});
}

void IrEmitter::emit_value_to_fmt_buf(llvm::Value* buf, llvm::Value* val,
                                      TypeId ty, bool as_code)
{
    if (emit_number_fmt(buf, val, ty, nullptr))
        return;
    if (ty == hir_.types.string_ty()) {
        val = emit_string_view(spill(val, "text"));
        ty = hir_.types.str_ty();
    }
    const auto& kind = hir_.types.get(ty).kind;

    if (std::holds_alternative<StrType>(kind)) {
        if (as_code) {
            builder_.CreateCall(
                rt_fn("slang_rt_fmt_str_repr", void_ty_,
                      {ptr_ty_, ptr_ty_, i64_ty_}),
                {buf, builder_.CreateExtractValue(val, 0),
                 builder_.CreateExtractValue(val, 1)});
        } else {
            emit_buf_call("write_str", {buf, val});
        }
        return;
    }
    if (std::holds_alternative<BoolType>(kind)) {
        emit_buf_call("write_str",
                      {buf, builder_.CreateSelect(val, make_slang_str("true"),
                                                  make_slang_str("false"))});
        return;
    }
    if (std::holds_alternative<CharType>(kind)) {
        if (as_code)
            builder_.CreateCall(rt_fn("slang_rt_fmt_char_repr", void_ty_,
                                      {ptr_ty_, i32_ty_}),
                                {buf, val});
        else
            emit_buf_call("write_char", {buf, val});
        return;
    }
    if (std::holds_alternative<PointerType>(kind) ||
        std::holds_alternative<RawPtrType>(kind)) {
        llvm::Value* raw_ptr =
            val->getType()->isStructTy()
                ? builder_.CreateExtractValue(val, 0)
                : val;
        builder_.CreateCall(
            rt_fn("slang_rt_fmt_ptr", void_ty_, {ptr_ty_, ptr_ty_}),
            {buf, raw_ptr});
        return;
    }
    if (std::holds_alternative<VoidType>(kind)) {
        emit_append_cstr(buf, "()");
        return;
    }
    if (is_formatted_in_parts(ty)) {
        builder_.CreateCall(formatter(ty),
                            {spill(val, "fmt.value"), buf,
                             llvm::ConstantInt::get(i32_ty_, as_code)});
        return;
    }
    // Functions, tasks, channels, and regions have nothing to show.
    emit_append_cstr(buf, support::format("<{}>", hir_.types.to_string(ty)));
}

bool IrEmitter::is_formatted_in_parts(TypeId ty) const
{
    if (ty == hir_.types.string_ty())
        return false;
    const auto& kind = hir_.types.get(ty).kind;
    return std::holds_alternative<StructType>(kind) ||
           std::holds_alternative<EnumType>(kind) ||
           std::holds_alternative<ArrayType>(kind) ||
           std::holds_alternative<SliceType>(kind) ||
           std::holds_alternative<TupleType>(kind) ||
           std::holds_alternative<UnionType>(kind) ||
           std::holds_alternative<AnyType>(kind);
}

llvm::Function* IrEmitter::formatter(TypeId ty)
{
    const std::string name = support::format("__slang_fmt_{}", ty);
    if (llvm::Function* existing = mod_.getFunction(name))
        return existing;
    return emit_helper_fn(
        name, void_ty_, {ptr_ty_, ptr_ty_, i32_ty_}, [&](llvm::Function* fn) {
            llvm::Value* place = fn->getArg(0);
            llvm::Value* buf = fn->getArg(1);
            llvm::Value* repr = fn->getArg(2);
            // A value inside a union or an enum is aligned to 8 at most.
            const auto load = [&](llvm::Type* type) {
                return builder_.CreateAlignedLoad(type, place,
                                                  payload_align(type));
            };
            const auto& kind = hir_.types.get(ty).kind;
            if (const auto* st = std::get_if<StructType>(&kind)) {
                if (!emit_custom_fmt(place, buf, repr, st->name))
                    emit_struct_fmt(buf, place, *st, ty);
            } else if (const auto* et = std::get_if<EnumType>(&kind)) {
                if (!emit_custom_fmt(place, buf, repr, et->name))
                    emit_enum_fmt(buf, place, *et, ty);
            } else if (const auto* at = std::get_if<ArrayType>(&kind)) {
                emit_elements_fmt(
                    buf, place, llvm::ConstantInt::get(i64_ty_, at->length),
                    at->elem);
            } else if (const auto* sl = std::get_if<SliceType>(&kind)) {
                llvm::Value* slice = load(lower_type(ty));
                emit_elements_fmt(buf, builder_.CreateExtractValue(slice, 0),
                                  builder_.CreateExtractValue(slice, 1),
                                  sl->elem);
            } else if (const auto* tt = std::get_if<TupleType>(&kind)) {
                llvm::Value* tuple = load(lower_type(ty));
                emit_append_cstr(buf, "(");
                for (std::size_t i = 0; i < tt->elems.size(); ++i) {
                    if (i > 0)
                        emit_append_cstr(buf, ", ");
                    emit_value_to_fmt_buf(
                        buf,
                        builder_.CreateExtractValue(tuple,
                                                    static_cast<unsigned>(i)),
                        tt->elems[i], true);
                }
                emit_append_cstr(buf, ")");
            } else if (const auto* ut = std::get_if<UnionType>(&kind)) {
                emit_union_fmt(buf, place, ty, *ut, repr);
            } else {
                llvm::Value* any = load(any_ty_);
                builder_.CreateCall(
                    rt_fn("slang_rt_fmt_any", void_ty_,
                          {ptr_ty_, ptr_ty_, ptr_ty_, i32_ty_}),
                    {buf, builder_.CreateExtractValue(any, 0),
                     builder_.CreateExtractValue(any, 1), repr});
            }
            builder_.CreateRetVoid();
        });
}

bool IrEmitter::emit_custom_fmt(llvm::Value* place, llvm::Value* buf,
                                llvm::Value* repr, const std::string& type_name)
{
    const std::string fmt_name = support::format("{}.fmt", type_name);
    const std::string repr_name = support::format("{}.repr", type_name);
    const bool has_repr = fn_map_.contains(repr_name);
    const auto call = [&](const std::string& name) {
        std::vector<llvm::Value*> args{place, buf};
        if (fn_meta_.at(name)->allocates)
            args.push_back(llvm::ConstantPointerNull::get(ptr_ty_));
        builder_.CreateCall(fn_map_.at(name), args);
    };
    if (!fn_map_.contains(fmt_name)) {
        if (has_repr)
            call(repr_name);
        return has_repr;
    }
    auto* fmt_bb = llvm::BasicBlock::Create(ctx_, "fmt.text", cur_llvm_fn_);
    auto* repr_bb = llvm::BasicBlock::Create(ctx_, "fmt.repr", cur_llvm_fn_);
    builder_.CreateCondBr(
        builder_.CreateICmpEQ(repr, llvm::ConstantInt::get(i32_ty_, 0)), fmt_bb,
        repr_bb);
    builder_.SetInsertPoint(fmt_bb);
    call(fmt_name);
    if (!has_repr) {
        // The caller writes the fields, and ends the function.
        builder_.CreateRetVoid();
        builder_.SetInsertPoint(repr_bb);
        return false;
    }
    auto* done = llvm::BasicBlock::Create(ctx_, "fmt.done", cur_llvm_fn_);
    builder_.CreateBr(done);
    builder_.SetInsertPoint(repr_bb);
    call(repr_name);
    builder_.CreateBr(done);
    builder_.SetInsertPoint(done);
    return true;
}

void IrEmitter::emit_elements_fmt(llvm::Value* buf, llvm::Value* first,
                                  llvm::Value* count, TypeId elem)
{
    emit_append_cstr(buf, "[");
    llvm::Type* elem_ty = lower_type(elem);
    llvm::Value* zero = llvm::ConstantInt::get(i64_ty_, 0);
    auto* entry = builder_.GetInsertBlock();
    auto* loop = llvm::BasicBlock::Create(ctx_, "elem.loop", cur_llvm_fn_);
    auto* comma = llvm::BasicBlock::Create(ctx_, "elem.comma", cur_llvm_fn_);
    auto* body = llvm::BasicBlock::Create(ctx_, "elem.body", cur_llvm_fn_);
    auto* done = llvm::BasicBlock::Create(ctx_, "elem.done", cur_llvm_fn_);
    auto* check = llvm::BasicBlock::Create(ctx_, "elem.check", cur_llvm_fn_);
    builder_.CreateBr(loop);
    builder_.SetInsertPoint(loop);
    auto* index = builder_.CreatePHI(i64_ty_, 2, "index");
    index->addIncoming(zero, entry);
    builder_.CreateCondBr(builder_.CreateICmpEQ(index, count), done, check);
    builder_.SetInsertPoint(check);
    builder_.CreateCondBr(builder_.CreateICmpEQ(index, zero), body, comma);
    builder_.SetInsertPoint(comma);
    emit_append_cstr(buf, ", ");
    builder_.CreateBr(body);
    builder_.SetInsertPoint(body);
    llvm::Value* value =
        elem_ty->isVoidTy()
            ? nullptr
            : builder_.CreateAlignedLoad(
                  elem_ty, builder_.CreateGEP(elem_ty, first, index),
                  payload_align(elem_ty));
    emit_value_to_fmt_buf(buf, value, elem, true);
    index->addIncoming(
        builder_.CreateAdd(index, llvm::ConstantInt::get(i64_ty_, 1)),
        builder_.GetInsertBlock());
    builder_.CreateBr(loop);
    builder_.SetInsertPoint(done);
    emit_append_cstr(buf, "]");
}

void IrEmitter::emit_union_fmt(llvm::Value* buf, llvm::Value* place, TypeId ty,
                               const UnionType& type, llvm::Value* repr)
{
    llvm::Type* union_ty = lower_type(ty);
    llvm::Value* tag = builder_.CreateLoad(
        i32_ty_, builder_.CreateStructGEP(union_ty, place, 0));
    auto* done = llvm::BasicBlock::Create(ctx_, "union.end", cur_llvm_fn_);
    auto* sw = builder_.CreateSwitch(tag, done,
                                     static_cast<unsigned>(type.members.size()));
    for (std::size_t i = 0; i < type.members.size(); ++i) {
        const TypeId member = type.members[i];
        auto* bb = llvm::BasicBlock::Create(ctx_, "union.member", cur_llvm_fn_);
        sw->addCase(llvm::ConstantInt::get(i32_ty_, i), bb);
        builder_.SetInsertPoint(bb);
        emit_place_fmt(buf, builder_.CreateStructGEP(union_ty, place, 1),
                       member, repr);
        builder_.CreateBr(done);
    }
    builder_.SetInsertPoint(done);
}

void IrEmitter::emit_place_fmt(llvm::Value* buf, llvm::Value* place, TypeId ty,
                               llvm::Value* repr)
{
    if (is_formatted_in_parts(ty)) {
        builder_.CreateCall(formatter(ty), {place, buf, repr});
        return;
    }
    llvm::Type* value_ty = lower_type(ty);
    llvm::Value* value = value_ty->isVoidTy()
                             ? nullptr
                             : builder_.CreateAlignedLoad(
                                   value_ty, place, payload_align(value_ty));
    // Only text looks different when it is shown as code.
    if (ty != hir_.types.str_ty() && ty != hir_.types.string_ty() &&
        ty != hir_.types.char_ty()) {
        emit_value_to_fmt_buf(buf, value, ty, false);
        return;
    }
    auto* text = llvm::BasicBlock::Create(ctx_, "text.plain", cur_llvm_fn_);
    auto* code = llvm::BasicBlock::Create(ctx_, "text.code", cur_llvm_fn_);
    auto* done = llvm::BasicBlock::Create(ctx_, "text.end", cur_llvm_fn_);
    builder_.CreateCondBr(
        builder_.CreateICmpEQ(repr, llvm::ConstantInt::get(i32_ty_, 0)), text,
        code);
    builder_.SetInsertPoint(text);
    emit_value_to_fmt_buf(buf, value, ty, false);
    builder_.CreateBr(done);
    builder_.SetInsertPoint(code);
    emit_value_to_fmt_buf(buf, value, ty, true);
    builder_.CreateBr(done);
    builder_.SetInsertPoint(done);
}

llvm::Function* IrEmitter::any_formatter(TypeId ty)
{
    return emit_helper_fn(
        support::format("__slang_any_fmt_{}", ty), void_ty_,
        {ptr_ty_, ptr_ty_, i32_ty_}, [&](llvm::Function* fn) {
            emit_place_fmt(fn->getArg(1), fn->getArg(0), ty, fn->getArg(2));
            builder_.CreateRetVoid();
        });
}

void IrEmitter::emit_struct_fmt(llvm::Value* buf, llvm::Value* place,
                                const StructType& st, TypeId type_id)
{
    const auto& hs = hir_.structs[st.struct_id];
    const std::string name = hir_.types.to_code(type_id);
    if (hs.fields.empty()) {
        emit_append_cstr(buf, support::format("{}.{{}}", name));
        return;
    }
    llvm::StructType* type = struct_types_[st.struct_id];
    llvm::Value* packed =
        hs.is_packed ? builder_.CreateAlignedLoad(packed_word_type(type), place,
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
                field_of_word(packed, packed_offset(hir_, hs, at),
                              hs.fields[i].type),
                hs.fields[i].type, true);
        } else {
            emit_place_fmt(buf,
                           builder_.CreateStructGEP(type, place,
                                                    member_slot(type_id, at)),
                           hs.fields[i].type,
                           llvm::ConstantInt::get(i32_ty_, 1));
        }
    }
    emit_append_cstr(buf, " }");
}

void IrEmitter::emit_enum_fmt(llvm::Value* buf, llvm::Value* place,
                              const EnumType& et, TypeId type_id)
{
    const auto& he = hir_.enums[et.enum_id];
    const std::string name = hir_.types.to_code(type_id);
    llvm::Value* tag = builder_.CreateLoad(
        i32_ty_,
        builder_.CreateStructGEP(enum_types_[et.enum_id], place, 0));
    auto* done = llvm::BasicBlock::Create(ctx_, "enum.end", cur_llvm_fn_);
    auto* sw = builder_.CreateSwitch(tag, done,
                                     static_cast<unsigned>(he.variants.size()));
    for (const auto& v : he.variants) {
        auto* vbb = llvm::BasicBlock::Create(
            ctx_, support::format("enum.{}", v.name), cur_llvm_fn_);
        sw->addCase(llvm::ConstantInt::get(i32_ty_, v.tag), vbb);
        builder_.SetInsertPoint(vbb);
        emit_append_cstr(buf, support::format("{}.{}", name, v.name));
        if (!v.payload.empty()) {
            emit_append_cstr(buf, "(");
            for (std::size_t pi = 0; pi < v.payload.size(); ++pi) {
                if (pi > 0)
                    emit_append_cstr(buf, ", ");
                llvm::Value* pv = load_enum_payload(
                    place, et.enum_id, v.tag, static_cast<std::uint32_t>(pi));
                emit_value_to_fmt_buf(buf, pv, v.payload[pi], true);
            }
            emit_append_cstr(buf, ")");
        }
        builder_.CreateBr(done);
    }
    builder_.SetInsertPoint(done);
}

void IrEmitter::emit_format_parts(llvm::Value* buf, const HirFormatExpr& f)
{
    for (const auto& part : f.parts) {
        if (part.is_expr)
            emit_format_part(buf, emit_borrow(part.expr.get()), part.expr->type,
                             part.spec.has_value() ? &*part.spec : nullptr);
        else
            emit_append_cstr(buf, part.text);
    }
}

llvm::Value* IrEmitter::emit_format_expr(const HirFormatExpr& f)
{
    // Most values are short. Text that is too long for this moves once or twice.
    constexpr std::size_t kValueSize = 8;
    std::size_t size = 0;
    for (const auto& part : f.parts)
        size += part.is_expr ? kValueSize : part.text.size();
    const TypeId string = hir_.types.string_ty();
    llvm::Value* empty = builder_.CreateCall(
        fn_map_.at("std.core.String.new"),
        {llvm::ConstantInt::get(i64_ty_, size),
         builder_.CreateLoad(ptr_ty_, active_region_slot_, "fmt_reg")});
    // A value that leaves the function, as in `f"{read()?}"`, destroys it.
    const auto [buf, is_owned] = hold_temporary(empty, string);
    emit_format_parts(buf, f);
    set_flag(is_owned, false);
    return builder_.CreateLoad(lower_type(string), buf);
}

llvm::AllocaInst* IrEmitter::begin_print()
{
    const TypeId string = hir_.types.string_ty();
    llvm::AllocaInst* buf = create_entry_alloca(lower_type(string), "print.buf");
    builder_.CreateCall(rt_fn("slang_rt_print_begin", void_ty_, {ptr_ty_}),
                        {buf});
    llvm::AllocaInst* flag = create_flag();
    set_flag(flag, true);
    push_drop(string, buf, flag, true);
    return buf;
}

void IrEmitter::end_print(llvm::Value* buf, bool newline, bool to_stderr)
{
    // It is left without memory, so destroying it afterwards does nothing.
    builder_.CreateCall(
        rt_fn("slang_rt_print_end", void_ty_, {ptr_ty_, i32_ty_, i32_ty_}),
        {buf, llvm::ConstantInt::get(i32_ty_, newline),
         llvm::ConstantInt::get(i32_ty_, to_stderr)});
}

bool IrEmitter::uses_buffer(const HirFormatExpr& f) const
{
    bool found = false;
    const TypeId buffer = fn_meta_.at("std.core.FmtBuf.write_str")->locals[0].type;
    for (const auto& part : f.parts) {
        for_each_expression(part.expr.get(), [&](const HirExpr& e) {
            found = found || e.type == buffer;
        });
    }
    return found;
}

std::optional<llvm::Value*> IrEmitter::emit_print_call(const HirCall& call)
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
        emit_format_parts(emit_borrow(call.args[0].get()), *text);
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
                emit_value_to_fmt_buf(buf, emit_borrow(&arg), arg.type, false);
        }
        end_print(buf, call.callee_name.ends_with("ln"),
                  call.callee_name.starts_with("e"));
        return nullptr;
    }

    if (call.callee_name == "dbg" && call.args.size() == 1) {
        llvm::Value* v = emit_expr(call.args[0].get());
        llvm::Value* buf = begin_print();
        emit_append_cstr(buf, "[dbg] ");
        emit_value_to_fmt_buf(buf, v, call.args[0]->type, true);
        end_print(buf, true, true);
        return v;
    }
    return std::nullopt;
}

void IrEmitter::emit_panic_call(const HirCall& call)
{
    llvm::Value* message = emit_borrow(call.args.front().get());
    llvm::Value* buf = begin_print();
    emit_value_to_fmt_buf(buf, message, call.args.front()->type, false);
    emit_panic(buf, diag::Code::RT0014);
}

void IrEmitter::emit_assert_call(const HirCall& call)
{
    const bool goes_on = call.callee_name == "__slang_check";
    const HirExpr& condition = *call.args.front();
    const auto* binary = std::get_if<HirBinary>(&condition.kind);
    const bool compares = binary != nullptr &&
                          binary->op != ast::BinaryOp::And &&
                          binary->op != ast::BinaryOp::Or &&
                          binary->lhs->type != hir_.types.bool_ty();
    llvm::Value* lhs = nullptr;
    llvm::Value* rhs = nullptr;
    llvm::Value* holds = nullptr;
    const bool has_parts =
        compares && is_compared_by_parts(binary->lhs->type);
    if (has_parts) {
        // Compared where they are, and loaded only to show them.
        const auto place_of = [&](const HirExpr* expr) {
            llvm::Value* place = emit_lvalue_ptr(expr);
            return place != nullptr ? place : emit_referent(expr);
        };
        lhs = place_of(binary->lhs.get());
        rhs = place_of(binary->rhs.get());
        const bool is_order = binary->op != ast::BinaryOp::Eq &&
                              binary->op != ast::BinaryOp::Ne;
        holds = emit_ordering(
            binary->op,
            emit_compare_at(binary->lhs->type, lhs, rhs, is_order));
    } else if (compares) {
        lhs = emit_borrow(binary->lhs.get());
        rhs = emit_borrow(binary->rhs.get());
        holds = emit_binary_values(binary->op, binary->lhs->type, lhs, rhs);
    } else {
        holds = emit_expr(&condition);
    }

    auto* fails = llvm::BasicBlock::Create(ctx_, "assert.fails", cur_llvm_fn_);
    auto* ok = llvm::BasicBlock::Create(ctx_, "assert.ok", cur_llvm_fn_);
    builder_.CreateCondBr(holds, ok, fails);
    builder_.SetInsertPoint(fails);
    const std::size_t depth = cleanups_.size();
    llvm::Value* buf = begin_print();
    emit_append_cstr(buf, support::format("{} failed: {}",
                                          goes_on ? "check" : "assertion",
                                          source_text(condition.span)));
    if (has_parts) {
        llvm::Type* loaded = lower_type(binary->lhs->type);
        lhs = builder_.CreateLoad(loaded, lhs);
        rhs = builder_.CreateLoad(loaded, rhs);
    }
    if (compares) {
        emit_append_cstr(buf, "\n  left:  ");
        emit_value_to_fmt_buf(buf, lhs, binary->lhs->type, true);
        emit_append_cstr(buf, "\n  right: ");
        emit_value_to_fmt_buf(buf, rhs, binary->rhs->type, true);
    }
    if (call.args.size() > 1) {
        // Last, since it may change what the condition compared.
        llvm::Value* message = emit_borrow(call.args[1].get());
        emit_append_cstr(buf, "\n  ");
        emit_value_to_fmt_buf(buf, message, call.args[1]->type, false);
    }
    if (goes_on) {
        emit_append_cstr(buf, place_line());
        builder_.CreateCall(
            rt_fn("slang_rt_test_check_failed", void_ty_, {ptr_ty_}), {buf});
        end_statement(depth);
    } else {
        emit_panic(buf, diag::Code::RT0015);
    }
    builder_.CreateBr(ok);
    builder_.SetInsertPoint(ok);
}

const HirExpr* IrEmitter::viewed_string(const HirExpr& expr)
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

llvm::Value* IrEmitter::emit_string_view(llvm::Value* place)
{
    return builder_.CreateCall(fn_map_.at("std.core.String.view"), {place});
}

llvm::Value* IrEmitter::emit_string_lend(const HirExpr& string)
{
    llvm::Value* place = emit_lvalue_ptr(&string);
    return emit_string_view(place != nullptr ? place
                                             : emit_referent(&string));
}

} // namespace slang::codegen
