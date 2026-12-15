/// @file
/// @brief Implementation of the reference checks (`check_borrows`).

#include "borrow_check.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <format>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <variant>
#include <vector>

#include "slang/hir/drop_info.hpp"

namespace slang::sema {

namespace {

using namespace slang::hir;

/// @brief What a reference points into.
enum class OriginKind : std::uint8_t {
    Local,   ///< The storage of a variable of this function.
    Temp,    ///< A temporary, which ends with its statement.
    Outside, ///< What a parameter refers to; outlives the function.
    Region,  ///< The memory of a region block, named by its LocalId.
    Frame,   ///< A temporary with nothing to destroy: its stack slot lasts
             ///< until the function returns.
};

/// @brief Why a loan ended.
enum class Ended : std::uint8_t {
    No,      ///< Still valid.
    Changed, ///< The target was assigned, moved, or lent `*mut`.
    Used,    ///< The target was used while lent `*mut`.
    Gone,    ///< The target went out of scope.
};

/// @brief One reference a value may hold.
struct Loan {
    OriginKind kind = OriginKind::Outside;
    std::uint32_t id = 0;   ///< LocalId (of the parameter, for Outside) or
                            ///< temporary number.
    bool is_mut = false;    ///< Lent as `*mut`.
    /// For Outside: reached through a pointer stored in what the parameter
    /// points to, rather than in it directly.
    bool deep = false;
    std::uint32_t stamp = 0; ///< Creation order, for the two-phase rule.
    Ended ended = Ended::No;
    source::SourceSpan ended_at{}; ///< Where it ended.

    [[nodiscard]] bool same_target(const Loan& o) const
    {
        return kind == o.kind && id == o.id && is_mut == o.is_mut &&
               deep == o.deep;
    }
    [[nodiscard]] bool is_local() const
    {
        return kind != OriginKind::Outside;
    }
};

using Loans = std::vector<Loan>;

/// @brief Adds @p loan to @p set; a loan that may have ended stays ended.
void add_loan(Loans& set, const Loan& loan)
{
    for (Loan& l : set) {
        if (l.same_target(loan)) {
            if (l.ended == Ended::No && loan.ended != Ended::No) {
                l.ended = loan.ended;
                l.ended_at = loan.ended_at;
            }
            return;
        }
    }
    set.push_back(loan);
}

/// @brief Adds every loan of @p from to @p to.
void add_loans(Loans& to, const Loans& from)
{
    for (const Loan& l : from)
        add_loan(to, l);
}

/// @brief Loans of every variable at one program point.
struct Flow {
    std::vector<Loans> loans; ///< Indexed by LocalId.
    bool reachable = false;   ///< `false` when no path gets here.

    /// @brief Joins the state of another path into this one.
    void merge(const Flow& other)
    {
        if (!other.reachable)
            return;
        if (!reachable) {
            *this = other;
            return;
        }
        for (std::size_t i = 0; i < loans.size(); ++i)
            add_loans(loans[i], other.loans[i]);
    }
};

/// @brief Construct that `yield`, `break`, or `continue` may target.
struct Frame {
    std::string label;
    bool is_loop = false;
    std::size_t declared_mark = 0; ///< Locals declared inside start here.
    Flow exits;     ///< Joined states of `yield`/`break` paths.
    Flow continues; ///< Joined states of `continue` paths.
    Loans result;   ///< Loans of the yielded values.
};

/// @brief Checks the functions of one module.
class BorrowPass {
public:
    BorrowPass(const HirModule& mod, diag::DiagnosticEngine& diag)
        : mod_(mod), diag_(diag)
    {
        for (const auto& fn : mod_.functions)
            functions_.emplace(fn.name, &fn);
    }

    void run()
    {
        for (const auto& fn : mod_.functions) {
            if (fn.body != nullptr && !fn.is_extern)
                visit_function(fn);
        }
    }

private:
    // ------------------------------------------------------------------
    // Setup and reporting
    // ------------------------------------------------------------------

    void visit_function(const HirFunction& fn)
    {
        fn_ = &fn;
        frames_.clear();
        declared_.clear();
        pending_.clear();
        next_temp_ = 0;
        stamp_ = 0;
        holds_ref_.assign(fn.locals.size(), 0);
        alias_.assign(fn.locals.size(), std::nullopt);
        is_region_.assign(fn.locals.size(), 0);
        is_task_.assign(fn.locals.size(), 0);
        for (std::size_t i = 0; i < fn.locals.size(); ++i) {
            holds_ref_[i] = holds_reference(fn.locals[i].type) ? 1 : 0;
            is_task_[i] = std::holds_alternative<TaskType>(
                              mod_.types.get(fn.locals[i].type).kind)
                              ? 1
                              : 0;
        }
        flow_ = Flow{.loans = std::vector<Loans>(fn.locals.size()),
                     .reachable = true};
        // What the caller passes in lives longer than this call.
        const auto outside = [&](LocalId id) {
            if (id < fn.locals.size() && holds_ref_[id] != 0)
                flow_.loans[id].push_back(
                    Loan{.kind = OriginKind::Outside, .id = id});
        };
        for (const LocalId id : fn.params)
            outside(id);
        for (const LocalId id : fn.capture_unpack_locals)
            outside(id);
        visit_block(fn.body.get());
    }

    [[nodiscard]] bool holds_reference(TypeId type) const
    {
        return type_holds_reference(mod_, type);
    }

    [[nodiscard]] bool holds_ref_local(LocalId id) const
    {
        return id < holds_ref_.size() && holds_ref_[id] != 0;
    }

