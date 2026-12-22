/// @file
/// @brief Expressions that have no file of their own.

#include "interface_values.hpp"
#include "builtins.hpp"
#include "constants.hpp"
#include "channels.hpp"
#include "patterns.hpp"
#include "bounds.hpp"
#include "calls.hpp"
#include "literals.hpp"
#include "module_analyzer.hpp"
#include "operator_methods.hpp"

#include "place.hpp"
#include "syntax_queries.hpp"
#include "slang/support/format.hpp"
#include "slang/support/target_features.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>
#include "slang/diag/codes.hpp"
#include "slang/ast/expressions.hpp"
#include "slang/ast/types.hpp"
#include "slang/hir/expressions.hpp"
#include "slang/hir/items.hpp"

namespace slang::sema {

using namespace slang::hir;

std::unique_ptr<HirExpr> ModuleAnalyzer::lower_expr(const ast::Expr* expr,
                                                    TypeId expected)
{
    auto res = lower_expr_inner(expr, expected);
    // Modules, types, and functions such as `print` have no type of their own.
    if (const auto* name = std::get_if<HirGlobalRef>(&res->kind);
        name != nullptr && !name->is_const &&
        res->type == mod_.types.void_ty()) {
        report_once(Code::S0047,
                    support::format("'{}' is a name, not a value", name->name),
                    expr->span);
        return error_expr(expr->span);
    }
    if (res->type == mod_.types.raw_ptr_ty() &&
        !require_unsafe("using a 'RawPtr'", expr->span))
        return error_expr(expr->span);
    return wrap_implicit_conversion(std::move(res), expected);
}

std::unique_ptr<HirExpr> ModuleAnalyzer::lower_expr_inner(const ast::Expr* expr,
                                                          TypeId expected)
{
    if (expr == nullptr) {
        return std::make_unique<HirExpr>(HirExpr{
            .type = mod_.types.error_ty(),
            .span = {},
            .kind = HirBoolLit{.value = false},
        });
    }

    return std::visit(
        [this, expr, expected](const auto& e) -> std::unique_ptr<HirExpr> {
            using T = std::decay_t<decltype(e)>;
            if constexpr (std::is_same_v<T, ast::IntLitExpr>) {
                return Literals(*this).lower_int_lit(e, expected, expr->span);
            } else if constexpr (std::is_same_v<T, ast::FloatLitExpr>) {
                return Literals(*this).lower_float_lit(e, expected, expr->span);
            } else if constexpr (std::is_same_v<T, ast::CharLitExpr>) {
                return std::make_unique<HirExpr>(HirExpr{
                    .type = mod_.types.char_ty(),
                    .span = expr->span,
                    .kind = HirCharLit{.codepoint = e.codepoint},
                });
            } else if constexpr (std::is_same_v<T, ast::StringLitExpr>) {
                return Literals(*this).lower_string_lit(e, expr->span);
            } else if constexpr (std::is_same_v<T, ast::FormatStringExpr>) {
                return Literals(*this).lower_format_string(e, expr->span);
            } else if constexpr (std::is_same_v<T, ast::BoolLitExpr>) {
                return std::make_unique<HirExpr>(HirExpr{
                    .type = mod_.types.bool_ty(),
                    .span = expr->span,
                    .kind = HirBoolLit{.value = e.value},
                });
            } else if constexpr (std::is_same_v<T, ast::SelfExpr>) {
                return lower_self_expr(expr->span);
            } else if constexpr (std::is_same_v<T, ast::IdentExpr>) {
                return lower_ident_expr(e, expr->span);
            } else if constexpr (std::is_same_v<T, ast::UnaryExpr>) {
                return lower_unary_expr(e, expected, expr->span);
            } else if constexpr (std::is_same_v<T, ast::BinaryExpr>) {
                return lower_binary_expr(e, expected, expr->span);
            } else if constexpr (std::is_same_v<T, ast::CastExpr>) {
                return lower_cast_expr(e, expr->span);
            } else if constexpr (std::is_same_v<T, ast::NamedArgExpr>) {
                report_once(Code::S0056,
                            support::format("this call has no parameter '{}': it "
                                            "takes its arguments by their place",
                                            e.name),
                            expr->span, "leave the name out");
                return lower_expr(e.value, expected);
            } else if constexpr (std::is_same_v<T, ast::CallExpr>) {
                return Calls(*this).lower_call_expr(e, expected, expr->span, false);
            } else if constexpr (std::is_same_v<T, ast::IndexExpr>) {
                return lower_index_expr(e, expr->span);
            } else if constexpr (std::is_same_v<T, ast::SliceExpr>) {
                return lower_slice_expr(e, expr->span);
            } else if constexpr (std::is_same_v<T, ast::FieldExpr>) {
                return lower_field_expr(e, expected, expr->span);
            } else if constexpr (std::is_same_v<T, ast::DerefExpr>) {
                return lower_deref_expr(e, expr->span);
            } else if constexpr (std::is_same_v<T, ast::AddrOfExpr>) {
                return lower_addr_of_expr(e, expr->span);
            } else if constexpr (std::is_same_v<T, ast::TryExpr>) {
                return lower_try_expr(e, expr->span);
            } else if constexpr (std::is_same_v<T, ast::StructLitExpr>) {
                return Literals(*this).lower_struct_lit(e, expected, expr->span);
            } else if constexpr (std::is_same_v<T, ast::ArrayLitExpr>) {
                return Literals(*this).lower_array_lit(e, expected, expr->span);
            } else if constexpr (std::is_same_v<T, ast::TupleLitExpr>) {
                return Literals(*this).lower_tuple_lit(e, expected, expr->span);
            } else if constexpr (std::is_same_v<T, ast::ClosureExpr>) {
                return lower_closure(e, expr->span);
            } else if constexpr (std::is_same_v<T, ast::IfExpr>) {
                return lower_if_expr(e, expected, expr->span);
            } else if constexpr (std::is_same_v<T, ast::MatchExpr>) {
                return Patterns(*this).lower_match_expr(e, expected, expr->span);
            } else if constexpr (std::is_same_v<T, ast::SelectExpr>) {
                return Channels(*this).lower_select(e, expected, expr->span);
            } else if constexpr (std::is_same_v<T, ast::BlockExpr>) {
                return lower_block_expr(e, expected, expr->span);
            } else if constexpr (std::is_same_v<T, ast::RegionExpr>) {
                return lower_region_expr(e, expected, expr->span);
            } else {
                return std::make_unique<HirExpr>(HirExpr{
                    .type = mod_.types.error_ty(),
                    .span = expr->span,
                    .kind = HirBoolLit{.value = false},
                });
            }
        },
        expr->kind);
}

std::unique_ptr<HirExpr>
ModuleAnalyzer::lower_self_expr(source::SourceSpan span)
{
    if (const auto* loc = lookup_local("self"))
        return Calls(*this).read_local(*loc, span);
    diag_.report(Code::S0006, "'self' not in scope", span);
    return std::make_unique<HirExpr>(HirExpr{
        .type = mod_.types.error_ty(),
        .span = span,
        .kind = HirBoolLit{.value = false},
    });
}

std::unique_ptr<HirExpr>
ModuleAnalyzer::lower_cast_expr(const ast::CastExpr& e, source::SourceSpan span)
{
    if (e.is_fits)
        return InterfaceValues(*this).fits(e, span);
    const TypeId dst = resolve_type(
        e.target_type, *cur_type_env_, cur_owner_struct_);
    // Fold integer literal casts to fixed-width integers at compile time (wrapping
    // mod 2^N) so wide literals like `big as u256` never allocate a runtime bigint.
    if (const auto* il = std::get_if<ast::IntLitExpr>(&e.operand->kind)) {
        const auto& dk = mod_.types.get(dst).kind;
        if (const auto* ui = std::get_if<UnsignedIntType>(&dk)) {
            const bigint::BigInt mask =
                (bigint::BigInt(1) << ui->bits) - bigint::BigInt(1);
            return std::make_unique<HirExpr>(HirExpr{
                .type = dst,
                .span = span,
                .kind = HirIntLit{.value = il->value & mask},
            });
        }
        if (const auto* si = std::get_if<SignedIntType>(&dk)) {
            const bigint::BigInt mod = bigint::BigInt(1) << si->bits;
            const bigint::BigInt half = bigint::BigInt(1) << (si->bits - 1);
            bigint::BigInt v = il->value & (mod - bigint::BigInt(1));
            if (v >= half)
                v = v - mod;
            return std::make_unique<HirExpr>(HirExpr{
                .type = dst,
                .span = span,
                .kind = HirIntLit{.value = std::move(v)},
            });
        }
    }
    // A literal takes the target type itself, so nothing is
    // lost on the way there.
    const bool is_exact =
        is_number_literal(e.operand) &&
        (dst == mod_.types.bigint_ty() ||
         dst == mod_.types.bigrat_ty() ||
         dst == mod_.types.bigfloat_ty());
    // So does a list that is written where a slice is needed.
    const bool is_list =
        std::holds_alternative<SliceType>(mod_.types.get(dst).kind) &&
        std::holds_alternative<ast::ArrayLitExpr>(e.operand->kind);
    auto op = lower_expr(e.operand,
                         is_exact || is_list ? dst : kInvalidTypeId);
    if (op->type == dst)
        return op;
    if (lend_as(op, dst, span) && op->type == dst)
        return op;
    if (dst == mod_.types.any_ty() ||
        std::holds_alternative<UnionType>(
            mod_.types.get(dst).kind)) {
        op = wrap_implicit_conversion(std::move(op), dst);
        if (op->type == dst)
            return op;
    }
    if (InterfaceValues values(*this);
        values.behind(dst) != kInvalidTypeId)
        return values.convert(std::move(op), dst, span);
    // The address without the table, or as another type, would be of no use.
    const bool from_interface =
        InterfaceValues(*this).behind(op->type) != kInvalidTypeId;
    if (from_interface || !is_castable(op->type, dst)) {
        report_once(
            Code::S0034,
            support::format("cannot convert '{}' to '{}'",
                        mod_.types.to_string(op->type),
                        mod_.types.to_string(dst)),
            span);
        return error_expr(span);
    }
    if (const auto* to = std::get_if<PointerType>(
            &mod_.types.get(dst).kind)) {
        const auto* from = std::get_if<PointerType>(
            &mod_.types.get(op->type).kind);
        if (from == nullptr)
            (void)require_unsafe("making a pointer from an address", span);
        else if (to->is_mut && !from->is_mut) {
            // A `*T` may be passed as `noalias readonly`: writing through it
            // would be undefined, so not even @[unsafe] code may make one.
            report_once(Code::S0066,
                        support::format("cannot make '{}' from '{}', which "
                                        "only reads",
                                        mod_.types.to_string(dst),
                                        mod_.types.to_string(op->type)),
                        span);
            return error_expr(span);
        } else if (from->pointee != to->pointee ||
                 (to->is_mut && !from->is_mut))
            (void)require_unsafe("changing what a pointer points to", span);
    }
    return std::make_unique<HirExpr>(HirExpr{
        .type = dst,
        .span = span,
        .kind = HirCast{.operand = std::move(op)},
    });
}

std::unique_ptr<HirExpr>
ModuleAnalyzer::lower_index_expr(const ast::IndexExpr& e,
                                 source::SourceSpan span)
{
    OperatorMethods operators(*this);
    auto tgt = operators.lower_container(e.target, "op []");
    if (auto place = operators.lower_index(tgt, e.index, span))
        return place;
    // A text is indexed by its bytes.
    if (tgt->type == mod_.types.str_ty() || tgt->type == mod_.types.string_ty())
        tgt = Builtins(*this).view_string(std::move(tgt), true, e.target->span);
    auto idx = lower_expr(e.index, mod_.types.usize_ty());
    TypeId elem_ty = mod_.types.error_ty();
    const auto& tk = mod_.types.get(tgt->type).kind;
    if (const auto* sl = std::get_if<SliceType>(&tk))
        elem_ty = sl->elem;
    else if (const auto* ar = std::get_if<ArrayType>(&tk))
        elem_ty = ar->elem;
    else if (tgt->type != mod_.types.error_ty())
        report_once(Code::S0013,
                    support::format("cannot index a value of type '{}'",
                                    mod_.types.to_string(tgt->type)),
                    tgt->span);
    return std::make_unique<HirExpr>(HirExpr{
        .type = elem_ty,
        .span = span,
        .kind = HirIndex{.target = std::move(tgt),
                         .index = std::move(idx)},
    });
}

std::unique_ptr<HirExpr>
ModuleAnalyzer::lower_slice_expr(const ast::SliceExpr& e,
                                 source::SourceSpan span)
{
    OperatorMethods operators(*this);
    auto tgt = operators.lower_container(e.target, "op [..]");
    if (auto part = operators.lower_slice(tgt, e, span))
        return part;
    std::unique_ptr<HirExpr> start_hir;
    std::unique_ptr<HirExpr> end_hir;
    if (e.start != nullptr)
        start_hir = lower_expr(e.start, mod_.types.usize_ty());
    if (e.end != nullptr)
        end_hir = lower_expr(e.end, mod_.types.usize_ty());
    TypeId res_ty = mod_.types.error_ty();
    const auto& tk = mod_.types.get(tgt->type).kind;
    if (std::holds_alternative<StrType>(tk)) {
        res_ty = mod_.types.str_ty();
    } else if (std::holds_alternative<SliceType>(tk)) {
        res_ty = tgt->type;
    } else if (const auto* ar = std::get_if<ArrayType>(&tk)) {
        res_ty = mod_.types.intern_slice(
            ar->elem,
            find_read_only(mod_.types, *cur_fn_, tgt.get())
                .writable());
    } else if (tgt->type != mod_.types.error_ty()) {
        // An error in the target was reported already.
        diag_.report(
            Code::S0013,
            support::format("cannot slice value of type '{}'",
                        mod_.types.to_string(tgt->type)),
            span);
    }
    return std::make_unique<HirExpr>(HirExpr{
        .type = res_ty,
        .span = span,
        .kind = HirSlice{.target = std::move(tgt),
                         .start = std::move(start_hir),
                         .end = std::move(end_hir)},
    });
}

std::unique_ptr<HirExpr>
ModuleAnalyzer::lower_deref_expr(const ast::DerefExpr& e,
                                 source::SourceSpan span)
{
    auto tgt = lower_expr(e.target, kInvalidTypeId);
    if (auto place = OperatorMethods(*this).lower_deref(tgt, span))
        return place;
    if (tgt->type != mod_.types.error_ty() &&
        !std::holds_alternative<PointerType>(mod_.types.get(tgt->type).kind)) {
        diag_.report(
            Code::S0013,
            support::format("cannot dereference non-pointer type '{}'",
                        mod_.types.to_string(tgt->type)),
            span);
        return error_expr(span);
    }
    auto place = deref(std::move(tgt));
    place->span = span;
    return place;
}

std::unique_ptr<HirExpr> ModuleAnalyzer::deref(std::unique_ptr<HirExpr> tgt)
{
    const auto span = tgt->span;
    TypeId elem_ty = mod_.types.error_ty();
    bool check_gen = false;
    if (const auto* pt = std::get_if<PointerType>(
            &mod_.types.get(tgt->type).kind)) {
        elem_ty = pt->pointee;
        if (pt->is_region_fat) {
            // Static dominance elision: elide check iff pointer originates
            // from an active enclosing region dominating this dereference.
            check_gen = true;
            if (const auto* lref =
                    std::get_if<HirLocalRef>(&tgt->kind)) {
                const auto& loc = local_states_[lref->local_id];
                if (loc.origin_region_depth.has_value() &&
                    *loc.origin_region_depth <= cur_region_depth_) {
                    check_gen = false;
                }
            }
        }
    }
    return std::make_unique<HirExpr>(HirExpr{
        .type = elem_ty,
        .span = span,
        .kind = HirDeref{.target = std::move(tgt),
                         .check_gen_required = check_gen},
    });
}

std::unique_ptr<HirExpr>
ModuleAnalyzer::lower_addr_of_expr(const ast::AddrOfExpr& e,
                                   source::SourceSpan span)
{
    const bool tracked = std::exchange(track_address_, false);
    auto tgt = lower_expr(e.target, kInvalidTypeId);
    if (InterfaceValues values(*this); values.is_interface(tgt->type)) {
        const TypeId pointer = mod_.types.intern_pointer(tgt->type, e.is_mut);
        return values.lend(std::move(tgt), pointer, e.is_mut);
    }
    if (e.is_mut)
        OperatorMethods(*this).make_writable(*tgt);
    require_address(*tgt);
    const TypeId pty = mod_.types.intern_pointer(
        tgt->type, e.is_mut, tracked);
    return std::make_unique<HirExpr>(HirExpr{
        .type = pty,
        .span = span,
        .kind = HirAddrOf{.target = std::move(tgt),
                          .is_mut = e.is_mut},
    });
}

std::unique_ptr<HirExpr> ModuleAnalyzer::lower_try_expr(const ast::TryExpr& e,
                                                        source::SourceSpan span)
{
    auto tgt = lower_expr(e.target, kInvalidTypeId);
    TypeId ok_ty = tgt->type;
    std::uint32_t ok_tag = 0;
    std::uint32_t err_tag = 1;
    bool is_option = false;
    if (const auto* et = std::get_if<EnumType>(
            &mod_.types.get(tgt->type).kind)) {
        const auto& he = mod_.enums[et->enum_id];
        bool found_ok = false;
        for (const auto& v : he.variants) {
            if (v.name == "Ok" || v.name == "Some") {
                ok_tag = v.tag;
                is_option = (v.name == "Some");
                ok_ty = v.payload.empty() ? mod_.types.void_ty()
                                          : v.payload[0];
                found_ok = true;
            } else if (v.name == "Err" || v.name == "None") {
                err_tag = v.tag;
            }
        }
        if (!found_ok) {
            diag_.report(
                Code::S0018,
                support::format("'?' requires Option or Result enum, got '{}'",
                            he.name),
                span);
        }
    } else if (tgt->type != mod_.types.error_ty()) {
        diag_.report(
            Code::S0018,
            support::format("'?' requires Option or Result, got '{}'",
                        mod_.types.to_string(tgt->type)),
            span);
    }
    check_try_propagation(tgt->type, is_option, span);
    return std::make_unique<HirExpr>(HirExpr{
        .type = ok_ty,
        .span = span,
        .kind = HirTry{.target = std::move(tgt),
                       .ok_tag = ok_tag,
                       .err_tag = err_tag,
                       .is_option = is_option},
    });
}

std::unique_ptr<HirExpr> ModuleAnalyzer::lower_if_expr(const ast::IfExpr& e,
                                                       TypeId expected,
                                                       source::SourceSpan span)
{
    bool has_pat_branch = false;
    for (const auto& br : e.branches) {
        if (br.is_pattern_branch) {
            has_pat_branch = true;
            break;
        }
    }
    if (has_pat_branch) {
        YieldInfo yields{.type = expected};
        return Patterns(*this).lower_pattern_if_expr(e, 0, yields, span);
    }

    // `if target_has("...")` dead-branch pruning, mirroring `if T fits I`.
    std::function<std::optional<bool>(const ast::Expr*)> eval_target_cond;
    eval_target_cond = [&](const ast::Expr* cond) -> std::optional<bool> {
        if (cond == nullptr)
            return std::nullopt;
        if (const auto* call = std::get_if<ast::CallExpr>(&cond->kind)) {
            const auto* id = std::get_if<ast::IdentExpr>(&call->callee->kind);
            if (id != nullptr && id->name == "target_has" &&
                lookup_local(id->name) == nullptr &&
                id->generic_args.empty() && call->args.size() == 1) {
                const auto val = Constants(*this).eval_const_expr(
                    call->args[0], mod_.types.str_ty());
                const auto* feat =
                    val ? std::get_if<std::string>(&*val) : nullptr;
                if (feat != nullptr && support::is_known_target_feature(*feat))
                    return cur_target_features_.contains(*feat);
            }
            return std::nullopt;
        }
        if (const auto* un = std::get_if<ast::UnaryExpr>(&cond->kind);
            un != nullptr && un->op == ast::UnaryOp::Not) {
            if (auto inner = eval_target_cond(un->operand))
                return !(*inner);
            return std::nullopt;
        }
        if (const auto* bin = std::get_if<ast::BinaryExpr>(&cond->kind);
            bin != nullptr &&
            (bin->op == ast::BinaryOp::And || bin->op == ast::BinaryOp::Or)) {
            const auto lhs = eval_target_cond(bin->lhs);
            if (bin->op == ast::BinaryOp::And && lhs && !*lhs)
                return false;
            if (bin->op == ast::BinaryOp::Or && lhs && *lhs)
                return true;
            const auto rhs = eval_target_cond(bin->rhs);
            if (lhs && rhs)
                return bin->op == ast::BinaryOp::And ? (*lhs && *rhs)
                                                     : (*lhs || *rhs);
        }
        return std::nullopt;
    };

    HirIf hi;
    hi.label = std::string(e.label);
    YieldInfo yields{.type = expected};
    for (const auto& br : e.branches) {
        if (const auto target_val = eval_target_cond(br.condition)) {
            if (!*target_val) {
                left_out_branch_ = true;
                continue;
            }
            left_out_branch_ = left_out_branch_ || &br != &e.branches.back() ||
                               e.else_block != nullptr;
            hi.else_block = lower_block(br.body, e.label, false, false,
                                        std::nullopt, &yields);
            break;
        }
        if (is_written_constant(br.condition))
            report_once(Code::W0004, "this condition is always the same",
                        br.condition->span,
                        "remove the test; or give the value a name with "
                        "'const' if it is a switch");
        // `if T fits I`: in generic code, the branch may use the methods of
        // `I`; in an instance, only the branch that applies is made.
        const auto* test = std::get_if<ast::CastExpr>(&br.condition->kind);
        const auto type_test =
            test != nullptr ? InterfaceValues(*this).type_test(*test) : std::nullopt;
        if (type_test && !is_type_param(type_test->first)) {
            if (!Bounds(*this).check_bound(type_test->first, type_test->second, std::nullopt)) {
                left_out_branch_ = true;
                continue;
            }
            left_out_branch_ = left_out_branch_ || &br != &e.branches.back() ||
                               e.else_block != nullptr;
            hi.else_block = lower_block(br.body, e.label, false, false,
                                        std::nullopt, &yields);
            break;
        }
        const auto outer_bounds = param_bounds_;
        if (type_test)
            param_bounds_[type_test->first].push_back(type_test->second);
        auto cond = lower_expr(br.condition, mod_.types.bool_ty());
        auto body = lower_block(br.body, e.label, false, false,
                                std::nullopt, &yields);
        param_bounds_ = outer_bounds;
        hi.branches.push_back(HirIfBranch{
            .condition = std::move(cond),
            .body = std::move(body),
        });
    }
    if (hi.else_block != nullptr) {
        // A branch that always applies took the place of what follows.
    } else if (e.else_block != nullptr) {
        hi.else_block = lower_block(e.else_block, e.label, false,
                                    false, std::nullopt, &yields);
    }
    if (hi.branches.empty()) {
        // Only `T fits I` tests, decided: what remains is one block.
        auto body = hi.else_block != nullptr ? std::move(hi.else_block)
                                             : std::make_unique<HirBlock>();
        body->span = span;
        return std::make_unique<HirExpr>(HirExpr{
            .type = result_type(yields),
            .span = span,
            .kind = HirBlockExpr{.label = std::string(e.label), .body = std::move(body)},
        });
    }
    return std::make_unique<HirExpr>(HirExpr{
        .type = result_type(yields),
        .span = span,
        .kind = std::move(hi),
    });
}

std::unique_ptr<HirExpr>
ModuleAnalyzer::lower_block_expr(const ast::BlockExpr& e, TypeId expected,
                                 source::SourceSpan span)
{
    YieldInfo yields{.type = expected};
    auto blk = lower_block(e.block, e.label, false, false,
                           std::nullopt, &yields);
    return std::make_unique<HirExpr>(HirExpr{
        .type = result_type(yields),
        .span = span,
        .kind = HirBlockExpr{.label = std::string(e.label),
                             .body = std::move(blk)},
    });
}

std::unique_ptr<HirExpr>
ModuleAnalyzer::lower_region_expr(const ast::RegionExpr& e, TypeId expected,
                                  source::SourceSpan span)
{
    cur_fn_->allocates = true;
    HirRegionExpr hre;
    hre.label = std::string(e.label);
    if (e.cap != nullptr)
        hre.cap = lower_expr(e.cap, mod_.types.usize_ty());
    const TypeId lent_region =
        mod_.types.intern_pointer(mod_.types.region_ty(), true);
    if (e.from != nullptr) {
        hre.from = lower_expr(e.from, lent_region);
        if (hre.from->type != lent_region &&
            hre.from->type != mod_.types.error_ty()) {
            report_once(
                Code::S0010,
                support::format("'from' takes a '*mut Region', not '{}'",
                            mod_.types.to_string(hre.from->type)),
                hre.from->span, "write 'region r(from: pool.&mut)'");
        }
    }

    YieldInfo yields{.type = expected};
    push_scope(e.label, false, true, std::nullopt, &yields);
    if (!e.name.empty()) {
        // `r` lends the block's region; the block itself owns it.
        const LocalId rloc = declare_local(
            e.name, lent_region, true, false, span,
            std::nullopt, std::nullopt, std::nullopt);
        // The block allocates in it, and options need a name: never unused.
        local_states_[rloc].used = true;
        scopes_.back().region_local = rloc;
        hre.region_local = rloc;
        active_regions_.insert(rloc);
    }
    hre.body = lower_block(e.body, {}, false, false,
                           hre.region_local, &yields);
    pop_scope();

    return std::make_unique<HirExpr>(HirExpr{
        .type = result_type(yields),
        .span = span,
        .kind = std::move(hre),
    });
}

std::unique_ptr<HirExpr>
ModuleAnalyzer::lower_closure(const ast::ClosureExpr& cl,
                              source::SourceSpan span)
{
    HirClosure hc;
    hc.lifted_fn_name =
        support::format("{}__closure_{}", cur_fn_->name,
                        closure_counts_[cur_fn_->name]++);
    std::vector<std::string> cap_names;
    for (const auto& cap : cl.captures) {
        if (lookup_local(cap.name) == nullptr) {
            diag_.report(
                Code::S0006,
                support::format("closure captures unresolved identifier '{}'",
                            cap.name),
                cap.span);
            continue;
        }
        hc.captures.push_back(lower_expr(cap.value, kInvalidTypeId));
        cap_names.emplace_back(cap.name);
    }
    FunctionType ft;
    for (const auto& p : cl.params)
        ft.params.push_back(
            resolve_type(p.type, *cur_type_env_, cur_owner_struct_));
    ft.ret = cl.ret_type != nullptr
                 ? resolve_type(cl.ret_type, *cur_type_env_, cur_owner_struct_)
                 : mod_.types.void_ty();

    // Lift closure body into a real HirFunction taking `(__env: *u8, params...)`.
    HirFunction lifted;
    lifted.name = hc.lifted_fn_name;
    lifted.ret_type = ft.ret;
    lifted.span = span;
    lifted.is_closure_lifted = true;
    // Callers of a function value pass the region unconditionally.
    lifted.allocates = true;

    HirFunction* saved_fn = cur_fn_;
    auto saved_scopes = std::move(scopes_);
    auto saved_locals = std::move(local_states_);
    const std::size_t saved_reg_depth = cur_region_depth_;
    const bool saved_declares_return = cur_declares_return_;

    auto saved_active_regions = std::exchange(active_regions_, {});
    cur_fn_ = &lifted;
    cur_declares_return_ = cl.ret_type != nullptr;
    scopes_.clear();
    local_states_.clear();
    cur_region_depth_ = 0;

    push_scope({}, false, false, std::nullopt);
    const LocalId env_lid =
        declare_local("__env", mod_.types.raw_ptr_ty(), true, true, span, std::nullopt,
                      std::nullopt, std::nullopt);
    lifted.params.push_back(env_lid);

    for (std::size_t i = 0; i < cl.params.size(); ++i) {
        const LocalId plid =
            declare_local(cl.params[i].name, ft.params[i], true, true,
                          cl.params[i].span, std::nullopt, std::nullopt,
                          std::nullopt);
        lifted.params.push_back(plid);
    }

    for (std::size_t i = 0; i < cap_names.size(); ++i) {
        // All copies of the closure share what it captured, and other
        // coroutines may hold one, so its body cannot change it.
        const LocalId clid =
            declare_local(cap_names[i], hc.captures[i]->type, true, false,
                          hc.captures[i]->span, std::nullopt, std::nullopt, std::nullopt);
        // A capture may only keep a value alive, and has to repeat the name
        // of the variable it takes: it is never reported as unused.
        local_states_[clid].used = true;
        lifted.capture_unpack_locals.push_back(clid);
    }

    lifted.body = lower_block(cl.body, {}, false, false, std::nullopt,
                              nullptr);
    pop_scope();

    cur_fn_ = saved_fn;
    scopes_ = std::move(saved_scopes);
    local_states_ = std::move(saved_locals);
    cur_region_depth_ = saved_reg_depth;
    active_regions_ = std::move(saved_active_regions);
    cur_declares_return_ = saved_declares_return;

    lifted.module = cur_module_prefix_;
    mod_.functions.push_back(std::move(lifted));

    return std::make_unique<HirExpr>(HirExpr{
        .type = mod_.types.intern_function(std::move(ft)),
        .span = span,
        .kind = std::move(hc),
    });
}

std::unique_ptr<HirExpr> ModuleAnalyzer::error_expr(source::SourceSpan span)
{
    return std::make_unique<HirExpr>(HirExpr{
        .type = mod_.types.error_ty(),
        .span = span,
        .kind = HirIntLit{.value = BigInt(0)},
    });
}

} // namespace slang::sema
