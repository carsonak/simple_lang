/// @file
/// @brief Implementation of the ownership pass (`check_ownership`).

#include "ownership.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <format>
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

/// @brief What the surrounding code does with an expression's value.
enum class Use {
    Borrow,  ///< Only looked at; a fresh value is destroyed afterwards.
    Consume, ///< Ownership is taken; locals need an explicit `move`.
    Exit,    ///< Ownership leaves the scope; locals move implicitly.
};

/// @brief Set of bindings that may have been moved at a program point.
struct Flow {
    std::vector<bool> moved; ///< Indexed by LocalId.
    bool reachable = false;  ///< `false` when no path gets here.

    /// @brief Joins the state of another path into this one.
    /// @param other State at the end of the other path.
    void merge(const Flow& other)
    {
        if (!other.reachable)
            return;
        if (!reachable) {
            *this = other;
            return;
        }
        for (std::size_t i = 0; i < moved.size(); ++i)
            moved[i] = moved[i] || other.moved[i];
    }
};

/// @brief Enclosing construct that `yield`, `break`, or `continue` may target.
struct Frame {
    std::string label;
    bool is_loop = false;
    bool has_finally = false;
    Flow exits;     ///< Joined states of `yield`/`break` paths.
    Flow continues; ///< Joined states of `continue` paths.
    Flow aborts;    ///< Joined states of paths leaving through `finally`.
};

/// @brief Checks and annotates the functions of one module.
class OwnershipPass {
public:
    OwnershipPass(HirModule& mod, diag::DiagnosticEngine& diag)
        : mod_(mod), diag_(diag)
    {
        for (const auto& fn : mod_.functions)
            functions_.emplace(fn.name, &fn);
    }

    void run()
    {
        for (auto& fn : mod_.functions)
            visit_function(fn);
    }

private:
    void visit_function(HirFunction& fn)
    {
        fn_ = &fn;
        frames_.clear();
        referring_locals_.clear();
        for (auto& loc : fn.locals)
            loc.needs_drop = type_needs_drop(mod_, loc.type);
        // Captured values belong to the closure environment, not to the call.
        for (const LocalId id : fn.capture_unpack_locals)
            bind_local(id, false);
        flow_ = Flow{.moved = std::vector<bool>(fn.locals.size(), false),
                     .reachable = true};
        visit_block(fn.body.get());
        if (fn.body != nullptr && flow_.reachable &&
            fn.ret_type != mod_.types.void_ty() &&
            fn.ret_type != mod_.types.error_ty()) {
            report("S0032",
                   std::format("'{}' can end without returning a '{}'", fn.name,
                               mod_.types.to_string(fn.ret_type)),
                   fn.span, "every path must end in 'return'");
        }
    }

    /// @brief Reports a path that reaches the end of a block whose value is used.
    ///
    /// Called where control falls out of the block, before its `yield` paths
    /// are joined.
    /// @param expr Construct that should produce a value.
    void check_yields(const HirExpr& expr)
    {
        if (flow_.reachable && &expr != discarded_ &&
            expr.type != mod_.types.void_ty() &&
            expr.type != mod_.types.error_ty()) {
            report("S0032",
                   std::format("this can end without yielding a '{}'",
                               mod_.types.to_string(expr.type)),
                   expr.span,
                   "every path must end in 'yield'; inside a nested 'match', "
                   "'if', or block, name the target: 'yield :label value'");
        }
    }

    /// @brief Records whether a binding owns the value it is initialized with.
    /// @param id Local being bound.
    /// @param owned `false` when the value stays owned by the place it came from.
    /// @note Clonable values are duplicated by codegen, so they are always owned.
    void bind_local(LocalId id, bool owned)
    {
        if (id >= fn_->locals.size())
            return;
        auto& loc = fn_->locals[id];
        loc.needs_drop = type_needs_drop(mod_, loc.type) &&
                         (owned || is_clonable(loc.type));
        if (id < flow_.moved.size())
            flow_.moved[id] = false;
    }

    [[nodiscard]] bool is_clonable(TypeId type) const
    {
        return !handle_clone_fn(mod_.types, type).empty();
    }

    /// @brief Reports an error once, however often its code is revisited.
    ///
    /// Loops are walked twice, and generic bodies once per instantiation.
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

    // ------------------------------------------------------------------
    // Control flow
    // ------------------------------------------------------------------

    /// @brief Finds the construct targeted by a jump, like codegen does.
    /// @return Index into `frames_`, or `frames_.size()` when there is none.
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

