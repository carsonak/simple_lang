/// @file
/// @brief Statements and loops.

#include "zero_values.hpp"
#include "patterns.hpp"
#include "constants.hpp"
#include "module_analyzer.hpp"

#include "loop_items.hpp"
#include "operator_methods.hpp"

#include "place.hpp"
#include "syntax_queries.hpp"
#include "slang/support/format.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <type_traits>
#include <utility>
#include <variant>
#include "slang/diag/codes.hpp"
#include "slang/ast/expressions.hpp"
#include "slang/ast/operators.hpp"
#include "slang/ast/statements.hpp"
#include "slang/ast/types.hpp"
#include "slang/hir/expressions.hpp"
#include "slang/hir/statements.hpp"

namespace slang::sema {

using namespace slang::hir;

std::unique_ptr<HirStmt> ModuleAnalyzer::lower_stmt(const ast::Stmt* stmt)
{
    if (stmt == nullptr)
        return nullptr;
    return std::visit(
        [this, stmt](const auto& s) -> std::unique_ptr<HirStmt> {
            using T = std::decay_t<decltype(s)>;
            if constexpr (std::is_same_v<T, ast::VarDeclStmt>) {
                return lower_var_decl(s, stmt->span);
            } else if constexpr (std::is_same_v<T, ast::AssignStmt>) {
                return lower_assign_stmt(s, stmt->span);
            } else if constexpr (std::is_same_v<T, ast::ChannelSendStmt>) {
                return lower_send_stmt(s, stmt->span);
            } else if constexpr (std::is_same_v<T, ast::ForStmt>) {
                return lower_for_stmt(s, stmt->span);
            } else if constexpr (std::is_same_v<T, ast::ReturnStmt>) {
                return lower_return_stmt(s, stmt->span);
            } else if constexpr (std::is_same_v<T, ast::BreakStmt>) {
                return lower_break_stmt(s, stmt->span);
            } else if constexpr (std::is_same_v<T, ast::ContinueStmt>) {
                return lower_continue_stmt(s, stmt->span);
            } else if constexpr (std::is_same_v<T, ast::YieldStmt>) {
                return lower_yield_stmt(s, stmt->span);
            } else if constexpr (std::is_same_v<T, ast::ExprStmt>) {
                return lower_expr_stmt(s, stmt->span);
            } else if constexpr (std::is_same_v<T, ast::BlockStmt>) {
                auto b = lower_block(&s, s.label, false, false, std::nullopt,
                                     nullptr);
                return std::make_unique<HirStmt>(
                    HirStmt{.span = stmt->span, .kind = std::move(*b)});
            } else {
                return nullptr;
            }
        },
        stmt->kind);
}

std::unique_ptr<HirStmt>
ModuleAnalyzer::lower_var_decl(const ast::VarDeclStmt& s,
                               source::SourceSpan span)
{
    if (!s.tuple_names.empty())
        return lower_tuple_decl(s, span);

    TypeId expected = s.type != nullptr
                          ? resolve_type(s.type, *cur_type_env_,
                                         cur_owner_struct_)
                          : kInvalidTypeId;
    std::unique_ptr<HirExpr> init;
    TypeId final_ty = expected;
    if (s.init != nullptr) {
        track_address_ =
            s.type == nullptr && cur_region_depth_ > 0 &&
            std::holds_alternative<ast::AddrOfExpr>(
                s.init->kind);
        init = lower_expr(s.init, expected);
        final_ty =
            expected != kInvalidTypeId ? expected : init->type;
    } else {
        init = ZeroValues(*this).zero_value(expected, span);
        // Zero bytes are written in place.
        if (const auto* zero = std::get_if<HirCall>(&init->kind);
            zero != nullptr && zero->callee_name == "__slang_zero")
            init = nullptr;
    }
    if (final_ty == mod_.types.untyped_float_ty())
        final_ty = mod_.types.f64_ty();
    std::optional<ConstValue> cval;
    if (s.is_const && s.init != nullptr)
        cval = Constants(*this).eval_const_expr(s.init, final_ty);

    std::optional<std::size_t> orig_reg_depth;
    std::optional<LocalId> orig_reg_local;
    if (const auto* pt = std::get_if<PointerType>(
            &mod_.types.get(final_ty).kind)) {
        if (pt->is_region_fat && cur_region_depth_ > 0) {
            orig_reg_depth = cur_region_depth_;
            for (std::size_t i = scopes_.size(); i > 0; --i) {
                if (scopes_[i - 1].is_region) {
                    orig_reg_local = scopes_[i - 1].region_local;
                    break;
                }
            }
        }
    }

    const LocalId lid = declare_local(
        s.name, final_ty, s.is_const, false, span,
        orig_reg_depth, orig_reg_local, std::move(cval));
    return std::make_unique<HirStmt>(HirStmt{
        .span = span,
        .kind = HirLocalInit{.local_id = lid,
                             .init = std::move(init)},
    });
}

std::unique_ptr<HirStmt>
ModuleAnalyzer::lower_tuple_decl(const ast::VarDeclStmt& s,
                                 source::SourceSpan span)
{
    auto init = lower_expr(s.init, kInvalidTypeId);
    const TypeId tup_ty = init->type;
    const auto* tt = std::get_if<TupleType>(
        &mod_.types.get(tup_ty).kind);
    if (tt == nullptr ||
        tt->elems.size() != s.tuple_names.size()) {
        diag_.report(
            Code::S0010,
            support::format(
                "cannot destructure type '{}' into {} bindings",
                mod_.types.to_string(tup_ty),
                s.tuple_names.size()),
            span);
        return nullptr;
    }
    const LocalId tmp_id = declare_local(
        "__tuple parts", tup_ty, true, false, span,
        std::nullopt, std::nullopt, std::nullopt);
    cur_fn_->locals[tmp_id].gives_parts = true;
    HirBlock blk;
    blk.is_scope = false;
    blk.stmts.push_back(std::make_unique<HirStmt>(HirStmt{
        .span = span,
        .kind = HirLocalInit{.local_id = tmp_id,
                             .init = std::move(init)},
    }));
    for (std::size_t i = 0; i < s.tuple_names.size(); ++i) {
        const TypeId el_ty = tt->elems[i];
        const LocalId lid = declare_local(
            s.tuple_names[i], el_ty, s.is_const, false,
            span, std::nullopt, std::nullopt,
            std::nullopt);
        auto ref = std::make_unique<HirExpr>(HirExpr{
            .type = tup_ty,
            .span = span,
            .kind = HirLocalRef{.local_id = tmp_id,
                                .name = "__tuple parts"},
        });
        auto fld = std::make_unique<HirExpr>(HirExpr{
            .type = el_ty,
            .span = span,
            .kind = HirField{
                .target = std::move(ref),
                .field_name = std::to_string(i),
                .field_index =
                    static_cast<std::uint32_t>(i),
                .auto_deref = false},
        });
        blk.stmts.push_back(std::make_unique<HirStmt>(HirStmt{
            .span = span,
            .kind = HirLocalInit{.local_id = lid,
                                 .init = std::move(fld)},
        }));
    }
    return std::make_unique<HirStmt>(HirStmt{
        .span = span,
        .kind = std::move(blk),
    });
}

std::unique_ptr<HirStmt>
ModuleAnalyzer::lower_assign_stmt(const ast::AssignStmt& s,
                                  source::SourceSpan span)
{
    const auto* name =
        std::get_if<ast::IdentExpr>(&s.target->kind);
    if (name != nullptr && name->name == "_" &&
        s.op == ast::AssignOp::Assign) {
        // `_ = value;` evaluates and drops the value.
        return std::make_unique<HirStmt>(HirStmt{
            .span = span,
            .kind = HirExprStmt{
                .expr = lower_expr(s.value, kInvalidTypeId)},
        });
    }
    auto target = lower_expr(s.target, kInvalidTypeId);
    OperatorMethods(*this).make_writable(*target);
    if (const auto* lref =
            std::get_if<HirLocalRef>(&target->kind)) {
        auto& loc = local_states_[lref->local_id];
        if (loc.is_const) {
            diag_.report(
                Code::S0005,
                support::format("cannot assign to immutable const binding '{}'",
                            loc.name),
                span,
                is_captured(*cur_fn_, lref->local_id)
                    ? std::string(kCaptureHint)
                    : "declare with 'var' if mutation is intended");
        } else if (s.op == ast::AssignOp::Assign) {
            loc.moved = false; // Re-initializes moved var.
        }
    }
    auto val = lower_expr(s.value, target->type);
    if (auto done = OperatorMethods(*this).lower_assign(s, target, val, span))
        return done;
    if (s.op != ast::AssignOp::Assign)
        check_operands(ast::compound_operator(s.op), target->type,
                       val->type, span);
    return std::make_unique<HirStmt>(HirStmt{
        .span = span,
        .kind = HirAssign{.op = s.op,
                          .target = std::move(target),
                          .value = std::move(val)},
    });
}

std::unique_ptr<HirStmt>
ModuleAnalyzer::lower_send_stmt(const ast::ChannelSendStmt& s,
                                source::SourceSpan span)
{
    cur_fn_->is_suspending = true;
    auto ch = lower_expr(s.channel, kInvalidTypeId);
    TypeId elem_ty = kInvalidTypeId;
    if (const auto* ct = std::get_if<ChanType>(
            &mod_.types.get(ch->type).kind)) {
        elem_ty = ct->elem;
    }
    auto val = lower_expr(s.value, elem_ty);
    return std::make_unique<HirStmt>(HirStmt{
        .span = span,
        .kind = HirChanSend{.channel = std::move(ch),
                            .value = std::move(val)},
    });
}

std::unique_ptr<HirStmt>
ModuleAnalyzer::lower_return_stmt(const ast::ReturnStmt& s,
                                  source::SourceSpan span)
{
    std::unique_ptr<HirExpr> val;
    if (s.value != nullptr) {
        val = lower_expr(s.value, cur_fn_->ret_type);
        reject_region(*val);
        if (!cur_declares_return_) {
            report_once(
                Code::S0010,
                "a function without a return type cannot "
                "return a value",
                span,
                "write 'return;', or declare a return type");
            val.reset();
        }
    }
    return std::make_unique<HirStmt>(HirStmt{
        .span = span,
        .kind = HirReturn{.value = std::move(val)},
    });
}

std::unique_ptr<HirStmt>
ModuleAnalyzer::lower_break_stmt(const ast::BreakStmt& s,
                                 source::SourceSpan span)
{
    find_target_scope(s.label, true, span, "break");
    if (s.value != nullptr) {
        diag_.report(
            Code::S0011, "a loop has no value, so 'break' cannot carry one",
            span,
            "assign to a variable, or 'yield' from a labelled block");
    }
    return std::make_unique<HirStmt>(HirStmt{
        .span = span,
        .kind = HirBreak{.label = std::string(s.label),
                         .value = nullptr},
    });
}

std::unique_ptr<HirStmt>
ModuleAnalyzer::lower_continue_stmt(const ast::ContinueStmt& s,
                                    source::SourceSpan span)
{
    find_target_scope(s.label, true, span, "continue");
    return std::make_unique<HirStmt>(HirStmt{
        .span = span,
        .kind = HirContinue{.label = std::string(s.label)},
    });
}

std::unique_ptr<HirStmt>
ModuleAnalyzer::lower_yield_stmt(const ast::YieldStmt& s,
                                 source::SourceSpan span)
{
    if (s.label.empty() && s.value == nullptr) {
        cur_fn_->is_suspending = true;
        HirCall hc;
        hc.callee_name = "slang_rt_coro_yield";
        return std::make_unique<HirStmt>(HirStmt{
            .span = span,
            .kind = HirExprStmt{.expr = std::make_unique<HirExpr>(HirExpr{
                .type = mod_.types.void_ty(),
                .span = span,
                .kind = std::move(hc),
            })},
        });
    }
    const auto target_idx =
        find_target_scope(s.label, false, span, "yield");
    YieldInfo nowhere;
    auto val = lower_yielded(
        s.value,
        target_idx ? *scopes_[*target_idx].yields : nowhere);
    reject_region(*val);
    return std::make_unique<HirStmt>(HirStmt{
        .span = span,
        .kind = HirYield{.label = std::string(s.label),
                         .value = std::move(val)},
    });
}

std::unique_ptr<HirStmt>
ModuleAnalyzer::lower_expr_stmt(const ast::ExprStmt& s, source::SourceSpan span)
{
    const auto* me = std::get_if<ast::MatchExpr>(&s.expr->kind);
    auto e = me != nullptr
                 ? Patterns(*this).lower_match_expr(*me, kInvalidTypeId,
                                    s.expr->span, true)
                 : lower_expr(s.expr, kInvalidTypeId);
    const bool is_construct = std::holds_alternative<ast::IfExpr>(s.expr->kind) ||
                              std::holds_alternative<ast::BlockExpr>(s.expr->kind) ||
                              std::holds_alternative<ast::RegionExpr>(s.expr->kind);
    if (!is_construct && me == nullptr)
        check_used_result(*e);
    if (is_construct && e->type != mod_.types.void_ty() &&
        e->type != mod_.types.never_ty() && e->type != mod_.types.error_ty())
        report_once(Code::S0048,
                    support::format("this yields a '{}' that nothing uses",
                                    mod_.types.to_string(e->type)),
                    span,
                    "'yield' ends the innermost block, 'if', or 'match'; to "
                    "yield from an outer one, label it: ':out { ... yield "
                    ":out value; }'");
    return std::make_unique<HirStmt>(HirStmt{
        .span = span,
        .kind = HirExprStmt{.expr = std::move(e)},
    });
}

std::unique_ptr<HirStmt> ModuleAnalyzer::lower_for_stmt(const ast::ForStmt& fs,
                                                        source::SourceSpan span)
{
    cur_fn_->has_loop = true;
    HirFor hf;
    hf.label = std::string(fs.label);
    LoopItems items(*this);
    bool calls_next = false;

    push_scope(fs.label, true, false, std::nullopt);

    std::visit(
        [this, &hf, &items, &calls_next, span](const auto& cl) {
            using C = std::decay_t<decltype(cl)>;
            if constexpr (std::is_same_v<C, ast::ForInfinite>) {
                hf.mode = HirFor::Mode::Infinite;
            } else if constexpr (std::is_same_v<C, ast::ForCondition>) {
                hf.mode = HirFor::Mode::Condition;
                if (is_written_constant(cl.condition))
                    report_once(Code::W0004, "this condition is always the same",
                                cl.condition->span,
                                "a loop without end is written 'for { ... }'");
                hf.condition = lower_expr(cl.condition, mod_.types.bool_ty());
            } else if constexpr (std::is_same_v<C, ast::ForRange>) {
                hf.mode = HirFor::Mode::Range;
                TypeId elem_ty = mod_.types.i64_ty();
                if (cl.end != nullptr) {
                    // A literal bound takes the type of the other one.
                    if (is_number_literal(cl.iterable) &&
                        !is_number_literal(cl.end)) {
                        hf.range_end = lower_expr(cl.end, kInvalidTypeId);
                        hf.iterable = lower_expr(cl.iterable,
                                                 hf.range_end->type);
                    } else {
                        hf.iterable =
                            lower_expr(cl.iterable, kInvalidTypeId);
                        hf.range_end =
                            lower_expr(cl.end, hf.iterable->type);
                    }
                    elem_ty = hf.iterable->type;
                    if (cl.step != nullptr) {
                        hf.range_step = lower_expr(cl.step, elem_ty);
                        if (const auto* lit =
                                std::get_if<ast::IntLitExpr>(&cl.step->kind);
                            lit != nullptr && lit->value.is_zero())
                            report_once(Code::S0064,
                                        "a range with a step of 0 never ends",
                                        cl.step->span, "write a step that is not 0");
                    }
                    if (!cl.index_var.empty()) {
                        report_once(Code::S0016,
                                    "a 'start..end' loop has one variable",
                                    span);
                    }
                } else {
                    hf.iterable = lower_expr(cl.iterable, kInvalidTypeId);
                    calls_next = items.open(hf.iterable, cl, hf, span);
                    if (calls_next)
                        return;
                }
                const auto& ik = mod_.types.get(hf.iterable->type).kind;
                if (cl.end != nullptr) {
                    // The loop variable has the type of the bounds.
                } else if (const auto* sl = std::get_if<SliceType>(&ik)) {
                    elem_ty = sl->elem;
                } else if (const auto* ar = std::get_if<ArrayType>(&ik)) {
                    elem_ty = ar->elem;
                } else if (const auto* ch = std::get_if<ChanType>(&ik)) {
                    elem_ty = ch->elem;
                    hf.iterable_is_channel = true;
                    cur_fn_->is_suspending = true;
                }
                if (!cl.index_var.empty()) {
                    hf.index_local = declare_local(
                        cl.index_var, mod_.types.usize_ty(), true, false,
                        cl.index_span, std::nullopt, std::nullopt, std::nullopt);
                }
                hf.item_local = declare_local(
                    cl.item_var, elem_ty, true, false, cl.item_span, std::nullopt,
                    std::nullopt, std::nullopt);
            } else if constexpr (std::is_same_v<C, ast::ForThreeClause>) {
                hf.mode = HirFor::Mode::ThreeClause;
                if (cl.init != nullptr)
                    hf.init = lower_stmt(cl.init);
                if (cl.condition != nullptr) {
                    hf.condition =
                        lower_expr(cl.condition, mod_.types.bool_ty());
                }
                if (cl.post != nullptr)
                    hf.post = lower_stmt(cl.post);
            }
        },
        fs.clause);

    hf.body = lower_block(fs.body, {}, true, false, std::nullopt, nullptr);
    if (fs.then_block != nullptr) {
        hf.then_block = lower_block(fs.then_block, {}, false, false,
                                    std::nullopt, nullptr);
    }
    if (fs.finally_block != nullptr) {
        hf.finally_block = lower_block(fs.finally_block, {}, false, false,
                                       std::nullopt, nullptr);
    }
    pop_scope();

    if (calls_next)
        return items.close(std::move(hf), span);
    return std::make_unique<HirStmt>(
        HirStmt{.span = span, .kind = std::move(hf)});
}

} // namespace slang::sema
