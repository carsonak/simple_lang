/// @file
/// @brief The reference checks (`check_borrows`): functions, scopes, and uses.

#include "borrow_check.hpp"

#include "borrow_pass.hpp"

#include "slang/diag/codes.hpp"
#include "slang/hir/drop_info.hpp"
#include "slang/hir/expressions.hpp"
#include "slang/hir/module.hpp"
#include "slang/hir/walk.hpp"
#include "slang/support/format.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace slang::sema {

using namespace slang::hir;

BorrowPass::BorrowPass(HirModule& mod, diag::DiagnosticEngine& diag, bool params_are_values)
    : mod_(mod), diag_(diag), params_are_values_(params_are_values) {
  for (auto& fn : mod_.functions)
    functions_.emplace(fn.name, &fn);
}

void BorrowPass::run() {
  find_hidden_values();
  for (const auto& fn : mod_.functions) {
    if (fn.body != nullptr && !fn.is_extern)
      visit_function(fn);
  }
}

void BorrowPass::find_hidden_values() {
  // By name: the functions that call it or make a closure of it.
  std::unordered_map<std::string_view, std::vector<std::string_view>> users;
  for (const auto& fn : mod_.functions) {
    Loans& own = hidden_[fn.name];
    if (fn.is_cached_foreign) {
      if (fn.hides_region)
        add_loan(own, new_loan(OriginKind::Region, kInvalidLocalId, false));
      // Which type it hides is not known any more
      if (fn.hides_destructor)
        add_loan(own, new_loan(OriginKind::Destructor, mod_.types.any_ty(), false));
      if (fn.hides_one_coroutine)
        add_loan(own, new_loan(OriginKind::OneCoroutine, mod_.types.any_ty(), false));
      continue;
    }
    for_each_expression(fn.body.get(), [&](const HirExpr& expr) {
      const auto keep = [&](const HirExpr* value) {
        if (value != nullptr)
          remember_hidden(value->type, own);
      };
      if (const auto* closure = std::get_if<HirClosure>(&expr.kind)) {
        for (const auto& capture : closure->captures)
          keep(capture.get());
        users[closure->lifted_fn_name].push_back(fn.name);
      } else if (const auto* any = std::get_if<HirBoxAny>(&expr.kind)) {
        keep(any->value.get());
      } else if (const auto* call = std::get_if<HirCall>(&expr.kind)) {
        users[call->callee_name].push_back(fn.name);
      } else if (const auto* ref = std::get_if<HirGlobalRef>(&expr.kind)) {
        users[ref->name].push_back(fn.name);
      }
    });
  }
  std::vector<std::string_view> changed;
  for (const auto& [name, values] : hidden_) {
    if (!values.empty())
      changed.push_back(name);
  }
  while (!changed.empty()) {
    const std::string_view name = changed.back();
    changed.pop_back();
    const Loans values = hidden_[name];
    for (const std::string_view user : users[name]) {
      Loans& theirs = hidden_[user];
      const std::size_t before = theirs.size();
      add_loans(theirs, values);
      if (theirs.size() != before)
        changed.push_back(user);
    }
  }
  for (auto& fn : mod_.functions) {
    const auto it = hidden_.find(fn.name);
    if (it == hidden_.end())
      continue;
    for (const Loan& l : it->second) {
      fn.hides_region |= l.kind == OriginKind::Region;
      fn.hides_one_coroutine |= l.kind == OriginKind::OneCoroutine;
      fn.hides_destructor |= l.kind == OriginKind::Destructor;
    }
  }
}