    /// @brief Reports an error once, however often its code is revisited.
    void report(std::string code, std::string message, source::SourceSpan span,
                std::string hint = {})
    {
        if (reported_
                .emplace(code, span.start.file, span.start.offset, span.length,
                         message)
                .second) {
            diag_.report_error(std::move(code), std::move(message), span,
                               std::move(hint));
        }
    }

    /// @brief Names what a loan points into, for messages.
    [[nodiscard]] std::string target_name(const Loan& l) const
    {
        if (l.kind == OriginKind::Local && l.id < fn_->locals.size())
            return std::format("'{}'", fn_->locals[l.id].name);
        if (l.kind == OriginKind::Region && l.id < fn_->locals.size())
            return std::format("region '{}'", fn_->locals[l.id].name);
        if (l.kind == OriginKind::Outside && l.id < fn_->locals.size())
            return std::format("what '{}' points to", fn_->locals[l.id].name);
        return "a temporary value";
    }

    [[nodiscard]] static std::string line_of(source::SourceSpan span)
    {
        return std::format("line {}", span.start.line);
    }

    /// @brief Reports the loans of @p loans that have ended, then forgets them
    ///        so that each is reported once.
    /// @param loans Loans of the value being used.
    /// @param what Name of the value, for the message.
    /// @param span Where it is used.
    void check_use(Loans& loans, std::string_view what, source::SourceSpan span)
    {
        std::erase_if(loans, [&](const Loan& l) {
            if (l.ended == Ended::No)
                return false;
            report_ended(l, what, span);
            return true;
        });
    }

    void report_ended(const Loan& l, std::string_view what,
                      source::SourceSpan span)
    {
        const std::string target = target_name(l);
        switch (l.ended) {
        case Ended::Gone:
            report("S0041",
                   std::format("{} refers to {}, which no longer exists", what,
                               target),
                   span,
                   l.kind == OriginKind::Temp
                       ? std::format("the temporary ended at {}; keep it in a "
                                     "variable first",
                                     line_of(l.ended_at))
                       : std::format("{} ended at {}; keep the value in a "
                                     "longer-lived place, or use an owned copy",
                                     target, line_of(l.ended_at)));
            return;
        case Ended::Changed:
            report("S0042",
                   std::format("{} refers to {}, which was changed while it was "
                               "still in use",
                               what, target),
                   span,
                   std::format("{} was changed, moved, or lent '*mut' at {}; "
                               "use the reference before that",
                               target, line_of(l.ended_at)));
            return;
        case Ended::Used:
            report("S0042",
                   std::format("{} can change {}, which was used elsewhere "
                               "while it was still in use",
                               what, target),
                   span,
                   std::format("{} was used directly at {}; while a '*mut' "
                               "reference is in use, go through it",
                               target, line_of(l.ended_at)));
            return;
        case Ended::No:
            return;
        }
    }

    /// @brief Reports local loans in a value that leaves for a place that
    ///        outlives this function.
    void check_escape(const Loans& loans, source::SourceSpan span,
                      std::string_view where)
    {
        for (const Loan& l : loans) {
            if (!l.is_local())
                continue;
            report("S0041",
                   std::format("{} refers to {}, which ends with this function",
                               where, target_name(l)),
                   span,
                   "return or store an owned value instead, such as "
                   "'String(s)', a copy, or 'Owned(value)'");
            return;
        }
    }

    // ------------------------------------------------------------------
    // Loans
    // ------------------------------------------------------------------

    /// @brief Ends the loans on @p origin that an access ends.
    /// @param kind Local or temporary.
    /// @param id Its number.
    /// @param write `true` for a change, move, `*mut` loan, or end of scope:
    ///        every loan ends. `false` for a read: only `*mut` loans end.
    /// @param why Reason recorded in the loans.
    /// @param span Where it happens.
    /// @param skip Loans that are not ended, or null.
    /// @param deep_only Only end loans reached through stored pointers.
    void end_loans(OriginKind kind, std::uint32_t id, bool write, Ended why,
                   source::SourceSpan span, const Loans* skip = nullptr,
                   bool deep_only = false)
    {
        const auto end_in = [&](Loans& set, std::size_t holder) {
            if (&set == skip)
                return;
            for (Loan& l : set) {
                if (l.kind != kind || l.id != id || l.ended != Ended::No ||
                    (!write && !l.is_mut) || (deep_only && !l.deep))
                    continue;
                // A running task uses its loans all along: the conflict is
                // reported here, once, rather than at `wait`.
                if (holder < is_task_.size() && is_task_[holder] != 0 &&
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
        for (Loans* set : pending_)
            end_in(*set, static_cast<std::size_t>(-1));
    }

    void report_task_conflict(const Loan& l, std::size_t task,
                              source::SourceSpan span)
    {
        report("S0043",
               std::format("{} is used here while task '{}' may still be "
                           "using it",
                           target_name(l), fn_->locals[task].name),
               span,
               std::format("'wait {}' first; to share a value that changes, "
                           "use a Mutex, atomics, or a channel",
                           fn_->locals[task].name));
    }

    /// @brief Records a read of local @p id.
    void read_local(LocalId id, source::SourceSpan span)
    {
        end_loans(OriginKind::Local, id, false, Ended::Used, span);
    }

    /// @brief Records a change of local @p id.
    void write_local(LocalId id, source::SourceSpan span)
    {
        end_loans(OriginKind::Local, id, true, Ended::Changed, span);
    }

    [[nodiscard]] Loan new_loan(OriginKind kind, std::uint32_t id, bool is_mut)
    {
        return Loan{.kind = kind, .id = id, .is_mut = is_mut, .stamp = stamp_++};
    }

    [[nodiscard]] Loan new_temp() { return new_loan(OriginKind::Temp, next_temp_++, false); }

    /// @brief Returns what a value read through a pointer with @p ptr may
    ///        refer to: what the pointed-to variables refer to.
    [[nodiscard]] Loans through(const Loans& ptr) const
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
                // What a region holds points into the region.
                add_loan(out, l);
            }
        }
        return out;
    }