    /// @brief Records that the current path runs the `finally` blocks of all
    ///        loops nested inside frame @p target (exclusive).
    void leave_loops_above(std::size_t target)
    {
        for (std::size_t i = target; i < frames_.size(); ++i) {
            if (frames_[i].has_finally)
                frames_[i].aborts.merge(flow_);
        }
    }

    /// @brief Ends the current path with a jump out of @p label's construct.
    void jump(std::string_view label, bool must_be_loop, bool is_continue)
    {
        const std::size_t target = find_frame(label, must_be_loop);
        if (target < frames_.size()) {
            leave_loops_above(target + 1);
            (is_continue ? frames_[target].continues : frames_[target].exits)
                .merge(flow_);
        }
        flow_.reachable = false;
    }

    /// @brief Opens a construct that nested `yield` statements may target.
    void push_frame(std::string_view label)
    {
        frames_.push_back(Frame{.label = std::string(label),
                                .exits = {},
                                .continues = {},
                                .aborts = {}});
    }

    /// @brief Closes the innermost construct, joining its `yield` paths.
    void pop_frame()
    {
        flow_.merge(frames_.back().exits);
        frames_.pop_back();
    }

    // ------------------------------------------------------------------
    // Statements
    // ------------------------------------------------------------------

    void visit_block(HirBlock* blk)
    {
        if (blk == nullptr)
            return;
        for (auto& stmt : blk->stmts) {
            if (stmt != nullptr)
                visit_stmt(*stmt);
        }
    }

    void visit_stmt(HirStmt& stmt)
    {
        std::visit([this](auto& s) { visit_stmt_kind(s); }, stmt.kind);
    }

    void visit_stmt_kind(HirLocalInit& s)
    {
        if (auto name = referred_capture(s.init.get()); !name.empty())
            referring_locals_.insert_or_assign(s.local_id, std::move(name));
        visit(s.init, Use::Consume);
        // The destructuring temporary hands its elements to the new bindings.
        bind_local(s.local_id, true);
        if (is_tuple_temp(s.local_id))
            fn_->locals[s.local_id].needs_drop = false;
    }

    void visit_stmt_kind(HirAssign& s)
    {
        const auto* lref = s.target != nullptr
                               ? std::get_if<HirLocalRef>(&s.target->kind)
                               : nullptr;
        if (s.op != ast::AssignOp::Assign) {
            visit(s.target, Use::Borrow);
            visit(s.value, Use::Borrow);
        } else if (lref != nullptr) {
            visit(s.value, Use::Consume);
            if (lref->local_id < flow_.moved.size())
                flow_.moved[lref->local_id] = false;
        } else {
            if (is_behind_pointer(s.target.get()))
                check_escape(s.value.get());
            visit(s.target, Use::Borrow);
            visit(s.value, Use::Consume);
        }
    }

    /// @brief Returns whether a place belongs to something other than a local.
    [[nodiscard]] static bool is_behind_pointer(const HirExpr* place)
    {
        while (place != nullptr) {
            const auto* field = std::get_if<HirField>(&place->kind);
            if (field == nullptr || field->auto_deref)
                return !std::holds_alternative<HirLocalRef>(place->kind);
            place = field->target.get();
        }
        return false;
    }

    void visit_stmt_kind(HirChanSend& s)
    {
        check_escape(s.value.get());
        visit(s.channel, Use::Borrow);
        visit(s.value, Use::Consume);
    }

    /// @brief Finds a closure in @p expr that refers to a variable in place.
    /// @param expr Value about to be stored somewhere.
    /// @return Name of the variable, or an empty string.
    [[nodiscard]] std::string referred_capture(const HirExpr* expr) const
    {
        if (expr == nullptr)
            return {};
        const auto first_of = [&](const auto& exprs) {
            for (const auto& e : exprs)
                if (auto name = referred_capture(e.get()); !name.empty())
                    return name;
            return std::string{};
        };
        return std::visit(
            [&](const auto& e) -> std::string {
                using T = std::decay_t<decltype(e)>;
                if constexpr (std::is_same_v<T, HirClosure>) {
                    for (std::size_t i = 0; i < e.capture_locals.size(); ++i)
                        if (is_capture_by_ref(mod_, e.capture_types[i],
                                              e.capture_is_move[i]))
                            return fn_->locals[e.capture_locals[i]].name;
                } else if constexpr (std::is_same_v<T, HirLocalRef>) {
                    const auto it = referring_locals_.find(e.local_id);
                    if (it != referring_locals_.end())
                        return it->second;
                } else if constexpr (std::is_same_v<T, HirStructLit>) {
                    return first_of(e.fields);
                } else if constexpr (std::is_same_v<T, HirArrayLit> ||
                                     std::is_same_v<T, HirTupleLit>) {
                    return first_of(e.elements);
                } else if constexpr (std::is_same_v<T, HirEnumLit>) {
                    return first_of(e.payload);
                } else if constexpr (std::is_same_v<T, HirBoxAny> ||
                                     std::is_same_v<T, HirUnionWrap>) {
                    return referred_capture(e.value.get());
                }
                return {};
            },
            expr->kind);
    }