void BorrowPass::visit_function(const HirFunction& fn) {
  fn_ = &fn;
  item_sources_.clear();
  frames_.clear();
  declared_.clear();
  pending_.clear();
  next_temp_ = 0;
  stamp_ = 0;
  holds_ref_.assign(fn.locals.size(), 0);
  is_alias_.assign(fn.locals.size(), 0);
  has_task_.assign(fn.locals.size(), 0);
  for (std::size_t i = 0; i < fn.locals.size(); ++i) {
    holds_ref_[i] = holds_reference(fn.locals[i].type) ? 1 : 0;
    has_task_[i] = power_of(fn.locals[i].type).has_task ? 1 : 0;
  }
  open_regions_.clear();
  split_slices_.clear();
  unnamed_regions_.clear();
  for_each_expression(fn.body.get(), [this](const HirExpr& expr) {
    const auto* region = std::get_if<HirRegionExpr>(&expr.kind);
    if (region != nullptr && !region->region_local.has_value())
      unnamed_regions_.emplace(
          region, static_cast<LocalId>(fn_->locals.size() * 2 + unnamed_regions_.size()));
  });
  flow_ = Flow{.loans = std::vector<Loans>(fn.locals.size() * 2 + unnamed_regions_.size()),
               .temps = {},
               .kept_temps = {},
               .reachable = true};
  is_region_.assign(flow_.loans.size(), 0);

  // What the caller passes in lives longer than this call.
  const auto outside = [&](LocalId id) {
    if (id < fn.locals.size() && holds_ref_[id] != 0)
      flow_.loans[id].push_back(
          Loan{.kind = OriginKind::Outside, .id = id, .is_mut = may_change(fn.locals[id].type)});
  };
  for (const LocalId id : fn.params)
    outside(id);
  for (const LocalId id : fn.capture_unpack_locals)
    outside(id);
  visit_block(fn.body.get());
}

bool BorrowPass::holds_reference(TypeId type) const {
  if (!params_are_values_)
    return type_holds_reference(mod_, type);
  RefTypes refs;
  collect_ref_types(type, refs);
  return refs.any || !refs.types.empty();
}

bool BorrowPass::holds_ref_local(LocalId id) const {
  return id < holds_ref_.size() && holds_ref_[id] != 0;
}

void BorrowPass::report(Code code, std::string message, source::SourceSpan span, std::string hint) {
  if (reported_.emplace(code, span.start.file, span.start.offset, span.length).second) {
    diag_.report(code, std::move(message), span, std::move(hint));
  }
}

std::string BorrowPass::target_name(const Loan& l) const {
  if (l.kind == OriginKind::Local && l.id < fn_->locals.size())
    return support::format("'{}'", fn_->locals[l.id].name);
  if (l.kind == OriginKind::Region && l.id < fn_->locals.size())
    return support::format("region '{}'", fn_->locals[l.id].name);
  if (l.kind == OriginKind::Outside && l.id < fn_->locals.size())
    return support::format("what '{}' points to", fn_->locals[l.id].name);
  if (l.kind == OriginKind::Region)
    return "the 'region' block";
  return "a temporary value";
}

std::string BorrowPass::line_of(source::SourceSpan span) {
  return support::format("line {}", span.start.line);
}

bool BorrowPass::check_use(Loans& loans, std::string_view what, source::SourceSpan span) {
  const auto ended =
      std::ranges::find_if(loans, [](const Loan& l) { return l.ended != Ended::No; });
  if (ended == loans.end())
    return false;
  // One reason is enough to see what is wrong.
  report_ended(*ended, what, span);
  std::erase_if(loans, [](const Loan& l) { return l.ended != Ended::No; });
  return true;
}

void BorrowPass::report_ended(const Loan& l, std::string_view what, source::SourceSpan span) {
  const std::string target = target_name(l);
  switch (l.ended) {
  case Ended::Gone:
    report(Code::S0041, support::format("{} refers to {}, which no longer exists", what, target),
           span,
           l.kind == OriginKind::Temp ? support::format("the temporary ended at {}; keep it in a "
                                                        "variable first",
                                                        line_of(l.ended_at))
                                      : support::format("{} ended at {}; keep the value in a "
                                                        "longer-lived place, or use an owned copy",
                                                        target, line_of(l.ended_at)));
    return;
  case Ended::Changed:
    report(Code::S0042,
           support::format("{} refers to {}, which was changed while it was "
                           "still in use",
                           what, target),
           span,
           support::format("{} was changed, moved, or lent '*mut' at {}; "
                           "use the reference before that",
                           target, line_of(l.ended_at)));
    return;
  case Ended::Used:
    report(Code::S0042,
           support::format("{} can change {}, which was used elsewhere "
                           "while it was still in use",
                           what, target),
           span,
           support::format("{} was used directly at {}; while a '*mut' "
                           "reference is in use, go through it",
                           target, line_of(l.ended_at)));
    return;
  case Ended::No:
    return;
  }
}

