/// @file
/// @brief Text: format strings, printing, and `String`.

#include "ir_emitter_impl.hpp"

#include "slang/hir/drop_info.hpp"
#include "slang/hir/packed.hpp"
#include "slang/support/format.hpp"

#include <llvm/IR/BasicBlock.h>
#include <llvm/IR/Constants.h>
#include <llvm/IR/Instructions.h>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace slang::codegen {

using namespace slang::hir;

void IrEmitter::emit_append_cstr(llvm::Value* buf, std::string_view text)
{
    if (text.empty())
        return;
    builder_.CreateCall(
        rt_fn("slang_rt_fmt_str", void_ty_,
              {ptr_ty_, ptr_ty_, i64_ty_, ptr_ty_}),
        {buf, make_global_cstr(text),
         llvm::ConstantInt::get(i64_ty_, text.size()),
         make_global_cstr("")});
}

void IrEmitter::emit_value_to_fmt_buf(llvm::Value* buf, llvm::Value* val,
                                      TypeId ty, std::string_view spec,
                                      bool force_repr)
{
    if (spec == "r") {
        force_repr = true;
        spec = "";
    }
    llvm::Value* spec_cstr = make_global_cstr(spec);
    if (std::holds_alternative<StringType>(hir_.types.get(ty).kind)) {
        val = emit_string_view(val);
        ty = hir_.types.str_ty();
    }
    const auto& kind = hir_.types.get(ty).kind;

    if (std::holds_alternative<StrType>(kind)) {
        llvm::Value* p = builder_.CreateExtractValue(val, 0);
        llvm::Value* l = builder_.CreateExtractValue(val, 1);
        if (force_repr) {
            builder_.CreateCall(
                rt_fn("slang_rt_fmt_str_repr", void_ty_,
                      {ptr_ty_, ptr_ty_, i64_ty_}),
                {buf, p, l});
        } else {
            builder_.CreateCall(
                rt_fn("slang_rt_fmt_str", void_ty_,
                      {ptr_ty_, ptr_ty_, i64_ty_, ptr_ty_}),
                {buf, p, l, spec_cstr});
        }
        return;
    }
    if (std::holds_alternative<BoolType>(kind)) {
        builder_.CreateCall(
            rt_fn("slang_rt_fmt_bool", void_ty_,
                  {ptr_ty_, i32_ty_, ptr_ty_}),
            {buf, builder_.CreateZExt(val, i32_ty_), spec_cstr});
        return;
    }
    if (std::holds_alternative<CharType>(kind)) {
        if (force_repr) {
            builder_.CreateCall(
                rt_fn("slang_rt_fmt_char_repr", void_ty_,
                      {ptr_ty_, i32_ty_}),
                {buf, val});
        } else {
            builder_.CreateCall(
                rt_fn("slang_rt_fmt_char", void_ty_,
                      {ptr_ty_, i32_ty_, ptr_ty_}),
                {buf, val, spec_cstr});
        }
        return;
    }
    if (std::holds_alternative<FloatType>(kind)) {
        llvm::Value* dv = val->getType()->isFloatTy()
                              ? builder_.CreateFPExt(val, f64_ty_)
                              : val;
        builder_.CreateCall(
            rt_fn("slang_rt_fmt_f64", void_ty_,
                  {ptr_ty_, f64_ty_, ptr_ty_}),
            {buf, dv, spec_cstr});
        return;
    }
    if (std::holds_alternative<BigIntType>(kind)) {
        builder_.CreateCall(
            rt_fn("slang_rt_fmt_bigint", void_ty_,
                  {ptr_ty_, ptr_ty_, ptr_ty_}),
            {buf, val, spec_cstr});
        return;
    }
    if (std::holds_alternative<BigRatType>(kind)) {
        builder_.CreateCall(
            rt_fn("slang_rt_fmt_bigrat", void_ty_,
                  {ptr_ty_, ptr_ty_, ptr_ty_}),
            {buf, val, spec_cstr});
        return;
    }
    if (std::holds_alternative<BigFloatType>(kind)) {
        builder_.CreateCall(
            rt_fn("slang_rt_fmt_bigfloat", void_ty_,
                  {ptr_ty_, ptr_ty_, ptr_ty_}),
            {buf, val, spec_cstr});
        return;
    }
    if (val != nullptr && val->getType()->isIntegerTy() &&
        val->getType()->getIntegerBitWidth() > 64) {
        llvm::Value* big = emit_big_cast(val, ty, hir_.types.bigint_ty());
        builder_.CreateCall(
            rt_fn("slang_rt_fmt_bigint", void_ty_,
                  {ptr_ty_, ptr_ty_, ptr_ty_}),
            {buf, big, spec_cstr});
        builder_.CreateCall(
            rt_fn("slang_rt_bigint_drop", void_ty_, {ptr_ty_}), {big});
        return;
    }
    if (std::holds_alternative<UnsignedIntType>(kind)) {
        builder_.CreateCall(
            rt_fn("slang_rt_fmt_u64", void_ty_,
                  {ptr_ty_, i64_ty_, ptr_ty_}),
            {buf, coerce_to_i64(val, ty), spec_cstr});
        return;
    }
    if (std::holds_alternative<SignedIntType>(kind) ||
        std::holds_alternative<UntypedIntType>(kind)) {
        builder_.CreateCall(
            rt_fn("slang_rt_fmt_i64", void_ty_,
                  {ptr_ty_, i64_ty_, ptr_ty_}),
            {buf, coerce_to_i64(val, ty), spec_cstr});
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
                             llvm::ConstantInt::get(i32_ty_, force_repr)});
        return;
    }
    // Functions, tasks, channels, and regions have nothing to show.
    emit_append_cstr(buf, support::format("<{}>", hir_.types.to_string(ty)));
}

