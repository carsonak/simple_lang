/// @file
/// @brief Literals: numbers, text, arrays, tuples, and structs.

#include "module_analyzer.hpp"

#include "slang/hir/drop_info.hpp"
#include "slang/support/format.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace slang::sema {

using namespace slang::hir;

std::unique_ptr<HirExpr> ModuleAnalyzer::lower_int_lit(const ast::IntLitExpr& e,
                                                       TypeId expected,
                                                       source::SourceSpan span)
{
    TypeId resolved = default_int_type_for_literal(e.value);
    if (expected != kInvalidTypeId &&
        (mod_.types.is_fixed_int(expected) ||
         expected == mod_.types.bigint_ty() ||
         expected == mod_.types.bigrat_ty() ||
         expected == mod_.types.bigfloat_ty() ||
         mod_.types.is_float(expected) ||
         has_bound(expected, Bound::Numeric))) {
        validate_int_fits_type(e.value, expected, span);
        resolved = expected;
    }
    return std::make_unique<HirExpr>(HirExpr{
        .type = resolved,
        .span = span,
        .kind = HirIntLit{.value = e.value},
    });
}

std::unique_ptr<HirExpr>
ModuleAnalyzer::lower_float_lit(const ast::FloatLitExpr& e, TypeId expected,
                                source::SourceSpan span)
{
    TypeId resolved =
        (expected != kInvalidTypeId &&
         (mod_.types.is_float(expected) ||
          expected == mod_.types.bigfloat_ty() ||
          has_bound(expected, Bound::Numeric)))
            ? expected
            : mod_.types.f64_ty();
    return std::make_unique<HirExpr>(HirExpr{
        .type = resolved,
        .span = span,
        .kind = HirFloatLit{.value = e.value},
    });
}

std::unique_ptr<HirExpr>
ModuleAnalyzer::lower_string_lit(const ast::StringLitExpr& e,
                                 source::SourceSpan span)
{
    if (e.is_bytes) {
        HirCall hc;
        hc.callee_name = "__slang_str_as_bytes";
        hc.args.push_back(std::make_unique<HirExpr>(HirExpr{
            .type = mod_.types.str_ty(),
            .span = span,
            .kind = HirStringLit{.value = std::string(e.value)},
        }));
        return std::make_unique<HirExpr>(HirExpr{
            .type = mod_.types.intern_slice(
                mod_.types.intern_unsigned(8)),
            .span = span,
            .kind = std::move(hc),
        });
    }
    require_text(e.value, span);
    return std::make_unique<HirExpr>(HirExpr{
        .type = mod_.types.str_ty(),
        .span = span,
        .kind = HirStringLit{.value = std::string(e.value)},
    });
}

