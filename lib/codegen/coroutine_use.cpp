/// @file
/// @brief Decides whether a program needs the scheduler.

#include "coroutine_use.hpp"

#include "slang/hir/expressions.hpp"
#include "slang/hir/module.hpp"
#include "slang/hir/statements.hpp"
#include "slang/hir/walk.hpp"

#include <algorithm>
#include <cstddef>
#include <memory>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <variant>
#include <vector>

namespace slang::codegen {

using namespace slang::hir;

namespace {

bool stmt_uses_coro(const HirStmt* stmt);

/// @brief Returns true if @p blk contains a direct coroutine operation.
bool block_uses_coro(const HirBlock* blk) {
  if (blk == nullptr)
    return false;
  return std::ranges::any_of(blk->stmts, [](const auto& st) { return stmt_uses_coro(st.get()); });
}

/// @brief Returns true if @p expr contains a direct coroutine operation (`cor`, `wait`, `select`).
bool expr_uses_coro(const HirExpr* expr) {
  if (expr == nullptr)
    return false;
  return std::visit(
      [](const auto& k) -> bool {
        using T = std::decay_t<decltype(k)>;
        if constexpr (std::is_same_v<T, HirCall>) {
          if (k.is_coro_spawn || k.callee_name == "slang_rt_task_wait" ||
              k.callee_name == "slang_rt_task_take" || k.callee_name == "slang_rt_task_cancel" ||
              k.callee_name == "slang_rt_task_done_within" ||
              k.callee_name == "slang_rt_coro_yield")
            return true;
          if (expr_uses_coro(k.callee_expr.get()) || expr_uses_coro(k.region_override.get()))
            return true;
          return std::ranges::any_of(k.args, [](const auto& a) { return expr_uses_coro(a.get()); });
        } else if constexpr (std::is_same_v<T, HirSelect>) {
          return true;
        } else if constexpr (std::is_same_v<T, HirUnary>) {
          return k.op == ast::UnaryOp::Wait || expr_uses_coro(k.operand.get());
        } else if constexpr (std::is_same_v<T, HirBinary>) {
          return expr_uses_coro(k.lhs.get()) || expr_uses_coro(k.rhs.get());
        } else if constexpr (std::is_same_v<T, HirCast>) {
          return expr_uses_coro(k.operand.get());
        } else if constexpr (std::is_same_v<T, HirField>) {
          return expr_uses_coro(k.target.get());
        } else if constexpr (std::is_same_v<T, HirIndex>) {
          return expr_uses_coro(k.target.get()) || expr_uses_coro(k.index.get());
        } else if constexpr (std::is_same_v<T, HirSlice>) {
          return expr_uses_coro(k.target.get()) || expr_uses_coro(k.start.get()) ||
                 expr_uses_coro(k.end.get());
        } else if constexpr (std::is_same_v<T, HirDeref>) {
          return expr_uses_coro(k.target.get());
        } else if constexpr (std::is_same_v<T, HirAddrOf>) {
          return expr_uses_coro(k.target.get());
        } else if constexpr (std::is_same_v<T, HirTry>) {
          return expr_uses_coro(k.target.get());
        } else if constexpr (std::is_same_v<T, HirStructLit>) {
          return std::ranges::any_of(k.fields,
                                     [](const auto& f) { return expr_uses_coro(f.get()); });
        } else if constexpr (std::is_same_v<T, HirArrayLit>) {
          return std::ranges::any_of(k.elements,
                                     [](const auto& el) { return expr_uses_coro(el.get()); });
        } else if constexpr (std::is_same_v<T, HirTupleLit>) {
          return std::ranges::any_of(k.elements,
                                     [](const auto& el) { return expr_uses_coro(el.get()); });
        } else if constexpr (std::is_same_v<T, HirEnumLit>) {
          return std::ranges::any_of(k.payload,
                                     [](const auto& el) { return expr_uses_coro(el.get()); });
        } else if constexpr (std::is_same_v<T, HirIf>) {
          for (const auto& br : k.branches) {
            if (expr_uses_coro(br.condition.get()) || block_uses_coro(br.body.get()))
              return true;
          }
          return block_uses_coro(k.else_block.get());
        } else if constexpr (std::is_same_v<T, HirMatch>) {
          if (expr_uses_coro(k.scrutinee.get()))
            return true;
          return std::ranges::any_of(k.arms, [](const auto& arm) {
            return expr_uses_coro(arm.literal.get()) || block_uses_coro(arm.body.get());
          });
        } else if constexpr (std::is_same_v<T, HirBlockExpr>) {
          return block_uses_coro(k.body.get());
        } else if constexpr (std::is_same_v<T, HirRegionExpr>) {
          return expr_uses_coro(k.cap.get()) || expr_uses_coro(k.from.get()) ||
                 block_uses_coro(k.body.get());
        } else {
          return false;
        }
      },
      expr->kind);
}

/// @brief Returns true if @p stmt contains a direct coroutine operation.
bool stmt_uses_coro(const HirStmt* stmt) {
  if (stmt == nullptr)
    return false;
  return std::visit(
      [](const auto& s) -> bool {
        using T = std::decay_t<decltype(s)>;
        if constexpr (std::is_same_v<T, HirLocalInit>) {
          return expr_uses_coro(s.init.get());
        } else if constexpr (std::is_same_v<T, HirAssign>) {
          return expr_uses_coro(s.target.get()) || expr_uses_coro(s.value.get());
        } else if constexpr (std::is_same_v<T, HirExprStmt>) {
          return expr_uses_coro(s.expr.get());
        } else if constexpr (std::is_same_v<T, HirReturn>) {
          return expr_uses_coro(s.value.get());
        } else if constexpr (std::is_same_v<T, HirYield>) {
          return expr_uses_coro(s.value.get());
        } else if constexpr (std::is_same_v<T, HirChanSend>) {
          return expr_uses_coro(s.channel.get()) || expr_uses_coro(s.value.get());
        } else if constexpr (std::is_same_v<T, HirFor>) {
          return expr_uses_coro(s.iterable.get()) || expr_uses_coro(s.range_end.get()) ||
                 expr_uses_coro(s.range_step.get()) || expr_uses_coro(s.condition.get()) ||
                 stmt_uses_coro(s.init.get()) || stmt_uses_coro(s.post.get()) ||
                 block_uses_coro(s.body.get()) || block_uses_coro(s.then_block.get()) ||
                 block_uses_coro(s.finally_block.get());
        } else if constexpr (std::is_same_v<T, HirBlock>) {
          return block_uses_coro(&s);
        } else {
          return false;
        }
      },
      stmt->kind);
}

} // namespace

bool function_uses_coroutines(const HirModule& hir, const HirFunction& root) {
  std::unordered_map<std::string_view, const HirFunction*> by_name;
  by_name.reserve(hir.functions.size());
  for (const auto& fn : hir.functions)
    by_name[fn.name] = &fn;

  std::unordered_set<const HirFunction*> visited;
  std::vector<const HirFunction*> queue{&root};
  visited.insert(&root);
  bool found = false;

  for (std::size_t i = 0; i < queue.size() && !found; ++i) {
    const HirFunction* fn = queue[i];
    if (fn->body == nullptr)
      continue;
    if (block_uses_coro(fn->body.get()))
      return true;
    hir::for_each_expression(fn->body.get(), [&](const HirExpr& expr) {
      if (found)
        return;
      if (const auto* call = std::get_if<HirCall>(&expr.kind)) {
        const auto it = by_name.find(call->callee_name);
        if (it == by_name.end())
          return;
        found = it->second->is_extern && it->second->is_suspending;
        if (visited.insert(it->second).second)
          queue.push_back(it->second);
      }
    });
  }
  return found;
}

bool uses_coroutines(const HirModule& hir) {
  for (const auto& fn : hir.functions) {
    if (fn.body == nullptr)
      continue;
    for (const auto& st : fn.body->stmts) {
      if (stmt_uses_coro(st.get()))
        return true;
    }
  }
  return false;
}

} // namespace slang::codegen
