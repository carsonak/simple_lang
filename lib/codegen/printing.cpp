/// @file
/// @brief `print`, `panic` and `assert`: text that leaves the program.

#include "cleanup.hpp"
#include "comparison.hpp"
#include "formatting.hpp"
#include "ir_emitter_impl.hpp"
#include "packed.hpp"

#include "slang/ast/operators.hpp"
#include "slang/diag/codes.hpp"
#include "slang/hir/expressions.hpp"
#include "slang/hir/walk.hpp"
#include "slang/support/format.hpp"

#include <llvm/IR/BasicBlock.h>
#include <llvm/IR/Constants.h>
#include <llvm/IR/Instructions.h>

#include <cstddef>
#include <initializer_list>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace slang::codegen {

using namespace slang::hir;

llvm::AllocaInst* Formatting::begin_print() {
  const TypeId string = e_.hir_.types.string_ty();
  llvm::AllocaInst* buf = e_.create_entry_alloca(e_.lower_type(string), "print.buf");
  e_.builder_.CreateCall(e_.rt_fn("slang_rt_print_begin"), {buf});
  llvm::AllocaInst* flag = CleanupEmitter(e_).create_flag();
  CleanupEmitter(e_).set_flag(flag, true);
  CleanupEmitter(e_).push_drop(string, buf, flag, true);
  return buf;
}

void Formatting::end_print(llvm::Value* buf, bool newline, bool to_stderr) {
  // It is left without memory, so destroying it afterwards does nothing.
  e_.builder_.CreateCall(e_.rt_fn("slang_rt_print_end"),
                         {buf, llvm::ConstantInt::get(e_.i32_ty_, newline),
                          llvm::ConstantInt::get(e_.i32_ty_, to_stderr)});
}

bool Formatting::uses_buffer(const HirFormatExpr& f) const {
  bool found = false;
  const TypeId buffer = e_.fn_meta_.at("std.core.FmtBuf.write_str")->locals[0].type;
  for (const auto& part : f.parts) {
    for_each_expression(part.expr.get(),
                        [&](const HirExpr& e) { found = found || e.type == buffer; });
  }
  return found;
}

std::optional<llvm::Value*> Formatting::emit_print_call(const HirCall& call) {
  // `buf.write_str(f"...")` needs no String, unless a value of the text writes to the buffer as
  // well.
  if (call.callee_name == "std.core.FmtBuf.write_str") {
    const auto* view = std::get_if<HirCall>(&call.args[1]->kind);
    const auto* text = view != nullptr && view->callee_name == "$slang_string_view"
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
        emit_value_to_fmt_buf(buf, e_.emit_borrow(&arg), arg.type, Shown::Plain);
    }
    end_print(buf, call.callee_name.ends_with("ln"), call.callee_name.starts_with('e'));
    return nullptr;
  }

  if (call.callee_name == "dbg" && call.args.size() == 1) {
    llvm::Value* v = e_.emit_expr(call.args[0].get());
    llvm::Value* buf = begin_print();
    emit_append_cstr(buf, "[dbg] ");
    emit_value_to_fmt_buf(buf, v, call.args[0]->type, Shown::Part);
    end_print(buf, true, true);
    return v;
  }
  return std::nullopt;
}

void Formatting::emit_panic_call(const HirCall& call) {
  llvm::Value* message = e_.emit_borrow(call.args.front().get());
  llvm::Value* buf = begin_print();
  emit_value_to_fmt_buf(buf, message, call.args.front()->type, Shown::Plain);
  e_.emit_panic(buf, diag::Code::RT0014);
}

void Formatting::emit_assert_call(const HirCall& call) {
  const bool goes_on = call.callee_name == "$slang_check";
  const HirExpr& condition = *call.args.front();
  const auto* binary = std::get_if<HirBinary>(&condition.kind);
  const bool compares = binary != nullptr && binary->op != ast::BinaryOp::And &&
                        binary->op != ast::BinaryOp::Or &&
                        binary->lhs->type != e_.hir_.types.bool_ty();
  llvm::Value* lhs = nullptr;
  llvm::Value* rhs = nullptr;
  llvm::Value* holds = nullptr;
  const bool has_parts = compares && Comparison(e_).is_compared_by_parts(binary->lhs->type);
  if (has_parts) {
    // Compared where they are, and loaded only to show them.
    const auto place_of = [&](const HirExpr* expr) {
      llvm::Value* place = e_.emit_lvalue_ptr(expr);
      return place != nullptr ? place : e_.emit_referent(expr);
    };
    lhs = place_of(binary->lhs.get());
    rhs = place_of(binary->rhs.get());
    const bool is_order = binary->op != ast::BinaryOp::Eq && binary->op != ast::BinaryOp::Ne;
    holds = e_.emit_ordering(binary->op,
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
  emit_append_cstr(buf, support::format("{} failed: {}", goes_on ? "check" : "assertion",
                                        e_.source_text(condition.span)));
  if (has_parts) {
    llvm::Type* loaded = e_.lower_type(binary->lhs->type);
    lhs = e_.builder_.CreateLoad(loaded, lhs);
    rhs = e_.builder_.CreateLoad(loaded, rhs);
  }
  if (compares) {
    const auto show = [&](llvm::Value* value, TypeId type) {
      // Pointers were compared by their addresses.
      if (std::holds_alternative<PointerType>(e_.hir_.types.get(type).kind))
        emit_address_fmt(buf, value, type);
      else
        emit_value_to_fmt_buf(buf, value, type, Shown::Part);
    };
    emit_append_cstr(buf, "\n  left:  ");
    show(lhs, binary->lhs->type);
    emit_append_cstr(buf, "\n  right: ");
    show(rhs, binary->rhs->type);
  }
  if (call.args.size() > 1) {
    // Last, since it may change what the condition compared.
    llvm::Value* message = e_.emit_borrow(call.args[1].get());
    emit_append_cstr(buf, "\n  ");
    emit_value_to_fmt_buf(buf, message, call.args[1]->type, Shown::Plain);
  }
  if (goes_on) {
    emit_append_cstr(buf, e_.place_line());
    e_.builder_.CreateCall(e_.rt_fn("slang_rt_test_check_failed"), {buf});
    CleanupEmitter(e_).end_statement(depth);
  } else {
    e_.emit_panic(buf, diag::Code::RT0015);
  }
  e_.builder_.CreateBr(ok);
  e_.builder_.SetInsertPoint(ok);
}

} // namespace slang::codegen