    /// @brief Reports a closure that would outlive a variable it refers to.
    /// @param expr Value that leaves the function.
    void check_escape(const HirExpr* expr)
    {
        if (const std::string name = referred_capture(expr); !name.empty())
            report("S0035",
                   std::format("the closure refers to '{}', which ends with "
                               "this function",
                               name),
                   expr->span, std::format("capture it with 'move {}'", name));
    }

    void visit_stmt_kind(HirReturn& s)
    {
        check_escape(s.value.get());
        visit(s.value, Use::Exit);
        leave_loops_above(0);
        flow_.reachable = false;
    }

    void visit_stmt_kind(HirBreak& s) { jump(s.label, true, false); }

    void visit_stmt_kind(HirContinue& s) { jump(s.label, true, true); }

    void visit_stmt_kind(HirYield& s)
    {
        visit(s.value, Use::Exit);
        jump(s.label, false, false);
    }

    void visit_stmt_kind(HirExprStmt& s)
    {
        discarded_ = s.expr.get();
        visit(s.expr, Use::Borrow);
    }

    void visit_stmt_kind(HirBlock& s) { visit_block(&s); }

    void visit_stmt_kind(HirFor& f)
    {
        if (f.init != nullptr)
            visit_stmt(*f.init);
        visit(f.iterable, Use::Borrow);
        visit(f.range_end, Use::Borrow);
        if (f.index_local.has_value())
            bind_local(*f.index_local, true);
        // Received values are owned; array and slice items stay in place.
        if (f.item_local.has_value())
            bind_local(*f.item_local, f.iterable_is_channel);

        frames_.push_back(Frame{.label = f.label,
                                .is_loop = true,
                                .has_finally = f.finally_block != nullptr,
                                .exits = {},
                                .continues = {},
                                .aborts = {}});
        const Flow entry = flow_;
        Flow back_edge;
        Flow normal_exit;
        // The second round sees what the first iteration moved.
        for (int round = 0; round < 2; ++round) {
            flow_ = entry;
            flow_.merge(back_edge);
            visit(f.condition, Use::Borrow);
            if (f.mode != HirFor::Mode::Infinite &&
                (f.condition != nullptr || f.mode == HirFor::Mode::Range))
                normal_exit.merge(flow_);
            if (f.item_local.has_value())
                flow_.moved[*f.item_local] = false;
            visit_block(f.body.get());
            flow_.merge(frames_.back().continues);
            if (f.post != nullptr)
                visit_stmt(*f.post);
            back_edge = flow_;
        }

        const Frame frame = std::move(frames_.back());
        frames_.pop_back();
        // An owning item no longer exists once the loop is over.
        const auto retire_item = [&](Flow& state) {
            if (state.reachable && f.item_local.has_value() &&
                type_needs_drop(mod_, fn_->locals[*f.item_local].type))
                state.moved[*f.item_local] = true;
        };

        flow_ = normal_exit;
        retire_item(flow_);
        visit_block(f.then_block.get());
        flow_.merge(frame.exits);
        retire_item(flow_);
        if (f.finally_block != nullptr) {
            // Paths that leave the function or an outer loop also run the
            // block, but must not affect the code after this loop.
            const Flow after = flow_;
            flow_.merge(frame.aborts);
            retire_item(flow_);
            visit_block(f.finally_block.get());
            flow_ = after;
            visit_block(f.finally_block.get());
        }
    }

    // ------------------------------------------------------------------
    // Expressions
    // ------------------------------------------------------------------

    void visit(std::unique_ptr<HirExpr>& expr, Use use)
    {
        if (expr == nullptr)
            return;
        std::visit([&](auto& e) { visit_kind(expr, e, use); }, expr->kind);
    }

