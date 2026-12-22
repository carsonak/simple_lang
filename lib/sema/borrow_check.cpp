/// @file
/// @brief The reference checks (`check_borrows`): functions, scopes, and uses.

#include "borrow_pass.hpp"

#include "borrow_check.hpp"
#include "slang/hir/drop_info.hpp"
#include "slang/hir/walk.hpp"
#include "slang/support/format.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>
#include "slang/diag/codes.hpp"
#include "slang/ast/types.hpp"
#include "slang/hir/expressions.hpp"
#include "slang/hir/module.hpp"

namespace slang::sema {

using namespace slang::hir;

BorrowPass::BorrowPass(HirModule& mod, diag::DiagnosticEngine& diag)
    : mod_(mod), diag_(diag)
{
    for (auto& fn : mod_.functions)
        functions_.emplace(fn.name, &fn);
}

void BorrowPass::run()
{
    find_hidden_values();
    for (const auto& fn : mod_.functions) {
        if (fn.body != nullptr && !fn.is_extern)
            visit_function(fn);
    }
}

void BorrowPass::find_hidden_values()
{
    // By name: the functions that call it or make a closure of it.
    std::unordered_map<std::string_view, std::vector<std::string_view>> users;
    for (const auto& fn : mod_.functions) {
        Loans& own = hidden_[fn.name];
        if (fn.is_cached_foreign) {
            if (fn.hides_region)
                add_loan(own, new_loan(OriginKind::Region, kInvalidLocalId, false));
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
            if (l.kind == OriginKind::Region) {
                fn.hides_region = true;
                break;
            }
        }
    }
}

void BorrowPass::visit_function(const HirFunction& fn)
{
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
        RefTypes refs;
        collect_ref_types(fn.locals[i].type, refs);
        has_task_[i] = refs.tasks.empty() ? 0 : 1;
    }
    open_regions_.clear();
    unnamed_regions_.clear();
    for_each_expression(fn.body.get(), [this](const HirExpr& expr) {
        const auto* region = std::get_if<HirRegionExpr>(&expr.kind);
        if (region != nullptr && !region->region_local.has_value())
            unnamed_regions_.emplace(
                region, static_cast<LocalId>(fn_->locals.size() * 2 +
                                             unnamed_regions_.size()));
    });
    flow_ = Flow{.loans = std::vector<Loans>(fn.locals.size() * 2 +
                                             unnamed_regions_.size()),
                 .temps = {},
                 .reachable = true};
    is_region_.assign(flow_.loans.size(), 0);
    // What the caller passes in lives longer than this call.
    const auto outside = [&](LocalId id) {
        if (id < fn.locals.size() && holds_ref_[id] != 0)
            flow_.loans[id].push_back(
                Loan{.kind = OriginKind::Outside,
                     .id = id,
                     .is_mut = may_change(fn.locals[id].type)});
    };
    for (const LocalId id : fn.params)
        outside(id);
    for (const LocalId id : fn.capture_unpack_locals)
        outside(id);
    visit_block(fn.body.get());
}

bool BorrowPass::holds_reference(TypeId type) const
{
    return type_holds_reference(mod_, type);
}

bool BorrowPass::holds_ref_local(LocalId id) const
{
    return id < holds_ref_.size() && holds_ref_[id] != 0;
}

void BorrowPass::report(Code code, std::string message,
                        source::SourceSpan span, std::string hint)
{
    if (reported_
            .emplace(code, span.start.file, span.start.offset, span.length)
            .second) {
        diag_.report(code, std::move(message), span,
                     std::move(hint));
    }
}

