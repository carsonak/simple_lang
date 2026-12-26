/// @file
/// @brief Implementation of endless-recursion (`W0010`) and endless-loop (`W0011`) warnings.

#include "endless_checks.hpp"

#include "slang/ast/operators.hpp"
#include "slang/diag/codes.hpp"
#include "slang/hir/expressions.hpp"
#include "slang/hir/items.hpp"
#include "slang/hir/statements.hpp"
#include "slang/hir/types.hpp"
#include "slang/hir/walk.hpp"
#include "slang/support/format.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

namespace slang::sema {

using namespace slang::hir;
using diag::Code;

namespace {

/// @brief Deduplication key for emitted warnings.
using ReportedKey = std::tuple<Code, std::uint32_t, std::size_t>;

/// @brief Emits a warning at most once per `(code, file, offset)`.
/// @param diag Diagnostic sink.
/// @param reported Previously reported keys.
/// @param code Diagnostic code.
/// @param message Primary warning text.
/// @param span Source span.
/// @param hint Actionable fix suggestion.
void warn_once(diag::DiagnosticEngine& diag, std::set<ReportedKey>& reported, Code code,
               std::string message, source::SourceSpan span, std::string hint) {
  if (!reported.emplace(code, span.start.file, span.start.offset).second)
    return;
  diag.report(code, std::move(message), span, std::move(hint));
}

/// @brief Tells whether @p callee_name is a known process-terminating call.
/// @param callee_name Canonical callee name.
/// @return `true` for `panic` and `process.exit`.
bool is_abort_callee(std::string_view callee_name) noexcept {
  return callee_name == "panic" || callee_name == "std.process.exit" ||
         callee_name == "slang_rt_process_exit";
}

/// @brief Returns the root local referenced by an lvalue expression, if any.
/// @param expr Lvalue target of an assignment or `.&mut`.
/// @return Root `LocalId`, or `kInvalidLocalId` when the base is not a local.
LocalId root_local_of(const HirExpr* expr) {
  while (expr != nullptr) {
    if (const auto* loc = std::get_if<HirLocalRef>(&expr->kind))
      return loc->local_id;
    if (const auto* fld = std::get_if<HirField>(&expr->kind))
      expr = fld->target.get();
    else if (const auto* idx = std::get_if<HirIndex>(&expr->kind))
      expr = idx->target.get();
    else if (const auto* sl = std::get_if<HirSlice>(&expr->kind))
      expr = sl->target.get();
    else if (const auto* d = std::get_if<HirDeref>(&expr->kind))
      expr = d->target.get();
    else
      return kInvalidLocalId;
  }
  return kInvalidLocalId;
}

/// @brief Invokes @p on_expr on every immediate child expression and @p on_block on every
///        immediate child block of @p expr (not entering lifted closure bodies).
/// @tparam OnExpr Callable taking `const HirExpr*`.
/// @tparam OnBlock Callable taking `const HirBlock*`.
/// @param expr Expression whose direct children are visited.
/// @param on_expr Callback for child expressions.
/// @param on_block Callback for child blocks.
template <typename OnExpr, typename OnBlock>
void visit_expr_children(const HirExpr& expr, const OnExpr& on_expr, const OnBlock& on_block) {
  const auto each_expr = [&](const std::vector<std::unique_ptr<HirExpr>>& list) {
    for (const std::unique_ptr<HirExpr>& e : list)
      on_expr(e.get());
  };
  std::visit(
      [&](const auto& e) {
        using E = std::decay_t<decltype(e)>;
        if constexpr (std::is_same_v<E, HirUnary> || std::is_same_v<E, HirCast>) {
          on_expr(e.operand.get());
        } else if constexpr (std::is_same_v<E, HirBinary>) {
          on_expr(e.lhs.get());
          on_expr(e.rhs.get());
        } else if constexpr (std::is_same_v<E, HirCall>) {
          on_expr(e.region_override.get());
          on_expr(e.callee_expr.get());
          each_expr(e.args);
        } else if constexpr (std::is_same_v<E, HirIndex>) {
          on_expr(e.target.get());
          on_expr(e.index.get());
        } else if constexpr (std::is_same_v<E, HirSlice>) {
          on_expr(e.target.get());
          on_expr(e.start.get());
          on_expr(e.end.get());
        } else if constexpr (std::is_same_v<E, HirField> || std::is_same_v<E, HirDeref> ||
                             std::is_same_v<E, HirAddrOf> || std::is_same_v<E, HirTry>) {
          on_expr(e.target.get());
        } else if constexpr (std::is_same_v<E, HirStructLit>) {
          each_expr(e.fields);
        } else if constexpr (std::is_same_v<E, HirEnumLit>) {
          each_expr(e.payload);
        } else if constexpr (std::is_same_v<E, HirArrayLit> || std::is_same_v<E, HirTupleLit>) {
          each_expr(e.elements);
        } else if constexpr (std::is_same_v<E, HirFormatExpr>) {
          for (const HirFormatPart& p : e.parts) {
            if (p.is_expr)
              on_expr(p.expr.get());
          }
        } else if constexpr (std::is_same_v<E, HirClosure>) {
          each_expr(e.captures);
        } else if constexpr (std::is_same_v<E, HirIf>) {
          for (const HirIfBranch& br : e.branches) {
            on_expr(br.condition.get());
            on_block(br.body.get());
          }
          on_block(e.else_block.get());
        } else if constexpr (std::is_same_v<E, HirMatch>) {
          on_expr(e.scrutinee.get());
          for (const HirMatchArm& arm : e.arms) {
            on_expr(arm.literal.get());
            on_block(arm.body.get());
          }
        } else if constexpr (std::is_same_v<E, HirSelect>) {
          for (const HirSelectArm& arm : e.arms) {
            on_expr(arm.chan.get());
            on_expr(arm.send_val.get());
            on_block(arm.body.get());
          }
        } else if constexpr (std::is_same_v<E, HirBoxAny> || std::is_same_v<E, HirInterfaceValue> ||
                             std::is_same_v<E, HirUnionWrap>) {
          on_expr(e.value.get());
        } else if constexpr (std::is_same_v<E, HirBlockExpr>) {
          on_block(e.body.get());
        } else if constexpr (std::is_same_v<E, HirRegionExpr>) {
          on_expr(e.cap.get());
          on_expr(e.from.get());
          on_block(e.body.get());
        }
      },
      expr.kind);
}

/// @brief Recursively visits every statement in @p blk (including those inside nested expressions).
/// @tparam OnStmt Callable taking `const HirStmt&`.
/// @param blk Block to walk (may be null).
/// @param on_stmt Callback invoked for each statement before descending.
template <typename OnStmt> void for_each_stmt(const HirBlock* blk, const OnStmt& on_stmt);

/// @brief Recursively visits statements nested inside @p expr.
/// @tparam OnStmt Callable taking `const HirStmt&`.
/// @param expr Expression to walk (may be null).
/// @param on_stmt Callback invoked for each statement.
template <typename OnStmt> void for_each_stmt_in_expr(const HirExpr* expr, const OnStmt& on_stmt) {
  if (expr == nullptr)
    return;
  visit_expr_children(
      *expr, [&](const HirExpr* child) { for_each_stmt_in_expr(child, on_stmt); },
      [&](const HirBlock* child) { for_each_stmt(child, on_stmt); });
}

/// @brief Visits @p stmt and all nested statements within it.
/// @tparam OnStmt Callable taking `const HirStmt&`.
/// @param stmt Statement to walk (may be null).
/// @param on_stmt Callback invoked for each statement.
template <typename OnStmt> void for_each_stmt_node(const HirStmt* stmt, const OnStmt& on_stmt) {
  if (stmt == nullptr)
    return;
  on_stmt(*stmt);
  std::visit(
      [&](const auto& s) {
        using S = std::decay_t<decltype(s)>;
        if constexpr (std::is_same_v<S, HirLocalInit>) {
          for_each_stmt_in_expr(s.init.get(), on_stmt);
        } else if constexpr (std::is_same_v<S, HirAssign>) {
          for_each_stmt_in_expr(s.target.get(), on_stmt);
          for_each_stmt_in_expr(s.value.get(), on_stmt);
        } else if constexpr (std::is_same_v<S, HirChanSend>) {
          for_each_stmt_in_expr(s.channel.get(), on_stmt);
          for_each_stmt_in_expr(s.value.get(), on_stmt);
        } else if constexpr (std::is_same_v<S, HirFor>) {
          for_each_stmt_node(s.init.get(), on_stmt);
          for_each_stmt_in_expr(s.condition.get(), on_stmt);
          for_each_stmt_in_expr(s.iterable.get(), on_stmt);
          for_each_stmt_in_expr(s.range_end.get(), on_stmt);
          for_each_stmt_in_expr(s.range_step.get(), on_stmt);
          for_each_stmt(s.body.get(), on_stmt);
          for_each_stmt_node(s.post.get(), on_stmt);
          for_each_stmt(s.then_block.get(), on_stmt);
          for_each_stmt(s.finally_block.get(), on_stmt);
        } else if constexpr (std::is_same_v<S, HirReturn> || std::is_same_v<S, HirBreak> ||
                             std::is_same_v<S, HirYield>) {
          for_each_stmt_in_expr(s.value.get(), on_stmt);
        } else if constexpr (std::is_same_v<S, HirExprStmt>) {
          for_each_stmt_in_expr(s.expr.get(), on_stmt);
        } else if constexpr (std::is_same_v<S, HirBlock>) {
          for_each_stmt(&s, on_stmt);
        }
      },
      stmt->kind);
}

template <typename OnStmt> void for_each_stmt(const HirBlock* blk, const OnStmt& on_stmt) {
  if (blk == nullptr)
    return;
  for (const std::unique_ptr<HirStmt>& s : blk->stmts)
    for_each_stmt_node(s.get(), on_stmt);
}

/// @brief Tells whether @p type is a pure value type with no pointers, interior mutability,
///        generic type parameters, or OS/runtime handles.
/// @param mod Owning HIR module.
/// @param type TypeId to inspect.
/// @param seen Visited types for cycle protection.
/// @return `true` only when every reachable part is a pure value.
bool is_pure_value_type(const HirModule& mod, TypeId type, std::set<TypeId>& seen) {
  if (type == kInvalidTypeId || !seen.insert(type).second)
    return false;
  const auto& kind = mod.types.get(type).kind;
  const bool result = std::visit(
      [&](const auto& k) -> bool {
        using K = std::decay_t<decltype(k)>;
        if constexpr (std::is_same_v<K, BoolType> || std::is_same_v<K, CharType> ||
                      std::is_same_v<K, SignedIntType> || std::is_same_v<K, UnsignedIntType> ||
                      std::is_same_v<K, FloatType> || std::is_same_v<K, StrType> ||
                      std::is_same_v<K, BigIntType> || std::is_same_v<K, BigRatType> ||
                      std::is_same_v<K, BigFloatType> || std::is_same_v<K, VoidType>) {
          return true;
        } else if constexpr (std::is_same_v<K, ArrayType> || std::is_same_v<K, SimdType>) {
          return is_pure_value_type(mod, k.elem, seen);
        } else if constexpr (std::is_same_v<K, TupleType>) {
          return std::ranges::all_of(k.elems,
                                     [&](TypeId e) { return is_pure_value_type(mod, e, seen); });
        } else if constexpr (std::is_same_v<K, UnionType>) {
          return std::ranges::all_of(k.members,
                                     [&](TypeId m) { return is_pure_value_type(mod, m, seen); });
        } else if constexpr (std::is_same_v<K, StructType>) {
          const HirStruct& hs = mod.structs[k.struct_id];
          if (hs.is_cell || (hs.name.starts_with("std.") && hs.name != "std.core.String"))
            return false;
          return std::ranges::all_of(hs.fields, [&](const HirStructField& f) {
            return is_pure_value_type(mod, f.type, seen);
          });
        } else if constexpr (std::is_same_v<K, EnumType>) {
          const HirEnum& he = mod.enums[k.enum_id];
          if (he.name.starts_with("std.") && !he.name.starts_with("std.core.Option!") &&
              !he.name.starts_with("std.core.Result!"))
            return false;
          return std::ranges::all_of(he.variants, [&](const HirEnumVariant& v) {
            return std::ranges::all_of(v.payload,
                                       [&](TypeId p) { return is_pure_value_type(mod, p, seen); });
          });
        } else {
          return false;
        }
      },
      kind);
  seen.erase(type);
  return result;
}

/// @brief Convenience wrapper for `is_pure_value_type`.
/// @param mod Owning HIR module.
/// @param type TypeId to inspect.
/// @return `true` when @p type is a pure value type.
bool is_pure_value_type(const HirModule& mod, TypeId type) {
  std::set<TypeId> seen;
  return is_pure_value_type(mod, type, seen);
}

// ---------------------------------------------------------------------------
// Break targeting helper (shared with scopes.cpp for W0003 after `for { }`)
// ---------------------------------------------------------------------------

bool block_breaks_to(const HirBlock* blk, std::string_view label, int loop_depth);
bool stmt_breaks_to(const HirStmt* stmt, std::string_view label, int loop_depth);

/// @brief Checks whether @p expr contains a `break` targeting the enclosing loop.
/// @param expr Expression to inspect (may be null).
/// @param label Target loop label (may be empty).
/// @param loop_depth Number of nested loops inside the target loop.
/// @return `true` if a targeting `break` exists.
bool expr_breaks_to(const HirExpr* expr, std::string_view label, int loop_depth) {
  if (expr == nullptr)
    return false;
  bool found = false;
  visit_expr_children(
      *expr,
      [&](const HirExpr* child) { found = found || expr_breaks_to(child, label, loop_depth); },
      [&](const HirBlock* child) { found = found || block_breaks_to(child, label, loop_depth); });
  return found;
}

/// @brief Checks whether @p stmt contains a `break` targeting the enclosing loop.
/// @param stmt Statement to inspect (may be null).
/// @param label Target loop label (may be empty).
/// @param loop_depth Number of nested loops inside the target loop.
/// @return `true` if a targeting `break` exists.
bool stmt_breaks_to(const HirStmt* stmt, std::string_view label, int loop_depth) {
  if (stmt == nullptr)
    return false;
  return std::visit(
      [&](const auto& s) -> bool {
        using S = std::decay_t<decltype(s)>;
        if constexpr (std::is_same_v<S, HirBreak>) {
          return s.label.empty() ? loop_depth == 0 : (!label.empty() && s.label == label);
        } else if constexpr (std::is_same_v<S, HirLocalInit>) {
          return expr_breaks_to(s.init.get(), label, loop_depth);
        } else if constexpr (std::is_same_v<S, HirAssign>) {
          return expr_breaks_to(s.target.get(), label, loop_depth) ||
                 expr_breaks_to(s.value.get(), label, loop_depth);
        } else if constexpr (std::is_same_v<S, HirChanSend>) {
          return expr_breaks_to(s.channel.get(), label, loop_depth) ||
                 expr_breaks_to(s.value.get(), label, loop_depth);
        } else if constexpr (std::is_same_v<S, HirFor>) {
          return stmt_breaks_to(s.init.get(), label, loop_depth) ||
                 expr_breaks_to(s.condition.get(), label, loop_depth) ||
                 expr_breaks_to(s.iterable.get(), label, loop_depth) ||
                 expr_breaks_to(s.range_end.get(), label, loop_depth) ||
                 expr_breaks_to(s.range_step.get(), label, loop_depth) ||
                 block_breaks_to(s.body.get(), label, loop_depth + 1) ||
                 stmt_breaks_to(s.post.get(), label, loop_depth + 1) ||
                 block_breaks_to(s.then_block.get(), label, loop_depth + 1) ||
                 block_breaks_to(s.finally_block.get(), label, loop_depth + 1);
        } else if constexpr (std::is_same_v<S, HirReturn> || std::is_same_v<S, HirYield>) {
          return expr_breaks_to(s.value.get(), label, loop_depth);
        } else if constexpr (std::is_same_v<S, HirExprStmt>) {
          return expr_breaks_to(s.expr.get(), label, loop_depth);
        } else if constexpr (std::is_same_v<S, HirBlock>) {
          return block_breaks_to(&s, label, loop_depth);
        } else {
          return false;
        }
      },
      stmt->kind);
}

bool block_breaks_to(const HirBlock* blk, std::string_view label, int loop_depth) {
  if (blk == nullptr)
    return false;
  return std::ranges::any_of(blk->stmts, [&](const std::unique_ptr<HirStmt>& s) {
    return stmt_breaks_to(s.get(), label, loop_depth);
  });
}

// ---------------------------------------------------------------------------
// 1. Unconditional recursion (direct + mutual SCC fixed point)
// ---------------------------------------------------------------------------

/// @brief Abstract control-flow outcomes of a statement, expression, or block.
struct FlowOutcome {
  bool falls_through = false;                 ///< Execution can reach the end normally.
  bool returns = false;                       ///< Execution can return from the function.
  bool diverges = false;                      ///< Execution can stop intentionally.
  bool breaks_unlabeled = false;              ///< Execution can hit an unlabeled `break`.
  bool continues_unlabeled = false;           ///< Execution can hit an unlabeled `continue`.
  bool yields_unlabeled = false;              ///< Execution can hit an unlabeled `yield`.
  std::set<std::string> break_labels = {};    ///< Labels targeted by `break :label`.
  std::set<std::string> continue_labels = {}; ///< Labels targeted by `continue :label`.
  std::set<std::string> yield_labels = {};    ///< Labels targeted by `yield :label`.

