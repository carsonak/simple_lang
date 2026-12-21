/// @file
/// @brief Which types fit where, and the conversions between them.

#include "builtins.hpp"
#include "bounds.hpp"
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
#include "slang/diag/codes.hpp"
#include "slang/ast/expressions.hpp"
#include "slang/ast/types.hpp"
#include "slang/hir/expressions.hpp"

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
ModuleAnalyzer::to_read_only(std::unique_ptr<HirExpr> self, TypeId wanted)
{
    const auto* from = std::get_if<PointerType>(&mod_.types.get(self->type).kind);
    const auto* to = std::get_if<PointerType>(&mod_.types.get(wanted).kind);
    if (from == nullptr || to == nullptr || !from->is_mut || to->is_mut)
        return self;
    const TypeId type =
        mod_.types.intern_pointer(from->pointee, false, from->is_region_fat);
    const auto span = self->span;
    return std::make_unique<HirExpr>(
        HirExpr{.type = type,
                .span = span,
                .kind = HirCast{.operand = std::move(self)}});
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

bool ModuleAnalyzer::lend_as(std::unique_ptr<HirExpr>& value, TypeId to,
                             source::SourceSpan span)
{
    const auto as_slice = [this](TypeId type) {
        return std::get_if<SliceType>(&mod_.types.get(type).kind);
    };
    const bool is_text = value->type == mod_.types.string_ty() ||
                         value->type == mod_.types.str_ty();
    const auto* wanted = as_slice(to);
    if (is_text) {
        const bool is_bytes = wanted != nullptr && !wanted->is_mut &&
                              wanted->elem == mod_.types.intern_unsigned(8);
        if (!is_bytes && to != mod_.types.str_ty())
            return false;
        value = Builtins(*this).view_string(std::move(value), is_bytes, span);
        return true;
    }
    if (wanted == nullptr)
        return false;
    const auto& kind = mod_.types.get(value->type).kind;
    const auto* array = std::get_if<ArrayType>(&kind);
    const auto* slice = std::get_if<SliceType>(&kind);
    if ((array != nullptr && array->elem == wanted->elem) ||
        (slice != nullptr && slice->elem == wanted->elem && slice->is_mut)) {
        value = std::make_unique<HirExpr>(HirExpr{
            .type = to,
            .span = span,
            .kind = HirSlice{.target = std::move(value),
                             .start = nullptr,
                             .end = nullptr}});
        return true;
    }
    // A container gives all of itself, as 'v[..]' does.
    const bool is_mut = wanted->is_mut;
    OperatorMethods operators(*this);
    if (!operators.gives_slice(value->type, to))
        return false;
    value = operators.lower_slice(value, ast::SliceExpr{}, span);
    if (is_mut)
        operators.make_writable(*value);
    return true;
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
    const auto* slice =
        std::get_if<SliceType>(&mod_.types.get(expected).kind);
    if (slice != nullptr && slice->is_mut) {
        // Only here it shows that the elements will be changed.
        OperatorMethods(*this).make_writable(*res);
        if (res->type == expected)
            return res;
        slice = std::get_if<SliceType>(&mod_.types.get(expected).kind);
    }
    if (slice != nullptr && !slice->is_mut &&
        std::holds_alternative<HirSlice>(res->kind) &&
        res->type == mod_.types.intern_slice(slice->elem, true)) {
        // A range takes the right to change elements only where it is needed.
        res->type = expected;
        return res;
    }
    // A list is a slice from the start where a slice is needed.
    const auto* arr =
        std::holds_alternative<HirArrayLit>(res->kind)
            ? std::get_if<ArrayType>(&mod_.types.get(res->type).kind)
            : nullptr;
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
        // An interface pattern on an `Any` may meet this type.
        if (!Bounds(*this).mentions_param(src))
            any_sources_.insert(src);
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
