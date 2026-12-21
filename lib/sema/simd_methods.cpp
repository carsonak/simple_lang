/// @file
/// @brief Semantic checking and HIR lowering for `Simd![T, N]` operations.

#include "simd_methods.hpp"

#include "constants.hpp"
#include "slang/ast/expressions.hpp"
#include "slang/ast/types.hpp"
#include "slang/diag/codes.hpp"
#include "slang/hir/expressions.hpp"
#include "slang/support/format.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace slang::sema {

using namespace slang::hir;
using diag::Code;

namespace {

/// @brief All instance methods provided on `Simd![T, N]`.
constexpr std::array<std::string_view, 16> kSimdMethods{
    "len",          "get",          "set",          "store",
    "to_array",     "shuffle",      "wrapping_add", "wrapping_sub",
    "wrapping_mul", "wrapping_neg", "reduce_add",   "reduce_or",
    "reduce_and",   "reduce_xor",   "any",          "all",
};

/// @brief All static constructors provided on `Simd![T, N]`.
constexpr std::array<std::string_view, 3> kSimdStaticMethods{
    "splat", "load", "from_array",
};

} // namespace

void SimdMethods::offer_names(support::Closest& near)
{
    for (const std::string_view name : kSimdMethods)
        near.offer(name);
}

std::optional<TypeId> SimdMethods::resolve_simd_target(const ast::Expr* target)
{
    const auto* id = std::get_if<ast::IdentExpr>(&target->kind);
    if (id == nullptr || sema_.lookup_local(id->name) != nullptr)
        return std::nullopt;
    if (id->name == "Simd") {
        std::array<std::string_view, 1> path{id->name};
        const ast::TypeNode node{
            .span = target->span,
            .kind = ast::NamedType{.path = path,
                                   .generic_args = id->generic_args}};
        return sema_.resolve_type(&node, *sema_.cur_type_env_,
                                  sema_.cur_owner_struct_);
    }
    if (const auto param = sema_.cur_type_env_->find(std::string(id->name));
        param != sema_.cur_type_env_->end()) {
        if (std::holds_alternative<SimdType>(
                sema_.mod_.types.get(param->second).kind))
            return param->second;
    }
    const std::string qname = sema_.resolve_local_or_qualified(id->name);
    if (sema_.alias_decls_.contains(qname)) {
        std::array<std::string_view, 1> path{id->name};
        const ast::TypeNode node{
            .span = target->span,
            .kind = ast::NamedType{.path = path,
                                   .generic_args = id->generic_args}};
        const TypeId resolved = sema_.resolve_type(
            &node, *sema_.cur_type_env_, sema_.cur_owner_struct_);
        if (std::holds_alternative<SimdType>(
                sema_.mod_.types.get(resolved).kind))
            return resolved;
    }
    return std::nullopt;
}