  /// @brief Unions @p other's possible outcomes into this one.
  /// @param other Outcome from an alternative path.
  void merge(const FlowOutcome& other) {
    falls_through |= other.falls_through;
    returns |= other.returns;
    diverges |= other.diverges;
    breaks_unlabeled |= other.breaks_unlabeled;
    continues_unlabeled |= other.continues_unlabeled;
    yields_unlabeled |= other.yields_unlabeled;
    break_labels.insert(other.break_labels.begin(), other.break_labels.end());
    continue_labels.insert(other.continue_labels.begin(), other.continue_labels.end());
    yield_labels.insert(other.yield_labels.begin(), other.yield_labels.end());
  }

  /// @brief Merges non-fallthrough exits of @p other and adopts its `falls_through`.
  /// @param other Outcome of the subsequent sequential step.
  void sequence(const FlowOutcome& other) {
    merge(other);
    falls_through = other.falls_through;
  }

  /// @brief Consumes any `yield` targeting a value-producing expression with @p label.
  /// @param label Label of the construct (may be empty).
  void consume_yield(const std::string& label) {
    if (yields_unlabeled) {
      yields_unlabeled = false;
      falls_through = true;
    }
    if (!label.empty() && yield_labels.erase(label) > 0)
      falls_through = true;
  }
};

/// @brief Fixed-point context for evaluating control-flow termination of local functions.
struct RecursionFlowCtx {
  const HirModule& mod;                             ///< HIR module.
  const std::map<std::string, bool>& can_terminate; ///< Known terminating functions.
  std::set<std::string>* non_term_edges = nullptr;  ///< Optional sink for non-terminating callees.
};

FlowOutcome eval_flow_block(const RecursionFlowCtx& ctx, const HirBlock* blk);
FlowOutcome eval_flow_stmt(const RecursionFlowCtx& ctx, const HirStmt* stmt);
FlowOutcome eval_flow_expr(const RecursionFlowCtx& ctx, const HirExpr* expr);

/// @brief Evaluates a list of subexpressions in evaluation order.
/// @param ctx Flow context.
/// @param exprs Expressions to evaluate.
/// @param order Optional evaluation order permutation.
/// @return Combined sequential outcome.
FlowOutcome eval_flow_list(const RecursionFlowCtx& ctx,
                           const std::vector<std::unique_ptr<HirExpr>>& exprs,
                           const std::vector<std::uint32_t>& order = {}) {
  FlowOutcome out{.falls_through = true};
  for (const std::uint32_t idx : in_order(order, exprs.size())) {
    if (!out.falls_through)
      break;
    out.sequence(eval_flow_expr(ctx, exprs[idx].get()));
  }
  return out;
}

/// @brief Evaluates a `HirCall` expression for termination flow.
/// @param ctx Flow context.
/// @param e Call node.
/// @param ret_type Result type of the call expression.
/// @return Reachable outcomes.
FlowOutcome eval_flow_call(const RecursionFlowCtx& ctx, const HirCall& e, TypeId ret_type) {
  FlowOutcome out = eval_flow_expr(ctx, e.region_override.get());
  if (out.falls_through)
    out.sequence(eval_flow_expr(ctx, e.callee_expr.get()));
  if (out.falls_through)
    out.sequence(eval_flow_list(ctx, e.args, e.order));
  if (!out.falls_through)
    return out;
  if (e.is_coro_spawn)
    return out;
  if (is_abort_callee(e.callee_name)) {
    out.diverges = true;
    out.falls_through = false;
    return out;
  }
  if (e.callee_expr == nullptr) {
    if (const auto it = ctx.can_terminate.find(e.callee_name); it != ctx.can_terminate.end()) {
      if (!it->second) {
        out.falls_through = false;
        if (ctx.non_term_edges != nullptr)
          ctx.non_term_edges->insert(e.callee_name);
        return out;
      }
    }
  }
  if (ret_type == ctx.mod.types.never_ty()) {
    out.diverges = true;
    out.falls_through = false;
  }
  return out;
}

/// @brief Evaluates a `HirFor` statement for termination flow.
/// @param ctx Flow context.
/// @param f Loop node.
/// @return Reachable outcomes.
FlowOutcome eval_flow_for(const RecursionFlowCtx& ctx, const HirFor& f) {
  FlowOutcome out = eval_flow_stmt(ctx, f.init.get());
  if (!out.falls_through)
    return out;
  if (f.mode == HirFor::Mode::Range) {
    out.sequence(eval_flow_expr(ctx, f.iterable.get()));
    if (out.falls_through)
      out.sequence(eval_flow_expr(ctx, f.range_end.get()));
    if (out.falls_through)
      out.sequence(eval_flow_expr(ctx, f.range_step.get()));
  } else if (f.condition != nullptr) {
    out.sequence(eval_flow_expr(ctx, f.condition.get()));
  }
  if (!out.falls_through)
    return out;

  FlowOutcome body = eval_flow_block(ctx, f.body.get());
  bool breaks_this = std::exchange(body.breaks_unlabeled, false);
  if (!f.label.empty() && body.break_labels.erase(f.label) > 0)
    breaks_this = true;
  bool continues_this = std::exchange(body.continues_unlabeled, false);
  if (!f.label.empty() && body.continue_labels.erase(f.label) > 0)
    continues_this = true;

  if (f.post != nullptr && (body.falls_through || continues_this)) {
    body.sequence(eval_flow_stmt(ctx, f.post.get()));
    continues_this = false;
  }

  FlowOutcome result = out;
  result.merge(body);
  result.falls_through = false;

  // An explicit `for { }` whose body completes an iteration without recursing is an intentional
  // endless loop, not endless recursion.
  if (f.mode == HirFor::Mode::Infinite) {
    if (body.falls_through || continues_this)
      result.diverges = true;
  } else {
    FlowOutcome normal = eval_flow_block(ctx, f.then_block.get());
    if (normal.falls_through)
      normal.sequence(eval_flow_block(ctx, f.finally_block.get()));
    result.merge(normal);
  }
  if (breaks_this)
    result.merge(eval_flow_block(ctx, f.finally_block.get()));
  return result;
}

/// @brief Evaluates a single expression for termination flow.
/// @param ctx Flow context.
/// @param expr Expression (may be null).
/// @return Reachable outcomes.
FlowOutcome eval_flow_expr(const RecursionFlowCtx& ctx, const HirExpr* expr) {
  if (expr == nullptr)
    return FlowOutcome{.falls_through = true};
  return std::visit(
      [&](const auto& e) -> FlowOutcome {
        using E = std::decay_t<decltype(e)>;
        if constexpr (std::is_same_v<E, HirBinary>) {
          FlowOutcome out = eval_flow_expr(ctx, e.lhs.get());
          if (!out.falls_through)
            return out;
          if (e.op == ast::BinaryOp::And || e.op == ast::BinaryOp::Or) {
            out.merge(eval_flow_expr(ctx, e.rhs.get()));
            out.falls_through = true;
            return out;
          }
          out.sequence(eval_flow_expr(ctx, e.rhs.get()));
          return out;
        } else if constexpr (std::is_same_v<E, HirCall>) {
          return eval_flow_call(ctx, e, expr->type);
        } else if constexpr (std::is_same_v<E, HirTry>) {
          FlowOutcome out = eval_flow_expr(ctx, e.target.get());
          if (out.falls_through)
            out.returns = true;
          return out;
        } else if constexpr (std::is_same_v<E, HirStructLit>) {
          return eval_flow_list(ctx, e.fields, e.order);
        } else if constexpr (std::is_same_v<E, HirIf>) {
          FlowOutcome total;
          FlowOutcome cond{.falls_through = true};
          for (const HirIfBranch& br : e.branches) {
            if (!cond.falls_through)
              break;
            cond.sequence(eval_flow_expr(ctx, br.condition.get()));
            if (cond.falls_through)
              total.merge(eval_flow_block(ctx, br.body.get()));
          }
          if (cond.falls_through) {
            if (e.else_block != nullptr)
              total.merge(eval_flow_block(ctx, e.else_block.get()));
            else
              total.falls_through = true;
          }
          cond.falls_through = false;
          total.merge(cond);
          total.consume_yield(e.label);
          return total;
        } else if constexpr (std::is_same_v<E, HirMatch>) {
          FlowOutcome out = eval_flow_expr(ctx, e.scrutinee.get());
          if (!out.falls_through)
            return out;
          FlowOutcome total = out;
          total.falls_through = e.arms.empty();
          for (const HirMatchArm& arm : e.arms) {
            FlowOutcome arm_out = eval_flow_expr(ctx, arm.literal.get());
            if (arm_out.falls_through)
              arm_out.sequence(eval_flow_block(ctx, arm.body.get()));
            total.merge(arm_out);
          }
          total.consume_yield(e.label);
          return total;
        } else if constexpr (std::is_same_v<E, HirSelect>) {
          FlowOutcome setup{.falls_through = true};
          for (const HirSelectArm& arm : e.arms) {
            if (!setup.falls_through)
              break;
            setup.sequence(eval_flow_expr(ctx, arm.chan.get()));
            if (setup.falls_through)
              setup.sequence(eval_flow_expr(ctx, arm.send_val.get()));
          }
          if (!setup.falls_through)
            return setup;
          FlowOutcome total = setup;
          total.falls_through = e.arms.empty();
          for (const HirSelectArm& arm : e.arms)
            total.merge(eval_flow_block(ctx, arm.body.get()));
          return total;
        } else if constexpr (std::is_same_v<E, HirBlockExpr>) {
          FlowOutcome out = eval_flow_block(ctx, e.body.get());
          out.consume_yield(e.label);
          return out;
        } else if constexpr (std::is_same_v<E, HirRegionExpr>) {
          FlowOutcome out = eval_flow_expr(ctx, e.cap.get());
          if (out.falls_through)
            out.sequence(eval_flow_expr(ctx, e.from.get()));
          if (out.falls_through)
            out.sequence(eval_flow_block(ctx, e.body.get()));
          out.consume_yield(e.label);
          return out;
        } else {
          FlowOutcome out{.falls_through = true};
          visit_expr_children(
              *expr,
              [&](const HirExpr* child) {
                if (out.falls_through)
                  out.sequence(eval_flow_expr(ctx, child));
              },
              [&](const HirBlock* child) {
                if (out.falls_through)
                  out.sequence(eval_flow_block(ctx, child));
              });
          return out;
        }
      },
      expr->kind);
}

/// @brief Evaluates a single statement for termination flow.
/// @param ctx Flow context.
/// @param stmt Statement (may be null).
/// @return Reachable outcomes.
FlowOutcome eval_flow_stmt(const RecursionFlowCtx& ctx, const HirStmt* stmt) {
  if (stmt == nullptr)
    return FlowOutcome{.falls_through = true};
  return std::visit(
      [&](const auto& s) -> FlowOutcome {
        using S = std::decay_t<decltype(s)>;
        if constexpr (std::is_same_v<S, HirLocalInit>) {
          return eval_flow_expr(ctx, s.init.get());
        } else if constexpr (std::is_same_v<S, HirAssign>) {
          FlowOutcome out = eval_flow_expr(ctx, s.target.get());
          if (out.falls_through)
            out.sequence(eval_flow_expr(ctx, s.value.get()));
          return out;
        } else if constexpr (std::is_same_v<S, HirChanSend>) {
          FlowOutcome out = eval_flow_expr(ctx, s.channel.get());
          if (out.falls_through)
            out.sequence(eval_flow_expr(ctx, s.value.get()));
          return out;
        } else if constexpr (std::is_same_v<S, HirFor>) {
          return eval_flow_for(ctx, s);
        } else if constexpr (std::is_same_v<S, HirReturn>) {
          FlowOutcome out = eval_flow_expr(ctx, s.value.get());
          if (out.falls_through) {
            out.returns = true;
            out.falls_through = false;
          }
          return out;
        } else if constexpr (std::is_same_v<S, HirBreak>) {
          FlowOutcome out = eval_flow_expr(ctx, s.value.get());
          if (out.falls_through) {
            if (s.label.empty())
              out.breaks_unlabeled = true;
            else
              out.break_labels.insert(s.label);
            out.falls_through = false;
          }
          return out;
        } else if constexpr (std::is_same_v<S, HirContinue>) {
          FlowOutcome out;
          if (s.label.empty())
            out.continues_unlabeled = true;
          else
            out.continue_labels.insert(s.label);
          return out;
        } else if constexpr (std::is_same_v<S, HirYield>) {
          FlowOutcome out = eval_flow_expr(ctx, s.value.get());
          if (out.falls_through) {
            if (s.label.empty())
              out.yields_unlabeled = true;
            else
              out.yield_labels.insert(s.label);
            out.falls_through = false;
          }
          return out;
        } else if constexpr (std::is_same_v<S, HirExprStmt>) {
          return eval_flow_expr(ctx, s.expr.get());
        } else if constexpr (std::is_same_v<S, HirBlock>) {
          FlowOutcome out = eval_flow_block(ctx, &s);
          out.consume_yield(s.label);
          return out;
        } else {
          return FlowOutcome{.falls_through = true};
        }
      },
      stmt->kind);
}

FlowOutcome eval_flow_block(const RecursionFlowCtx& ctx, const HirBlock* blk) {
  FlowOutcome out{.falls_through = true};
  if (blk == nullptr)
    return out;
  for (const std::unique_ptr<HirStmt>& stmt : blk->stmts) {
    if (!out.falls_through)
      break;
    out.sequence(eval_flow_stmt(ctx, stmt.get()));
  }
  return out;
}

/// @brief Finds whether @p start can reach itself in >= 1 steps along @p edges, returning the first
///        hop on the cycle (or empty if no cycle contains @p start).
/// @param start Starting function name.
/// @param edges Directed adjacency list of non-terminating calls.
/// @return First callee along a cycle back to @p start, or empty.
std::string cycle_partner(const std::string& start,
                          const std::map<std::string, std::set<std::string>>& edges) {
  const auto it = edges.find(start);
  if (it == edges.end())
    return {};
  if (it->second.contains(start))
    return start;
  for (const std::string& first_hop : it->second) {
    std::set<std::string> visited{first_hop};
    std::vector<std::string> work{first_hop};
    while (!work.empty()) {
      const std::string cur = std::move(work.back());
      work.pop_back();
      const auto next = edges.find(cur);
      if (next == edges.end())
        continue;
      for (const std::string& dst : next->second) {
        if (dst == start)
          return first_hop;
        if (visited.insert(dst).second)
          work.push_back(dst);
      }
    }
  }
  return {};
}

/// @brief Runs fixed-point unconditional recursion detection across the module.
/// @param mod HIR module.
/// @param diag Diagnostic sink.
/// @param reported Deduplication set.
/// @return Canonical names of functions warned as unconditionally recursive.
std::set<std::string> check_unconditional_recursion(const HirModule& mod,
                                                    diag::DiagnosticEngine& diag,
                                                    std::set<ReportedKey>& reported) {
  std::map<std::string, const HirFunction*> local_fns;
  std::map<std::string, bool> can_terminate;
  for (const HirFunction& fn : mod.functions) {
    if (!fn.module.empty() || fn.body == nullptr || fn.is_extern || fn.is_cached_foreign)
      continue;
    local_fns[fn.name] = &fn;
    can_terminate[fn.name] = false;
  }

  for (bool changed = true; changed;) {
    changed = false;
    const RecursionFlowCtx ctx{.mod = mod, .can_terminate = can_terminate};
    for (const auto& [name, fn] : local_fns) {
      if (can_terminate[name])
        continue;
      const FlowOutcome out = eval_flow_block(ctx, fn->body.get());
      if (out.falls_through || out.returns || out.diverges) {
        can_terminate[name] = true;
        changed = true;
      }
    }
  }

  std::map<std::string, std::set<std::string>> non_term_edges;
  for (const auto& [name, fn] : local_fns) {
    if (can_terminate[name])
      continue;
    std::set<std::string> edges;
    const RecursionFlowCtx ctx{
        .mod = mod, .can_terminate = can_terminate, .non_term_edges = &edges};
    (void)eval_flow_block(ctx, fn->body.get());
    non_term_edges.emplace(name, std::move(edges));
  }

  std::set<std::string> warned;
  for (const HirFunction& fn : mod.functions) {
    if (!local_fns.contains(fn.name) || can_terminate[fn.name])
      continue;
    const std::string partner = cycle_partner(fn.name, non_term_edges);
    if (partner.empty())
      continue;
    warned.insert(fn.name);
    const std::string shown = written_name(fn, mod.types);
    const std::string msg =
        partner == fn.name
            ? support::format("'{}' calls itself on every path and never ends", shown)
            : support::format("'{}' calls itself through '{}' on every path and never ends", shown,
                              written_name(*local_fns.at(partner), mod.types));
    warn_once(diag, reported, Code::W0010, msg, fn.span,
              "add a base case that returns without calling itself, or use a loop");
  }
  return warned;
}

// ---------------------------------------------------------------------------
// Shared mutation / capture / purity scanners
// ---------------------------------------------------------------------------

/// @brief Collects every local assigned to, lent as `*mut`, or captured inside @p blk.
/// @param blk Block to scan (may be null).
/// @param modified Output set of modified/escaped locals.
void collect_modified_block(const HirBlock* blk, std::set<LocalId>& modified) {
  for_each_stmt(blk, [&](const HirStmt& stmt) {
    if (const auto* assign = std::get_if<HirAssign>(&stmt.kind)) {
      if (const LocalId root = root_local_of(assign->target.get()); root != kInvalidLocalId)
        modified.insert(root);
    }
  });
  for_each_expression(blk, [&](const HirExpr& expr) {
    if (const auto* addr = std::get_if<HirAddrOf>(&expr.kind); addr != nullptr && addr->is_mut) {
      if (const LocalId root = root_local_of(addr->target.get()); root != kInvalidLocalId)
        modified.insert(root);
    } else if (const auto* cl = std::get_if<HirClosure>(&expr.kind)) {
      for (const std::unique_ptr<HirExpr>& cap : cl->captures) {
        if (const LocalId root = root_local_of(cap.get()); root != kInvalidLocalId)
          modified.insert(root);
      }
    }
  });
}

/// @brief Collects every local assigned to, lent as `*mut`, or captured inside @p stmt.
/// @param stmt Statement to scan (may be null).
/// @param modified Output set of modified/escaped locals.
void collect_modified_stmt(const HirStmt* stmt, std::set<LocalId>& modified) {
  if (stmt == nullptr)
    return;
  for_each_stmt_node(stmt, [&](const HirStmt& s) {
    if (const auto* assign = std::get_if<HirAssign>(&s.kind)) {
      if (const LocalId root = root_local_of(assign->target.get()); root != kInvalidLocalId)
        modified.insert(root);
      for_each_expression(assign->value.get(), [&](const HirExpr& expr) {
        if (const auto* addr = std::get_if<HirAddrOf>(&expr.kind);
            addr != nullptr && addr->is_mut) {
          if (const LocalId root = root_local_of(addr->target.get()); root != kInvalidLocalId)
            modified.insert(root);
        }
      });
    } else if (const auto* es = std::get_if<HirExprStmt>(&s.kind)) {
      for_each_expression(es->expr.get(), [&](const HirExpr& expr) {
        if (const auto* addr = std::get_if<HirAddrOf>(&expr.kind);
            addr != nullptr && addr->is_mut) {
          if (const LocalId root = root_local_of(addr->target.get()); root != kInvalidLocalId)
            modified.insert(root);
        } else if (const auto* cl = std::get_if<HirClosure>(&expr.kind)) {
          for (const std::unique_ptr<HirExpr>& cap : cl->captures) {
            if (const LocalId root = root_local_of(cap.get()); root != kInvalidLocalId)
              modified.insert(root);
          }
        }
      });
    }
  });
}

/// @brief Collects locals captured by closures anywhere in @p blk.
/// @param blk Block to scan (may be null).
/// @param captured Output set of captured locals.
void collect_captured_locals(const HirBlock* blk, std::set<LocalId>& captured) {
  for_each_expression(blk, [&](const HirExpr& expr) {
    if (const auto* cl = std::get_if<HirClosure>(&expr.kind)) {
      for (const std::unique_ptr<HirExpr>& cap : cl->captures) {
        if (const LocalId root = root_local_of(cap.get()); root != kInvalidLocalId)
          captured.insert(root);
      }
    }
  });
}

/// @brief Checks whether @p expr is purely composed of literals, constants, pure operators, and
///        local reads, recording every read `LocalId` in @p locals.
/// @param expr Expression to inspect.
/// @param locals Set collecting all read locals.
/// @return `true` when @p expr contains no calls, dereferences, or impure constructs.
bool collect_pure_expr_locals(const HirExpr* expr, std::set<LocalId>& locals) {
  if (expr == nullptr)
    return false;
  const auto all_pure = [&](const std::vector<std::unique_ptr<HirExpr>>& list) {
    return std::ranges::all_of(list, [&](const std::unique_ptr<HirExpr>& e) {
      return collect_pure_expr_locals(e.get(), locals);
    });
  };
  return std::visit(
      [&](const auto& e) -> bool {
        using E = std::decay_t<decltype(e)>;
        if constexpr (std::is_same_v<E, HirIntLit> || std::is_same_v<E, HirFloatLit> ||
                      std::is_same_v<E, HirCharLit> || std::is_same_v<E, HirStringLit> ||
                      std::is_same_v<E, HirBoolLit>) {
          return true;
        } else if constexpr (std::is_same_v<E, HirGlobalRef>) {
          return e.is_const;
        } else if constexpr (std::is_same_v<E, HirLocalRef>) {
          locals.insert(e.local_id);
          return true;
        } else if constexpr (std::is_same_v<E, HirUnary> || std::is_same_v<E, HirCast>) {
          return collect_pure_expr_locals(e.operand.get(), locals);
        } else if constexpr (std::is_same_v<E, HirBinary>) {
          return collect_pure_expr_locals(e.lhs.get(), locals) &&
                 collect_pure_expr_locals(e.rhs.get(), locals);
        } else if constexpr (std::is_same_v<E, HirField>) {
          return !e.auto_deref && collect_pure_expr_locals(e.target.get(), locals);
        } else if constexpr (std::is_same_v<E, HirIndex>) {
          return collect_pure_expr_locals(e.target.get(), locals) &&
                 collect_pure_expr_locals(e.index.get(), locals);
        } else if constexpr (std::is_same_v<E, HirTupleLit> || std::is_same_v<E, HirArrayLit>) {
          return all_pure(e.elements);
        } else if constexpr (std::is_same_v<E, HirStructLit>) {
          return all_pure(e.fields);
        } else if constexpr (std::is_same_v<E, HirEnumLit>) {
          return all_pure(e.payload);
        } else if constexpr (std::is_same_v<E, HirUnionWrap>) {
          return collect_pure_expr_locals(e.value.get(), locals);
        } else {
          return false;
        }
      },
      expr->kind);
}

// ---------------------------------------------------------------------------
// 2. Self-call branch with identical pure arguments (W0010)
// ---------------------------------------------------------------------------

/// @brief Searches pure parameter-guarded branches of @p fn for a synchronous self-call with
///        identical unchanged pure arguments.
class SameArgsFinder {
public:
  /// @brief Pure path status of a statement or block.
  enum class Path : std::uint8_t {
    PureFallthrough, ///< Pure and may continue to the next statement.
    Exited,          ///< Pure and never falls through (`return`/`yield`).
    Impure,          ///< May have side effects or depend on non-parameter state.
  };

