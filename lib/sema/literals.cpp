/// @file
/// @brief Literals: numbers, text, arrays, tuples, and structs.

#include "lengths.hpp"
#include "format_specs.hpp"
#include "constants.hpp"
#include "literals.hpp"
#include "module_analyzer.hpp"
#include "syntax_queries.hpp"

#include "slang/hir/drop_info.hpp"
#include "slang/support/format.hpp"
#include "slang/support/spelling.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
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

std::unique_ptr<HirExpr> Literals::lower_int_lit(const ast::IntLitExpr& e,
                                                       TypeId expected,
                                                       source::SourceSpan span)
{
    TypeId resolved = Constants(a_).default_int_type_for_literal(e.value);
    if (expected != kInvalidTypeId &&
        (a_.mod_.types.is_fixed_int(expected) ||
         expected == a_.mod_.types.bigint_ty() ||
         expected == a_.mod_.types.bigrat_ty() ||
         expected == a_.mod_.types.bigfloat_ty() ||
         a_.mod_.types.is_float(expected) ||
         a_.has_bound(expected, Bound::Numeric))) {
        Constants(a_).validate_int_fits_type(e.value, expected, span);
        resolved = expected;
    }
    return std::make_unique<HirExpr>(HirExpr{
        .type = resolved,
        .span = span,
        .kind = HirIntLit{.value = e.value},
    });
}

std::unique_ptr<HirExpr>
Literals::lower_float_lit(const ast::FloatLitExpr& e, TypeId expected,
                                source::SourceSpan span)
{
    TypeId resolved =
        (expected != kInvalidTypeId &&
         (a_.mod_.types.is_float(expected) ||
          expected == a_.mod_.types.bigfloat_ty() ||
          a_.has_bound(expected, Bound::Numeric)))
            ? expected
            : a_.mod_.types.f64_ty();
    return std::make_unique<HirExpr>(HirExpr{
        .type = resolved,
        .span = span,
        .kind = HirFloatLit{.value = e.value},
    });
}

std::unique_ptr<HirExpr>
Literals::lower_string_lit(const ast::StringLitExpr& e,
                                 source::SourceSpan span)
{
    if (e.is_bytes) {
        HirCall hc;
        hc.callee_name = "__slang_str_as_bytes";
        hc.args.push_back(std::make_unique<HirExpr>(HirExpr{
            .type = a_.mod_.types.str_ty(),
            .span = span,
            .kind = HirStringLit{.value = std::string(e.value)},
        }));
        return std::make_unique<HirExpr>(HirExpr{
            .type = a_.mod_.types.intern_slice(
                a_.mod_.types.intern_unsigned(8)),
            .span = span,
            .kind = std::move(hc),
        });
    }
    Constants(a_).require_text(e.value, span);
    return std::make_unique<HirExpr>(HirExpr{
        .type = a_.mod_.types.str_ty(),
        .span = span,
        .kind = HirStringLit{.value = std::string(e.value)},
    });
}

std::unique_ptr<HirExpr>
Literals::lower_format_string(const ast::FormatStringExpr& e,
                                    source::SourceSpan span)
{
    a_.cur_fn_->allocates = true;
    HirFormatExpr hf;
    for (const auto& part : e.parts) {
        if (!part.is_expr) {
            Constants(a_).require_text(part.text, span);
            hf.parts.push_back(HirFormatPart{
                .is_expr = false,
                .text = std::string(part.text),
                .expr = nullptr,
            });
        } else {
            auto sub = a_.lower_expr(part.expr, kInvalidTypeId);
            auto spec = part.spec;
            if (spec) {
                FormatSpecs(a_).check(*spec, sub->type);
                spec->raw = {}; // It ends with the syntax tree.
            }
            hf.parts.push_back(HirFormatPart{
                .is_expr = true,
                .text = {},
                .expr = std::move(sub),
                .spec = spec,
                .spec_raw = part.spec
                                ? std::string(part.spec->raw)
                                : std::string{},
            });
        }
    }
    return std::make_unique<HirExpr>(HirExpr{
        .type = a_.mod_.types.string_ty(),
        .span = span,
        .kind = std::move(hf),
    });
}

