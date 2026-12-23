/// @file
/// @brief The functions on integers that the compiler knows, such as `checked_add`.

#include "channel_emitter.hpp"
#include "char_range.hpp"
#include "comparison.hpp"
#include "ir_emitter_impl.hpp"
#include "packed.hpp"
#include "task_emitter.hpp"

#include "slang/ast/operators.hpp"
#include "slang/hir/expressions.hpp"

#include <llvm/IR/Constants.h>
#include <llvm/IR/Instructions.h>
#include <llvm/IR/Intrinsics.h>

#include <algorithm>
#include <string_view>

namespace slang::codegen {

using namespace slang::hir;

llvm::Value* IrEmitter::emit_option(TypeId option, llvm::Value* value, llvm::Value* is_none) {
  const auto& type = std::get<EnumType>(hir_.types.get(option).kind);
  const auto& variants = hir_.enums[type.enum_id].variants;
  const std::uint32_t some = variants[0].name == "Some" ? 0 : 1;
  llvm::Type* ety = enum_types_[type.enum_id];
  llvm::AllocaInst* slot = spill(llvm::Constant::getNullValue(ety), "option");
  builder_.CreateStore(builder_.CreateSelect(is_none, llvm::ConstantInt::get(i32_ty_, 1 - some),
                                             llvm::ConstantInt::get(i32_ty_, some)),
                       builder_.CreateStructGEP(ety, slot, 0));
  store_enum_payload(slot, type.enum_id, some, 0, value);
  return builder_.CreateLoad(ety, slot);
}

std::optional<llvm::Value*> IrEmitter::emit_integer_builtin(const HirCall& call, TypeId res_ty) {
  std::string_view name = call.callee_name;
  if (!name.starts_with("__slang_"))
    return std::nullopt;
  name.remove_prefix(std::string_view("__slang_").size());
  if (name == "trailing_zeros" || name == "leading_zeros" || name == "count_ones") {
    // Of all bits, so a zero has as many trailing zeros as its width.
    llvm::Value* a = emit_operands(call.args)[0];
    const auto id = name == "trailing_zeros"  ? llvm::Intrinsic::cttz
                    : name == "leading_zeros" ? llvm::Intrinsic::ctlz
                                              : llvm::Intrinsic::ctpop;
    if (id == llvm::Intrinsic::ctpop)
      return builder_.CreateUnaryIntrinsic(id, a);
    return builder_.CreateBinaryIntrinsic(id, a, builder_.getFalse());
  }
  if ((name == "rotl" || name == "rotr") && call.args.size() == 2) {
    const auto ops = emit_operands(call.args);
    const auto id = name == "rotl" ? llvm::Intrinsic::fshl : llvm::Intrinsic::fshr;
    return builder_.CreateIntrinsic(id, {ops[0]->getType()}, {ops[0], ops[0], ops[1]});
  }
  const bool wraps = name.starts_with("wrapping_");
  if (!wraps && !name.starts_with("checked_"))
    return std::nullopt;
  const std::string_view op = name.substr(name.find('_') + 1);

  const TypeId type = call.args[0]->type;
  const bool is_unsigned = is_unsigned_type(type);
  const auto operands = emit_operands(call.args);
  llvm::Value* a = operands[0];
  if (op == "as") {
    // Both ways in a type that holds every value of either.
    const auto& option = std::get<EnumType>(hir_.types.get(res_ty).kind);
    const TypeId to = hir_.enums[option.enum_id].type_args[0];
    llvm::Type* target = lower_type(to);
    if (to == hir_.types.char_ty())
      return emit_option(res_ty, builder_.CreateIntCast(a, target, !is_unsigned),
                         emit_is_no_char(builder_, a, is_unsigned));
    const bool to_unsigned = is_unsigned_type(to);
    llvm::Type* wide = builder_.getIntNTy(
        std::max(a->getType()->getIntegerBitWidth(), target->getIntegerBitWidth()) + 1);
    llvm::Value* value = builder_.CreateIntCast(a, target, !is_unsigned);
    llvm::Value* differs = builder_.CreateICmpNE(builder_.CreateIntCast(a, wide, !is_unsigned),
                                                 builder_.CreateIntCast(value, wide, !to_unsigned));
    return emit_option(res_ty, value, differs);
  }
  if (op == "div") {
    llvm::Value* b = operands[1];
    llvm::Value* bad = builder_.CreateIsNull(b);
    if (!is_unsigned)
      bad = builder_.CreateOr(
          bad, builder_.CreateAnd(
                   emit_is_least(a),
                   builder_.CreateICmpEQ(b, llvm::Constant::getAllOnesValue(b->getType()))));
    llvm::Value* safe = builder_.CreateSelect(bad, llvm::ConstantInt::get(b->getType(), 1), b);
    return emit_option(
        res_ty, is_unsigned ? builder_.CreateUDiv(a, safe) : builder_.CreateSDiv(a, safe), bad);
  }

  // `-a` is `0 - a`.
  llvm::Value* lhs = op == "neg" ? llvm::Constant::getNullValue(a->getType()) : a;
  llvm::Value* rhs = op == "neg" ? a : operands[1];
  const auto kind = op == "add"   ? ast::BinaryOp::Add
                    : op == "mul" ? ast::BinaryOp::Mul
                                  : ast::BinaryOp::Sub;
  if (wraps) {
    return kind == ast::BinaryOp::Add   ? builder_.CreateAdd(lhs, rhs)
           : kind == ast::BinaryOp::Mul ? builder_.CreateMul(lhs, rhs)
                                        : builder_.CreateSub(lhs, rhs);
  }
  const auto [value, overflows] = emit_overflowing(kind, is_unsigned, lhs, rhs);
  return emit_option(res_ty, value, overflows);
}

} // namespace slang::codegen