  /// @brief Constructs the finder for one function.
  /// @param mod HIR module.
  /// @param fn Function to check (already verified to have pure unchanged parameters).
  /// @param diag Diagnostic sink.
  /// @param reported Deduplication set.
  SameArgsFinder(const HirModule& mod, const HirFunction& fn, diag::DiagnosticEngine& diag,
                 std::set<ReportedKey>& reported)
      : mod_(mod), fn_(fn), diag_(diag), reported_(reported) {
    for (const LocalId id : fn_.params)
      params_.insert(id);
  }

  /// @brief Checks @p blk along deterministic pure paths.
  /// @param blk Block to walk (may be null).
  /// @return Resulting path state.
  Path scan_block(const HirBlock* blk) {
    if (blk == nullptr)
      return Path::PureFallthrough;
    for (const std::unique_ptr<HirStmt>& s : blk->stmts) {
      if (const Path p = scan_stmt(s.get()); p != Path::PureFallthrough)
        return p;
    }
    return Path::PureFallthrough;
  }

private:
  /// @brief Returns whether @p expr reads only @p fn_'s parameters and constants (>= 1 parameter).
  /// @param expr Condition or scrutinee expression.
  /// @return `true` when pure and parameter-dependent.
  bool is_param_guard(const HirExpr* expr) const {
    std::set<LocalId> locals;
    if (!collect_pure_expr_locals(expr, locals) || locals.empty())
      return false;
    return std::ranges::all_of(locals, [this](LocalId id) { return params_.contains(id); });
  }