bool IrEmitter::is_formatted_in_parts(TypeId ty) const
{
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
                        tt->elems[i], "", true);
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
    emit_value_to_fmt_buf(buf, value, elem, "", true);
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
        emit_value_to_fmt_buf(buf, value, ty, "", false);
        return;
    }
    auto* text = llvm::BasicBlock::Create(ctx_, "text.plain", cur_llvm_fn_);
    auto* code = llvm::BasicBlock::Create(ctx_, "text.code", cur_llvm_fn_);
    auto* done = llvm::BasicBlock::Create(ctx_, "text.end", cur_llvm_fn_);
    builder_.CreateCondBr(
        builder_.CreateICmpEQ(repr, llvm::ConstantInt::get(i32_ty_, 0)), text,
        code);
    builder_.SetInsertPoint(text);
    emit_value_to_fmt_buf(buf, value, ty, "", false);
    builder_.CreateBr(done);
    builder_.SetInsertPoint(code);
    emit_value_to_fmt_buf(buf, value, ty, "", true);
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
                hs.fields[i].type, "", true);
        } else {
            emit_place_fmt(buf, builder_.CreateStructGEP(type, place, at),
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
                emit_value_to_fmt_buf(buf, pv, v.payload[pi], "", true);
            }
            emit_append_cstr(buf, ")");
        }
        builder_.CreateBr(done);
    }
    builder_.SetInsertPoint(done);
}

llvm::Value* IrEmitter::emit_format_expr(const HirFormatExpr& f)
{
    llvm::Value* buf =
        builder_.CreateCall(rt_fn("slang_rt_fmt_begin", ptr_ty_, {}), {});

    for (const auto& part : f.parts) {
        if (!part.is_expr) {
            emit_append_cstr(buf, part.text);
            continue;
        }
        llvm::Value* val = emit_borrow(part.expr.get());
        emit_value_to_fmt_buf(buf, val, part.expr->type, part.spec_raw,
                              false);
    }

    llvm::Value* active_reg =
        builder_.CreateLoad(ptr_ty_, active_region_slot_, "fmt_reg");
    return builder_.CreateCall(
        rt_fn("slang_rt_fmt_finish_string", ptr_ty_, {ptr_ty_, ptr_ty_}),
        {buf, active_reg});
}

