/// @file
/// @brief Methods of fixed-width integers: `checked_add`, `wrapping_mul`, and
///        the like, which say what happens when a result does not fit.

#include "integer_methods.hpp"

#include "slang/support/format.hpp"

#include <algorithm>
#include <array>
#include <memory>
#include <string_view>
#include <utility>
#include <variant>
#include "slang/diag/codes.hpp"
#include "slang/ast/expressions.hpp"
#include "slang/hir/expressions.hpp"
#include "generics.hpp"

namespace slang::sema {

using namespace slang::hir;

namespace {

/// @brief One method of every fixed-width integer.
struct IntegerMethod {
    std::string_view name; ///< Name as written.
    bool has_operand;      ///< Whether it takes a second number.
};

constexpr std::array<IntegerMethod, 14> kMethods{{
    {"checked_add", true},
    {"checked_sub", true},
    {"checked_mul", true},
    {"checked_div", true},
    {"checked_neg", false},
    {"wrapping_add", true},
    {"wrapping_sub", true},
    {"wrapping_mul", true},
    {"wrapping_neg", false},
    {"trailing_zeros", false},
    {"leading_zeros", false},
    {"count_ones", false},
    {"rotl", true},
    {"rotr", true},
}};

} // namespace

void IntegerMethods::offer_names(support::Closest& near)
{
    for (const IntegerMethod& method : kMethods)
        near.offer(method.name);
    near.offer("checked_as");
}

TypeId IntegerMethods::option_of(TypeId value, source::SourceSpan span)
{
    const std::string name = "std.core.Option";
    const auto decl = sema_.enum_decls_.find(name);
    if (decl == sema_.enum_decls_.end()) {
        sema_.report_once(Code::S0006, "this method needs 'Option' from std.core",
                    span);
        return sema_.mod_.types.error_ty();
    }
    return Generics(sema_).instantiate_generic_enum(name, decl->second,
                                    std::vector<TypeId>{value}, span);
}

std::unique_ptr<HirExpr>
IntegerMethods::lower(std::unique_ptr<HirExpr>& recv, TypeId recv_ty,
                      const ast::FieldExpr& fld, const ast::CallExpr& call,
                      source::SourceSpan span)
{
    if (!sema_.mod_.types.is_fixed_int(recv_ty))
        return nullptr;
    const bool is_conversion = fld.field == "checked_as";
    const auto* const method =
        std::ranges::find(kMethods, fld.field, &IntegerMethod::name);
    if (!is_conversion && method == kMethods.end())
        return nullptr;

    const std::size_t types = is_conversion ? 1 : 0;
    const std::size_t numbers = !is_conversion && method->has_operand ? 1 : 0;
    if (fld.generic_args.size() != types) {
        sema_.diag_.report(Code::S0009,
                     support::format("'{}' expects {} type argument(s), got {}",
                                     fld.field, types,
                                     fld.generic_args.size()),
                     span,
                     is_conversion ? "write 'x.checked_as![u8]()'" : "");
        return sema_.error_expr(span);
    }
    if (call.args.size() != numbers) {
        sema_.diag_.report(Code::S0016,
                     support::format("'{}' expects {} argument(s), got {}",
                                     fld.field, numbers, call.args.size()),
                     span);
        return sema_.error_expr(span);
    }

    TypeId number = recv_ty;
    if (is_conversion) {
        number = sema_.resolve_type(fld.generic_args[0], *sema_.cur_type_env_,
                              sema_.cur_owner_struct_);
        if (number == sema_.mod_.types.error_ty())
            return sema_.error_expr(span);
        if (!sema_.mod_.types.is_fixed_int(number) &&
            number != sema_.mod_.types.char_ty()) {
            sema_.diag_.report(
                Code::S0034,
                support::format("'checked_as' converts to a fixed-width "
                                "integer or a 'char', not to '{}'",
                                sema_.mod_.types.to_string(number)),
                span);
            return sema_.error_expr(span);
        }
    }

    HirCall hc;
    hc.callee_name = support::format("__slang_{}", fld.field);
    if (recv->type != recv_ty) {
        const auto at = recv->span;
        recv = std::make_unique<HirExpr>(HirExpr{
            .type = recv_ty,
            .span = at,
            .kind = HirDeref{.target = std::move(recv)},
        });
    }
    hc.args.push_back(std::move(recv));
    for (const ast::Expr* arg : call.args) {
        auto operand = sema_.lower_expr(arg, recv_ty);
        if (operand->type != recv_ty) {
            if (operand->type != sema_.mod_.types.error_ty())
                sema_.diag_.report(
                    Code::S0010,
                    support::format("the argument of '{}' must be '{}', not '{}'",
                                    fld.field, sema_.mod_.types.to_string(recv_ty),
                                    sema_.mod_.types.to_string(operand->type)),
                    operand->span, "convert it with 'as'");
            return sema_.error_expr(span);
        }
        hc.args.push_back(std::move(operand));
    }
    const TypeId result = fld.field.starts_with("checked_")
                              ? option_of(number, span)
                              : number;
    if (result == sema_.mod_.types.error_ty())
        return sema_.error_expr(span);
    return std::make_unique<HirExpr>(HirExpr{
        .type = result, .span = span, .kind = std::move(hc)});
}

} // namespace slang::sema