  /// @brief Checks whether @p call is a synchronous self-call passing every parameter unchanged.
  /// @param call Call node.
  /// @param span Call source span.
  void check_identical_self_call(const HirCall& call, source::SourceSpan span) {
    if (call.is_coro_spawn || call.callee_expr != nullptr || call.callee_name != fn_.name ||
        call.args.size() != fn_.params.size())
      return;
    for (std::size_t i = 0; i < fn_.params.size(); ++i) {
      const auto* ref = std::get_if<HirLocalRef>(&call.args[i]->kind);
      if (ref == nullptr || ref->local_id != fn_.params[i])
        return;
    }
    warn_once(
        diag_, reported_, Code::W0010,
        support::format("'{}' calls itself here with the same arguments, so this branch never ends",
                        written_name(fn_, mod_.types)),
        span, "change an argument so the recursion moves toward a base case");
  }

  /// @brief Scans @p expr along a pure evaluation path.
  /// @param expr Expression to inspect (may be null).
  /// @return Resulting path state.
  Path scan_expr(const HirExpr* expr) {
    if (expr == nullptr)
      return Path::PureFallthrough;
    return std::visit(
        [this, expr](const auto& e) -> Path {
          using E = std::decay_t<decltype(e)>;
          if constexpr (std::is_same_v<E, HirIntLit> || std::is_same_v<E, HirFloatLit> ||
                        std::is_same_v<E, HirCharLit> || std::is_same_v<E, HirStringLit> ||
                        std::is_same_v<E, HirBoolLit> || std::is_same_v<E, HirLocalRef> ||
                        std::is_same_v<E, HirGlobalRef>) {
            return Path::PureFallthrough;
          } else if constexpr (std::is_same_v<E, HirUnary> || std::is_same_v<E, HirCast>) {
            return scan_expr(e.operand.get());
          } else if constexpr (std::is_same_v<E, HirBinary>) {
            if (const Path p = scan_expr(e.lhs.get()); p != Path::PureFallthrough)
              return p;
            if (e.op == ast::BinaryOp::And || e.op == ast::BinaryOp::Or)
              return Path::Impure;
            return scan_expr(e.rhs.get());
          } else if constexpr (std::is_same_v<E, HirCall>) {
            if (const Path p = scan_expr(e.region_override.get()); p != Path::PureFallthrough)
              return p;
            if (const Path p = scan_expr(e.callee_expr.get()); p != Path::PureFallthrough)
              return p;
            for (const std::uint32_t idx : in_order(e.order, e.args.size())) {
              if (const Path p = scan_expr(e.args[idx].get()); p != Path::PureFallthrough)
                return p;
            }
            check_identical_self_call(e, expr->span);
            return Path::Impure;
          } else if constexpr (std::is_same_v<E, HirIf>) {
            bool falls = e.else_block == nullptr;
            for (const HirIfBranch& br : e.branches) {
              if (!is_param_guard(br.condition.get()))
                return Path::Impure;
              const Path p = scan_block(br.body.get());
              if (p == Path::Impure)
                return Path::Impure;
              falls |= p == Path::PureFallthrough;
            }
            if (e.else_block != nullptr) {
              const Path p = scan_block(e.else_block.get());
              if (p == Path::Impure)
                return Path::Impure;
              falls |= p == Path::PureFallthrough;
            }
            return falls ? Path::PureFallthrough : Path::Exited;
          } else if constexpr (std::is_same_v<E, HirMatch>) {
            if (!is_param_guard(e.scrutinee.get()))
              return Path::Impure;
            for (const HirMatchArm& arm : e.arms) {
              std::set<LocalId> lit_locals;
              if (arm.is_type_match || arm.by_interface != kInvalidTypeId ||
                  (arm.literal != nullptr &&
                   (!collect_pure_expr_locals(arm.literal.get(), lit_locals) ||
                    !lit_locals.empty())))
                return Path::Impure;
            }
            bool falls = e.arms.empty();
            for (const HirMatchArm& arm : e.arms) {
              const Path p = scan_block(arm.body.get());
              if (p == Path::Impure)
                return Path::Impure;
              falls |= p == Path::PureFallthrough;
            }
            return falls ? Path::PureFallthrough : Path::Exited;
          } else if constexpr (std::is_same_v<E, HirBlockExpr>) {
            return scan_block(e.body.get());
          } else if constexpr (std::is_same_v<E, HirField>) {
            return !e.auto_deref ? scan_expr(e.target.get()) : Path::Impure;
          } else if constexpr (std::is_same_v<E, HirIndex>) {
            const Path p = scan_expr(e.target.get());
            return p == Path::PureFallthrough ? scan_expr(e.index.get()) : p;
          } else if constexpr (std::is_same_v<E, HirTupleLit> || std::is_same_v<E, HirArrayLit>) {
            return scan_list(e.elements);
          } else if constexpr (std::is_same_v<E, HirStructLit>) {
            for (const std::uint32_t idx : in_order(e.order, e.fields.size())) {
              if (const Path p = scan_expr(e.fields[idx].get()); p != Path::PureFallthrough)
                return p;
            }
            return Path::PureFallthrough;
          } else if constexpr (std::is_same_v<E, HirEnumLit>) {
            return scan_list(e.payload);
          } else if constexpr (std::is_same_v<E, HirUnionWrap>) {
            return scan_expr(e.value.get());
          } else {
            return Path::Impure;
          }
        },
        expr->kind);
  }

