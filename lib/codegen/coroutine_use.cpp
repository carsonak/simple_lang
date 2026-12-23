/// @file
/// @brief Decides whether a program needs the scheduler.

#include "coroutine_use.hpp"

#include "slang/hir/expressions.hpp"
#include "slang/hir/module.hpp"
#include "slang/hir/walk.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <variant>
#include <vector>

namespace slang::codegen {

using namespace slang::hir;

namespace {

/// @brief Tells whether an expression, without its parts, starts a task or waits for one.
bool is_coroutine_operation(const HirExpr& expr) {
  if (const auto* unary = std::get_if<HirUnary>(&expr.kind))
    return unary->op == ast::UnaryOp::Wait;
  if (const auto* call = std::get_if<HirCall>(&expr.kind)) {
    static constexpr std::array<std::string_view, 5> kOperations = {
        "slang_rt_task_wait", "slang_rt_task_take", "slang_rt_task_cancel",
        "slang_rt_task_done_within", "slang_rt_coro_yield"};
    return call->is_coro_spawn || std::ranges::contains(kOperations, call->callee_name);
  }
  return std::holds_alternative<HirSelect>(expr.kind);
}

/// @brief Tells whether the body of a function, without those that it calls, uses coroutines.
bool body_uses_coroutines(const HirFunction& fn) {
  bool found = false;
  for_each_expression(fn.body.get(),
                      [&](const HirExpr& expr) { found = found || is_coroutine_operation(expr); });
  return found;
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
    if (body_uses_coroutines(*fn))
      return true;
    for_each_expression(fn->body.get(), [&](const HirExpr& expr) {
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
  return std::ranges::any_of(hir.functions, body_uses_coroutines);
}

} // namespace slang::codegen
