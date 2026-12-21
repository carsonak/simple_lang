/// @file
/// @brief Implementation of ConstantTypes.

#include "constant_types.hpp"

#include "lengths.hpp"
#include "slang/support/format.hpp"

#include <cmath>
#include <cstdint>
#include <string>
#include <type_traits>
#include <utility>
#include <variant>
#include "slang/diag/codes.hpp"
#include "slang/ast/expressions.hpp"
#include "slang/ast/operators.hpp"
#include "slang/ast/types.hpp"
#include "constants.hpp"

namespace slang::sema {

using namespace slang::hir;

TypeId ConstantTypes::target(const ast::TypeNode* node)
{
    if (sema_.cur_type_env_ == nullptr)
        return sema_.resolve_type(node, {}, {});
    return sema_.resolve_type(node, *sema_.cur_type_env_,
                              sema_.cur_owner_struct_);
}

TypeId ConstantTypes::of(const ast::Expr* expr)
{
    const auto named = [this](const std::string& name) {
        if (!sema_.const_decls_.contains(name))
            return kInvalidTypeId;
        (void)Constants(sema_).const_value_of(name);
        return sema_.resolved_consts_.at(name).first;
    };
    return std::visit(
        [&](const auto& e) -> TypeId {
            using T = std::decay_t<decltype(e)>;
            if constexpr (std::is_same_v<T, ast::IdentExpr>) {
                const std::string name(e.name);
                if (const auto* local = sema_.lookup_local(name))
                    return sema_.cur_fn_->locals[local->id].type;
                if (Lengths(sema_).number(name))
                    return sema_.mod_.types.usize_ty();
                return named(sema_.resolve_local_or_qualified(name));
            } else if constexpr (std::is_same_v<T, ast::FieldExpr>) {
                const auto* base = std::get_if<ast::IdentExpr>(&e.target->kind);
                if (base == nullptr || sema_.lookup_local(base->name) != nullptr)
                    return kInvalidTypeId;
                const std::string* imported =
                    sema_.find_import(base->name, e.target->span);
                return imported == nullptr
                           ? kInvalidTypeId
                           : named(sema_.imported_item(*imported, e.field,
                                                       e.target->span));
            } else if constexpr (std::is_same_v<T, ast::CastExpr>) {
                return e.is_fits ? sema_.mod_.types.bool_ty() : target(e.target_type);
            } else if constexpr (std::is_same_v<T, ast::UnaryExpr>) {
                return of(e.operand);
            } else if constexpr (std::is_same_v<T, ast::BinaryExpr>) {
                using enum ast::BinaryOp;
                const TypeId left = of(e.lhs);
                const TypeId right = of(e.rhs);
                if (left != kInvalidTypeId && right != kInvalidTypeId &&
                    left != right && left != sema_.mod_.types.error_ty() &&
                    right != sema_.mod_.types.error_ty()) {
                    sema_.report_once(
                        Code::S0028,
                        support::format(
                            "'{}' needs two values of one type, not '{}' and "
                            "'{}'",
                            ast::to_string(e.op),
                            sema_.mod_.types.to_string(left),
                            sema_.mod_.types.to_string(right)),
                        expr->span, "convert one of them with 'as'");
                    return sema_.mod_.types.error_ty();
                }
                if (e.op == Eq || e.op == Ne || e.op == Lt || e.op == Le ||
                    e.op == Gt || e.op == Ge)
                    return sema_.mod_.types.bool_ty();
                return left != kInvalidTypeId ? left : right;
            } else {
                return kInvalidTypeId;
            }
        },
        expr->kind);
}

std::optional<ConstValue> ConstantTypes::cast(const ConstValue& value,
                                              TypeId to) const
{
    const TypeTable& types = sema_.mod_.types;
    BigInt number;
    if (const auto* integer = std::get_if<BigInt>(&value))
        number = *integer;
    else if (const auto* flag = std::get_if<bool>(&value))
        number = BigInt(*flag ? 1 : 0);
    else if (const auto* character = std::get_if<std::uint32_t>(&value))
        number = BigInt(static_cast<std::int64_t>(*character));
    else if (const auto* real = std::get_if<double>(&value)) {
        if (to == types.f64_ty())
            return value;
        if (to == types.f32_ty())
            return ConstValue{static_cast<double>(static_cast<float>(*real))};
        return std::nullopt;
    } else
        return std::nullopt;

    if (to == types.f64_ty() || to == types.f32_ty())
        return cast(ConstValue{number.to_double()}, to);
    if (to == types.bigint_ty())
        return ConstValue{std::move(number)};
    if (to == types.bool_ty())
        return ConstValue{!(number == 0)};
    if (to == types.char_ty()) {
        if (number < 0 || number > 0x10FFFF ||
            (number >= 0xD800 && number <= 0xDFFF))
            return std::nullopt;
        return ConstValue{static_cast<std::uint32_t>(std::stoul(number.to_string()))};
    }
    // Keeps the low bits; the highest of them is the sign of a signed type.
    const auto& kind = types.get(to).kind;
    const auto* with_sign = std::get_if<SignedIntType>(&kind);
    const auto* without = std::get_if<UnsignedIntType>(&kind);
    if (with_sign == nullptr && without == nullptr)
        return std::nullopt;
    const std::uint32_t bits = with_sign != nullptr ? with_sign->bits : without->bits;
    const BigInt range = BigInt(1) << bits;
    BigInt low = number & (range - BigInt(1));
    if (with_sign != nullptr && low >= (BigInt(1) << (bits - 1)))
        low = low - range;
    return ConstValue{std::move(low)};
}

} // namespace slang::sema
