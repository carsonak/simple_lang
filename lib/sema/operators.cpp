/// @file
/// @brief Unary and binary operators.

#include "constants.hpp"
#include "calls.hpp"
#include "module_analyzer.hpp"

#include "operator_methods.hpp"
#include "syntax_queries.hpp"
#include "slang/support/format.hpp"

#include <memory>
#include <string_view>
#include <utility>
#include <variant>
#include "slang/diag/codes.hpp"
#include "slang/ast/expressions.hpp"
#include "slang/ast/operators.hpp"
#include "slang/ast/types.hpp"
#include "slang/hir/expressions.hpp"

namespace slang::sema {

using namespace slang::hir;

std::unique_ptr<HirExpr>
ModuleAnalyzer::lower_unary_expr(const ast::UnaryExpr& u, TypeId expected,
                                 source::SourceSpan span)
{
    if (u.op == ast::UnaryOp::Cor) {
        const auto* call = std::get_if<ast::CallExpr>(&u.operand->kind);
        auto started = call != nullptr
                           ? Calls(*this).lower_call_expr(*call, expected, span, true)
                           : lower_expr(u.operand, kInvalidTypeId);
        const auto* hc = std::get_if<HirCall>(&started->kind);
        const bool is_function =
            hc != nullptr && hc->is_coro_spawn &&
            (hc->callee_expr != nullptr || fn_sigs_.contains(hc->callee_name) ||
             hc->callee_name == kInterfaceCall ||
             hc->callee_name == "__slang_bound_method");
        if (is_function || started->type == mod_.types.error_ty())
            return started;
        report_once(Code::S0013,
                    "'cor' needs a call of a function; this runs in place",
                    span,
                    "put it in a function: 'cor fun() { ... }()'");
        return error_expr(span);
    }

    if (u.op == ast::UnaryOp::Move) {
        auto inner = lower_expr(u.operand, expected);
        reject_region(*inner);
        // The expected type may have wrapped the variable, as in `move x`
        // passed for a `Union![...]`; the move is still the variable's.
        HirExpr* core = inner.get();
        while (true) {
            if (auto* wrap = std::get_if<HirUnionWrap>(&core->kind))
                core = wrap->value.get();
            else if (auto* box = std::get_if<HirBoxAny>(&core->kind))
                core = box->value.get();
            else
                break;
        }
        if (auto* lref = std::get_if<HirLocalRef>(&core->kind)) {
            local_states_[lref->local_id].moved = true;
            lref->is_move = true;
            return inner;
        }
        return std::make_unique<HirExpr>(HirExpr{
            .type = inner->type,
            .span = span,
            .kind = HirUnary{.op = u.op, .operand = std::move(inner)},
        });
    }

    if (u.op == ast::UnaryOp::Wait) {
        cur_fn_->is_suspending = true;
        auto inner = lower_expr(u.operand, kInvalidTypeId);
        TypeId res_ty = inner->type;
        if (const auto* tt =
                std::get_if<TaskType>(&mod_.types.get(inner->type).kind)) {
            res_ty = tt->result;
        }
        return std::make_unique<HirExpr>(HirExpr{
            .type = res_ty,
            .span = span,
            .kind = HirUnary{.op = u.op, .operand = std::move(inner)},
        });
    }

    if (u.op == ast::UnaryOp::ChanRecv) {
        cur_fn_->is_suspending = true;
        auto inner = lower_expr(u.operand, kInvalidTypeId);
        TypeId res_ty = mod_.types.error_ty();
        if (const auto* ct =
                std::get_if<ChanType>(&mod_.types.get(inner->type).kind)) {
            res_ty = ct->elem;
        }
        return std::make_unique<HirExpr>(HirExpr{
            .type = res_ty,
            .span = span,
            .kind = HirUnary{.op = u.op, .operand = std::move(inner)},
        });
    }

    // Fold `-IntLit` directly so `-9223372036854775808` fits `i64` without false overflow!
    if (u.op == ast::UnaryOp::Neg) {
        if (const auto* il = std::get_if<ast::IntLitExpr>(&u.operand->kind)) {
            const BigInt neg_val = -(il->value);
            TypeId resolved = Constants(*this).default_int_type_for_literal(neg_val);
            if (expected != kInvalidTypeId &&
                (mod_.types.is_fixed_int(expected) ||
                 expected == mod_.types.bigint_ty() ||
                 expected == mod_.types.bigrat_ty() ||
                 expected == mod_.types.bigfloat_ty() ||
                 mod_.types.is_float(expected))) {
                Constants(*this).validate_int_fits_type(neg_val, expected, span);
                resolved = expected;
            }
            return std::make_unique<HirExpr>(HirExpr{
                .type = resolved,
                .span = span,
                .kind = HirIntLit{.value = neg_val},
            });
        }
    }

    auto inner =
        lower_expr(u.operand,
                   u.op == ast::UnaryOp::Not ? mod_.types.bool_ty() : expected);
    if (auto call = OperatorMethods(*this).lower_unary(u.op, inner, span))
        return call;
    const TypeId out_ty =
        u.op == ast::UnaryOp::Not ? mod_.types.bool_ty() : inner->type;
    if (const auto* sv = std::get_if<SimdType>(&mod_.types.get(inner->type).kind)) {
        const bool is_float =
            std::holds_alternative<FloatType>(mod_.types.get(sv->elem).kind);
        if (u.op == ast::UnaryOp::BitNot && is_float) {
            report_once(Code::S0028,
                        support::format("operator is not defined for '{}'",
                                        mod_.types.to_string(inner->type)),
                        span);
            return error_expr(span);
        }
        if (u.op == ast::UnaryOp::Not) {
            report_once(Code::S0028,
                        support::format("operator is not defined for '{}'",
                                        mod_.types.to_string(inner->type)),
                        span);
            return error_expr(span);
        }
    }
    if ((u.op == ast::UnaryOp::Neg || u.op == ast::UnaryOp::Pos) &&
        is_type_param(inner->type) &&
        !has_bound(inner->type, Bound::Numeric)) {
        report_once(Code::S0013,
                    support::format("cannot negate a value of type '{}'",
                                mod_.types.to_string(inner->type)),
                    span,
                    support::format("declare '{}: Numeric'",
                                mod_.types.to_string(inner->type)));
    }
    return std::make_unique<HirExpr>(HirExpr{
        .type = out_ty,
        .span = span,
        .kind = HirUnary{.op = u.op, .operand = std::move(inner)},
    });
}

bool ModuleAnalyzer::check_operands(ast::BinaryOp op, TypeId lhs, TypeId rhs,
                                    source::SourceSpan span)
{
    using enum ast::BinaryOp;
    const TypeId error = mod_.types.error_ty();
    if (lhs == error || rhs == error || op == And || op == Or)
        return true;
    const auto is_pointer = [this](TypeId ty) {
        return std::holds_alternative<PointerType>(mod_.types.get(ty).kind);
    };
    const bool is_bit = op == BitAnd || op == BitOr || op == BitXor ||
                        op == Shl || op == Shr;
    const bool is_big = lhs == mod_.types.bigint_ty() ||
                        lhs == mod_.types.bigrat_ty() ||
                        lhs == mod_.types.bigfloat_ty();
    if (lhs == rhs && is_type_param(lhs)) {
        const Bound::Kind need = op == Eq || op == Ne ? Bound::Eq
                                 : op == Lt || op == Le || op == Gt ||
                                         op == Ge || op == Order
                                     ? Bound::Ord
                                     : Bound::Numeric;
        if (is_bit || !has_bound(lhs, need)) {
            const std::string_view name = need == Bound::Eq    ? "Eq"
                                          : need == Bound::Ord ? "Ord"
                                                               : "Numeric";
            report_once(
                Code::S0028,
                support::format("operator is not defined for '{}'",
                            mod_.types.to_string(lhs)),
                span,
                is_bit ? "no bound promises bit operators"
                       : support::format("declare '{}: {}'",
                                     mod_.types.to_string(lhs), name));
            return false;
        }
        return true;
    }
    bool ok = false;
    OperatorMethods methods(*this);
    const bool is_order = op == Lt || op == Le || op == Gt || op == Ge;
    if (const auto* sv = std::get_if<SimdType>(&mod_.types.get(lhs).kind)) {
        const bool is_float =
            std::holds_alternative<FloatType>(mod_.types.get(sv->elem).kind);
        if (lhs == rhs) {
            if (op == Eq || op == Ne || op == Add || op == Sub || op == Mul ||
                op == Div)
                ok = true;
            else if (is_bit && !is_float)
                ok = true;
        }
    } else if (op == Order)
        ok = lhs == rhs && methods.is_ordered(lhs);
    else if (op == Eq || op == Ne || is_order)
        ok = lhs != rhs ? is_pointer(lhs) && is_pointer(rhs)
             : !is_compound(lhs) ? true
             : is_order          ? methods.is_ordered(lhs)
                                 : methods.is_equatable(lhs);
    else if (is_bit)
        ok = lhs == rhs &&
             (mod_.types.is_fixed_int(lhs) ||
              lhs == mod_.types.bigint_ty() ||
              (lhs == mod_.types.bool_ty() && op != Shl && op != Shr));
    else if (op == Pow && lhs == mod_.types.bigint_ty())
        ok = mod_.types.is_integer(rhs);
    else if ((op == Pow || op == Mod) && is_big)
        ok = op == Mod && lhs == rhs && lhs == mod_.types.bigint_ty();
    else
        ok = lhs == rhs && mod_.types.is_numeric(lhs);
    if (ok)
        return true;
    const bool both_numbers =
        mod_.types.is_numeric(lhs) && mod_.types.is_numeric(rhs);
    diag_.report(
        Code::S0028,
        support::format("operator is not defined for '{}' and '{}'",
                    mod_.types.to_string(lhs), mod_.types.to_string(rhs)),
        span,
        both_numbers       ? "convert one side with 'as'"
        : lhs == rhs ? methods.hint(op, lhs)
                     : "");
    return false;
}

std::unique_ptr<HirExpr>
ModuleAnalyzer::lower_binary_expr(const ast::BinaryExpr& b, TypeId expected,
                                  source::SourceSpan span)
{
    const bool is_logic =
        (b.op == ast::BinaryOp::And || b.op == ast::BinaryOp::Or);
    const bool is_cmp =
        (b.op == ast::BinaryOp::Eq || b.op == ast::BinaryOp::Ne ||
         b.op == ast::BinaryOp::Lt || b.op == ast::BinaryOp::Le ||
         b.op == ast::BinaryOp::Gt || b.op == ast::BinaryOp::Ge ||
         b.op == ast::BinaryOp::Order);

    TypeId op_expected =
        is_logic ? mod_.types.bool_ty()
                 : (is_cmp ? kInvalidTypeId : expected);

    // A literal on the left takes the type of the right side.
    const bool lhs_is_lit =
        is_number_literal(b.lhs) && !is_number_literal(b.rhs);
    OperatorMethods operators(*this);
    std::unique_ptr<HirExpr> lhs;
    std::unique_ptr<HirExpr> rhs;
    if (lhs_is_lit) {
        rhs = lower_expr(b.rhs, op_expected);
        lhs = lower_expr(b.lhs, rhs->type);
    } else {
        lhs = lower_expr(b.lhs, op_expected);
        rhs = lower_expr(b.rhs, is_cmp ? operators.borrowed_type(lhs->type)
                                       : lhs->type);
    }

    // `panic` gives no value, so it takes the type of the other side.
    const TypeId never = mod_.types.never_ty();
    if (lhs->type == never && !is_logic)
        lhs->type = rhs->type;
    if (rhs->type == never && !is_logic)
        rhs->type = lhs->type;
    if (lhs->type == never && !is_logic)
        return lhs;
    if (is_cmp) {
        lhs = operators.borrowed(std::move(lhs));
        rhs = operators.borrowed(std::move(rhs));
        // Comparing only reads, so a '[]mut T' is as good as a '[]T'.
        for (auto* side : {&lhs, &rhs}) {
            const auto* slice = std::get_if<SliceType>(
                &mod_.types.get((*side)->type).kind);
            if (lhs->type == rhs->type || slice == nullptr || !slice->is_mut)
                continue;
            const TypeId shared = mod_.types.intern_slice(slice->elem, false);
            const auto at = (*side)->span;
            *side = std::make_unique<HirExpr>(
                HirExpr{.type = shared,
                        .span = at,
                        .kind = HirSlice{.target = std::move(*side),
                                         .start = nullptr,
                                         .end = nullptr}});
        }
    }
    if (auto call = operators.lower_binary(b.op, lhs, rhs, span))
        return call;
    const bool is_defined = check_operands(b.op, lhs->type, rhs->type, span);
    if (b.op == ast::BinaryOp::Pow && lhs->type == mod_.types.bigint_ty() &&
        mod_.types.is_fixed_int(rhs->type)) {
        rhs = std::make_unique<HirExpr>(HirExpr{
            .type = mod_.types.bigint_ty(),
            .span = rhs->span,
            .kind = HirCast{.operand = std::move(rhs)},
        });
    }
    const TypeId out_ty =
        b.op == ast::BinaryOp::Order && is_defined
            ? enum_name_to_type_.at("std.core.Ordering")
        : is_logic || is_cmp ? mod_.types.bool_ty()
        : is_defined         ? lhs->type
                             : mod_.types.error_ty();
    return std::make_unique<HirExpr>(HirExpr{
        .type = out_ty,
        .span = span,
        .kind = HirBinary{.op = b.op,
                          .lhs = std::move(lhs),
                          .rhs = std::move(rhs)},
    });
}

} // namespace slang::sema
