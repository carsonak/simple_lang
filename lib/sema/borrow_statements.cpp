/// @file
/// @brief Reference checks of statements and loops.

#include "borrow_pass.hpp"

#include "slang/ast/operators.hpp"
#include "slang/ast/types.hpp"
#include "slang/diag/codes.hpp"
#include "slang/hir/drop_info.hpp"
#include "slang/hir/expressions.hpp"
#include "slang/hir/items.hpp"
#include "slang/support/format.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <set>
#include <string>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

namespace slang::sema {

using namespace slang::hir;

void BorrowPass::visit_block(const HirBlock* blk) {
  if (blk == nullptr)
    return;
  const std::size_t mark = declared_.size();
  for (const auto& stmt : blk->stmts) {
    if (stmt != nullptr)
      visit_stmt(*stmt);
  }
  if (blk->is_scope) {
    if (flow_.reachable)
      end_scope(mark, blk->span);
    declared_.resize(mark);
  }
}

void BorrowPass::visit_stmt(const HirStmt& stmt) {
  // Nothing is known about the variables where no path gets to, such as after an endless loop.
  if (!flow_.reachable)
    return;
  const std::uint32_t temps = next_temp_;
  std::visit([this](const auto& s) { visit_stmt_kind(s); }, stmt.kind);
  if (flow_.reachable)
    end_temps(temps, stmt_span(stmt));
}

source::SourceSpan BorrowPass::stmt_span(const HirStmt& stmt) {
  return std::visit(
      [](const auto& s) -> source::SourceSpan {
        using T = std::decay_t<decltype(s)>;
        if constexpr (std::is_same_v<T, HirLocalInit>)
          return s.init != nullptr ? s.init->span : source::SourceSpan{};
        else if constexpr (std::is_same_v<T, HirAssign>)
          return s.target != nullptr ? s.target->span : source::SourceSpan{};
        else if constexpr (std::is_same_v<T, HirExprStmt>)
          return s.expr != nullptr ? s.expr->span : source::SourceSpan{};
        else if constexpr (std::is_same_v<T, HirBlock>)
          return s.span;
        else
          return source::SourceSpan{};
      },
      stmt.kind);
}

void BorrowPass::visit_stmt_kind(const HirLocalInit& s) {
  // `var p = make().&;` keeps what `p` points at for as long as `p`, as the generated code does.
  const HirExpr* const outer = std::exchange(block_lived_, nullptr);
  const auto* pointer = s.init != nullptr ? std::get_if<HirAddrOf>(&s.init->kind) : nullptr;
  const auto* slice = s.init != nullptr ? std::get_if<HirSlice>(&s.init->kind) : nullptr;
  if (pointer != nullptr)
    block_lived_ = pointer->target.get();
  else if (slice != nullptr)
    block_lived_ = slice->target.get();
  flow_.kept_temps.erase(s.local_id);
  kept_for_ = s.local_id;
  Loans value = eval(s.init.get());
  block_lived_ = outer;
  if (s.local_id >= flow_.loans.size())
    return;
  const source::SourceSpan span = s.init != nullptr ? s.init->span : source::SourceSpan{};
  // A new variable: references into a previous one (a loop) end.
  end_loans({.id = s.local_id, .why = Ended::Gone, .span = span});
  // Where the parts get their names at once, each has a loan of its own.
  const auto* field = s.init != nullptr ? std::get_if<HirField>(&s.init->kind) : nullptr;
  const auto* source = field != nullptr ? std::get_if<HirLocalRef>(&field->target->kind) : nullptr;
  if (source != nullptr && split_slices_.contains(source->local_id)) {
    for (Loan& l : value)
      l.path.enter_half(field->field_index == 1);
  }
  const auto* call = s.init != nullptr ? std::get_if<HirCall>(&s.init->kind) : nullptr;
  if (call != nullptr && call->callee_name == "$slang_split_at" &&
      fn_->locals[s.local_id].gives_parts)
    split_slices_.insert(s.local_id);
  flow_.loans[s.local_id] = holds_ref_local(s.local_id) ? std::move(value) : Loans{};
  declare(s.local_id);
}

void BorrowPass::visit_stmt_kind(const HirAssign& s) {
  if (s.target == nullptr)
    return;
  Loans value = eval(s.value.get());
  const HirExpr& target = *s.target;
  if (const auto* lref = std::get_if<HirLocalRef>(&target.kind)) {
    const LocalId id = lref->local_id;
    if (id >= flow_.loans.size())
      return;
    if (s.op == ast::AssignOp::Assign)
      check_destroyed(id, target.span);
    write_local(id, target.span);
    if (s.op == ast::AssignOp::Assign)
      flow_.loans[id] = holds_ref_local(id) ? std::move(value) : Loans{};
    return;
  }

  // A field or element: the place keeps its other references too.
  pending_.push_back(&value);
  const Place place = eval_place(target, true);
  pending_.pop_back();
  end_replaced(target, place.behind, value);
  check_use(value, "the stored value", target.span);
  if (!holds_reference(target.type))
    return;
  store_into(place, value, target.span);
}

void BorrowPass::visit_stmt_kind(const HirChanSend& s) {
  (void)eval(s.channel.get());
  const Loans value = eval(s.value.get());
  check_sent(s.value.get(), value);
}

void BorrowPass::check_sent(const HirExpr* value, const Loans& loans) {
  if (value == nullptr)
    return;
  check_sendable(loans, value->span, "a value sent on a channel");
  check_one_coroutine(value->type, loans, value->span);
}

void BorrowPass::check_one_coroutine(TypeId type, const Loans& loans, source::SourceSpan span) {
  std::set<TypeId> seen;
  std::string name = single_coroutine_type(type, seen);
  RefTypes refs;
  collect_ref_types(type, refs);
  // What a task itself has was checked where it was started; its result counts.
  add_results_of_tasks(refs);
  const bool may_hide_values = refs.has_untyped || refs.has_param || hides_captures(refs);
  for (const Loan& l : loans) {
    if (!name.empty())
      break;
    if (l.kind == OriginKind::OneCoroutine) {
      name = mod_.types.to_string(l.id);
    } else if (l.kind == OriginKind::Outside && may_hide_values) {
      report(Code::S0043,
             support::format("{} may hold a value that belongs to one "
                             "coroutine",
                             target_name(l)),
             span,
             hides_captures(refs)
                 ? "mark the type of the function '@[coroutines(any)] fun(...)'; what it captured "
                   "is then checked where it is passed in"
                 : "the type does not tell what the value holds; make it where the coroutine "
                   "starts");
      return;
    }
  }
  if (!name.empty()) {
    const bool is_interface = std::ranges::any_of(mod_.interfaces, [&](const HirInterface& i) {
      return i.name == name.substr(0, name.find('!'));
    });
    report(Code::S0043,
           support::format("'{}' belongs to one coroutine and cannot reach "
                           "another",
                           name),
           span,
           is_interface ? "the interface says nothing about coroutines; mark it "
                          "'@[coroutines(any)]' if every type that becomes one may "
                          "go to another"
                        : "share a Mutex or atomics through a sync.Arc instead");
  }
}

void BorrowPass::check_captures(const HirExpr& function, const Loans& loans) {
  const auto why_not = [&]() -> std::string {
    if (const auto* closure = std::get_if<HirClosure>(&function.kind)) {
      for (const auto& captured : closure->captures) {
        std::set<TypeId> seen;
        const auto* local = std::get_if<HirLocalRef>(&captured->kind);
        const std::string name = single_coroutine_type(captured->type, seen);
        if (local != nullptr && !name.empty())
          return support::format("captures '{}', and '{}' belongs to one coroutine", local->name,
                                 name);
      }
    }
    for (const Loan& l : loans) {
      if (l.kind == OriginKind::OneCoroutine)
        return support::format("captured '{}', which belongs to one coroutine",
                               mod_.types.to_string(l.id));
      if (l.kind == OriginKind::Region)
        return "captured something in the memory of a region, which belongs to one coroutine";
      if (l.is_place() && l.is_mut)
        return support::format("can change {}", target_name(l));
    }
    return {};
  }();
  if (!why_not.empty())
    report(Code::S0043,
           support::format("several coroutines may call this function, but it {}", why_not),
           function.span,
           "capture owned values or a '*T'; to share a value that changes, capture a "
           "sync.Arc![sync.Mutex![T]]");
}

void BorrowPass::report_lent_region(source::SourceSpan span) {
  report(Code::S0043, "a region belongs to the coroutine that opened it", span,
         "open a 'region' block inside of the task; what it returns is copied out of there");
}

void BorrowPass::check_region_stays(const PassedValue& value) {
  const auto levels = levels_of(value.type, value.loans);
  for (const Level& level : levels) {
    if (std::ranges::any_of(level.refs.types, [this](TypeId ref) {
          return target_of(ref).type == mod_.types.region_ty();
        })) {
      report_lent_region(value.expr->span);
      return;
    }
  }

  // Code generation takes what the task is lent out of the region, as far as types show it, and
  // looks into a closure that is written where the task starts.
  const auto* closure = std::get_if<HirClosure>(&value.expr->kind);
  if (closure != nullptr && std::ranges::none_of(closure->captures, [this](const auto& captured) {
        return value_hides_parts(captured->type);
      }))
    return;
  const bool hides = std::ranges::any_of(levels, [this](const Level& level) {
    return level.refs.has_untyped || !level.refs.functions.empty() ||
           std::ranges::any_of(level.refs.types,
                               [this](TypeId ref) { return type_lends_owners(mod_, ref); });
  });
  if (!hides || (type_lends_owners(mod_, value.type) && !value_hides_parts(value.type)))
    return;
  for (const Loan& l : value.loans) {
    const bool is_region = l.kind == OriginKind::Region;
    const bool may_grow = l.is_mut && l.kind == OriginKind::Local && l.id < fn_->locals.size() &&
                          type_needs_relocate(mod_, fn_->locals[l.id].type);
    if (!is_region && !may_grow)
      continue;
    report(
        Code::S0043,
        support::format("the task could take memory from the region of {}, which belongs to this "
                        "coroutine",
                        target_name(l)),
        value.expr->span,
        "the type does not show what the value leads to; write the closure where the task "
        "starts, or pass the container itself");
    return;
  }
}

bool BorrowPass::value_hides_parts(TypeId type) const {
  std::vector<TypeId> open{type};
  std::set<TypeId> seen;
  while (!open.empty()) {
    const TypeId next = open.back();
    open.pop_back();
    if (!seen.insert(next).second)
      continue;
    for (const TypeId part : parts_by_value(mod_, next)) {
      const auto& kind = mod_.types.get(part).kind;
      if (std::holds_alternative<FunctionType>(kind) || std::holds_alternative<AnyType>(kind))
        return true;
      if (const auto* container = std::get_if<StructType>(&kind);
          container != nullptr &&
          std::ranges::any_of(mod_.structs[container->struct_id].type_args,
                              [this](TypeId arg) { return type_lends_owners(mod_, arg); }))
        return true;
      if (const auto* pointer = std::get_if<PointerType>(&kind))
        open.push_back(pointer->pointee);
      else if (const auto* slice = std::get_if<SliceType>(&kind))
        open.push_back(slice->elem);
    }
  }
  return false;
}

void BorrowPass::remember_hidden(TypeId type, Loans& loans) {
  std::set<TypeId> seen;
  if (!single_coroutine_type(type, seen).empty())
    add_loan(loans, new_loan(OriginKind::OneCoroutine, type, false));
  if (drop_uses_references(type, loans))
    add_loan(loans, new_loan(OriginKind::Destructor, type, false));
  // It may have its memory from the region of the innermost block, and nothing can move that memory
  // once the type does not show it.
  if (type_needs_relocate(mod_, type)) {
    Loans memory{new_loan(OriginKind::Region, kInvalidLocalId, false)};
    add_loans(loans, fn_ != nullptr ? in_open_region(memory) : memory);
  }
}

Loans BorrowPass::in_open_region(const Loans& hidden) {
  Loans out;
  for (const Loan& l : hidden) {
    if (l.kind != OriginKind::Region)
      add_loan(out, l);
    else if (!open_regions_.empty())
      add_loan(out, new_loan(OriginKind::Region, open_regions_.back(), false));
  }
  return out;
}

void BorrowPass::visit_stmt_kind(const HirReturn& s) {
  const Loans value = eval(s.value.get());
  // Returning the active region itself is reported by sema (S0039).
  const auto* lref = s.value != nullptr ? std::get_if<HirLocalRef>(&s.value->kind) : nullptr;
  if (s.value != nullptr &&
      (lref == nullptr || lref->local_id >= is_region_.size() || is_region_[lref->local_id] == 0)) {
    check_escape(value, s.value->span, "the returned value");
    check_returned_tasks(value, s.value->type, s.value->span);
  }
  leave_function(value, "the returned value",
                 s.value != nullptr ? s.value->span : source::SourceSpan{});
  flow_.reachable = false;
}

void BorrowPass::visit_stmt_kind(const HirBreak& s) {
  jump(s.label, true, false, {}, {});
}

void BorrowPass::visit_stmt_kind(const HirContinue& s) {
  jump(s.label, true, true, {}, {});
}

void BorrowPass::visit_stmt_kind(const HirYield& s) {
  const std::uint32_t temps = next_temp_;
  Loans value = eval(s.value.get());
  // The temporaries of a `yield` end with it, before the block it leaves, as the generated code
  // destroys them: the value must not refer to them.
  const source::SourceSpan at = s.value != nullptr ? s.value->span : source::SourceSpan{};
  if (flow_.reachable) {
    end_temps(temps, at);
    const auto own = [temps](const Loan& l) {
      return l.kind == OriginKind::Temp && l.id >= temps;
    };
    if (std::ranges::any_of(value, own)) {
      report(Code::S0041,
             "the value of 'yield' refers to a temporary value, which ends "
             "with the 'yield'",
             at, "yield an owned value, such as the String itself");
      std::erase_if(value, own);
    }
  }
  jump(s.label, false, false, std::move(value),
       s.value != nullptr ? s.value->span : source::SourceSpan{});
}

void BorrowPass::visit_stmt_kind(const HirExprStmt& s) {
  if (s.expr == nullptr)
    return;
  const Loans value = eval(s.expr.get());
  // A coroutine whose task is dropped right away is never waited for.
  if (const auto* call = std::get_if<HirCall>(&s.expr->kind);
      call != nullptr && call->is_coro_spawn)
    check_sendable(value, s.expr->span, "a coroutine that is not waited for");
}

void BorrowPass::visit_stmt_kind(const HirBlock& s) {
  visit_block(&s);
}

void BorrowPass::visit_stmt_kind(const HirFor& f) {
  const std::size_t mark = declared_.size();
  const std::uint32_t temps = next_temp_;
  if (f.init != nullptr && f.init_lasts)
    std::visit([this](const auto& s) { visit_stmt_kind(s); }, f.init->kind);
  else if (f.init != nullptr)
    visit_stmt(*f.init);
  Place items;

  // What a slice or pointer refers to must last from round to round.
  std::optional<std::uint32_t> items_held;
  const bool in_place = f.item_local.has_value() && !f.iterable_is_channel &&
                        f.range_end == nullptr && f.iterable != nullptr;
  if (in_place) {
    // Items of an array or slice are named where they are. The rounds can change what a `*mut`
    // among them leads to, so nothing else may reach it meanwhile.
    const HirLocal& item = fn_->locals[*f.item_local];
    const bool may_change_items = !item.is_shared_part && type_holds_mut(mod_, item.type);
    items = is_array(f.iterable->type) ? eval_place(*f.iterable, may_change_items)
                                       : behind(eval(f.iterable.get()));
    items.enter_somewhere();
    if (!items.behind.empty()) {
      items_held = next_temp_++;
      flow_.temps[*items_held] = {
          .loans = items.behind, .ends = true, .elements = target_of(f.iterable->type).type};
    }
  } else {
    (void)eval(f.iterable.get());
  }
  (void)eval(f.range_end.get());
  (void)eval(f.range_step.get());
  if (f.index_local.has_value())
    declare(*f.index_local);
  if (f.item_local.has_value())
    declare(*f.item_local);
  if (in_place) {
    std::vector<LocalId> from = holders(*f.iterable);
    for (const Loan& l : items.behind) {
      if (l.kind == OriginKind::Local)
        from.push_back(l.id);
    }
    item_sources_[*f.item_local] = std::move(from);
  }

  push_frame(f.label, true);
  frames_.back().finally_block = f.finally_block.get();
  // Each round starts with what any earlier one may have left behind, until a round adds nothing: a
  // reference may take several to get somewhere.
  Flow head = flow_;
  Flow normal_exit;
  const std::uint32_t first_temp = next_temp_;
  std::uint32_t last_temp = next_temp_;
  const source::SourceSpan round_end = f.body != nullptr ? f.body->span : source::SourceSpan{};
  for (bool more = true; more;) {
    flow_ = head;
    next_temp_ = first_temp;
    eval_condition(f.condition.get());
    if (f.mode != HirFor::Mode::Infinite &&
        (f.condition != nullptr || f.mode == HirFor::Mode::Range))
      normal_exit.merge(flow_);
    if (items_held.has_value() && flow_.reachable) {
      Loans& held = flow_.temps[*items_held].loans;
      check_use(held, "this loop", f.iterable->span);
      items.behind = held;
    }
    if (in_place && flow_.reachable)
      bind_in_place(*f.item_local, place_as_loans(items), place_value(items));
    else if (f.item_local.has_value() && flow_.reachable)
      bind_in_place(*f.item_local, std::nullopt, {});
    visit_block(f.body.get());
    flow_.merge(frames_.back().continues);

    // The next iteration puts another item in the variable.
    if (f.item_local.has_value())
      end_loans({.id = *f.item_local, .why = Ended::Gone, .span = round_end});
    if (f.post != nullptr)
      visit_stmt(*f.post);
    end_frames(first_temp, round_end);
    more = head.merge(flow_);
    last_temp = std::max(last_temp, next_temp_);
  }
  next_temp_ = last_temp;
  Frame frame = std::move(frames_.back());
  frames_.pop_back();

  flow_ = std::move(normal_exit);
  visit_block(f.then_block.get());
  flow_.merge(frame.exits);
  visit_block(f.finally_block.get());
  const source::SourceSpan end = f.body != nullptr ? f.body->span : source::SourceSpan{};
  if (flow_.reachable) {
    end_scope(mark, end);
    end_temps(temps, end);
  }
  declared_.resize(mark);
}

bool BorrowPass::is_array(TypeId type) const {
  return type != kInvalidTypeId && std::holds_alternative<ArrayType>(mod_.types.get(type).kind);
}

} // namespace slang::sema