std::optional<llvm::Value*> IrEmitter::emit_print_call(const HirCall& call)
{
    if (call.callee_name == "__slang_fmt_write_str" &&
        call.args.size() == 2) {
        llvm::Value* buf = emit_borrow(call.args[0].get());
        if (const auto* fexpr =
                std::get_if<HirFormatExpr>(&call.args[1]->kind)) {
            for (const auto& part : fexpr->parts) {
                if (!part.is_expr) {
                    emit_append_cstr(buf, part.text);
                } else {
                    llvm::Value* pv = emit_borrow(part.expr.get());
                    emit_value_to_fmt_buf(buf, pv, part.expr->type,
                                          part.spec_raw, false);
                }
            }
            return nullptr;
        }
        llvm::Value* s = emit_borrow(call.args[1].get());
        builder_.CreateCall(
            rt_fn("slang_rt_fmt_str", void_ty_,
                  {ptr_ty_, ptr_ty_, i64_ty_, ptr_ty_}),
            {buf, builder_.CreateExtractValue(s, 0),
             builder_.CreateExtractValue(s, 1), make_global_cstr("")});
        return nullptr;
    }

    // Built-in print / println / eprint / eprintln helpers.
    if (call.callee_name == "println" || call.callee_name == "print" ||
        call.callee_name == "eprintln" || call.callee_name == "eprint") {
        const bool is_ln = (call.callee_name == "println" ||
                            call.callee_name == "eprintln");
        const bool is_err = (call.callee_name == "eprintln" ||
                             call.callee_name == "eprint");
        llvm::Value* buf = builder_.CreateCall(
            rt_fn("slang_rt_fmt_begin", ptr_ty_, {}), {});
        for (std::size_t i = 0; i < call.args.size(); ++i) {
            if (i > 0)
                emit_append_cstr(buf, " ");
            const auto& arg = call.args[i];
            if (const auto* fexpr =
                    std::get_if<HirFormatExpr>(&arg->kind)) {
                for (const auto& part : fexpr->parts) {
                    if (!part.is_expr) {
                        emit_append_cstr(buf, part.text);
                    } else {
                        llvm::Value* pv = emit_borrow(part.expr.get());
                        emit_value_to_fmt_buf(buf, pv, part.expr->type,
                                              part.spec_raw, false);
                    }
                }
            } else {
                llvm::Value* v = emit_borrow(arg.get());
                emit_value_to_fmt_buf(buf, v, arg->type, "", false);
            }
        }
        builder_.CreateCall(
            rt_fn("slang_rt_fmt_print", void_ty_,
                  {ptr_ty_, i32_ty_, i32_ty_}),
            {buf, llvm::ConstantInt::get(i32_ty_, is_ln ? 1 : 0),
             llvm::ConstantInt::get(i32_ty_, is_err ? 1 : 0)});
        return nullptr;
    }

    if (call.callee_name == "dbg" && call.args.size() == 1) {
        llvm::Value* v = emit_expr(call.args[0].get());
        llvm::Value* buf = builder_.CreateCall(
            rt_fn("slang_rt_fmt_begin", ptr_ty_, {}), {});
        emit_append_cstr(buf, "[dbg] ");
        emit_value_to_fmt_buf(buf, v, call.args[0]->type, "", true);
        builder_.CreateCall(
            rt_fn("slang_rt_fmt_print", void_ty_,
                  {ptr_ty_, i32_ty_, i32_ty_}),
            {buf, llvm::ConstantInt::get(i32_ty_, 1),
             llvm::ConstantInt::get(i32_ty_, 1)});
        return v;
    }
    return std::nullopt;
}

void IrEmitter::emit_panic_call(const HirCall& call)
{
    llvm::Value* message = emit_borrow(call.args.front().get());
    llvm::Value* buf =
        builder_.CreateCall(rt_fn("slang_rt_fmt_begin", ptr_ty_, {}), {});
    emit_value_to_fmt_buf(buf, message, call.args.front()->type, "", false);
    emit_panic(buf, diag::Code::RT0014);
}