std::unique_ptr<HirExpr>
Literals::lower_array_lit(const ast::ArrayLitExpr& e, TypeId expected,
                                source::SourceSpan span)
{
    TypeId elem_expected = kInvalidTypeId;
    if (expected != kInvalidTypeId) {
        const auto& ek = a_.mod_.types.get(expected).kind;
        if (const auto* ar = std::get_if<ArrayType>(&ek))
            elem_expected = ar->elem;
        else if (const auto* sl = std::get_if<SliceType>(&ek))
            elem_expected = sl->elem;
    }
    HirArrayLit hal;
    TypeId elem_ty = elem_expected != kInvalidTypeId
                         ? elem_expected
                         : a_.mod_.types.i64_ty();
    // Without a type from outside, the first element that is no number literal
    // says what the numbers around it are.
    std::size_t leader = 0;
    if (elem_expected == kInvalidTypeId) {
        const auto typed = std::ranges::find_if_not(e.elements, is_number_literal);
        if (typed != e.elements.end())
            leader = static_cast<std::size_t>(typed - e.elements.begin());
    }
    std::unique_ptr<HirExpr> first;
    if (leader < e.elements.size()) {
        first = a_.lower_expr(e.elements[leader], elem_expected);
        if (elem_expected == kInvalidTypeId)
            elem_ty = first->type;
    }
    for (std::size_t i = 0; i < e.elements.size(); ++i)
        hal.elements.push_back(i == leader ? std::move(first)
                                           : a_.lower_expr(e.elements[i], elem_ty));
    TypeId arr_ty = kInvalidTypeId;
    if (e.repeat == nullptr) {
        arr_ty = a_.mod_.types.intern_array(elem_ty, hal.elements.size());
    } else {
        const auto repeated =
            Lengths(a_).array_of(elem_ty, e.repeat, *a_.cur_type_env_);
        if (!repeated)
            return a_.error_expr(span);
        arr_ty = *repeated;
        hal.repeat = std::get<ArrayType>(a_.mod_.types.get(arr_ty).kind).length;
        if (type_needs_drop(a_.mod_, elem_ty)) {
            a_.report_once(Code::S0025,
                        support::format("'[value; length]' copies "
                                    "its value, and '{}' can "
                                    "only be moved",
                                    a_.mod_.types.to_string(
                                        elem_ty)),
                        span);
        }
        if (hal.repeat == 0)
            hal.elements.clear();
    }
    return std::make_unique<HirExpr>(HirExpr{
        .type = arr_ty,
        .span = span,
        .kind = std::move(hal),
    });
}

std::unique_ptr<HirExpr>
Literals::lower_tuple_lit(const ast::TupleLitExpr& e, TypeId expected,
                                source::SourceSpan span)
{
    const auto* exp_tt =
        expected != kInvalidTypeId
            ? std::get_if<TupleType>(
                  &a_.mod_.types.get(expected).kind)
            : nullptr;
    HirTupleLit htl;
    std::vector<TypeId> elem_tys;
    for (std::size_t i = 0; i < e.elements.size(); ++i) {
        const TypeId el_exp =
            (exp_tt != nullptr && i < exp_tt->elems.size())
                ? exp_tt->elems[i]
                : kInvalidTypeId;
        auto el = a_.lower_expr(e.elements[i], el_exp);
        elem_tys.push_back(el->type);
        htl.elements.push_back(std::move(el));
    }
    const TypeId tup_ty =
        a_.mod_.types.intern_tuple(std::move(elem_tys));
    return std::make_unique<HirExpr>(HirExpr{
        .type = tup_ty,
        .span = span,
        .kind = std::move(htl),
    });
}