std::unique_ptr<HirExpr> SimdMethods::lower_static(const ast::FieldExpr& fld,
                                                   const ast::CallExpr& call,
                                                   source::SourceSpan span)
{
    const auto simd_ty_opt = resolve_simd_target(fld.target);
    if (!simd_ty_opt)
        return nullptr;
    const TypeId simd_ty = *simd_ty_opt;
    if (simd_ty == sema_.mod_.types.error_ty()) {
        for (const ast::Expr* arg : call.args)
            sema_.lower_expr(arg, kInvalidTypeId);
        return sema_.error_expr(span);
    }
    const SimdType sv =
        std::get<SimdType>(sema_.mod_.types.get(simd_ty).kind);
    if (!fld.generic_args.empty()) {
        sema_.diag_.report(
            Code::S0009,
            support::format("'{}' expects 0 type arguments, got {}", fld.field,
                            fld.generic_args.size()),
            span);
        return sema_.error_expr(span);
    }

    if (fld.field == "splat") {
        if (call.args.size() != 1) {
            sema_.diag_.report(
                Code::S0016,
                support::format("'splat' expects 1 argument, got {}",
                                call.args.size()),
                span);
            return sema_.error_expr(span);
        }
        auto val = sema_.lower_expr(call.args[0], sv.elem);
        if (val->type != sv.elem &&
            val->type != sema_.mod_.types.error_ty()) {
            sema_.diag_.report(
                Code::S0010,
                support::format("the argument of 'splat' must be '{}', not '{}'",
                                sema_.mod_.types.to_string(sv.elem),
                                sema_.mod_.types.to_string(val->type)),
                val->span);
            return sema_.error_expr(span);
        }
        HirCall hc;
        hc.callee_name = "__slang_simd_splat";
        hc.args.push_back(std::move(val));
        return std::make_unique<HirExpr>(HirExpr{
            .type = simd_ty, .span = span, .kind = std::move(hc)});
    }

    if (fld.field == "load") {
        if (call.args.size() != 2) {
            sema_.diag_.report(
                Code::S0016,
                support::format("'load' expects 2 arguments (slice, index), got {}",
                                call.args.size()),
                span);
            return sema_.error_expr(span);
        }
        const TypeId ro_slice = sema_.mod_.types.intern_slice(sv.elem, false);
        const TypeId rw_slice = sema_.mod_.types.intern_slice(sv.elem, true);
        auto slice = sema_.lower_expr(call.args[0], ro_slice);
        if (slice->type != ro_slice && slice->type != rw_slice &&
            slice->type != sema_.mod_.types.error_ty()) {
            sema_.diag_.report(
                Code::S0010,
                support::format("first argument of 'load' must be '{}' or '{}', not '{}'",
                                sema_.mod_.types.to_string(ro_slice),
                                sema_.mod_.types.to_string(rw_slice),
                                sema_.mod_.types.to_string(slice->type)),
                slice->span);
            return sema_.error_expr(span);
        }
        auto idx = sema_.lower_expr(call.args[1], sema_.mod_.types.usize_ty());
        if (idx->type != sema_.mod_.types.usize_ty() &&
            idx->type != sema_.mod_.types.error_ty()) {
            sema_.diag_.report(
                Code::S0010,
                support::format("second argument of 'load' must be 'usize', not '{}'",
                                sema_.mod_.types.to_string(idx->type)),
                idx->span);
            return sema_.error_expr(span);
        }
        HirCall hc;
        hc.callee_name = "__slang_simd_load";
        hc.args.push_back(std::move(slice));
        hc.args.push_back(std::move(idx));
        return std::make_unique<HirExpr>(HirExpr{
            .type = simd_ty, .span = span, .kind = std::move(hc)});
    }

    if (fld.field == "from_array") {
        if (call.args.size() != 1) {
            sema_.diag_.report(
                Code::S0016,
                support::format("'from_array' expects 1 argument, got {}",
                                call.args.size()),
                span);
            return sema_.error_expr(span);
        }
        const TypeId arr_ty = sema_.mod_.types.intern_array(
            sv.elem, sv.lanes, sv.lanes_param);
        auto arr = sema_.lower_expr(call.args[0], arr_ty);
        if (arr->type != arr_ty &&
            arr->type != sema_.mod_.types.error_ty()) {
            sema_.diag_.report(
                Code::S0010,
                support::format("the argument of 'from_array' must be '{}', not '{}'",
                                sema_.mod_.types.to_string(arr_ty),
                                sema_.mod_.types.to_string(arr->type)),
                arr->span);
            return sema_.error_expr(span);
        }
        HirCall hc;
        hc.callee_name = "__slang_simd_from_array";
        hc.args.push_back(std::move(arr));
        return std::make_unique<HirExpr>(HirExpr{
            .type = simd_ty, .span = span, .kind = std::move(hc)});
    }

    support::Closest near(fld.field);
    for (const std::string_view m : kSimdStaticMethods)
        near.offer(m);
    sema_.report_once(
        Code::S0030,
        support::format("'{}' has no function '{}'",
                        sema_.mod_.types.to_string(simd_ty), fld.field),
        span, near.hint());
    for (const ast::Expr* arg : call.args)
        sema_.lower_expr(arg, kInvalidTypeId);
    return sema_.error_expr(span);
}