bool BorrowPass::is_way_there(const Loan& l, std::size_t holder, const Access& access) const {
  return holder < fn_->locals.size() && l.is_mut && l.path.contains(access.path) &&
         may_change(fn_->locals[holder].type);
}

void BorrowPass::end_loans(const Access& access) {
  const auto end_in = [&](Loans& set, std::size_t holder) {
    if (std::ranges::contains(access.keep, holder))
      return;
    const bool in_task = holder < has_task_.size() && has_task_[holder] != 0;
    if (access.only_in_tasks && !in_task)
      return;
    for (Loan& l : set) {
      if (l.kind != access.kind || l.id != access.id || l.ended != Ended::No ||
          (!access.write && !l.is_mut) || (access.only_deep && !l.deep) ||
          (access.only_direct && l.deep) || !l.path.overlaps(access.path) ||
          // A parameter never changes, so it still points there.
          (l.kind == OriginKind::Outside && holder == l.id && !l.deep) ||
          (!in_task && is_way_there(l, holder, access)))
        continue;
      // A running task uses its loans all along: the conflict is reported here, once, rather than
      // at `wait`.
      if (in_task && access.why != Ended::Gone) {
        report_task_conflict(l, holder, access.span);
        continue;
      }
      l.ended = access.why;
      l.ended_at = access.span;
    }
  };
  for (std::size_t i = 0; i < flow_.loans.size(); ++i)
    end_in(flow_.loans[i], i);
  constexpr auto kNoHolder = static_cast<std::size_t>(-1);
  for (auto& [id_of_temp, temp] : flow_.temps)
    end_in(temp.loans, temp_holder(id_of_temp));
  for (Loans* set : pending_)
    end_in(*set, kNoHolder);
}

void BorrowPass::report_task_conflict(const Loan& l, std::size_t task, source::SourceSpan span) {
  const bool is_one = std::holds_alternative<TaskType>(mod_.types.get(fn_->locals[task].type).kind);
  report(Code::S0043,
         support::format("{} is used here while {} '{}' may still be "
                         "using it",
                         target_name(l), is_one ? "task" : "a task in", fn_->locals[task].name),
         span,
         support::format("wait for '{}' first; to share a value that changes, "
                         "use a Mutex, atomics, or a channel",
                         fn_->locals[task].name));
}

void BorrowPass::read_local(LocalId id, source::SourceSpan span) {
  end_loans({.id = id, .write = false, .why = Ended::Used, .span = span});
}

void BorrowPass::write_local(LocalId id, source::SourceSpan span) {
  end_loans({.id = id, .span = span});
}

Loan BorrowPass::new_loan(OriginKind kind, std::uint32_t id, bool is_mut) {
  return Loan{.kind = kind, .id = id, .is_mut = is_mut, .stamp = stamp_++};
}

Loan BorrowPass::new_temp(TypeId type, Loans held) {
  const std::uint32_t id = next_temp_++;
  const bool ends = type_needs_drop(mod_, type);
  if (!held.empty()) {
    const bool drop_uses = ends && drop_uses_references(type, held);
    flow_.temps[id] = {.loans = std::move(held), .ends = ends, .drop_uses = drop_uses};
  }
  return new_loan(ends ? OriginKind::Temp : OriginKind::Frame, id, false);
}

Loans BorrowPass::through(const Loans& ptr) const {
  Loans out;
  for (const Loan& l : ptr) {
    if (l.kind == OriginKind::Local) {
      if (l.id < flow_.loans.size())
        add_loans(out, flow_.loans[l.id]);
    } else if (l.kind == OriginKind::Outside) {
      Loan d = l;
      d.deep = true;
      d.path.follow_pointer();
      add_loan(out, d);
    } else if (l.kind == OriginKind::Region) {
      // What a region holds points into the region, or to what was stored there.
      add_loan(out, l);
      if (l.id < flow_.loans.size())
        add_loans(out, flow_.loans[l.id]);
    } else if (const auto temp = flow_.temps.find(l.id);
               temp != flow_.temps.end() &&
               (l.kind == OriginKind::Temp || l.kind == OriginKind::Frame)) {
      add_loans(out, temp->second.loans);
    }
  }
  return out;
}