  /// @brief Scans a list of expressions sequentially.
  /// @param list Subexpressions.
  /// @return Resulting path state.
  Path scan_list(const std::vector<std::unique_ptr<HirExpr>>& list) {
    for (const std::unique_ptr<HirExpr>& x : list) {
      if (const Path p = scan_expr(x.get()); p != Path::PureFallthrough)
        return p;
    }
    return Path::PureFallthrough;
  }

  /// @brief Scans one statement along a pure path.
  /// @param stmt Statement to inspect (may be null).
  /// @return Resulting path state.
  Path scan_stmt(const HirStmt* stmt) {
    if (stmt == nullptr)
      return Path::PureFallthrough;
    return std::visit(
        [this](const auto& s) -> Path {
          using S = std::decay_t<decltype(s)>;
          if constexpr (std::is_same_v<S, HirLocalInit>) {
            return scan_expr(s.init.get());
          } else if constexpr (std::is_same_v<S, HirReturn> || std::is_same_v<S, HirYield>) {
            const Path p = scan_expr(s.value.get());
            return p == Path::PureFallthrough ? Path::Exited : p;
          } else if constexpr (std::is_same_v<S, HirExprStmt>) {
            return scan_expr(s.expr.get());
          } else if constexpr (std::is_same_v<S, HirBlock>) {
            return scan_block(&s);
          } else {
            return Path::Impure;
          }
        },
        stmt->kind);
  }