std::unique_ptr<HirExpr>
SimdMethods::lower_shuffle(std::unique_ptr<HirExpr> recv, TypeId recv_ty,
                           const SimdType& sv, const ast::CallExpr& call,
                           source::SourceSpan span)
{
    if (call.args.size() != 2) {
        sema_.diag_.report(
            Code::S0016,
            support::format("'shuffle' expects 2 arguments (other, mask), got {}",
                            call.args.size()),
            span);
        return sema_.error_expr(span);
    }
    auto other = sema_.lower_expr(call.args[0], recv_ty);
    if (other->type != recv_ty &&
        other->type != sema_.mod_.types.error_ty()) {
        sema_.diag_.report(
            Code::S0010,
            support::format("first argument of 'shuffle' must be '{}', not '{}'",
                            sema_.mod_.types.to_string(recv_ty),
                            sema_.mod_.types.to_string(other->type)),
            other->span);
        return sema_.error_expr(span);
    }

    // Evaluate compile-time lane index array (either inline `[...]` or module `const` array).
    std::vector<std::uint64_t> indices;
    const ast::Expr* mask_expr = call.args[1];
    if (const auto* arr = std::get_if<ast::ArrayLitExpr>(&mask_expr->kind)) {
        if (arr->repeat != nullptr) {
            const auto rep = Constants(sema_).array_length(arr->repeat);
            const auto elem =
                arr->elements.empty()
                    ? std::nullopt
                    : Constants(sema_).eval_const_expr(
                          arr->elements[0], sema_.mod_.types.usize_ty());
            const auto* num =
                elem ? std::get_if<BigInt>(&*elem) : nullptr;
            const auto lane_val = num != nullptr ? num->to_i64() : std::unexpected(bigint::BigIntError::Overflow);
            if (!rep || !lane_val || *lane_val < 0) {
                sema_.diag_.report(
                    Code::S0003,
                    "shuffle mask must be a compile-time constant array of lane indices",
                    mask_expr->span);
                return sema_.error_expr(span);
            }
            indices.assign(*rep, static_cast<std::uint64_t>(*lane_val));
        } else {
            for (const ast::Expr* el : arr->elements) {
                const auto val = Constants(sema_).eval_const_expr(
                    el, sema_.mod_.types.usize_ty());
                const auto* num =
                    val ? std::get_if<BigInt>(&*val) : nullptr;
                const auto lane_val =
                    num != nullptr ? num->to_i64()
                                   : std::unexpected(bigint::BigIntError::Overflow);
                if (!lane_val || *lane_val < 0) {
                    sema_.diag_.report(
                        Code::S0003,
                        "shuffle mask entries must be compile-time non-negative integers",
                        el->span);
                    return sema_.error_expr(span);
                }
                indices.push_back(static_cast<std::uint64_t>(*lane_val));
            }
        }
    } else if (const auto* id = std::get_if<ast::IdentExpr>(&mask_expr->kind);
               id != nullptr && sema_.lookup_local(id->name) == nullptr) {
        const std::string qname = sema_.resolve_local_or_qualified(id->name);
        if (const auto cit = sema_.const_decls_.find(qname);
            cit != sema_.const_decls_.end()) {
            Constants(sema_).resolve_top_const(qname, cit->second);
            const auto hir_c = std::ranges::find(
                sema_.mod_.consts, qname, &HirConst::name);
            if (hir_c != sema_.mod_.consts.end() &&
                !hir_c->elements.empty()) {
                for (const ConstValue& cv : hir_c->elements) {
                    const auto* num = std::get_if<BigInt>(&cv);
                    const auto lane_val =
                        num != nullptr
                            ? num->to_i64()
                            : std::unexpected(bigint::BigIntError::Overflow);
                    if (!lane_val || *lane_val < 0) {
                        sema_.diag_.report(
                            Code::S0003,
                            "shuffle mask entries must be non-negative integers",
                            mask_expr->span);
                        return sema_.error_expr(span);
                    }
                    indices.push_back(static_cast<std::uint64_t>(*lane_val));
                }
            }
        }
        if (indices.empty()) {
            sema_.diag_.report(
                Code::S0003,
                "shuffle mask must be a compile-time constant array of lane indices",
                mask_expr->span);
            return sema_.error_expr(span);
        }
    } else {
        sema_.diag_.report(
            Code::S0003,
            "shuffle mask must be a compile-time constant array of lane indices",
            mask_expr->span);
        return sema_.error_expr(span);
    }

    if (!TypeTable::is_valid_simd_lanes(indices.size())) {
        sema_.diag_.report(
            Code::S0008,
            support::format(
                "shuffle mask length '{}' must be a power of two between 2 and 64",
                indices.size()),
            mask_expr->span, "use 2, 4, 8, 16, 32, or 64 lanes");
        return sema_.error_expr(span);
    }
    if (sv.lanes_param == kInvalidTypeId) {
        const std::uint64_t limit = static_cast<std::uint64_t>(sv.lanes) * 2U;
        for (const std::uint64_t lane : indices) {
            if (lane >= limit) {
                sema_.diag_.report(
                    Code::S0004,
                    support::format(
                        "shuffle lane index {} is out of range 0..{}",
                        lane, limit - 1),
                    mask_expr->span);
                return sema_.error_expr(span);
            }
        }
    }

    const TypeId out_ty = sema_.mod_.types.intern_simd(
        sv.elem, static_cast<std::uint32_t>(indices.size()));
    const TypeId u32_ty = sema_.mod_.types.intern_unsigned(32);
    HirCall hc;
    hc.callee_name = "__slang_simd_shuffle";
    hc.args.push_back(std::move(recv));
    hc.args.push_back(std::move(other));
    for (const std::uint64_t lane : indices) {
        hc.args.push_back(std::make_unique<HirExpr>(HirExpr{
            .type = u32_ty,
            .span = mask_expr->span,
            .kind = HirIntLit{.value = BigInt(static_cast<std::int64_t>(lane))},
        }));
    }
    return std::make_unique<HirExpr>(HirExpr{
        .type = out_ty, .span = span, .kind = std::move(hc)});
}