void BorrowPass::end_scope(std::size_t mark, source::SourceSpan span) {
  // Destroyed in this order, so a destructor can use what was declared before.
  for (std::size_t i = declared_.size(); i > mark; --i) {
    const LocalId id = declared_[i - 1];
    check_destroyed(id);
    end_loans({.id = id, .why = Ended::Gone, .span = span});
    if (is_region_[id] != 0)
      end_loans({.kind = OriginKind::Region, .id = id, .why = Ended::Gone, .span = span});
    if (const auto kept = flow_.kept_temps.extract(id); !kept.empty())
      end_temp(kept.mapped(), span);
  }
}

void BorrowPass::end_function(source::SourceSpan span) {
  // Nothing is known about the variables where no path gets to.
  if (!flow_.reachable)
    return;
  const bool has_uses = std::ranges::any_of(declared_, [this](LocalId id) {
    return id < fn_->locals.size() && fn_->locals[id].needs_drop && !flow_.loans[id].empty();
  });
  if (!has_uses && flow_.kept_temps.empty())
    return;
  Flow saved = flow_;
  end_scope(0, span);
  flow_ = std::move(saved);
}

bool BorrowPass::drop_uses_references(TypeId type, const Loans& loans) {
  const Content content = content_of(type);
  return content.drop_uses ||
         (content.is_open && std::ranges::contains(loans, OriginKind::Destructor, &Loan::kind));
}

void BorrowPass::check_destroyed(LocalId id, std::optional<source::SourceSpan> span) {
  if (id >= fn_->locals.size() || flow_.loans[id].empty())
    return;
  const HirLocal& local = fn_->locals[id];
  Loans& loans = flow_.loans[id];
  const auto ended =
      std::ranges::find_if(loans, [](const Loan& l) { return l.ended != Ended::No; });
  if (ended == loans.end() || !local.needs_drop || local.gives_parts ||
      !drop_uses_references(local.type, loans))
    return;
  const std::string target = target_name(*ended);
  const bool is_gone = ended->ended == Ended::Gone;
  report(is_gone ? Code::S0041 : Code::S0042,
         support::format("the destructor of '{}' uses {}, which {} before that", local.name, target,
                         is_gone ? "ends" : "changes or is used elsewhere"),
         span.value_or(local.span),
         is_gone ? support::format("declare '{}' after what it refers to, or end it earlier with a "
                                   "block or 'drop'",
                                   local.name)
                 : support::format("that is at {}; end '{}' before, with a block or 'drop'",
                                   line_of(ended->ended_at), local.name));
  std::erase_if(loans, [](const Loan& l) { return l.ended != Ended::No; });
}

void BorrowPass::end_frames(std::uint32_t mark, source::SourceSpan span) {
  for (std::uint32_t t = mark; t < next_temp_; ++t)
    end_loans({.kind = OriginKind::Frame, .id = t, .why = Ended::Gone, .span = span});
}

void BorrowPass::end_temps(std::uint32_t mark, source::SourceSpan span) {
  for (std::uint32_t t = next_temp_; t > mark; --t) {
    const bool is_kept = std::ranges::any_of(
        flow_.kept_temps, [t](const auto& kept) { return kept.second == t - 1; });
    if (!is_kept)
      end_temp(t - 1, span);
  }
}

void BorrowPass::end_temp(std::uint32_t id, source::SourceSpan span) {
  const auto temp = flow_.temps.find(id);
  if (temp != flow_.temps.end() && temp->second.drop_uses)
    check_use(temp->second.loans, "the destructor of a temporary value", span);
  end_loans({.kind = OriginKind::Temp, .id = id, .why = Ended::Gone, .span = span});
  if (temp != flow_.temps.end() && temp->second.ends)
    flow_.temps.erase(temp);
}

void BorrowPass::declare(LocalId id) {
  declared_.push_back(id);
}

std::size_t BorrowPass::find_frame(std::string_view label, bool must_be_loop) const {
  for (std::size_t i = frames_.size(); i > 0; --i) {
    const Frame& f = frames_[i - 1];
    if (label.empty() ? f.is_loop == must_be_loop : f.label == label)
      return i - 1;
  }
  return frames_.size();
}