    /// @brief Ends every loan on the locals declared since @p mark.
    void end_scope(std::size_t mark, source::SourceSpan span)
    {
        for (std::size_t i = mark; i < declared_.size(); ++i) {
            end_loans(OriginKind::Local, declared_[i], true, Ended::Gone, span);
            if (is_region_[declared_[i]] != 0)
                end_loans(OriginKind::Region, declared_[i], true, Ended::Gone,
                          span);
        }
    }

    /// @brief Ends the temporaries created since @p mark.
    void end_temps(std::uint32_t mark, source::SourceSpan span)
    {
        for (std::uint32_t t = mark; t < next_temp_; ++t)
            end_loans(OriginKind::Temp, t, true, Ended::Gone, span);
    }

    void declare(LocalId id) { declared_.push_back(id); }

    // ------------------------------------------------------------------
    // Control flow
    // ------------------------------------------------------------------

    [[nodiscard]] std::size_t find_frame(std::string_view label,
                                         bool must_be_loop) const
    {
        for (std::size_t i = frames_.size(); i > 0; --i) {
            const Frame& f = frames_[i - 1];
            if (label.empty() ? f.is_loop == must_be_loop : f.label == label)
                return i - 1;
        }
        return frames_.size();
    }

    /// @brief Ends the current path with a jump out of @p label's construct.
    /// @param value Loans of the carried value, for `yield`.
    void jump(std::string_view label, bool must_be_loop, bool is_continue,
              Loans value, source::SourceSpan span)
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

    void push_frame(std::string_view label, bool is_loop = false)
    {
        frames_.push_back(Frame{.label = std::string(label),
                                .is_loop = is_loop,
                                .declared_mark = declared_.size(),
                                .exits = {},
                                .continues = {},
                                .result = {}});
    }

    /// @brief Closes the innermost construct; returns its yielded loans.
    Loans pop_frame(source::SourceSpan span)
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

    // ------------------------------------------------------------------
    // Statements
    // ------------------------------------------------------------------