std::unique_ptr<HirExpr>
SimdMethods::lower_method(std::unique_ptr<HirExpr>& recv, TypeId recv_ty,
                          const ast::FieldExpr& fld, const ast::CallExpr& call,
                          source::SourceSpan span)
{
    const auto* simd_ptr =
        std::get_if<SimdType>(&sema_.mod_.types.get(recv_ty).kind);
    if (simd_ptr == nullptr)
        return nullptr;
    const SimdType sv = *simd_ptr;
    const bool is_float =
        std::holds_alternative<FloatType>(sema_.mod_.types.get(sv.elem).kind);

    if (!fld.generic_args.empty()) {
        sema_.diag_.report(
            Code::S0009,
            support::format("'{}' expects 0 type arguments, got {}", fld.field,
                            fld.generic_args.size()),
            span);
        return sema_.error_expr(span);
    }

    auto take_recv = [&]() -> std::unique_ptr<HirExpr> {
        if (recv->type != recv_ty) {
            const auto at = recv->span;
            return std::make_unique<HirExpr>(HirExpr{
                .type = recv_ty,
                .span = at,
                .kind = HirDeref{.target = std::move(recv)},
            });
        }
        return std::move(recv);
    };

    if (fld.field == "len") {
        if (!call.args.empty()) {
            sema_.diag_.report(
                Code::S0016,
                support::format("'len' expects 0 arguments, got {}",
                                call.args.size()),
                span);
            return sema_.error_expr(span);
        }
        HirCall hc;
        hc.callee_name = "__slang_simd_len";
        hc.args.push_back(take_recv());
        return std::make_unique<HirExpr>(HirExpr{
            .type = sema_.mod_.types.usize_ty(),
            .span = span,
            .kind = std::move(hc),
        });
    }

    if (fld.field == "get") {
        if (call.args.size() != 1) {
            sema_.diag_.report(
                Code::S0016,
                support::format("'get' expects 1 argument, got {}",
                                call.args.size()),
                span);
            return sema_.error_expr(span);
        }
        auto idx = sema_.lower_expr(call.args[0], sema_.mod_.types.usize_ty());
        if (idx->type != sema_.mod_.types.usize_ty() &&
            idx->type != sema_.mod_.types.error_ty()) {
            sema_.diag_.report(
                Code::S0010,
                support::format("the argument of 'get' must be 'usize', not '{}'",
                                sema_.mod_.types.to_string(idx->type)),
                idx->span);
            return sema_.error_expr(span);
        }
        HirCall hc;
        hc.callee_name = "__slang_simd_get";
        hc.args.push_back(take_recv());
        hc.args.push_back(std::move(idx));
        return std::make_unique<HirExpr>(HirExpr{
            .type = sv.elem, .span = span, .kind = std::move(hc)});
    }

    if (fld.field == "set") {
        if (call.args.size() != 2) {
            sema_.diag_.report(
                Code::S0016,
                support::format("'set' expects 2 arguments (index, value), got {}",
                                call.args.size()),
                span);
            return sema_.error_expr(span);
        }
        auto idx = sema_.lower_expr(call.args[0], sema_.mod_.types.usize_ty());
        if (idx->type != sema_.mod_.types.usize_ty() &&
            idx->type != sema_.mod_.types.error_ty()) {
            sema_.diag_.report(
                Code::S0010,
                support::format("first argument of 'set' must be 'usize', not '{}'",
                                sema_.mod_.types.to_string(idx->type)),
                idx->span);
            return sema_.error_expr(span);
        }
        auto val = sema_.lower_expr(call.args[1], sv.elem);
        if (val->type != sv.elem &&
            val->type != sema_.mod_.types.error_ty()) {
            sema_.diag_.report(
                Code::S0010,
                support::format("second argument of 'set' must be '{}', not '{}'",
                                sema_.mod_.types.to_string(sv.elem),
                                sema_.mod_.types.to_string(val->type)),
                val->span);
            return sema_.error_expr(span);
        }
        HirCall hc;
        hc.callee_name = "__slang_simd_set";
        hc.args.push_back(take_recv());
        hc.args.push_back(std::move(idx));
        hc.args.push_back(std::move(val));
        return std::make_unique<HirExpr>(HirExpr{
            .type = recv_ty, .span = span, .kind = std::move(hc)});
    }

    if (fld.field == "store") {
        if (call.args.size() != 2) {
            sema_.diag_.report(
                Code::S0016,
                support::format("'store' expects 2 arguments (slice, index), got {}",
                                call.args.size()),
                span);
            return sema_.error_expr(span);
        }
        const TypeId rw_slice = sema_.mod_.types.intern_slice(sv.elem, true);
        auto slice = sema_.lower_expr(call.args[0], rw_slice);
        if (slice->type != rw_slice &&
            slice->type != sema_.mod_.types.error_ty()) {
            sema_.diag_.report(
                Code::S0010,
                support::format("first argument of 'store' must be '{}', not '{}'",
                                sema_.mod_.types.to_string(rw_slice),
                                sema_.mod_.types.to_string(slice->type)),
                slice->span);
            return sema_.error_expr(span);
        }
        auto idx = sema_.lower_expr(call.args[1], sema_.mod_.types.usize_ty());
        if (idx->type != sema_.mod_.types.usize_ty() &&
            idx->type != sema_.mod_.types.error_ty()) {
            sema_.diag_.report(
                Code::S0010,
                support::format("second argument of 'store' must be 'usize', not '{}'",
                                sema_.mod_.types.to_string(idx->type)),
                idx->span);
            return sema_.error_expr(span);
        }
        HirCall hc;
        hc.callee_name = "__slang_simd_store";
        hc.returns_nothing = true;
        hc.args.push_back(take_recv());
        hc.args.push_back(std::move(slice));
        hc.args.push_back(std::move(idx));
        return std::make_unique<HirExpr>(HirExpr{
            .type = sema_.mod_.types.void_ty(),
            .span = span,
            .kind = std::move(hc),
        });
    }

    if (fld.field == "to_array") {
        if (!call.args.empty()) {
            sema_.diag_.report(
                Code::S0016,
                support::format("'to_array' expects 0 arguments, got {}",
                                call.args.size()),
                span);
            return sema_.error_expr(span);
        }
        const TypeId arr_ty = sema_.mod_.types.intern_array(
            sv.elem, sv.lanes, sv.lanes_param);
        HirCall hc;
        hc.callee_name = "__slang_simd_to_array";
        hc.args.push_back(take_recv());
        return std::make_unique<HirExpr>(HirExpr{
            .type = arr_ty, .span = span, .kind = std::move(hc)});
    }

    if (fld.field == "shuffle")
        return lower_shuffle(take_recv(), recv_ty, sv, call, span);

    if (fld.field == "wrapping_add" || fld.field == "wrapping_sub" ||
        fld.field == "wrapping_mul" || fld.field == "wrapping_neg") {
        if (is_float) {
            sema_.diag_.report(
                Code::S0013,
                support::format("'{}' is only defined for integer Simd vectors, not '{}'",
                                fld.field, sema_.mod_.types.to_string(recv_ty)),
                span);
            return sema_.error_expr(span);
        }
        const std::size_t want_args = fld.field == "wrapping_neg" ? 0U : 1U;
        if (call.args.size() != want_args) {
            sema_.diag_.report(
                Code::S0016,
                support::format("'{}' expects {} argument(s), got {}",
                                fld.field, want_args, call.args.size()),
                span);
            return sema_.error_expr(span);
        }
        HirCall hc;
        hc.callee_name = support::format("__slang_simd_{}", fld.field);
        hc.args.push_back(take_recv());
        if (want_args == 1U) {
            auto other = sema_.lower_expr(call.args[0], recv_ty);
            if (other->type != recv_ty &&
                other->type != sema_.mod_.types.error_ty()) {
                sema_.diag_.report(
                    Code::S0010,
                    support::format("the argument of '{}' must be '{}', not '{}'",
                                    fld.field,
                                    sema_.mod_.types.to_string(recv_ty),
                                    sema_.mod_.types.to_string(other->type)),
                    other->span);
                return sema_.error_expr(span);
            }
            hc.args.push_back(std::move(other));
        }
        return std::make_unique<HirExpr>(HirExpr{
            .type = recv_ty, .span = span, .kind = std::move(hc)});
    }

    if (fld.field == "reduce_add" || fld.field == "reduce_or" ||
        fld.field == "reduce_and" || fld.field == "reduce_xor" ||
        fld.field == "any" || fld.field == "all") {
        if (is_float &&
            (fld.field == "reduce_or" || fld.field == "reduce_and" ||
             fld.field == "reduce_xor")) {
            sema_.diag_.report(
                Code::S0013,
                support::format("'{}' is only defined for integer Simd vectors, not '{}'",
                                fld.field, sema_.mod_.types.to_string(recv_ty)),
                span);
            return sema_.error_expr(span);
        }
        if (!call.args.empty()) {
            sema_.diag_.report(
                Code::S0016,
                support::format("'{}' expects 0 arguments, got {}", fld.field,
                                call.args.size()),
                span);
            return sema_.error_expr(span);
        }
        HirCall hc;
        hc.callee_name = support::format("__slang_simd_{}", fld.field);
        hc.args.push_back(take_recv());
        const TypeId ret_ty = (fld.field == "any" || fld.field == "all")
                                  ? sema_.mod_.types.bool_ty()
                                  : sv.elem;
        return std::make_unique<HirExpr>(HirExpr{
            .type = ret_ty, .span = span, .kind = std::move(hc)});
    }

    support::Closest near(fld.field);
    offer_names(near);
    sema_.report_once(
        Code::S0030,
        support::format("'{}' has no method '{}'",
                        sema_.mod_.types.to_string(recv_ty), fld.field),
        span, near.hint());
    for (const ast::Expr* arg : call.args)
        sema_.lower_expr(arg, kInvalidTypeId);
    return sema_.error_expr(span);
}

} // namespace slang::sema