void BorrowPass::jump(std::string_view label, bool must_be_loop, bool is_continue, Loans value,
                      source::SourceSpan span) {
  const std::size_t target = find_frame(label, must_be_loop);
  if (target < frames_.size() && flow_.reachable) {
    // Locals of the blocks being left end on this path.
    pending_.push_back(&value);
    LeftConstructs left = leave_loops_above(target + 1, span);
    if (flow_.reachable)
      end_scope(frames_[target].declared_mark, span);
    pending_.pop_back();
    return_inside(std::move(left));
    Frame& f = frames_[target];
    (is_continue ? f.continues : f.exits).merge(flow_);
    add_loans(f.result, value);
  }
  flow_.reachable = false;
}

BorrowPass::LeftConstructs BorrowPass::leave_loops_above(std::size_t target,
                                                         source::SourceSpan span) {
  LeftConstructs left{.frames = {}, .declared = declared_, .open_regions = open_regions_};
  while (frames_.size() > target) {
    Frame frame = std::move(frames_.back());
    frames_.pop_back();
    if (frame.finally_block != nullptr && flow_.reachable) {
      end_scope(frame.declared_mark, span);
      declared_.resize(frame.declared_mark);
      open_regions_.resize(frame.region_mark);
      visit_block(frame.finally_block);
    }
    left.frames.push_back(std::move(frame));
  }
  return left;
}

void BorrowPass::return_inside(LeftConstructs left) {
  while (!left.frames.empty()) {
    frames_.push_back(std::move(left.frames.back()));
    left.frames.pop_back();
  }
  declared_ = std::move(left.declared);
  open_regions_ = std::move(left.open_regions);
}

void BorrowPass::leave_function(Loans value, std::string_view what, source::SourceSpan span) {
  if (!flow_.reachable)
    return;
  Flow saved = flow_;
  pending_.push_back(&value);
  LeftConstructs left = leave_loops_above(0, span);
  pending_.pop_back();
  if (flow_.reachable) {
    check_use(value, what, span);
    end_function(span);
  }
  return_inside(std::move(left));
  flow_ = std::move(saved);
}

void BorrowPass::push_frame(std::string_view label, bool is_loop) {
  frames_.push_back(Frame{.label = std::string(label),
                          .is_loop = is_loop,
                          .declared_mark = declared_.size(),
                          .region_mark = open_regions_.size(),
                          .finally_block = nullptr,
                          .exits = {},
                          .continues = {},
                          .result = {}});
}

Loans BorrowPass::pop_frame(source::SourceSpan span) {
  Frame f = std::move(frames_.back());
  frames_.pop_back();
  if (flow_.reachable) {
    pending_.push_back(&f.result);
    end_scope(f.declared_mark, span);
    pending_.pop_back();
  }
  flow_.merge(f.exits);
  declared_.resize(f.declared_mark);
  return std::move(f.result);
}

void BorrowPass::store_into(const Place& place, const Loans& value, source::SourceSpan span) {
  if (value.empty())
    return;
  if (place.local.has_value()) {
    store_in_local(*place.local, value, span);
    return;
  }
  std::set<std::uint32_t> seen;
  Loans targets = place.behind;
  for (std::size_t i = 0; i < targets.size(); ++i) {
    const Loan l = targets[i];
    if (l.kind == OriginKind::Outside) {
      check_escape(value, span, "the stored value");
      check_kept(l, value, span);
    } else if (l.kind == OriginKind::Temp || l.kind == OriginKind::Frame) {
      if (const auto temp = flow_.temps.find(l.id); temp != flow_.temps.end())
        add_loans(temp->second.loans, value);
    }
    if ((l.kind != OriginKind::Local && l.kind != OriginKind::Region) ||
        l.id >= flow_.loans.size() || !seen.insert(l.id).second)
      continue;
    if (l.kind == OriginKind::Local && l.id < fn_->locals.size()) {
      for (const Loan& next : flow_.loans[l.id]) {
        if (shares_with(l.id, next))
          targets.push_back(next);
      }
    }
    store_in_local(l.id, value, span);
  }
}

