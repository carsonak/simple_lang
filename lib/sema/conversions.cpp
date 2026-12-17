/// @file
/// @brief Which types fit where, and the conversions between them.

#include "module_analyzer.hpp"
#include "operator_methods.hpp"

#include "slang/hir/drop_info.hpp"
#include "slang/hir/packed.hpp"
#include "slang/support/format.hpp"

#include <algorithm>
#include <cstdint>
#include <memory>
#include <optional>
#include <set>
#include <string_view>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

namespace slang::sema {

using namespace slang::hir;

std::unique_ptr<HirExpr>
ModuleAnalyzer::to_plain_pointer(std::unique_ptr<HirExpr> e)
{
    const auto* pt =
        std::get_if<PointerType>(&mod_.types.get(e->type).kind);
    if (pt == nullptr || !pt->is_region_fat)
        return e;
    const TypeId plain = mod_.types.intern_pointer(pt->pointee, pt->is_mut);
    const auto span = e->span;
    return std::make_unique<HirExpr>(HirExpr{
        .type = plain,
        .span = span,
        .kind = HirCast{.operand = std::move(e)},
    });
}

std::unique_ptr<HirExpr>
ModuleAnalyzer::lend_string(std::unique_ptr<HirExpr> value)
{
    if (value->type != mod_.types.string_ty())
        return value;
    const auto span = value->span;
    HirCall hc;
    hc.callee_name = "__slang_string_view";
    hc.args.push_back(std::move(value));
    return std::make_unique<HirExpr>(HirExpr{.type = mod_.types.str_ty(),
                                             .span = span,
                                             .kind = std::move(hc)});
}

std::unique_ptr<HirExpr>
ModuleAnalyzer::wrap_implicit_conversion(std::unique_ptr<HirExpr> res,
                                         TypeId expected)
{
    if (res == nullptr || expected == kInvalidTypeId ||
        res->type == expected || res->type == mod_.types.error_ty() ||
        expected == mod_.types.error_ty()) {
        return res;
    }
    const auto sp = res->span;
    if (res->type == mod_.types.never_ty()) {
        // It never gives the value, so any type will do.
        res->type = expected;
        return res;
    }
    if (expected == mod_.types.any_ty() && reject_region(*res))
        return res;
    if (const auto* ep =
            std::get_if<PointerType>(&mod_.types.get(expected).kind);
        ep != nullptr && !ep->is_region_fat)
        return to_plain_pointer(std::move(res));
    if (expected == mod_.types.str_ty() &&
        res->type == mod_.types.string_ty())
        return lend_string(std::move(res));
    const auto* slice =
        std::get_if<SliceType>(&mod_.types.get(expected).kind);
    if (slice != nullptr && slice->is_mut) {
        // Only here it shows that the elements will be changed.
        OperatorMethods(*this).make_writable(*res);
        if (res->type == expected)
            return res;
        slice = std::get_if<SliceType>(&mod_.types.get(expected).kind);
    }
    const auto* arr =
        std::get_if<ArrayType>(&mod_.types.get(res->type).kind);
    if (arr != nullptr && slice != nullptr && arr->elem == slice->elem) {
        return std::make_unique<HirExpr>(HirExpr{
            .type = expected,
            .span = sp,
            .kind = HirSlice{.target = std::move(res),
                             .start = nullptr,
                             .end = nullptr},
        });
    }
    if (expected == mod_.types.any_ty() &&
        res->type != mod_.types.void_ty()) {
        const TypeId src = res->type;
        return std::make_unique<HirExpr>(HirExpr{
            .type = expected,
            .span = sp,
            .kind = HirBoxAny{.value = std::move(res), .source_type = src},
        });
    }
    if (const auto* ut =
            std::get_if<UnionType>(&mod_.types.get(expected).kind)) {
        for (std::uint32_t i = 0; i < ut->members.size(); ++i) {
            if (ut->members[i] == res->type) {
                const TypeId src = res->type;
                return std::make_unique<HirExpr>(HirExpr{
                    .type = expected,
                    .span = sp,
                    .kind = HirUnionWrap{.value = std::move(res),
                                         .source_type = src,
                                         .member_index = i},
                });
            }
        }
    }
    return res;
}

void ModuleAnalyzer::check_used_result(const HirExpr& value)
{
    if (value.type == mod_.types.void_ty() ||
        value.type == mod_.types.never_ty() ||
        value.type == mod_.types.error_ty())
        return;
    // A started task may run on its own, and dbg() is there to be added anywhere.
    if (const auto* call = std::get_if<HirCall>(&value.kind);
        call != nullptr &&
        (call->is_coro_spawn || call->callee_name == "dbg"))
        return;
    if (result_error_type(value.type))
        report_once(Code::S0037, "this Result is ignored", value.span,
                    "handle it with 'match' or '?', or discard it with "
                    "'_ = ...;'");
    else
        report_once(Code::S0037,
                    support::format("nothing uses this '{}'",
                                    mod_.types.to_string(value.type)),
                    value.span, "discard it on purpose with '_ = ...;'");
}

void ModuleAnalyzer::check_try_propagation(TypeId source, bool is_option,
                                           source::SourceSpan span)
{
    const TypeId ret = cur_fn_->ret_type;
    if (source == mod_.types.error_ty() || ret == mod_.types.error_ty())
        return;
    const auto from = result_error_type(source);
    const auto into = result_error_type(ret);
    if (is_option) {
        const auto* et = std::get_if<EnumType>(&mod_.types.get(ret).kind);
        if (et != nullptr &&
            std::ranges::any_of(mod_.enums[et->enum_id].variants,
                                [](const auto& v) {
                                    return v.name == "None";
                                }))
            return;
        report_once(Code::S0018,
                    "'?' on an Option needs a function that returns an "
                    "Option",
                    span);
    } else if (from && !into) {
        report_once(Code::S0018,
                    "'?' on a Result needs a function that returns a Result",
                    span);
    } else if (from && into && *from != *into) {
        report_once(
            Code::S0018,
            support::format("'?' cannot return a '{}' from a function that "
                        "fails with '{}'",
                        mod_.types.to_string(*from),
                        mod_.types.to_string(*into)),
            span, "convert it first: '.map_err(...)?'");
    }
}

} // namespace slang::sema