  const HirModule& mod_;
  const HirFunction& fn_;
  diag::DiagnosticEngine& diag_;
  std::set<ReportedKey>& reported_;
  std::set<LocalId> params_;
};

/// @brief Checks a single function for pure parameter-guarded self-call branches (`W0010`).
/// @param mod HIR module.
/// @param fn Function to check.
/// @param modified Locals modified, mutably lent, or captured in @p fn.
/// @param diag Diagnostic sink.
/// @param reported Deduplication set.
void check_same_args_recursion(const HirModule& mod, const HirFunction& fn,
                               const std::set<LocalId>& modified, diag::DiagnosticEngine& diag,
                               std::set<ReportedKey>& reported) {
  if (fn.is_closure_lifted || fn.params.empty())
    return;
  for (const LocalId id : fn.params) {
    if (modified.contains(id) || !is_pure_value_type(mod, fn.locals[id].type))
      return;
  }
  SameArgsFinder(mod, fn, diag, reported).scan_block(fn.body.get());
}

// ---------------------------------------------------------------------------
// 3. Condition loop whose variables cannot change and that cannot exit (W0011)
// ---------------------------------------------------------------------------

/// @brief Checks whether a loop body or post step contains any construct that can exit the loop.
class LoopExitFinder {
public:
  /// @brief Constructs the finder for @p loop.
  /// @param mod HIR module.
  /// @param loop Loop being checked.
  LoopExitFinder(const HirModule& mod, const HirFor& loop) : mod_(mod), loop_label_(loop.label) {}