    void visit_block(const HirBlock* blk)
    {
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

    void visit_stmt(const HirStmt& stmt)
    {
        const std::uint32_t temps = next_temp_;
        std::visit([this](const auto& s) { visit_stmt_kind(s); }, stmt.kind);
        if (flow_.reachable)
            end_temps(temps, stmt_span(stmt));
    }

    [[nodiscard]] static source::SourceSpan stmt_span(const HirStmt& stmt)
    {
        return std::visit(
            [](const auto& s) -> source::SourceSpan {
                using T = std::decay_t<decltype(s)>;
                if constexpr (std::is_same_v<T, HirLocalInit>)
                    return s.init != nullptr ? s.init->span
                                             : source::SourceSpan{};
                else if constexpr (std::is_same_v<T, HirAssign>)
                    return s.target != nullptr ? s.target->span
                                               : source::SourceSpan{};
                else if constexpr (std::is_same_v<T, HirExprStmt>)
                    return s.expr != nullptr ? s.expr->span
                                             : source::SourceSpan{};
                else if constexpr (std::is_same_v<T, HirBlock>)
                    return s.span;
                else
                    return source::SourceSpan{};
            },
            stmt.kind);
    }

    void visit_stmt_kind(const HirLocalInit& s)
    {
        Loans value = eval(s.init.get());
        if (s.local_id >= flow_.loans.size())
            return;
        const source::SourceSpan span =
            s.init != nullptr ? s.init->span : source::SourceSpan{};
        // A new variable: references into a previous one (a loop) end.
        end_loans(OriginKind::Local, s.local_id, true, Ended::Gone, span);
        flow_.loans[s.local_id] =
            holds_ref_local(s.local_id) ? std::move(value) : Loans{};
        declare(s.local_id);
    }

    void visit_stmt_kind(const HirAssign& s)
    {
        if (s.target == nullptr)
            return;
        Loans value = eval(s.value.get());
        const HirExpr& target = *s.target;
        if (const auto* lref = std::get_if<HirLocalRef>(&target.kind)) {
            const LocalId id = lref->local_id;
            if (id >= flow_.loans.size())
                return;
            write_local(id, target.span);
            if (s.op == ast::AssignOp::Assign)
                flow_.loans[id] = holds_ref_local(id) ? std::move(value)
                                                      : Loans{};
            return;
        }
        // A field or element: the place keeps its other references too.
        const Place place = eval_place(target, true);
        if (!holds_reference(target.type))
            return;
        store_into(place, value, target.span);
    }

    /// @brief Where a place lives: in a variable of this function, or behind
    ///        the given pointer loans.
    struct Place {
        std::optional<LocalId> local; ///< Root variable, when not behind a pointer.
        Loans behind;                 ///< Pointer loans otherwise.
        bool is_temp = false;         ///< An rvalue held in a temporary.
        Loans temp;                   ///< Loan on that temporary.
    };

    /// @brief Adds @p value's loans to what the place may refer to.
    void store_into(const Place& place, const Loans& value,
                    source::SourceSpan span)
    {
        if (place.local.has_value()) {
            add_loans(flow_.loans[*place.local], value);
            return;
        }
        for (const Loan& l : place.behind) {
            if (l.kind == OriginKind::Local && l.id < flow_.loans.size())
                add_loans(flow_.loans[l.id], value);
            else if (l.kind == OriginKind::Outside)
                check_escape(value, span, "the stored value");
        }
    }

    void visit_stmt_kind(const HirChanSend& s)
    {
        (void)eval(s.channel.get());
        const Loans value = eval(s.value.get());
        if (s.value != nullptr) {
            check_sendable(value, s.value->span, "a value sent on a channel");
            check_one_coroutine(s.value->type, s.value->span);
        }
    }

    /// @brief Rejects values that belong to one coroutine, such as cells and
    ///        `Rc`, in or behind a value another coroutine receives.
    void check_one_coroutine(TypeId type, source::SourceSpan span)
    {
        std::set<TypeId> seen;
        if (const std::string name = single_coroutine_type(type, seen);
            !name.empty()) {
            report("S0043",
                   std::format("'{}' belongs to one coroutine and cannot reach "
                               "another",
                               name),
                   span, "share a Mutex or atomics through Arc instead");
        }
    }

    /// @brief Finds a cell or `Rc` reachable from a value of type @p id,
    ///        through pointers too; returns its name, or an empty string.
    [[nodiscard]] std::string single_coroutine_type(TypeId id,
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
                    for (const std::string_view prefix :
                         {"std.core.Cell", "std.core.RefCell", "std.core.Rc"}) {
                        if (k.name.starts_with(prefix) &&
                            (k.name.size() == prefix.size() ||
                             k.name.substr(prefix.size()).starts_with("__")))
                            return mod_.types.to_string(id);
                    }
                    const auto& hs = mod_.structs[k.struct_id];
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

    /// @brief Rejects references in a value that another coroutine receives.
    void check_sendable(const Loans& loans, source::SourceSpan span,
                        std::string_view what)
    {
        if (loans.empty())
            return;
        report("S0043",
               std::format("{} cannot hold a reference", what),
               span,
               "send an owned value; to share one, use Arc![Mutex![T]]");
    }

    void visit_stmt_kind(const HirReturn& s)
    {
        const Loans value = eval(s.value.get());
        // Returning the active region itself is reported by sema (S0039).
        const auto* lref = s.value != nullptr
                               ? std::get_if<HirLocalRef>(&s.value->kind)
                               : nullptr;
        if (s.value != nullptr &&
            (lref == nullptr || lref->local_id >= is_region_.size() ||
             is_region_[lref->local_id] == 0))
            check_escape(value, s.value->span, "the returned value");
        flow_.reachable = false;
    }

    void visit_stmt_kind(const HirBreak& s)
    {
        jump(s.label, true, false, {}, {});
    }

    void visit_stmt_kind(const HirContinue& s)
    {
        jump(s.label, true, true, {}, {});
    }

    void visit_stmt_kind(const HirYield& s)
    {
        Loans value = eval(s.value.get());
        jump(s.label, false, false, std::move(value),
             s.value != nullptr ? s.value->span : source::SourceSpan{});
    }

    void visit_stmt_kind(const HirExprStmt& s)
    {
        if (s.expr == nullptr)
            return;
        const Loans value = eval(s.expr.get());
        // A coroutine whose task is dropped right away is never waited for.
        if (const auto* call = std::get_if<HirCall>(&s.expr->kind);
            call != nullptr && call->is_coro_spawn)
            check_sendable(value, s.expr->span,
                           "a coroutine that is not waited for");
    }

    void visit_stmt_kind(const HirBlock& s) { visit_block(&s); }

    void visit_stmt_kind(const HirFor& f)
    {
        const std::size_t mark = declared_.size();
        const std::uint32_t temps = next_temp_;
        if (f.init != nullptr)
            visit_stmt(*f.init);
        Loans items;
        const bool in_place = f.item_local.has_value() &&
                              !f.iterable_is_channel && f.range_end == nullptr &&
                              f.iterable != nullptr;
        if (in_place) {
            // Items of an array or slice are named where they are.
            const Place place = is_array(f.iterable->type)
                                    ? eval_place(*f.iterable, false)
                                    : behind(eval(f.iterable.get()));
            items = place_value(place);
            alias_[*f.item_local] = place_as_loans(place);
        } else {
            (void)eval(f.iterable.get());
        }
        (void)eval(f.range_end.get());
        if (f.index_local.has_value())
            declare(*f.index_local);
        if (f.item_local.has_value())
            declare(*f.item_local);

        push_frame(f.label, true);
        const Flow entry = flow_;
        Flow back_edge;
        Flow normal_exit;
        for (int round = 0; round < 2; ++round) {
            flow_ = entry;
            flow_.merge(back_edge);
            (void)eval(f.condition.get());
            if (f.mode != HirFor::Mode::Infinite &&
                (f.condition != nullptr || f.mode == HirFor::Mode::Range))
                normal_exit.merge(flow_);
            if (f.item_local.has_value() && flow_.reachable &&
                holds_ref_local(*f.item_local))
                flow_.loans[*f.item_local] = items;
            visit_block(f.body.get());
            flow_.merge(frames_.back().continues);
            if (f.post != nullptr)
                visit_stmt(*f.post);
            back_edge = flow_;
        }
        Frame frame = std::move(frames_.back());
        frames_.pop_back();

        flow_ = normal_exit;
        visit_block(f.then_block.get());
        flow_.merge(frame.exits);
        visit_block(f.finally_block.get());
        const source::SourceSpan end =
            f.body != nullptr ? f.body->span : source::SourceSpan{};
        if (flow_.reachable) {
            end_scope(mark, end);
            end_temps(temps, end);
        }
        declared_.resize(mark);
    }

    // ------------------------------------------------------------------
    // Expressions
    // ------------------------------------------------------------------

    /// @brief Returns whether @p type is `*u8` or `*mut u8`: raw memory.
    [[nodiscard]] bool is_raw_bytes(TypeId type) const
    {
        if (type == kInvalidTypeId)
            return false;
        const auto* pt = std::get_if<PointerType>(&mod_.types.get(type).kind);
        if (pt == nullptr)
            return false;
        const auto* u =
            std::get_if<UnsignedIntType>(&mod_.types.get(pt->pointee).kind);
        return u != nullptr && u->bits == 8;
    }

    [[nodiscard]] bool is_array(TypeId type) const
    {
        return type != kInvalidTypeId &&
               std::holds_alternative<ArrayType>(mod_.types.get(type).kind);
    }

    /// @brief Evaluates @p expr and returns the loans its value holds.
    Loans eval(const HirExpr* expr)
    {
        if (expr == nullptr || !flow_.reachable)
            return {};
        Loans out = std::visit(
            [&](const auto& e) { return eval_kind(*expr, e); }, expr->kind);
        // Raw memory (`*mut u8`) is managed by hand, not by these rules.
        if (!holds_reference(expr->type) ||
            (is_raw_bytes(expr->type) &&
             !std::holds_alternative<HirAddrOf>(expr->kind)))
            out.clear();
        return out;
    }

    template <typename T>
    Loans eval_kind(const HirExpr&, const T&)
    {
        static_assert(std::is_same_v<T, HirIntLit> ||
                      std::is_same_v<T, HirFloatLit> ||
                      std::is_same_v<T, HirCharLit> ||
                      std::is_same_v<T, HirStringLit> ||
                      std::is_same_v<T, HirBoolLit> ||
                      std::is_same_v<T, HirGlobalRef>);
        return {};
    }

    Loans eval_kind(const HirExpr& expr, const HirLocalRef& ref)
    {
        const LocalId id = ref.local_id;
        if (id >= flow_.loans.size())
            return {};
        if (holds_ref_local(id))
            check_use(flow_.loans[id], std::format("'{}'", ref.name), expr.span);
        if (ref.is_move)
            write_local(id, expr.span);
        else
            read_local(id, expr.span);
        return flow_.loans[id];
    }

    Loans eval_kind(const HirExpr& expr, const HirUnary& u)
    {
        Loans v = eval(u.operand.get());
        const auto* lref = u.operand != nullptr
                               ? std::get_if<HirLocalRef>(&u.operand->kind)
                               : nullptr;
        if (u.op == ast::UnaryOp::Move && lref != nullptr)
            write_local(lref->local_id, expr.span);
        // A finished task no longer uses what it was given.
        if (u.op == ast::UnaryOp::Wait && lref != nullptr &&
            lref->local_id < flow_.loans.size()) {
            flow_.loans[lref->local_id].clear();
        }
        if (u.op == ast::UnaryOp::ChanRecv)
            return {};
        return v;
    }

    Loans eval_kind(const HirExpr&, const HirBinary& b)
    {
        (void)eval(b.lhs.get());
        if (b.op != ast::BinaryOp::And && b.op != ast::BinaryOp::Or) {
            (void)eval(b.rhs.get());
            return {};
        }
        const Flow skipped = flow_;
        (void)eval(b.rhs.get());
        flow_.merge(skipped);
        return {};
    }

    Loans eval_kind(const HirExpr&, const HirCast& c)
    {
        return eval(c.operand.get());
    }

    /// @brief Returns whether a call lends its arguments instead of taking
    ///        them, like the ownership pass decides.
    [[nodiscard]] bool lends_args(const HirCall& call) const
    {
        const std::string& name = call.callee_name;
        if (name.empty() || name == "__slang_drop" || name == "dbg" ||
            name == "__slang_region_alloc")
            return false;
        const auto it = functions_.find(name);
        return it == functions_.end() || it->second->is_extern ||
               !it->second->intrinsic_name.empty();
    }

    /// @brief Returns whether a builtin changes the `String` it is given first.
    [[nodiscard]] static bool changes_first_arg(std::string_view name)
    {
        return name == "__slang_string_push" ||
               name == "__slang_string_push_char" ||
               name == "__slang_string_clear" || name == "__slang_drop";
    }

    Loans eval_kind(const HirExpr& expr, const HirCall& call)
    {
        const std::uint32_t start = stamp_;
        Loans callee = eval(call.callee_expr.get());
        (void)eval(call.region_override.get());
        if (call.callee_name == "__slang_size_of")
            return {};

        const bool lends = lends_args(call);
        std::vector<Loans> args(call.args.size());
        for (Loans& a : args)
            pending_.push_back(&a);
        for (std::size_t i = 0; i < call.args.size(); ++i) {
            const HirExpr* arg = call.args[i].get();
            if (arg == nullptr)
                continue;
            // A builtin may hand back a view of an owned value it was lent.
            if (lends && type_needs_drop(mod_, arg->type) &&
                !holds_reference(arg->type)) {
                const bool changes =
                    i == 0 && changes_first_arg(call.callee_name);
                args[i] = place_loans(*arg, changes);
                if (changes) {
                    for (Loan& l : args[i])
                        l.is_mut = true;
                }
            } else {
                args[i] = eval(arg);
            }
        }
        pending_.resize(pending_.size() - args.size());

        // Two-phase: what one argument reads does not end what another,
        // made in this same call, borrowed.
        for (Loans& a : args) {
            for (Loan& l : a) {
                if (l.stamp >= start && l.ended == Ended::Used)
                    l.ended = Ended::No;
            }
        }
        // Handing on a `*mut` it holds lends the target again: other
        // references to it end, as for `x.&mut`. Allocating in a region
        // leaves what it already holds in place.
        const bool keeps_targets = call.callee_name == "__slang_region_alloc";
        for (std::size_t i = 0; i < args.size() && !keeps_targets; ++i) {
            const HirExpr* arg = call.args[i].get();
            if (arg == nullptr || std::holds_alternative<HirAddrOf>(arg->kind))
                continue;
            const auto* pt = std::get_if<PointerType>(
                &mod_.types.get(param_type(call, i, arg->type)).kind);
            if (pt == nullptr || !pt->is_mut)
                continue;
            const HirExpr* base = arg;
            while (const auto* cast = std::get_if<HirCast>(&base->kind)) {
                if (cast->operand == nullptr)
                    break;
                base = cast->operand.get();
            }
            const auto* lref = std::get_if<HirLocalRef>(&base->kind);
            const Loans* own = lref != nullptr && lref->local_id < flow_.loans.size()
                                   ? &flow_.loans[lref->local_id]
                                   : nullptr;
            // The other arguments see the change; this one keeps its loan.
            for (std::size_t j = 0; j < args.size(); ++j) {
                if (j != i)
                    pending_.push_back(&args[j]);
            }
            for (const Loan& l : args[i]) {
                if (l.kind == OriginKind::Local || l.kind == OriginKind::Outside)
                    end_loans(l.kind, l.id, true, Ended::Changed, arg->span,
                              own, l.deep);
            }
            pending_.resize(pending_.size() - (args.size() - 1));
        }
        check_call_conflicts(args, expr.span);
        for (std::size_t i = 0; i < args.size(); ++i) {
            if (call.args[i] != nullptr)
                check_use(args[i], "this argument", call.args[i]->span);
        }

        // A `*mut` parameter may keep the references passed with it.
        for (std::size_t i = 0; i < args.size(); ++i) {
            const HirExpr* arg = call.args[i].get();
            if (arg == nullptr)
                continue;
            const auto* pt = std::get_if<PointerType>(
                &mod_.types.get(param_type(call, i, arg->type)).kind);
            if (pt == nullptr || !pt->is_mut || !holds_reference(pt->pointee))
                continue;
            Loans others;
            for (std::size_t j = 0; j < args.size(); ++j) {
                if (j != i && call.args[j] != nullptr &&
                    may_store(pt->pointee, call.args[j]->type))
                    add_loans(others, args[j]);
            }
            const Place place{.local = std::nullopt,
                              .behind = args[i],
                              .is_temp = false,
                              .temp = {}};
            store_into(place, others, arg->span);
        }

        // Raw memory (`*mut u8`) comes from an allocator, not from a variable.
        if (is_raw_bytes(expr.type))
            return {};
        if (call.is_coro_spawn) {
            for (const auto& arg : call.args) {
                if (arg != nullptr)
                    check_one_coroutine(arg->type, arg->span);
            }
        }
        Loans out = std::move(callee);
        for (const Loans& a : args)
            add_loans(out, a);
        return out;
    }

    /// @brief Returns whether a value of type @p place can keep a reference
    ///        taken from a value of type @p value: whether they have a
    ///        reference type in common, or @p place can hold any.
    [[nodiscard]] bool may_store(TypeId place, TypeId value) const
    {
        RefTypes in_place;
        RefTypes in_value;
        collect_ref_types(place, in_place);
        collect_ref_types(value, in_value);
        if (in_place.any || in_value.any)
            return !in_place.types.empty() || in_place.any;
        return std::ranges::any_of(in_value.types, [&](TypeId t) {
            return in_place.types.contains(t);
        });
    }

    /// @brief Reference types a value may contain.
    struct RefTypes {
        std::set<TypeId> types; ///< Pointer, slice, and `str` types.
        bool any = false;       ///< Holds a value whose type is not known.
        std::set<TypeId> seen;  ///< Aggregates already visited.
    };

    void collect_ref_types(TypeId id, RefTypes& out) const
    {
        if (id == kInvalidTypeId || !out.seen.insert(id).second)
            return;
        std::visit(
            [&](const auto& k) {
                using T = std::decay_t<decltype(k)>;
                if constexpr (std::is_same_v<T, PointerType> ||
                              std::is_same_v<T, SliceType> ||
                              std::is_same_v<T, StrType>) {
                    out.types.insert(id);
                } else if constexpr (std::is_same_v<T, FunctionType> ||
                                     std::is_same_v<T, TaskType> ||
                                     std::is_same_v<T, AnyType> ||
                                     std::is_same_v<T, InterfaceType> ||
                                     std::is_same_v<T, TypeParamType>) {
                    out.any = true;
                } else if constexpr (std::is_same_v<T, StructType>) {
                    const auto& hs = mod_.structs[k.struct_id];
                    for (const TypeId a : hs.type_args)
                        collect_ref_types(a, out);
                    for (const auto& f : hs.fields) {
                        if (!f.is_raw)
                            collect_ref_types(f.type, out);
                    }
                } else if constexpr (std::is_same_v<T, EnumType>) {
                    const auto& he = mod_.enums[k.enum_id];
                    for (const TypeId a : he.type_args)
                        collect_ref_types(a, out);
                    for (const auto& v : he.variants) {
                        for (const TypeId p : v.payload)
                            collect_ref_types(p, out);
                    }
                } else if constexpr (std::is_same_v<T, TupleType>) {
                    for (const TypeId e : k.elems)
                        collect_ref_types(e, out);
                } else if constexpr (std::is_same_v<T, UnionType>) {
                    for (const TypeId m : k.members)
                        collect_ref_types(m, out);
                } else if constexpr (std::is_same_v<T, ArrayType>) {
                    collect_ref_types(k.elem, out);
                }
            },
            mod_.types.get(id).kind);
    }

    /// @brief Returns the type of parameter @p i of the called function.
    /// @param fallback Type of the argument, used when it is not known.
    [[nodiscard]] TypeId param_type(const HirCall& call, std::size_t i,
                                    TypeId fallback) const
    {
        if (call.callee_expr != nullptr) {
            const auto* ft = std::get_if<FunctionType>(
                &mod_.types.get(call.callee_expr->type).kind);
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

    /// @brief Reports a variable lent `*mut` and also lent otherwise to one call.
    void check_call_conflicts(const std::vector<Loans>& args,
                              source::SourceSpan span)
    {
        for (std::size_t i = 0; i < args.size(); ++i) {
            for (const Loan& a : args[i]) {
                if (a.kind != OriginKind::Local || !a.is_mut ||
                    a.ended != Ended::No)
                    continue;
                for (std::size_t j = 0; j < args.size(); ++j) {
                    if (j == i)
                        continue;
                    for (const Loan& b : args[j]) {
                        if (b.kind == OriginKind::Local && b.id == a.id) {
                            report("S0042",
                                   std::format("{} is lent as '*mut' and also "
                                               "lent to the same call",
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

    Loans eval_kind(const HirExpr&, const HirIndex& e)
    {
        Loans target = eval(e.target.get());
        (void)eval(e.index.get());
        if (e.target != nullptr && !is_array(e.target->type))
            return through(target);
        return target;
    }

    Loans eval_kind(const HirExpr&, const HirField& e)
    {
        Loans target = eval(e.target.get());
        return e.auto_deref ? through(target) : target;
    }

    Loans eval_kind(const HirExpr&, const HirDeref& e)
    {
        return through(eval(e.target.get()));
    }

    Loans eval_kind(const HirExpr&, const HirSlice& e)
    {
        Loans out;
        if (e.target != nullptr && is_array(e.target->type))
            out = place_loans(*e.target, false);
        else
            out = eval(e.target.get());
        (void)eval(e.start.get());
        (void)eval(e.end.get());
        return out;
    }

    Loans eval_kind(const HirExpr&, const HirAddrOf& e)
    {
        if (e.target == nullptr)
            return {};
        return place_loans(*e.target, e.is_mut);
    }

    /// @brief Evaluates a place and returns where it lives.
    /// @param expr The place.
    /// @param write `true` when it is changed or lent `*mut`.
    Place eval_place(const HirExpr& expr, bool write)
    {
        if (const auto* lref = std::get_if<HirLocalRef>(&expr.kind)) {
            const LocalId id = lref->local_id;
            if (id >= flow_.loans.size())
                return {};
            if (holds_ref_local(id))
                check_use(flow_.loans[id], std::format("'{}'", lref->name),
                          expr.span);
            if (alias_[id].has_value())
                return behind(*alias_[id]);
            if (write)
                write_local(id, expr.span);
            else
                read_local(id, expr.span);
            return Place{.local = id, .behind = {}, .is_temp = false, .temp = {}};
        }
        if (const auto* field = std::get_if<HirField>(&expr.kind);
            field != nullptr && field->target != nullptr) {
            if (field->auto_deref)
                return behind(eval(field->target.get()));
            return eval_place(*field->target, write);
        }
        if (const auto* index = std::get_if<HirIndex>(&expr.kind);
            index != nullptr && index->target != nullptr) {
            (void)eval(index->index.get());
            if (is_array(index->target->type))
                return eval_place(*index->target, write);
            return behind(eval(index->target.get()));
        }
        if (const auto* deref = std::get_if<HirDeref>(&expr.kind))
            return behind(eval(deref->target.get()));
        // Constants live as long as the program.
        if (std::holds_alternative<HirGlobalRef>(expr.kind) ||
            std::holds_alternative<HirStringLit>(expr.kind))
            return behind({});
        (void)eval(&expr);
        const bool ends = type_needs_drop(mod_, expr.type);
        return Place{.local = std::nullopt,
                     .behind = {},
                     .is_temp = true,
                     .temp = {ends ? new_temp()
                                   : new_loan(OriginKind::Frame, 0, false)}};
    }

    /// @brief Returns the loans held by the value stored in @p place.
    [[nodiscard]] Loans place_value(const Place& place) const
    {
        if (place.local.has_value())
            return flow_.loans[*place.local];
        return through(place.behind);
    }

    /// @brief Returns the loans of a reference to @p place, without creating
    ///        one when it is a variable.
    [[nodiscard]] Loans place_as_loans(const Place& place)
    {
        if (place.local.has_value())
            return {new_loan(OriginKind::Local, *place.local, false)};
        if (place.is_temp)
            return place.temp;
        return place.behind;
    }

    [[nodiscard]] static Place behind(Loans ptr)
    {
        return Place{.local = std::nullopt,
                     .behind = std::move(ptr),
                     .is_temp = false,
                     .temp = {}};
    }

    /// @brief Lends a place: returns the loans of a reference to it.
    Loans place_loans(const HirExpr& expr, bool is_mut)
    {
        Place place = eval_place(expr, is_mut);
        if (place.local.has_value())
            return {new_loan(OriginKind::Local, *place.local, is_mut)};
        if (place.is_temp)
            return place.temp;
        return place.behind;
    }

    Loans eval_kind(const HirExpr& expr, const HirTry& e)
    {
        Loans v = eval(e.target.get());
        if (fn_ != nullptr && holds_reference(fn_->ret_type))
            check_escape(v, expr.span, "the error returned by '?'");
        return v;
    }

    Loans eval_all(const std::vector<std::unique_ptr<HirExpr>>& exprs)
    {
        Loans out;
        for (const auto& e : exprs)
            add_loans(out, eval(e.get()));
        return out;
    }

    Loans eval_kind(const HirExpr&, const HirStructLit& e)
    {
        return eval_all(e.fields);
    }

    Loans eval_kind(const HirExpr&, const HirEnumLit& e)
    {
        return eval_all(e.payload);
    }

    Loans eval_kind(const HirExpr&, const HirArrayLit& e)
    {
        return eval_all(e.elements);
    }

    Loans eval_kind(const HirExpr&, const HirTupleLit& e)
    {
        return eval_all(e.elements);
    }

    Loans eval_kind(const HirExpr&, const HirFormatExpr& e)
    {
        for (const auto& part : e.parts)
            (void)eval(part.expr.get());
        return {};
    }

    Loans eval_kind(const HirExpr& expr, const HirClosure& e)
    {
        Loans out;
        for (std::size_t i = 0; i < e.capture_locals.size(); ++i) {
            const LocalId id = e.capture_locals[i];
            if (id >= flow_.loans.size())
                continue;
            if (is_capture_by_ref(mod_, e.capture_types[i],
                                  e.capture_is_move[i])) {
                read_local(id, expr.span);
                add_loan(out, new_loan(OriginKind::Local, id, false));
                continue;
            }
            if (holds_ref_local(id)) {
                check_use(flow_.loans[id],
                          std::format("'{}'", fn_->locals[id].name), expr.span);
                add_loans(out, flow_.loans[id]);
            }
            if (e.capture_is_move[i])
                write_local(id, expr.span);
        }
        return out;
    }

    Loans eval_kind(const HirExpr& expr, const HirIf& e)
    {
        push_frame(e.label);
        Flow done;
        Loans out;
        for (const auto& br : e.branches) {
            (void)eval(br.condition.get());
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

    Loans eval_kind(const HirExpr& expr, const HirMatch& e)
    {
        // A matched place is not copied: the bindings name its payload.
        Loans payload;
        std::optional<Loans> alias;
        if (e.scrutinee != nullptr && is_borrowed_value(*e.scrutinee)) {
            const Place place = eval_place(*e.scrutinee, false);
            payload = place_value(place);
            alias = place_as_loans(place);
        } else {
            payload = eval(e.scrutinee.get());
        }
        push_frame(e.label);
        const Flow entry = flow_;
        Flow done;
        for (const auto& arm : e.arms) {
            flow_ = entry;
            const std::size_t mark = declared_.size();
            for (const LocalId id : arm.bound_locals) {
                if (id >= flow_.loans.size())
                    continue;
                declare(id);
                alias_[id] = alias;
                flow_.loans[id] = holds_ref_local(id) ? payload : Loans{};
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

    Loans eval_kind(const HirExpr& expr, const HirSelect& e)
    {
        for (const auto& arm : e.arms) {
            (void)eval(arm.chan.get());
            const Loans sent = eval(arm.send_val.get());
            if (arm.send_val != nullptr)
                check_sendable(sent, arm.send_val->span,
                               "a value sent on a channel");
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

    Loans eval_kind(const HirExpr&, const HirBoxAny& e)
    {
        return eval(e.value.get());
    }

    Loans eval_kind(const HirExpr&, const HirUnionWrap& e)
    {
        return eval(e.value.get());
    }

    Loans eval_kind(const HirExpr& expr, const HirBlockExpr& e)
    {
        push_frame(e.label);
        visit_block(e.body.get());
        return pop_frame(expr.span);
    }

    Loans eval_kind(const HirExpr& expr, const HirRegionExpr& e)
    {
        (void)eval(e.capacity.get());
        Loans pool = eval(e.from.get());
        push_frame(e.label);
        if (e.region_local.has_value() &&
            *e.region_local < flow_.loans.size()) {
            // `r` points at this block's region, and at the pool it borrows.
            const LocalId r = *e.region_local;
            declare(r);
            Loans own = std::move(pool);
            is_region_[r] = 1;
            add_loan(own, new_loan(OriginKind::Region, r, false));
            flow_.loans[r] = std::move(own);
        }
        visit_block(e.body.get());
        return pop_frame(expr.span);
    }

    const HirModule& mod_;
    diag::DiagnosticEngine& diag_;
    std::unordered_map<std::string_view, const HirFunction*> functions_;
    std::set<std::tuple<std::string, std::uint32_t, std::size_t, std::size_t,
                        std::string>>
        reported_;
    const HirFunction* fn_ = nullptr;
    std::vector<char> holds_ref_; ///< Per local: its type holds a reference.
    std::vector<char> is_task_;   ///< Per local: it is a Task.
    std::vector<char> is_region_; ///< Per local: it names an active region.
    /// Per local: where a binding that names a place in the matched value or
    /// iterated array lives.
    std::vector<std::optional<Loans>> alias_;
    Flow flow_;
    std::vector<Frame> frames_;
    std::vector<LocalId> declared_; ///< Locals of the open scopes, in order.
    std::vector<Loans*> pending_;   ///< Loans not yet stored in a variable.
    std::uint32_t next_temp_ = 0;
    std::uint32_t stamp_ = 0;
};

} // namespace

void check_borrows(const hir::HirModule& mod, diag::DiagnosticEngine& diag)
{
    BorrowPass(mod, diag).run();
}

} // namespace slang::sema