    void visit_all(std::vector<std::unique_ptr<HirExpr>>& exprs, Use use)
    {
        for (auto& e : exprs)
            visit(e, use);
    }

    /// @brief Use of a literal's operands: they leave the scope if it does.
    [[nodiscard]] static Use operand_use(Use use)
    {
        return use == Use::Exit ? Use::Exit : Use::Consume;
    }

    /// @brief Replaces @p expr by a duplicate of the value it refers to.
    static void wrap_clone(std::unique_ptr<HirExpr>& expr)
    {
        const TypeId type = expr->type;
        const auto span = expr->span;
        HirCall call;
        call.callee_name = "__slang_clone";
        call.args.push_back(std::move(expr));
        expr = std::make_unique<HirExpr>(
            HirExpr{.type = type, .span = span, .kind = std::move(call)});
    }

    /// @brief Leaves: literals and global references never own anything.
    template <typename T>
    void visit_kind(std::unique_ptr<HirExpr>&, T&, Use)
    {
        static_assert(std::is_same_v<T, HirIntLit> ||
                      std::is_same_v<T, HirFloatLit> ||
                      std::is_same_v<T, HirCharLit> ||
                      std::is_same_v<T, HirStringLit> ||
                      std::is_same_v<T, HirBoolLit> ||
                      std::is_same_v<T, HirGlobalRef>);
    }

    void visit_kind(std::unique_ptr<HirExpr>& expr, HirLocalRef& ref, Use use)
    {
        const LocalId id = ref.local_id;
        if (id >= fn_->locals.size())
            return;
        check_not_moved(id, ref.name, expr->span);

        const HirLocal& loc = fn_->locals[id];
        const bool owning = type_needs_drop(mod_, loc.type);
        if (ref.is_move) {
            if (owning && !loc.needs_drop) {
                report_borrowed_move(ref.name, expr->span);
                ref.is_move = false;
                return;
            }
            flow_.moved[id] = true;
            return;
        }
        if (use == Use::Borrow || !owning)
            return;
        if (use == Use::Exit && loc.needs_drop) {
            ref.is_move = true;
            flow_.moved[id] = true;
        } else if (is_clonable(loc.type)) {
            wrap_clone(expr);
        } else if (!loc.needs_drop) {
            report_borrowed_move(ref.name, expr->span);
        } else {
            report("S0023",
                   std::format("'{}' of type '{}' owns a resource and must be "
                               "moved explicitly here",
                               ref.name, mod_.types.to_string(loc.type)),
                   expr->span,
                   std::format("write 'move {0}' to hand it over, or '{0}.&' "
                               "to lend it",
                               ref.name));
        }
    }

    void visit_kind(std::unique_ptr<HirExpr>& expr, HirUnary& u, Use use)
    {
        switch (u.op) {
        case ast::UnaryOp::Move:
            if (u.operand != nullptr && is_borrowed_value(*u.operand) &&
                type_needs_drop(mod_, u.operand->type)) {
                visit(u.operand, Use::Borrow);
                report_place_move(expr->type, expr->span);
                return;
            }
            visit(u.operand, use);
            return;
        case ast::UnaryOp::Pos:
            // `+x` yields its operand unchanged.
            visit(u.operand, Use::Consume);
            return;
        default:
            visit(u.operand, Use::Borrow);
            return;
        }
    }

    void visit_kind(std::unique_ptr<HirExpr>&, HirBinary& b, Use)
    {
        visit(b.lhs, Use::Borrow);
        if (b.op != ast::BinaryOp::And && b.op != ast::BinaryOp::Or) {
            visit(b.rhs, Use::Borrow);
            return;
        }
        const Flow skipped = flow_;
        visit(b.rhs, Use::Borrow);
        flow_.merge(skipped);
    }

    void visit_kind(std::unique_ptr<HirExpr>& expr, HirCast& c, Use)
    {
        // A cast to the same type yields its operand unchanged.
        const bool is_noop =
            c.operand != nullptr && c.operand->type == expr->type;
        visit(c.operand, is_noop ? Use::Consume : Use::Borrow);
    }

