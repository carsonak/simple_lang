/// @file
/// @brief Reference checks of expressions.

#include "borrow_pass.hpp"

#include "slang/ast/operators.hpp"
#include "slang/hir/drop_info.hpp"
#include "slang/hir/expressions.hpp"
#include "slang/support/format.hpp"

#include <cstddef>
#include <memory>
#include <optional>
#include <utility>
#include <variant>
#include <vector>

namespace slang::sema {

using namespace slang::hir;

Loans BorrowPass::eval(const HirExpr* expr) {
  if (expr == nullptr || !flow_.reachable)
    return {};
  Loans out = std::visit([&](const auto& e) { return eval_kind(*expr, e); }, expr->kind);
  if (!holds_reference(expr->type)) {
    out.clear();
  } else if (const Power power = power_of(expr->type); !power.may_change && !power.has_task) {
    for (Loan& l : out)
      l.is_mut = false;
  }
  // Read where it lies, so nothing has looked at what it refers to.
  if (std::holds_alternative<HirDeref>(expr->kind) ||
      std::holds_alternative<HirIndex>(expr->kind) || std::holds_alternative<HirField>(expr->kind))
    check_use(out, "this value", expr->span);
  return out;
}

Loans BorrowPass::eval_kind(const HirExpr& expr, const HirUnary& u) {
  Loans v = eval(u.operand.get());
  const auto* lref = u.operand != nullptr ? std::get_if<HirLocalRef>(&u.operand->kind) : nullptr;
  if (u.op == ast::UnaryOp::Move && lref != nullptr)
    write_local(lref->local_id, expr.span);
  // A finished task no longer uses what it was given.
  if (u.op == ast::UnaryOp::Wait && lref != nullptr && lref->local_id < flow_.loans.size()) {
    flow_.loans[lref->local_id].clear();
  }
  if (u.op == ast::UnaryOp::ChanRecv)
    return {};
  return v;
}

Loans BorrowPass::eval_kind(const HirExpr&, const HirBinary& b) {
  Loans left = eval(b.lhs.get());
  if (b.op != ast::BinaryOp::And && b.op != ast::BinaryOp::Or) {
    eval_beside(left, b.lhs.get(), b.rhs.get());
    return {};
  }
  const Flow skipped = flow_;
  (void)eval(b.rhs.get());
  flow_.merge(skipped);
  return {};
}

Loans BorrowPass::eval_kind(const HirExpr& expr, const HirCast& c) {
  Loans out = eval(c.operand.get());
  const auto* wanted = std::get_if<FunctionType>(&mod_.types.get(expr.type).kind);
  if (wanted != nullptr && wanted->is_sendable && c.operand->type != expr.type)
    check_captures(*c.operand, out);
  return out;
}

Loans BorrowPass::eval_kind(const HirExpr& expr, const HirTry& e) {
  Loans v = eval(e.target.get());
  if (fn_ != nullptr && holds_reference(fn_->ret_type))
    check_escape(v, expr.span, "the error returned by '?'");
  leave_function(v, "the error returned by '?'", expr.span);
  return v;
}

Loans BorrowPass::eval_beside(Loans& first, const HirExpr* made, const HirExpr* next) {
  pending_.push_back(&first);
  Loans out = eval(next);
  pending_.pop_back();
  if (made != nullptr)
    check_use(first, "this value", made->span);
  return out;
}

Loans BorrowPass::eval_kind(const HirExpr&, const HirStructLit& e) {
  return eval_together(e.fields, e.order);
}

Loans BorrowPass::eval_kind(const HirExpr&, const HirEnumLit& e) {
  return eval_together(e.payload);
}

Loans BorrowPass::eval_kind(const HirExpr&, const HirArrayLit& e) {
  return eval_together(e.elements);
}

Loans BorrowPass::eval_kind(const HirExpr&, const HirTupleLit& e) {
  return eval_together(e.elements);
}

Loans BorrowPass::eval_kind(const HirExpr&, const HirFormatExpr& e) {
  for (const auto& part : e.parts)
    (void)eval(part.expr.get());
  return {};
}

Loans BorrowPass::eval_kind(const HirExpr& expr, const HirClosure& e) {
  std::vector<PassedValue> captured(e.captures.size());
  for (std::size_t i = 0; i < captured.size(); ++i) {
    const HirExpr* capture = e.captures[i].get();
    pending_.push_back(&captured[i].loans);
    captured[i] = {.expr = capture, .type = capture->type, .loans = eval(capture)};
  }
  pending_.resize(pending_.size() - captured.size());
  for (PassedValue& c : captured)
    check_use(c.loans, "this capture", c.expr->span);

  // Its body may store one captured reference behind another.
  check_call_conflicts(captured, expr.span);
  const auto hidden = hidden_.find(e.lifted_fn_name);
  const Loans inside = hidden != hidden_.end() ? in_open_region(hidden->second) : Loans{};
  store_passed(captured, inside, false);
  Loans out;
  for (const PassedValue& c : captured) {
    add_loans(out, c.loans);
    remember_hidden(c.type, out);
  }
  add_loans(out, inside);
  return out;
}

void BorrowPass::eval_condition(const HirExpr* condition) {
  if (condition == nullptr)
    return;
  const std::uint32_t temps = next_temp_;
  (void)eval(condition);
  if (flow_.reachable)
    end_temps(temps, condition->span);
}

Loans BorrowPass::eval_kind(const HirExpr& expr, const HirIf& e) {
  push_frame(e.label);
  Flow done;
  Loans out;
  for (const auto& br : e.branches) {
    eval_condition(br.condition.get());
    const Flow otherwise = flow_;
    visit_block(br.body.get());
    done.merge(flow_);
    flow_ = otherwise;
  }
  visit_block(e.else_block.get());
  flow_.merge(done);
  add_loans(out, pop_frame(expr.span));
  return out;
}

Loans BorrowPass::eval_kind(const HirExpr& expr, const HirMatch& e) {
  // A matched place is not copied: the bindings name its payload.
  Loans payload;
  std::optional<Loans> place;
  if (e.scrutinee != nullptr && is_borrowed_value(*e.scrutinee)) {
    Place matched = eval_place(*e.scrutinee, false);
    place = place_as_loans(matched);
    matched.enter_somewhere();
    check_tasks(matched.behind, e.scrutinee->span);
    payload = place_value(matched);
  } else {
    payload = eval(e.scrutinee.get());
  }
  push_frame(e.label);
  const Flow entry = flow_;
  Flow done;
  for (const auto& arm : e.arms) {
    flow_ = entry;
    const std::size_t mark = declared_.size();
    for (std::size_t i = 0; i < arm.bound_locals.size(); ++i) {
      const LocalId id = arm.bound_locals[i];
      if (id >= flow_.loans.size())
        continue;
      declare(id);
      auto part = place;
      if (part.has_value()) {
        // The values of a variant lie beside each other, like the fields of a struct.
        for (Loan& l : *part) {
          if (i < arm.bound_payload_indices.size())
            l.path.enter_field(arm.bound_payload_indices[i]);
          else
            l.path.enter_somewhere();
        }
      }
      bind_in_place(id, part, payload);
    }
    visit_block(arm.body.get());
    if (flow_.reachable)
      end_scope(mark, expr.span);
    declared_.resize(mark);
    done.merge(flow_);
  }
  flow_ = std::move(done);
  return pop_frame(expr.span);
}

Loans BorrowPass::eval_kind(const HirExpr& expr, const HirSelect& e) {
  for (const auto& arm : e.arms) {
    (void)eval(arm.chan.get());
    const Loans sent = eval(arm.send_val.get());
    check_sent(arm.send_val.get(), sent);
  }
  push_frame({});
  const Flow entry = flow_;
  Flow done;
  for (const auto& arm : e.arms) {
    flow_ = entry;
    visit_block(arm.body.get());
    done.merge(flow_);
  }
  flow_ = std::move(done);
  return pop_frame(expr.span);
}

Loans BorrowPass::eval_kind(const HirExpr&, const HirBoxAny& e) {
  Loans out = eval(e.value.get());
  if (e.value != nullptr)
    remember_hidden(e.value->type, out);
  return out;
}

Loans BorrowPass::eval_kind(const HirExpr& expr, const HirInterfaceValue& e) {
  Loans out = eval(e.value.get());
  const auto& iface =
      mod_.interfaces[std::get<InterfaceType>(mod_.types.get(e.interface).kind).iface_id];
  if (iface.is_sendable)
    check_one_coroutine(e.source_type, out, expr.span);
  check_kept_arguments(expr, e, iface);
  return out;
}

Loans BorrowPass::eval_kind(const HirExpr&, const HirUnionWrap& e) {
  return eval(e.value.get());
}

Loans BorrowPass::eval_kind(const HirExpr& expr, const HirBlockExpr& e) {
  push_frame(e.label);
  visit_block(e.body.get());
  return pop_frame(expr.span);
}

Loans BorrowPass::eval_kind(const HirExpr& expr, const HirRegionExpr& e) {
  (void)eval(e.cap.get());
  Loans pool = eval(e.from.get());
  push_frame(e.label);

  // A block without a name has a number after the locals and their places.
  const bool is_named = e.region_local.has_value();
  const LocalId r = is_named ? *e.region_local : unnamed_regions_.at(&e);
  declare(r);
  is_region_[r] = 1;
  open_regions_.push_back(r);
  if (is_named) {
    // `r` points at this block's region, and at the pool it borrows.
    Loans own = std::move(pool);
    add_loan(own, new_loan(OriginKind::Region, r, false));
    flow_.loans[r] = std::move(own);
  }
  visit_block(e.body.get());
  open_regions_.pop_back();
  return pop_frame(expr.span);
}

} // namespace slang::sema