void IrEmitter::emit_assert_call(const HirCall& call)
{
    const HirExpr& condition = *call.args.front();
    const auto* binary = std::get_if<HirBinary>(&condition.kind);
    const bool compares = binary != nullptr &&
                          binary->op != ast::BinaryOp::And &&
                          binary->op != ast::BinaryOp::Or &&
                          binary->lhs->type != hir_.types.bool_ty();
    llvm::Value* lhs = nullptr;
    llvm::Value* rhs = nullptr;
    llvm::Value* holds = nullptr;
    if (compares) {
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
    llvm::Value* buf =
        builder_.CreateCall(rt_fn("slang_rt_fmt_begin", ptr_ty_, {}), {});
    emit_append_cstr(buf, support::format("assertion failed: {}",
                                          source_text(condition.span)));
    if (compares) {
        emit_append_cstr(buf, "\n  left:  ");
        emit_value_to_fmt_buf(buf, lhs, binary->lhs->type, "", true);
        emit_append_cstr(buf, "\n  right: ");
        emit_value_to_fmt_buf(buf, rhs, binary->rhs->type, "", true);
    }
    if (call.args.size() > 1) {
        // Last, since it may change what the condition compared.
        llvm::Value* message = emit_borrow(call.args[1].get());
        emit_append_cstr(buf, "\n  ");
        emit_value_to_fmt_buf(buf, message, call.args[1]->type, "", false);
    }
    emit_panic(buf, diag::Code::RT0015);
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

llvm::Value* IrEmitter::emit_string_view(llvm::Value* handle)
{
    return builder_.CreateCall(
        rt_fn("slang_rt_string_view", str_ty_, {ptr_ty_}), {handle});
}

llvm::Value* IrEmitter::emit_string_call(const HirCall& call)
{
    std::vector<llvm::Value*> args;
    for (const auto& arg : call.args) {
        if (arg.get() != block_lived_) {
            args.push_back(emit_borrow(arg.get()));
            continue;
        }
        // Viewed by a local, so destroyed with its block.
        llvm::Value* value = emit_expr(arg.get());
        if (!is_borrowed_value(*arg))
            hold_temporary(value, arg->type, false);
        args.push_back(value);
    }
    const std::string_view op = std::string_view(call.callee_name)
                                    .substr(std::string_view("__slang_string_").size());
    if (op == "view")
        return emit_string_view(args[0]);
    if (op == "new") {
        llvm::Value* region =
            builder_.CreateLoad(ptr_ty_, active_region_slot_);
        llvm::Value* ptr = llvm::ConstantPointerNull::get(ptr_ty_);
        llvm::Value* len = llvm::ConstantInt::get(i64_ty_, 0);
        if (!args.empty()) {
            ptr = builder_.CreateExtractValue(args[0], 0);
            len = builder_.CreateExtractValue(args[0], 1);
        }
        return builder_.CreateCall(
            rt_fn("slang_rt_string_new", ptr_ty_,
                  {ptr_ty_, i64_ty_, ptr_ty_}),
            {ptr, len, region});
    }
    if (op == "push") {
        return builder_.CreateCall(
            rt_fn("slang_rt_string_push", void_ty_,
                  {ptr_ty_, ptr_ty_, i64_ty_}),
            {args[0], builder_.CreateExtractValue(args[1], 0),
             builder_.CreateExtractValue(args[1], 1)});
    }
    if (op == "push_char") {
        return builder_.CreateCall(
            rt_fn("slang_rt_string_push_char", void_ty_,
                  {ptr_ty_, i32_ty_}),
            {args[0], args[1]});
    }
    return builder_.CreateCall(
        rt_fn("slang_rt_string_clear", void_ty_, {ptr_ty_}), {args[0]});
}

} // namespace slang::codegen
