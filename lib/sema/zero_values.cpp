/// @file
/// @brief The value of `Type()` and of a variable declared without one.

#include "zero_values.hpp"
#include "calls.hpp"
#include "module_analyzer.hpp"

#include "slang/support/format.hpp"

#include <algorithm>
#include <memory>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <variant>
#include "slang/diag/codes.hpp"
#include "slang/ast/types.hpp"
#include "slang/hir/expressions.hpp"

namespace slang::sema {

using namespace slang::hir;

std::string ZeroValues::missing_zero(TypeId ty) const
{
    const auto& mod_ = a_.mod_;
    const auto& fn_sigs_ = a_.fn_sigs_;
    const auto inside = [this](std::string_view what, TypeId part) {
        const std::string why = missing_zero(part);
        return why.empty() ? why : support::format("{}: {}", what, why);
    };
    return std::visit(
        [&](const auto& k) -> std::string {
            using T = std::decay_t<decltype(k)>;
            if constexpr (std::is_same_v<T, PointerType> ||
                          std::is_same_v<T, RawPtrType>) {
                return support::format("a '{}' must point to something",
                                       mod_.types.to_string(ty));
            } else if constexpr (std::is_same_v<T, ArrayType>) {
                return k.length == 0 ? "" : inside("its elements", k.elem);
            } else if constexpr (std::is_same_v<T, TupleType>) {
                for (const TypeId el : k.elems) {
                    if (std::string why = missing_zero(el); !why.empty())
                        return why;
                }
                return "";
            } else if constexpr (std::is_same_v<T, StructType>) {
                if (const auto ctor =
                        fn_sigs_.find(support::format("{}.new", k.name));
                    ctor != fn_sigs_.end()) {
                    const bool needs_args = std::ranges::any_of(
                        ctor->second.ast->params, [](const auto& p) {
                            return p.default_value == nullptr;
                        });
                    return needs_args ? support::format(
                                            "'{}.new' needs arguments", k.name)
                                      : "";
                }
                for (const auto& f : mod_.structs[k.struct_id].fields) {
                    if (std::string why = inside(
                            support::format("field '{}'", f.name), f.type);
                        !why.empty())
                        return why;
                }
                return "";
            } else if constexpr (std::is_same_v<T, EnumType>) {
                const auto& variants = mod_.enums[k.enum_id].variants;
                if (!variants.empty() && variants.front().payload.empty())
                    return "";
                return variants.empty()
                           ? support::format("'{}' has no variants", k.name)
                           : support::format("the first variant '{}' of '{}' "
                                             "holds a value",
                                             variants.front().name, k.name);
            } else if constexpr (std::is_same_v<T, FunctionType> ||
                                 std::is_same_v<T, TaskType> ||
                                 std::is_same_v<T, NeverType> ||
                                 std::is_same_v<T, InterfaceType> ||
                                 std::is_same_v<T, AnyType> ||
                                 std::is_same_v<T, UnionType>) {
                return support::format("there is no empty '{}'",
                                       mod_.types.to_string(ty));
            } else {
                // A type parameter is judged in each instance.
                return "";
            }
        },
        mod_.types.get(ty).kind);
}

bool ZeroValues::zero_takes_code(TypeId ty) const
{
    const auto& mod_ = a_.mod_;
    const auto& fn_sigs_ = a_.fn_sigs_;
    const auto& kind = mod_.types.get(ty).kind;
    if (const auto* array = std::get_if<ArrayType>(&kind))
        return array->length != 0 && zero_takes_code(array->elem);
    if (const auto* tuple = std::get_if<TupleType>(&kind))
        return std::ranges::any_of(
            tuple->elems, [this](TypeId el) { return zero_takes_code(el); });
    if (const auto* st = std::get_if<StructType>(&kind)) {
        return fn_sigs_.contains(support::format("{}.new", st->name)) ||
               std::ranges::any_of(
                   mod_.structs[st->struct_id].fields,
                   [this](const auto& f) { return zero_takes_code(f.type); });
    }
    return std::holds_alternative<BigIntType>(kind) ||
           std::holds_alternative<BigRatType>(kind) ||
           std::holds_alternative<BigFloatType>(kind) ||
           std::holds_alternative<RegionType>(kind) ||
           std::holds_alternative<ChanType>(kind);
}

std::unique_ptr<HirExpr>
ZeroValues::build_zero(TypeId ty, source::SourceSpan span)
{
    auto& mod_ = a_.mod_;
    auto& fn_sigs_ = a_.fn_sigs_;
    auto& cur_fn_ = a_.cur_fn_;
    const auto make = [ty, span](auto kind) {
        return std::make_unique<HirExpr>(
            HirExpr{.type = ty, .span = span, .kind = std::move(kind)});
    };
    const auto call = [&make](std::string name) {
        HirCall hc;
        hc.callee_name = std::move(name);
        return make(std::move(hc));
    };
    if (!zero_takes_code(ty))
        return call("__slang_zero");

    // Building parts can intern types, which moves nothing: types have stable
    // addresses.
    const auto& kind = mod_.types.get(ty).kind;
    if (const auto* array = std::get_if<ArrayType>(&kind)) {
        HirArrayLit lit{.elements = {},
                        .repeat = array->length,
                        .each_anew = true};
        lit.elements.push_back(build_zero(array->elem, span));
        return make(std::move(lit));
    }
    if (const auto* tuple = std::get_if<TupleType>(&kind)) {
        HirTupleLit lit;
        for (const TypeId el : tuple->elems)
            lit.elements.push_back(build_zero(el, span));
        return make(std::move(lit));
    }
    if (const auto* st = std::get_if<StructType>(&kind)) {
        const std::string ctor = support::format("{}.new", st->name);
        if (fn_sigs_.contains(ctor))
            return Calls(a_).build_direct_call(ctor, nullptr, CallSite{.span = span});
        HirStructLit lit{.struct_id = st->struct_id, .fields = {}};
        for (const auto& f : mod_.structs[st->struct_id].fields)
            lit.fields.push_back(build_zero(f.type, span));
        return make(std::move(lit));
    }
    if (std::holds_alternative<ChanType>(kind))
        return call("slang_rt_chan_new");
    if (std::holds_alternative<RegionType>(kind)) {
        cur_fn_->allocates = true;
        return call("slang_rt_region_new");
    }
    if (std::holds_alternative<BigIntType>(kind))
        return make(HirIntLit{.value = BigInt(0)});
    // 0/1, or 0 with as many bits as an f64 holds
    const bool is_ratio = std::holds_alternative<BigRatType>(kind);
    HirCall hc;
    hc.callee_name = is_ratio ? "slang_rt_bigrat_from_i64"
                              : "slang_rt_bigfloat_from_i64";
    for (const int value : {0, is_ratio ? 1 : 53}) {
        hc.args.push_back(std::make_unique<HirExpr>(
            HirExpr{.type = mod_.types.i64_ty(),
                    .span = span,
                    .kind = HirIntLit{.value = BigInt(value)}}));
    }
    return make(std::move(hc));
}

std::unique_ptr<HirExpr>
ZeroValues::zero_value(TypeId ty, source::SourceSpan span)
{
    if (const std::string why = missing_zero(ty); !why.empty()) {
        a_.report_once(Code::S0020,
                       support::format("type '{}' has no zero value: {}",
                                       a_.mod_.types.to_string(ty), why),
                       span, "give it a value, or use an Option, which starts "
                             "as None");
        return a_.error_expr(span);
    }
    return build_zero(ty, span);
}

} // namespace slang::sema