std::string BorrowPass::target_name(const Loan& l) const
{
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

std::string BorrowPass::line_of(source::SourceSpan span)
{
    return support::format("line {}", span.start.line);
}

bool BorrowPass::check_use(Loans& loans, std::string_view what,
                           source::SourceSpan span)
{
    const auto ended = std::ranges::find_if(
        loans, [](const Loan& l) { return l.ended != Ended::No; });
    if (ended == loans.end())
        return false;
    // One reason is enough to see what is wrong.
    report_ended(*ended, what, span);
    std::erase_if(loans, [](const Loan& l) { return l.ended != Ended::No; });
    return true;
}

void BorrowPass::report_ended(const Loan& l, std::string_view what,
                              source::SourceSpan span)
{
    const std::string target = target_name(l);
    switch (l.ended) {
    case Ended::Gone:
        report(Code::S0041,
               support::format("{} refers to {}, which no longer exists", what,
                           target),
               span,
               l.kind == OriginKind::Temp
                   ? support::format("the temporary ended at {}; keep it in a "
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

void BorrowPass::check_escape(const Loans& loans, source::SourceSpan span,
                              std::string_view where)
{
    for (const Loan& l : loans) {
        if (!l.is_local())
            continue;
        report(Code::S0041,
               support::format("{} refers to {}, which ends with this function",
                           where, target_name(l)),
               span,
               "return or store an owned value instead, such as "
               "'String(s as str)', a copy, or 'Owned(value)'");
        return;
    }
}

void BorrowPass::check_returned_tasks(const Loans& loans, TypeId type,
                                      source::SourceSpan span)
{
    RefTypes returned;
    collect_ref_types(type, returned);
    if (returned.tasks.empty())
        return;
    for (const Loan& l : loans) {
        if (l.kind != OriginKind::Outside || l.deep || l.id >= fn_->locals.size())
            continue;
        const HirLocal& param = fn_->locals[l.id];
        const auto levels = levels_of(param.type, {});
        if (levels.size() < 2 || !hands_out_tasks(returned, levels[1].refs))
            continue;
        report(Code::S0041,
               support::format("the returned task may use what '{}' points to, but it "
                               "looks like one of the tasks that are there",
                               param.name),
               span, "give the task its own copy of what it needs, or an Arc");
        return;
    }
}

void BorrowPass::end_loans(OriginKind kind, std::uint32_t id, bool write,
                           Ended why, source::SourceSpan span,
                           std::span<const LocalId> keep, bool deep_only,
                           bool not_deep)
{
    const auto end_in = [&](Loans& set, std::size_t holder) {
        if (std::ranges::contains(keep, holder))
            return;
        for (Loan& l : set) {
            if (l.kind != kind || l.id != id || l.ended != Ended::No ||
                (!write && !l.is_mut) || (deep_only && !l.deep) ||
                (not_deep && l.deep) ||
                // A parameter never changes, so it still points there.
                (kind == OriginKind::Outside && holder == id && !l.deep))
                continue;
            // A running task uses its loans all along: the conflict is
            // reported here, once, rather than at `wait`.
            if (holder < has_task_.size() && has_task_[holder] != 0 &&
                why != Ended::Gone) {
                report_task_conflict(l, holder, span);
                continue;
            }
            l.ended = why;
            l.ended_at = span;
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

void BorrowPass::report_task_conflict(const Loan& l, std::size_t task,
                                      source::SourceSpan span)
{
    const bool is_one = std::holds_alternative<TaskType>(
        mod_.types.get(fn_->locals[task].type).kind);
    report(Code::S0043,
           support::format("{} is used here while {} '{}' may still be "
                       "using it",
                       target_name(l), is_one ? "task" : "a task in",
                       fn_->locals[task].name),
           span,
           support::format("wait for '{}' first; to share a value that changes, "
                       "use a Mutex, atomics, or a channel",
                       fn_->locals[task].name));
}

void BorrowPass::read_local(LocalId id, source::SourceSpan span)
{
    end_loans(OriginKind::Local, id, false, Ended::Used, span);
}

void BorrowPass::write_local(LocalId id, source::SourceSpan span)
{
    end_loans(OriginKind::Local, id, true, Ended::Changed, span);
}

Loan BorrowPass::new_loan(OriginKind kind, std::uint32_t id, bool is_mut)
{
    return Loan{.kind = kind, .id = id, .is_mut = is_mut, .stamp = stamp_++};
}

Loan BorrowPass::new_temp(TypeId type, Loans held)
{
    const std::uint32_t id = next_temp_++;
    const bool ends = type_needs_drop(mod_, type);
    if (!held.empty())
        flow_.temps[id] = {.loans = std::move(held), .ends = ends};
    return new_loan(ends ? OriginKind::Temp : OriginKind::Frame, id, false);
}

Loans BorrowPass::through(const Loans& ptr) const
{
    Loans out;
    for (const Loan& l : ptr) {
        if (l.kind == OriginKind::Local) {
            if (l.id < flow_.loans.size())
                add_loans(out, flow_.loans[l.id]);
        } else if (l.kind == OriginKind::Outside) {
            Loan d = l;
            d.deep = true;
            add_loan(out, d);
        } else if (l.kind == OriginKind::Region) {
            // What a region holds points into the region, or to what was
            // stored there.
            add_loan(out, l);
            if (l.id < flow_.loans.size())
                add_loans(out, flow_.loans[l.id]);
        } else if (const auto temp = flow_.temps.find(l.id);
                   temp != flow_.temps.end() &&
                   (l.kind == OriginKind::Temp ||
                    l.kind == OriginKind::Frame)) {
            add_loans(out, temp->second.loans);
        }
    }
    return out;
}

void BorrowPass::end_scope(std::size_t mark, source::SourceSpan span)
{
    for (std::size_t i = mark; i < declared_.size(); ++i) {
        end_loans(OriginKind::Local, declared_[i], true, Ended::Gone, span);
        if (is_region_[declared_[i]] != 0)
            end_loans(OriginKind::Region, declared_[i], true, Ended::Gone,
                      span);
    }
}

void BorrowPass::end_temps(std::uint32_t mark, source::SourceSpan span)
{
    for (std::uint32_t t = mark; t < next_temp_; ++t)
        end_loans(OriginKind::Temp, t, true, Ended::Gone, span);
    std::erase_if(flow_.temps, [mark](const auto& temp) {
        return temp.first >= mark && temp.second.ends;
    });
}

void BorrowPass::declare(LocalId id)
{
    declared_.push_back(id);
}

std::size_t BorrowPass::find_frame(std::string_view label,
                                   bool must_be_loop) const
{
    for (std::size_t i = frames_.size(); i > 0; --i) {
        const Frame& f = frames_[i - 1];
        if (label.empty() ? f.is_loop == must_be_loop : f.label == label)
            return i - 1;
    }
    return frames_.size();
}

void BorrowPass::jump(std::string_view label, bool must_be_loop,
                      bool is_continue, Loans value, source::SourceSpan span)
{
    const std::size_t target = find_frame(label, must_be_loop);
    if (target < frames_.size() && flow_.reachable) {
        Frame& f = frames_[target];
        // Locals of the blocks being left end on this path.
        const Flow saved = flow_;
        pending_.push_back(&value);
        end_scope(f.declared_mark, span);
        pending_.pop_back();
        (is_continue ? f.continues : f.exits).merge(flow_);
        add_loans(f.result, value);
        flow_ = saved;
    }
    flow_.reachable = false;
}

void BorrowPass::push_frame(std::string_view label, bool is_loop)
{
    frames_.push_back(Frame{.label = std::string(label),
                            .is_loop = is_loop,
                            .declared_mark = declared_.size(),
                            .exits = {},
                            .continues = {},
                            .result = {}});
}

Loans BorrowPass::pop_frame(source::SourceSpan span)
{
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

void BorrowPass::check_kept(const Loan& place, const Loans& value,
                            source::SourceSpan span)
{
    for (const Loan& l : value) {
        if (l.kind != OriginKind::Outside || signature_shows(place, l))
            continue;
        const bool is_self = place.id == l.id;
        report(Code::S0041,
               support::format("{} may keep a reference into {} after the "
                               "call, which its caller cannot know",
                               target_name(place),
                               is_self ? "itself" : target_name(l)),
               span,
               "store an owned value, or take a parameter of the type that is "
               "stored");
        return;
    }
}

void BorrowPass::store_into(const Place& place, const Loans& value,
                            source::SourceSpan span)
{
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
            if (const auto temp = flow_.temps.find(l.id);
                temp != flow_.temps.end())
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

bool BorrowPass::shares_with(LocalId id, const Loan& made_from) const
{
    if ((made_from.kind != OriginKind::Local &&
         made_from.kind != OriginKind::Outside) ||
        made_from.id >= fn_->locals.size())
        return false;
    RefTypes own;
    collect_ref_types(fn_->locals[id].type, own);
    const TypeId source = fn_->locals[made_from.id].type;
    if (made_from.kind == OriginKind::Outside &&
        target_of(source).type == kInvalidTypeId) {
        RefTypes theirs;
        collect_ref_types(source, theirs);
        return !fits(own, theirs, Handing::Returned);
    }
    const TypeId target = made_from.kind == OriginKind::Local
                              ? source
                              : target_of(source).type;
    return std::ranges::none_of(own.types, [&](TypeId ref) {
        return target_of(ref).type == target;
    });
}

void BorrowPass::store_in_local(LocalId id, const Loans& value,
                                source::SourceSpan span)
{
    if (!holds_ref_local(id))
        return;
    const bool is_captured =
        std::ranges::contains(fn_->capture_unpack_locals, id);
    const bool is_shared =
        std::holds_alternative<AnyType>(mod_.types.get(fn_->locals[id].type).kind);
    const auto is_passed = [&](const Loan& l) {
        return l.is_local() ||
               (l.kind == OriginKind::Outside &&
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

std::string BorrowPass::single_coroutine_type(TypeId id,
                                              std::set<TypeId>& seen) const
{
    if (id == kInvalidTypeId || !seen.insert(id).second)
        return {};
    const auto first_of = [&](const std::vector<TypeId>& ids) {
        for (const TypeId t : ids) {
            if (auto n = single_coroutine_type(t, seen); !n.empty())
                return n;
        }
        return std::string{};
    };
    return std::visit(
        [&](const auto& k) -> std::string {
            using T = std::decay_t<decltype(k)>;
            if constexpr (std::is_same_v<T, StructType>) {
                const auto& hs = mod_.structs[k.struct_id];
                const bool has_raw = std::ranges::contains(
                    hs.fields, mod_.types.raw_ptr_ty(), &HirStructField::type);
                if (hs.coroutines == CoroutineUse::One ||
                    (has_raw && hs.coroutines == CoroutineUse::ByFields))
                    return mod_.types.to_string(id);
                std::vector<TypeId> parts = hs.type_args;
                for (const auto& f : hs.fields)
                    parts.push_back(f.type);
                return first_of(parts);
            } else if constexpr (std::is_same_v<T, EnumType>) {
                const auto& he = mod_.enums[k.enum_id];
                std::vector<TypeId> parts = he.type_args;
                for (const auto& v : he.variants)
                    parts.insert(parts.end(), v.payload.begin(),
                                 v.payload.end());
                return first_of(parts);
            } else if constexpr (std::is_same_v<T, InterfaceType>) {
                return mod_.interfaces[k.iface_id].is_sendable
                           ? std::string{}
                           : mod_.types.to_string(id);
            } else if constexpr (std::is_same_v<T, PointerType>) {
                return single_coroutine_type(k.pointee, seen);
            } else if constexpr (std::is_same_v<T, SliceType> ||
                                 std::is_same_v<T, ArrayType>) {
                return single_coroutine_type(k.elem, seen);
            } else if constexpr (std::is_same_v<T, TupleType>) {
                return first_of(k.elems);
            } else if constexpr (std::is_same_v<T, UnionType>) {
                return first_of(k.members);
            } else {
                return {};
            }
        },
        mod_.types.get(id).kind);
}

void BorrowPass::check_sendable(const Loans& loans, source::SourceSpan span,
                                std::string_view what)
{
    if (loans.empty())
        return;
    report(Code::S0043,
           support::format("{} cannot hold a reference", what),
           span,
           "send an owned value; to share one, use Arc![Mutex![T]]");
}

TypeId BorrowPass::param_type(const HirCall& call, std::size_t i,
                              TypeId fallback) const
{
    if (call.callee_expr != nullptr || call.callee_name == kInterfaceCall) {
        const auto* ft = std::get_if<FunctionType>(
            &mod_.types
                 .get(call.callee_expr != nullptr ? call.callee_expr->type
                                                  : call.type_arg)
                 .kind);
        if (ft != nullptr && i < ft->params.size())
            return ft->params[i];
        return fallback;
    }
    const auto it = functions_.find(call.callee_name);
    if (it == functions_.end() || i >= it->second->params.size())
        return fallback;
    const LocalId id = it->second->params[i];
    return id < it->second->locals.size() ? it->second->locals[id].type
                                          : fallback;
}

void BorrowPass::check_call_conflicts(const std::vector<PassedValue>& values,
                                      source::SourceSpan span)
{
    for (std::size_t i = 0; i < values.size(); ++i) {
        for (const Loan& a : values[i].loans) {
            if (a.kind != OriginKind::Local || !a.is_mut ||
                a.ended != Ended::No)
                continue;
            for (std::size_t j = 0; j < values.size(); ++j) {
                if (j == i)
                    continue;
                for (const Loan& b : values[j].loans) {
                    if (b.kind == OriginKind::Local && b.id == a.id) {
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

void check_borrows(hir::HirModule& mod, diag::DiagnosticEngine& diag)
{
    BorrowPass(mod, diag).run();
}

} // namespace slang::sema