std::unique_ptr<HirExpr>
ModuleAnalyzer::lower_format_string(const ast::FormatStringExpr& e,
                                    source::SourceSpan span)
{
    cur_fn_->allocates = true;
    HirFormatExpr hf;
    for (const auto& part : e.parts) {
        if (!part.is_expr) {
            require_text(part.text, span);
            hf.parts.push_back(HirFormatPart{
                .is_expr = false,
                .text = std::string(part.text),
                .expr = nullptr,
            });
        } else {
            auto sub = lower_expr(part.expr, kInvalidTypeId);
            auto spec = part.spec;
            if (spec) {
                check_format_spec(*spec, sub->type);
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
        .type = mod_.types.string_ty(),
        .span = span,
        .kind = std::move(hf),
    });
}

std::unique_ptr<HirExpr>
ModuleAnalyzer::lower_array_lit(const ast::ArrayLitExpr& e, TypeId expected,
                                source::SourceSpan span)
{
    TypeId elem_expected = kInvalidTypeId;
    if (expected != kInvalidTypeId) {
        const auto& ek = mod_.types.get(expected).kind;
        if (const auto* ar = std::get_if<ArrayType>(&ek))
            elem_expected = ar->elem;
        else if (const auto* sl = std::get_if<SliceType>(&ek))
            elem_expected = sl->elem;
    }
    HirArrayLit hal;
    TypeId elem_ty = elem_expected != kInvalidTypeId
                         ? elem_expected
                         : mod_.types.i64_ty();
    for (std::size_t i = 0; i < e.elements.size(); ++i) {
        auto el = lower_expr(e.elements[i],
                             i == 0 ? elem_expected : elem_ty);
        if (i == 0 && elem_expected == kInvalidTypeId)
            elem_ty = el->type;
        hal.elements.push_back(std::move(el));
    }
    std::uint64_t length = hal.elements.size();
    if (e.repeat != nullptr) {
        const auto repeat = array_length(e.repeat);
        if (!repeat)
            return error_expr(span);
        length = *repeat;
        hal.repeat = length;
        if (type_needs_drop(mod_, elem_ty)) {
            report_once(Code::S0025,
                        support::format("'[value; length]' copies "
                                    "its value, and '{}' can "
                                    "only be moved",
                                    mod_.types.to_string(
                                        elem_ty)),
                        span);
        }
        if (length == 0)
            hal.elements.clear();
    }
    const TypeId arr_ty =
        mod_.types.intern_array(elem_ty, length);
    return std::make_unique<HirExpr>(HirExpr{
        .type = arr_ty,
        .span = span,
        .kind = std::move(hal),
    });
}

std::unique_ptr<HirExpr>
ModuleAnalyzer::lower_tuple_lit(const ast::TupleLitExpr& e, TypeId expected,
                                source::SourceSpan span)
{
    const auto* exp_tt =
        expected != kInvalidTypeId
            ? std::get_if<TupleType>(
                  &mod_.types.get(expected).kind)
            : nullptr;
    HirTupleLit htl;
    std::vector<TypeId> elem_tys;
    for (std::size_t i = 0; i < e.elements.size(); ++i) {
        const TypeId el_exp =
            (exp_tt != nullptr && i < exp_tt->elems.size())
                ? exp_tt->elems[i]
                : kInvalidTypeId;
        auto el = lower_expr(e.elements[i], el_exp);
        elem_tys.push_back(el->type);
        htl.elements.push_back(std::move(el));
    }
    const TypeId tup_ty =
        mod_.types.intern_tuple(std::move(elem_tys));
    return std::make_unique<HirExpr>(HirExpr{
        .type = tup_ty,
        .span = span,
        .kind = std::move(htl),
    });
}

std::unique_ptr<HirExpr>
ModuleAnalyzer::lower_struct_lit(const ast::StructLitExpr& sl, TypeId expected,
                                 source::SourceSpan span)
{
    TypeId sty = sl.type != nullptr
                     ? resolve_type(sl.type, *cur_type_env_, cur_owner_struct_)
                     : expected;
    const auto* st =
        sty != kInvalidTypeId
            ? std::get_if<StructType>(&mod_.types.get(sty).kind)
            : nullptr;
    if (st == nullptr && sl.type == nullptr) {
        // Standalone inferred anonymous structural struct `.{ a: 1, b: "x" }`
        std::vector<std::unique_ptr<HirExpr>> lowered_vals;
        std::string anon_name = "__anon";
        for (const auto& f : sl.fields) {
            auto lv = lower_expr(f.value, kInvalidTypeId);
            if (lv->type == mod_.types.untyped_float_ty())
                lv->type = mod_.types.f64_ty();
            anon_name += support::format("__{}_{}", f.name, lv->type);
            lowered_vals.push_back(std::move(lv));
        }
        if (!struct_name_to_type_.contains(anon_name)) {
            const auto sid =
                static_cast<std::uint32_t>(mod_.structs.size());
            HirStruct hs{.id = sid, .name = anon_name, .is_pub = true};
            for (std::size_t i = 0; i < sl.fields.size(); ++i) {
                hs.fields.push_back(HirStructField{
                    .name = std::string(sl.fields[i].name),
                    .type = lowered_vals[i]->type,
                    .is_pub = true,
                });
            }
            mod_.structs.push_back(std::move(hs));
            struct_name_to_id_[anon_name] = sid;
            struct_name_to_type_[anon_name] =
                mod_.types.intern_struct(sid, anon_name);
        }
        const TypeId anon_ty = struct_name_to_type_.at(anon_name);
        const auto& ast_st = std::get<StructType>(mod_.types.get(anon_ty).kind);
        HirStructLit hsl{.struct_id = ast_st.struct_id,
                         .fields = std::move(lowered_vals)};
        return std::make_unique<HirExpr>(HirExpr{
            .type = anon_ty,
            .span = span,
            .kind = std::move(hsl),
        });
    }
    // An unknown type has had its error.
    if (sty == mod_.types.error_ty())
        return error_expr(span);
    if (st == nullptr) {
        diag_.report(Code::S0016, "cannot infer struct type for struct literal",
                     span);
        return std::make_unique<HirExpr>(HirExpr{
            .type = mod_.types.error_ty(),
            .span = span,
            .kind = HirBoolLit{.value = false},
        });
    }

    const HirStruct hs = mod_.structs[st->struct_id];
    HirStructLit hsl{.struct_id = st->struct_id, .fields = {}};
    hsl.fields.resize(hs.fields.size());

    for (const auto& f : sl.fields) {
        bool found = false;
        for (std::size_t i = 0; i < hs.fields.size(); ++i) {
            if (hs.fields[i].name == f.name) {
                require_visible_field(hs, hs.fields[i], f.span,
                                      FieldUse::Literal);
                if (hsl.fields[i] != nullptr)
                    diag_.report(
                        Code::S0017,
                        support::format("field '{}' is set twice", f.name),
                        f.span);
                else
                    hsl.order.push_back(static_cast<std::uint32_t>(i));
                hsl.fields[i] = lower_expr(f.value, hs.fields[i].type);
                found = true;
                break;
            }
        }
        if (!found) {
            diag_.report(
                Code::S0017,
                support::format("struct '{}' has no field '{}'", hs.name, f.name),
                f.span);
        }
    }
    for (std::size_t i = 0; i < hsl.fields.size(); ++i) {
        if (hsl.fields[i] == nullptr) {
            diag_.report(
                Code::S0017,
                support::format("field '{}' of '{}' is missing",
                            hs.fields[i].name, hs.name),
                span);
            hsl.fields[i] = error_expr(span);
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