    void visit_kind(std::unique_ptr<HirExpr>&, HirCall& call, Use)
    {
        if (call.is_coro_spawn) {
            // The coroutine may still run after this function returned.
            check_escape(call.callee_expr.get());
            for (const auto& arg : call.args)
                check_escape(arg.get());
        }
        visit(call.callee_expr, Use::Borrow);
        visit(call.region_override, Use::Borrow);
        const std::string& name = call.callee_name;
        if (name == "__slang_size_of")
            return; // Only the operand's type matters; it is never evaluated.
        if (name == "__slang_ptr_write" && call.args.size() == 2) {
            visit(call.args[0], Use::Borrow);
            visit(call.args[1], Use::Consume);
            return;
        }
        const auto it = functions_.find(name);
        const bool takes_ownership =
            name.empty() || name == "__slang_drop" || name == "dbg" ||
            (it != functions_.end() && !it->second->is_extern &&
             it->second->intrinsic_name.empty());
        visit_all(call.args, takes_ownership ? Use::Consume : Use::Borrow);
    }

    void visit_kind(std::unique_ptr<HirExpr>& expr, HirIndex& e, Use use)
    {
        visit(e.target, Use::Borrow);
        visit(e.index, Use::Borrow);
        visit_place_use(expr, use);
    }

    void visit_kind(std::unique_ptr<HirExpr>& expr, HirField& e, Use use)
    {
        const auto* lref = e.target != nullptr
                               ? std::get_if<HirLocalRef>(&e.target->kind)
                               : nullptr;
        const bool from_tuple_temp =
            lref != nullptr && is_tuple_temp(lref->local_id);
        visit(e.target, Use::Borrow);
        if (!from_tuple_temp)
            visit_place_use(expr, use);
    }

    void visit_kind(std::unique_ptr<HirExpr>& expr, HirDeref& e, Use use)
    {
        visit(e.target, Use::Borrow);
        visit_place_use(expr, use);
    }

    void visit_kind(std::unique_ptr<HirExpr>&, HirSlice& e, Use)
    {
        visit(e.target, Use::Borrow);
        visit(e.start, Use::Borrow);
        visit(e.end, Use::Borrow);
    }

    void visit_kind(std::unique_ptr<HirExpr>&, HirAddrOf& e, Use)
    {
        visit(e.target, Use::Borrow);
    }

    void visit_kind(std::unique_ptr<HirExpr>&, HirTry& e, Use)
    {
        visit(e.target, Use::Consume);
        leave_loops_above(0);
    }

    void visit_kind(std::unique_ptr<HirExpr>&, HirStructLit& e, Use use)
    {
        visit_all(e.fields, operand_use(use));
    }

    void visit_kind(std::unique_ptr<HirExpr>&, HirEnumLit& e, Use use)
    {
        visit_all(e.payload, operand_use(use));
    }

    void visit_kind(std::unique_ptr<HirExpr>&, HirArrayLit& e, Use use)
    {
        visit_all(e.elements, operand_use(use));
    }

    void visit_kind(std::unique_ptr<HirExpr>&, HirTupleLit& e, Use use)
    {
        visit_all(e.elements, operand_use(use));
    }

    void visit_kind(std::unique_ptr<HirExpr>&, HirFormatExpr& e, Use)
    {
        for (auto& part : e.parts)
            visit(part.expr, Use::Borrow);
    }

    void visit_kind(std::unique_ptr<HirExpr>& expr, HirClosure& e, Use)
    {
        for (std::size_t i = 0; i < e.capture_locals.size(); ++i) {
            const LocalId id = e.capture_locals[i];
            if (id >= fn_->locals.size())
                continue;
            const HirLocal& loc = fn_->locals[id];
            check_not_moved(id, loc.name, expr->span);
            if (!e.capture_is_move[i])
                continue;
            if (type_needs_drop(mod_, loc.type) && !loc.needs_drop) {
                report_borrowed_move(loc.name, expr->span);
                continue;
            }
            flow_.moved[id] = true;
        }
    }

    void visit_kind(std::unique_ptr<HirExpr>& expr, HirIf& e, Use)
    {
        push_frame(e.label);
        Flow done;
        for (auto& br : e.branches) {
            visit(br.condition, Use::Borrow);
            const Flow otherwise = flow_;
            visit_block(br.body.get());
            done.merge(flow_);
            flow_ = otherwise;
        }
        visit_block(e.else_block.get());
        flow_.merge(done);
        check_yields(*expr);
        pop_frame();
    }

    void visit_kind(std::unique_ptr<HirExpr>& expr, HirMatch& e, Use)
    {
        visit(e.scrutinee, Use::Borrow);
        const bool owns_payload =
            e.scrutinee != nullptr && !is_borrowed_value(*e.scrutinee);
        push_frame(e.label);
        const Flow entry = flow_;
        Flow done;
        for (auto& arm : e.arms) {
            flow_ = entry;
            for (const LocalId id : arm.bound_locals)
                bind_local(id, owns_payload);
            visit_block(arm.body.get());
            done.merge(flow_);
        }
        flow_ = std::move(done);
        check_yields(*expr);
        pop_frame();
    }