bool BorrowPass::shares_with(LocalId id, const Loan& made_from) const {
  if ((made_from.kind != OriginKind::Local && made_from.kind != OriginKind::Outside) ||
      made_from.id >= fn_->locals.size())
    return false;
  RefTypes own;
  collect_ref_types(fn_->locals[id].type, own);
  // A list of tasks holds what they borrow, but nothing is stored there through the list.
  if (!own.tasks.empty() && own.types.empty() && own.functions.empty() && !own.has_param &&
      !own.has_untyped)
    return false;
  const TypeId source = fn_->locals[made_from.id].type;
  if (made_from.kind == OriginKind::Outside && target_of(source).type == kInvalidTypeId) {
    RefTypes theirs;
    collect_ref_types(source, theirs);
    return !fits(own, theirs, Handing::Returned);
  }
  const TypeId target = made_from.kind == OriginKind::Local ? source : target_of(source).type;
  return std::ranges::none_of(own.types, [&](TypeId ref) { return target_of(ref).type == target; });
}

void BorrowPass::store_in_local(LocalId id, const Loans& value, source::SourceSpan span) {
  if (!holds_ref_local(id))
    return;
  const bool is_captured = std::ranges::contains(fn_->capture_unpack_locals, id);
  const bool is_shared = std::holds_alternative<AnyType>(mod_.types.get(fn_->locals[id].type).kind);
  const auto is_passed = [&](const Loan& l) {
    return l.is_local() || (l.kind == OriginKind::Outside &&
                            !std::ranges::contains(fn_->capture_unpack_locals, l.id));
  };
  if ((is_captured || is_shared) && std::ranges::any_of(value, is_passed)) {
    report(Code::S0041,
           support::format("every copy of '{}' would hold this reference, "
                           "also after its target is gone",
                           fn_->locals[id].name),
           span, "store an owned value instead");
    return;
  }
  add_loans(flow_.loans[id], value);
}

TypeId BorrowPass::param_type(const HirCall& call, std::size_t i, TypeId fallback) const {
  if (call.callee_expr != nullptr || call.callee_name == kInterfaceCall ||
      (call.callee_name == "$slang_bound_method" && call.type_arg != kInvalidTypeId)) {
    const auto* ft = std::get_if<FunctionType>(
        // NOLINTNEXTLINE(clang-analyzer-core.NullDereference): the condition asks for it
        &mod_.types.get(call.callee_expr != nullptr ? call.callee_expr->type : call.type_arg).kind);
    if (ft != nullptr && i < ft->params.size())
      return ft->params[i];
    return fallback;
  }
  const auto it = functions_.find(call.callee_name);
  if (it == functions_.end() || i >= it->second->params.size())
    return fallback;
  const LocalId id = it->second->params[i];
  return id < it->second->locals.size() ? it->second->locals[id].type : fallback;
}

void BorrowPass::check_call_conflicts(const std::vector<PassedValue>& values,
                                      source::SourceSpan span) {
  std::vector<Loans> reachable(values.size());
  for (std::size_t i = 0; i < values.size(); ++i) {
    reachable[i] = values[i].loans;
    if (values[i].expr != nullptr)
      add_loans(reachable[i], held_behind(values[i].type, values[i].loans));
  }
  for (std::size_t i = 0; i < values.size(); ++i) {
    // A region only grows: what is made in it may refer to what is there already.
    if (target_of(values[i].type).type == mod_.types.region_ty())
      continue;
    for (const Loan& a : reachable[i]) {
      if (!a.is_place() || !a.is_mut || a.ended != Ended::No)
        continue;
      for (std::size_t j = 0; j < values.size(); ++j) {
        if (j == i)
          continue;
        for (const Loan& b : reachable[j]) {
          // One that has ended is reported with its argument.
          if (b.ended == Ended::No && b.kind == a.kind && b.id == a.id && b.deep == a.deep &&
              b.path.overlaps(a.path)) {
            report(Code::S0042,
                   support::format("{} is lent as '*mut' and also "
                                   "lent beside it",
                                   target_name(a)),
                   span,
                   "a '*mut' reference must be the only way "
                   "to reach its target");
            return;
          }
        }
      }
    }
  }
}

void check_borrows(hir::HirModule& mod, diag::DiagnosticEngine& diag, bool params_are_values) {
  BorrowPass(mod, diag, params_are_values).run();
}

} // namespace slang::sema
