/// @file
/// @brief Reference checks of places: variables, fields, elements, and what pointers lead to.

#include "borrow_pass.hpp"

#include "slang/hir/drop_info.hpp"
#include "slang/hir/expressions.hpp"
#include "slang/support/format.hpp"

#include <array>
#include <optional>
#include <utility>
#include <variant>

namespace slang::sema {

using namespace slang::hir;

Loans BorrowPass::eval_kind(const HirExpr& expr, const HirLocalRef& ref) {
  const LocalId id = ref.local_id;
  if (id >= flow_.loans.size())
    return {};
  if (holds_ref_local(id))
    check_use(flow_.loans[id], support::format("'{}'", ref.name), expr.span);
  check_named_place(id, expr.span);
  if (ref.is_move) {
    write_local(id, expr.span);
    // A task goes on using its references, but from its new place, and so does a destructor.
    if (id < fn_->locals.size() && (has_task_[id] != 0 || fn_->locals[id].needs_drop))
      return std::exchange(flow_.loans[id], {});
  } else {
    read_local(id, expr.span);
  }
  return flow_.loans[id];
}

Loans BorrowPass::eval_kind(const HirExpr& expr, const HirIndex& e) {
  if (e.target != nullptr && (is_borrowed_value(*e.target) || !is_array(e.target->type)))
    return read_place(expr);
  Loans target = eval(e.target.get());
  (void)eval_beside(target, e.target.get(), e.index.get());
  return target;
}

Loans BorrowPass::eval_kind(const HirExpr& expr, const HirField& e) {
  if (e.target != nullptr && (e.auto_deref || is_borrowed_value(*e.target)))
    return read_place(expr);
  return eval(e.target.get());
}

Loans BorrowPass::eval_kind(const HirExpr& expr, const HirDeref&) {
  return read_place(expr);
}

Loans BorrowPass::read_place(const HirExpr& expr) {
  const Place place = eval_place(expr, false);
  check_tasks(place.behind, expr.span);
  return place_value(place);
}

void BorrowPass::check_tasks(const Loans& loans, source::SourceSpan span) {
  for (const Loan& l : loans)
    end_loans({.kind = l.kind,
               .id = l.id,
               .path = l.path,
               .write = false,
               .why = Ended::Used,
               .span = span,
               .only_deep = l.deep,
               .only_in_tasks = true});
}

Loans BorrowPass::eval_kind(const HirExpr& expr, const HirSlice& e) {
  Loans out;
  if (e.target != nullptr && is_array(e.target->type))
    out = place_loans(*e.target, target_of(expr.type).is_mut);
  else
    out = eval(e.target.get());
  (void)eval_beside(out, e.target.get(), e.start.get());
  (void)eval_beside(out, e.target.get(), e.end.get());
  return out;
}

Loans BorrowPass::eval_kind(const HirExpr&, const HirAddrOf& e) {
  if (e.target == nullptr)
    return {};
  return place_loans(*e.target, e.is_mut);
}

void BorrowPass::bind_in_place(LocalId id, const std::optional<Loans>& place, const Loans& value) {
  if (id >= is_alias_.size())
    return;
  const HirLocal& local = fn_->locals[id];
  const bool stays = place.has_value() && (local.names_place || type_needs_drop(mod_, local.type));
  is_alias_[id] = stays ? 1 : 0;
  flow_.loans[place_slot(id)] = stays ? *place : Loans{};
  flow_.loans[id] = holds_ref_local(id) ? value : Loans{};
}

void BorrowPass::check_named_place(LocalId id, source::SourceSpan span) {
  if (is_alias_[id] != 0)
    check_use(flow_.loans[place_slot(id)], support::format("'{}'", fn_->locals[id].name), span);
}

Place BorrowPass::eval_place(const HirExpr& expr, bool write) {
  Place place = find_place(expr, write);
  // Only this part of the variable is used: what refers to the fields beside it stays.
  if (place.local.has_value())
    end_loans({.id = *place.local,
               .path = place.path,
               .write = write,
               .why = write ? Ended::Changed : Ended::Used,
               .span = expr.span});
  return place;
}

Place BorrowPass::find_place(const HirExpr& expr, bool write) {
  // What is moved out is a temporary, and the variable has ended.
  if (const auto* lref = std::get_if<HirLocalRef>(&expr.kind); lref != nullptr && !lref->is_move) {
    const LocalId id = lref->local_id;
    if (id >= flow_.loans.size())
      return {};
    if (holds_ref_local(id))
      check_use(flow_.loans[id], support::format("'{}'", lref->name), expr.span);
    check_named_place(id, expr.span);
    if (is_alias_[id] != 0) {
      const auto slot = static_cast<LocalId>(place_slot(id));
      Loans place = flow_.loans[slot];
      if (write) {
        for (const Loan& l : place)
          end_loans({.kind = l.kind,
                     .id = l.id,
                     .path = l.path,
                     .span = expr.span,
                     .keep = std::array{slot},
                     .only_deep = l.deep});
      }
      return behind(std::move(place));
    }
    return Place{.local = id, .behind = {}, .is_temp = false, .temp = {}};
  }
  if (const auto* field = std::get_if<HirField>(&expr.kind);
      field != nullptr && field->target != nullptr) {
    Place place =
        field->auto_deref ? behind(eval(field->target.get())) : find_place(*field->target, write);
    place.enter([&](FieldPath& p) { p.enter_field(field->field_index); });
    return place;
  }
  if (const auto* index = std::get_if<HirIndex>(&expr.kind);
      index != nullptr && index->target != nullptr) {
    Place place = is_array(index->target->type) ? find_place(*index->target, write)
                                                : behind(eval(index->target.get()));
    (void)eval_beside(place.behind, index->target.get(), index->index.get());
    place.enter_somewhere();
    return place;
  }
  if (const auto* deref = std::get_if<HirDeref>(&expr.kind))
    return behind(eval(deref->target.get()));
  // Constants live as long as the program.
  if (std::holds_alternative<HirGlobalRef>(expr.kind) ||
      std::holds_alternative<HirStringLit>(expr.kind))
    return behind({});
  const bool is_kept = &expr == block_lived_;
  const LocalId keeper = kept_for_;
  Loans held = eval(&expr);
  const Loan made = new_temp(expr.type, std::move(held));
  if (is_kept)
    flow_.kept_temps[keeper] = made.id;
  return Place{.local = std::nullopt, .behind = {}, .is_temp = true, .temp = {made}};
}

Loans BorrowPass::place_value(const Place& place) const {
  if (place.local.has_value()) {
    Loans held = flow_.loans[*place.local];
    // What a field of a parameter refers to is known by the field.
    for (Loan& l : held) {
      if (l.kind == OriginKind::Outside && l.id == *place.local && !l.deep)
        l.path = place.path;
    }
    return held;
  }
  if (place.is_temp)
    return through(place.temp);
  return through(place.behind);
}

Loans BorrowPass::place_as_loans(const Place& place) {
  if (place.local.has_value()) {
    Loan loan = new_loan(OriginKind::Local, *place.local, false);
    loan.path = place.path;
    return {loan};
  }
  if (place.is_temp)
    return place.temp;
  return place.behind;
}

Place BorrowPass::behind(Loans ptr) {
  return Place{.local = std::nullopt, .behind = std::move(ptr), .is_temp = false, .temp = {}};
}

Loans BorrowPass::place_loans(const HirExpr& expr, bool is_mut) {
  const Place place = eval_place(expr, is_mut);
  Loans loans = place_as_loans(place);
  if (place.local.has_value()) {
    loans.front().is_mut = is_mut;
  } else if (!is_mut) {
    check_tasks(loans, expr.span);
    for (Loan& l : loans)
      l.is_mut = false;
  } else if (!place.is_temp) {
    end_lent(expr, loans);
  }
  return loans;
}

void BorrowPass::end_lent(const HirExpr& expr, const Loans& loans) {
  const HirExpr* pointer = pointer_to(expr);
  if (pointer == nullptr)
    return; // A name for a place; eval_place() did it.
  const std::vector<LocalId> keep = ways_to_change(*pointer, loans);
  const bool reaches_on = may_change(expr.type);
  for (const Loan& l : loans) {
    if (l.is_mut && l.is_place())
      end_loans({.kind = l.kind,
                 .id = l.id,
                 .path = l.path,
                 .span = expr.span,
                 .keep = keep,
                 .only_deep = l.deep,
                 .only_direct = !l.deep && !reaches_on});
  }
}

} // namespace slang::sema