std::unique_ptr<HirExpr>
Literals::lower_struct_lit(const ast::StructLitExpr& sl, TypeId expected,
                                 source::SourceSpan span)
{
    TypeId sty = sl.type != nullptr
                     ? a_.resolve_type(sl.type, *a_.cur_type_env_, a_.cur_owner_struct_)
                     : expected;
    const auto* st =
        sty != kInvalidTypeId
            ? std::get_if<StructType>(&a_.mod_.types.get(sty).kind)
            : nullptr;
    if (st == nullptr && sl.type == nullptr) {
        // Standalone inferred anonymous structural struct `.{ a: 1, b: "x" }`
        std::vector<std::unique_ptr<HirExpr>> lowered_vals;
        std::string anon_name = "__anon";
        for (const auto& f : sl.fields) {
            auto lv = a_.lower_expr(f.value, kInvalidTypeId);
            if (lv->type == a_.mod_.types.untyped_float_ty())
                lv->type = a_.mod_.types.f64_ty();
            // The type is named by its spelling, not its number, which
            // depends on the order of work; the length keeps names apart.
            anon_name += support::format("__{}{}{}", f.name.size(), f.name,
                                         a_.mod_.types.mangle("", {lv->type}));
            lowered_vals.push_back(std::move(lv));
        }
        if (!a_.struct_name_to_type_.contains(anon_name)) {
            const auto sid =
                static_cast<std::uint32_t>(a_.mod_.structs.size());
            HirStruct hs{.id = sid, .name = anon_name, .is_pub = true};
            for (std::size_t i = 0; i < sl.fields.size(); ++i) {
                hs.fields.push_back(HirStructField{
                    .name = std::string(sl.fields[i].name),
                    .type = lowered_vals[i]->type,
                    .is_pub = true,
                });
            }
            a_.mod_.structs.push_back(std::move(hs));
            a_.struct_name_to_id_[anon_name] = sid;
            a_.struct_name_to_type_[anon_name] =
                a_.mod_.types.intern_struct(sid, anon_name);
        }
        const TypeId anon_ty = a_.struct_name_to_type_.at(anon_name);
        const auto& ast_st = std::get<StructType>(a_.mod_.types.get(anon_ty).kind);
        HirStructLit hsl{.struct_id = ast_st.struct_id,
                         .fields = std::move(lowered_vals)};
        return std::make_unique<HirExpr>(HirExpr{
            .type = anon_ty,
            .span = span,
            .kind = std::move(hsl),
        });
    }
    // An unknown type has had its error.
    if (sty == a_.mod_.types.error_ty())
        return a_.error_expr(span);
    if (st == nullptr) {
        a_.diag_.report(Code::S0016, "cannot infer struct type for struct literal",
                     span);
        return std::make_unique<HirExpr>(HirExpr{
            .type = a_.mod_.types.error_ty(),
            .span = span,
            .kind = HirBoolLit{.value = false},
        });
    }

    const HirStruct hs = a_.mod_.structs[st->struct_id];
    HirStructLit hsl{.struct_id = st->struct_id, .fields = {}};
    hsl.fields.resize(hs.fields.size());

    for (const auto& f : sl.fields) {
        bool found = false;
        for (std::size_t i = 0; i < hs.fields.size(); ++i) {
            if (hs.fields[i].name == f.name) {
                a_.require_visible_field(hs, hs.fields[i], f.span,
                                      ModuleAnalyzer::FieldUse::Literal);
                if (hsl.fields[i] != nullptr)
                    a_.diag_.report(
                        Code::S0017,
                        support::format("field '{}' is set twice", f.name),
                        f.span);
                else
                    hsl.order.push_back(static_cast<std::uint32_t>(i));
                hsl.fields[i] = a_.lower_expr(f.value, hs.fields[i].type);
                found = true;
                break;
            }
        }
        if (!found) {
            support::Closest near(f.name);
            for (const auto& field : hs.fields)
                near.offer(field.name);
            a_.diag_.report(
                Code::S0017,
                support::format("struct '{}' has no field '{}'", hs.name, f.name),
                f.span, near.hint());
        }
    }
    for (std::size_t i = 0; i < hsl.fields.size(); ++i) {
        if (hsl.fields[i] == nullptr) {
            a_.diag_.report(
                Code::S0017,
                support::format("field '{}' of '{}' is missing",
                            hs.fields[i].name, hs.name),
                span);
            hsl.fields[i] = a_.error_expr(span);
            hsl.order.push_back(static_cast<std::uint32_t>(i));
        }
    }
    return std::make_unique<HirExpr>(HirExpr{
        .type = sty,
        .span = span,
        .kind = std::move(hsl),
    });
}

} // namespace slang::sema