  /// @brief Checks whether @p blk can exit the target loop.
  /// @param blk Block to scan (may be null).
  /// @return `true` when any exit exists.
  bool scan_block(const HirBlock* blk) {
    if (blk == nullptr)
      return false;
    const bool added = !blk->label.empty() && inner_block_labels_.insert(blk->label).second;
    const bool exited = std::ranges::any_of(
        blk->stmts, [this](const std::unique_ptr<HirStmt>& s) { return scan_stmt(s.get()); });
    if (added)
      inner_block_labels_.erase(blk->label);
    return exited;
  }

  /// @brief Checks whether @p stmt can exit the target loop.
  /// @param stmt Statement to scan (may be null).
  /// @return `true` when any exit exists.
  bool scan_stmt(const HirStmt* stmt) {
    if (stmt == nullptr)
      return false;
    return std::visit(
        [this](const auto& s) -> bool {
          using S = std::decay_t<decltype(s)>;
          if constexpr (std::is_same_v<S, HirReturn>) {
            return true;
          } else if constexpr (std::is_same_v<S, HirBreak>) {
            return s.label.empty() ? loop_depth_ == 0 : !inner_loop_labels_.contains(s.label);
          } else if constexpr (std::is_same_v<S, HirContinue>) {
            return !s.label.empty() && s.label != loop_label_ &&
                   !inner_loop_labels_.contains(s.label);
          } else if constexpr (std::is_same_v<S, HirYield>) {
            return s.label.empty() ? yield_depth_ == 0 : !inner_block_labels_.contains(s.label);
          } else if constexpr (std::is_same_v<S, HirLocalInit>) {
            return scan_expr(s.init.get());
          } else if constexpr (std::is_same_v<S, HirAssign>) {
            return scan_expr(s.target.get()) || scan_expr(s.value.get());
          } else if constexpr (std::is_same_v<S, HirChanSend>) {
            return scan_expr(s.channel.get()) || scan_expr(s.value.get());
          } else if constexpr (std::is_same_v<S, HirFor>) {
            if (scan_stmt(s.init.get()) || scan_expr(s.condition.get()) ||
                scan_expr(s.iterable.get()) || scan_expr(s.range_end.get()) ||
                scan_expr(s.range_step.get()))
              return true;
            ++loop_depth_;
            const bool added = !s.label.empty() && inner_loop_labels_.insert(s.label).second;
            const bool exited = scan_block(s.body.get()) || scan_stmt(s.post.get()) ||
                                scan_block(s.then_block.get()) || scan_block(s.finally_block.get());
            if (added)
              inner_loop_labels_.erase(s.label);
            --loop_depth_;
            return exited;
          } else if constexpr (std::is_same_v<S, HirExprStmt>) {
            return scan_expr(s.expr.get());
          } else if constexpr (std::is_same_v<S, HirBlock>) {
            return scan_block(&s);
          } else {
            return false;
          }
        },
        stmt->kind);
  }

private:
  /// @brief Checks whether @p expr can exit the target loop.
  /// @param expr Expression to scan (may be null).
  /// @return `true` when any exit or diverging call exists.
  bool scan_expr(const HirExpr* expr) {
    if (expr == nullptr)
      return false;
    if (expr->type == mod_.types.never_ty() || std::holds_alternative<HirTry>(expr->kind))
      return true;
    if (const auto* call = std::get_if<HirCall>(&expr->kind);
        call != nullptr && !call->is_coro_spawn && is_abort_callee(call->callee_name))
      return true;

    std::string label;
    bool enters_yield = false;
    if (const auto* i = std::get_if<HirIf>(&expr->kind)) {
      label = i->label;
      enters_yield = true;
    } else if (const auto* m = std::get_if<HirMatch>(&expr->kind)) {
      if (scan_expr(m->scrutinee.get()))
        return true;
      label = m->label;
      enters_yield = true;
    } else if (const auto* b = std::get_if<HirBlockExpr>(&expr->kind)) {
      label = b->label;
      enters_yield = true;
    } else if (const auto* r = std::get_if<HirRegionExpr>(&expr->kind)) {
      if (scan_expr(r->cap.get()) || scan_expr(r->from.get()))
        return true;
      label = r->label;
      enters_yield = true;
    }

    if (enters_yield)
      ++yield_depth_;
    const bool added = !label.empty() && inner_block_labels_.insert(label).second;
    bool exited = false;
    visit_expr_children(
        *expr,
        [&](const HirExpr* child) {
          if (!exited)
            exited = scan_expr(child);
        },
        [&](const HirBlock* child) {
          if (!exited)
            exited = scan_block(child);
        });
    if (added)
      inner_block_labels_.erase(label);
    if (enters_yield)
      --yield_depth_;
    return exited;
  }