    void visit_kind(std::unique_ptr<HirExpr>& expr, HirSelect& e, Use)
    {
        // All operands are evaluated once, before waiting for an arm.
        for (auto& arm : e.arms) {
            visit(arm.chan, Use::Borrow);
            visit(arm.send_val, Use::Consume);
        }
        push_frame({});
        const Flow entry = flow_;
        Flow done;
        for (auto& arm : e.arms) {
            flow_ = entry;
            bind_local(arm.recv_local, true);
            bind_local(arm.ok_local, true);
            visit_block(arm.body.get());
            done.merge(flow_);
        }
        flow_ = std::move(done);
        check_yields(*expr);
        pop_frame();
    }

    void visit_kind(std::unique_ptr<HirExpr>& expr, HirBoxAny& e, Use)
    {
        if (type_needs_drop(mod_, e.source_type) &&
            !is_clonable(e.source_type)) {
            visit(e.value, Use::Borrow);
            report("S0025",
                   std::format("cannot store '{}' in Any: copies of an Any "
                               "share its content",
                               mod_.types.to_string(e.source_type)),
                   expr->span, "use a Union![...] or store a pointer");
            return;
        }
        visit(e.value, Use::Consume);
    }

    void visit_kind(std::unique_ptr<HirExpr>&, HirUnionWrap& e, Use use)
    {
        visit(e.value, operand_use(use));
    }

    void visit_kind(std::unique_ptr<HirExpr>& expr, HirBlockExpr& e, Use)
    {
        push_frame(e.label);
        visit_block(e.body.get());
        check_yields(*expr);
        pop_frame();
    }

    void visit_kind(std::unique_ptr<HirExpr>& expr, HirRegionExpr& e, Use)
    {
        visit(e.capacity, Use::Borrow);
        visit(e.from, Use::Borrow);
        if (e.region_local.has_value())
            bind_local(*e.region_local, false);
        push_frame(e.label);
        visit_block(e.body.get());
        check_yields(*expr);
        pop_frame();
    }

    // ------------------------------------------------------------------
    // Rules
    // ------------------------------------------------------------------

    [[nodiscard]] bool is_tuple_temp(LocalId id) const
    {
        return id < fn_->locals.size() && fn_->locals[id].name == "__tup_tmp";
    }

    void check_not_moved(LocalId id, std::string_view name,
                         source::SourceSpan span)
    {
        if (flow_.reachable && flow_.moved[id])
            report("S0012", std::format("use of moved value '{}'", name), span);
    }

    /// @brief Applies the by-value rules to a field, element, or pointee.
    void visit_place_use(std::unique_ptr<HirExpr>& expr, Use use)
    {
        if (use == Use::Borrow || !type_needs_drop(mod_, expr->type))
            return;
        if (is_clonable(expr->type))
            wrap_clone(expr);
        else
            report_place_move(expr->type, expr->span);
    }

    void report_place_move(TypeId type, source::SourceSpan span)
    {
        report("S0024",
               std::format("cannot move a value of type '{}' out of a field, "
                           "element, or pointer",
                           mod_.types.to_string(type)),
               span, "borrow it with '.&', or replace the whole value");
    }

    void report_borrowed_move(std::string_view name, source::SourceSpan span)
    {
        report("S0024",
               std::format("cannot move '{}': it only borrows its value", name),
               span,
               "match on 'move value', or capture with 'move', to take "
               "ownership");
    }

    HirModule& mod_;
    diag::DiagnosticEngine& diag_;
    std::unordered_map<std::string_view, const HirFunction*> functions_;
    std::set<std::tuple<std::string, std::uint32_t, std::size_t, std::size_t,
                        std::string>>
        reported_;
    HirFunction* fn_ = nullptr;
    /// Closures kept in locals, with the variable each one refers to in place.
    std::unordered_map<LocalId, std::string> referring_locals_;
    const HirExpr* discarded_ = nullptr; ///< Last expression statement.
    Flow flow_;
    std::vector<Frame> frames_;
};

} // namespace

void check_ownership(hir::HirModule& mod, diag::DiagnosticEngine& diag)
{
    OwnershipPass(mod, diag).run();
}

} // namespace slang::sema