  const HirModule& mod_;
  std::string_view loop_label_;
  int loop_depth_ = 0;
  int yield_depth_ = 0;
  std::set<std::string> inner_loop_labels_;
  std::set<std::string> inner_block_labels_;
};

/// @brief Checks every condition and three-clause loop inside @p fn for `W0011`.
/// @param mod HIR module.
/// @param fn Function to check.
/// @param diag Diagnostic sink.
/// @param reported Deduplication set.
void check_endless_loops(const HirModule& mod, const HirFunction& fn, diag::DiagnosticEngine& diag,
                         std::set<ReportedKey>& reported) {
  std::set<LocalId> fn_captured;
  collect_captured_locals(fn.body.get(), fn_captured);

  for_each_stmt(fn.body.get(), [&](const HirStmt& stmt) {
    const auto* f = std::get_if<HirFor>(&stmt.kind);
    if (f == nullptr ||
        (f->mode != HirFor::Mode::Condition && f->mode != HirFor::Mode::ThreeClause) ||
        f->condition == nullptr)
      return;

    std::set<LocalId> cond_locals;
    if (!collect_pure_expr_locals(f->condition.get(), cond_locals) || cond_locals.empty())
      return;

    std::set<LocalId> loop_modified;
    collect_modified_block(f->body.get(), loop_modified);
    collect_modified_stmt(f->post.get(), loop_modified);
    collect_modified_block(f->finally_block.get(), loop_modified);

    const bool all_unchanged_pure = std::ranges::all_of(cond_locals, [&](LocalId id) {
      return id < fn.locals.size() && !loop_modified.contains(id) && !fn_captured.contains(id) &&
             is_pure_value_type(mod, fn.locals[id].type);
    });
    if (!all_unchanged_pure)
      return;

    LoopExitFinder exits(mod, *f);
    if (!exits.scan_block(f->body.get()) && !exits.scan_stmt(f->post.get())) {
      warn_once(diag, reported, Code::W0011,
                "nothing in this loop can change its condition or leave it", f->condition->span,
                "update a variable in the condition, add a 'break', or write 'for { ... }' if an "
                "endless loop is intended");
    }
  });
}

} // namespace

bool has_break_targeting_loop(const HirFor& loop) {
  return block_breaks_to(loop.body.get(), loop.label, 0) ||
         block_breaks_to(loop.finally_block.get(), loop.label, 0);
}

void check_endless(const HirModule& mod, diag::DiagnosticEngine& diag, bool check_recursion) {
  std::set<ReportedKey> reported;
  std::set<std::string> warned_recursion;
  if (check_recursion)
    warned_recursion = check_unconditional_recursion(mod, diag, reported);

  for (const HirFunction& fn : mod.functions) {
    if (!fn.module.empty() || fn.body == nullptr || fn.is_extern || fn.is_cached_foreign)
      continue;
    if (check_recursion && !warned_recursion.contains(fn.name)) {
      std::set<LocalId> modified;
      collect_modified_block(fn.body.get(), modified);
      check_same_args_recursion(mod, fn, modified, diag, reported);
    }
    // Generic templates are already checked with their `TypeParamType`s intact during
    // `check_generics`; checking monomorphized instances would false-positive when `T` happens to
    // be instantiated with a pure value type.
    if (!check_recursion || !fn.is_instance)
      check_endless_loops(mod, fn, diag, reported);
  }
}

} // namespace slang::sema
