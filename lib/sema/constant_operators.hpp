/// @file
/// @brief Computes the operators of constant expressions on values of known types.
#ifndef SLANG_LIB_SEMA_CONSTANT_OPERATORS_HPP
#define SLANG_LIB_SEMA_CONSTANT_OPERATORS_HPP

#include "slang/ast/operators.hpp"
#include "slang/bigint/bigint.hpp"
#include "slang/hir/fwd.hpp"

#include <cstdint>
#include <optional>

namespace slang::sema {

/// @brief Tests whether an operator compares, so that its result is a `bool` whatever it is given.
/// @param op The operator.
/// @return `true` for `==`, `<` and the others like them.
[[nodiscard]] bool is_comparison(ast::BinaryOp op);

/// @brief Keeps what a type with @p bits bits can hold, as `as` and `<<` do in a program.
/// @param value Any whole number.
/// @param bits Width of the type.
/// @param is_signed Whether the highest bit is the sign.
/// @return The number that those bits stand for.
[[nodiscard]] BigInt keep_low_bits(const BigInt& value, std::uint32_t bits, bool is_signed);

/// @brief Converts a float as `as` does: the fraction is dropped, and what is out of range becomes
/// the
///        closest number.
/// @param value Any float but an infinity or NaN when @p bits is empty.
/// @param bits Width of the type; empty for a `bigint`.
/// @param is_signed Whether the type is a signed one.
/// @return The whole number.
[[nodiscard]] BigInt to_whole(double value, std::optional<std::uint32_t> bits, bool is_signed);

/// @brief Computes with two values of one type.
///
/// Whole numbers have no limit here: the caller knows the type, and checks the result.
/// @param op Operator between the two.
/// @param lhs Left side.
/// @param rhs Right side, of the same kind.
/// @param is_f32 Whether floats are rounded to an `f32`.
/// @return The value; nothing for what would stop the program, for a float divided by zero, and for
///         operators that the type does not have.
[[nodiscard]] std::optional<hir::ConstValue>
fold_binary(ast::BinaryOp op, const hir::ConstValue& lhs, const hir::ConstValue& rhs, bool is_f32);

/// @brief Computes `-`, `+`, `~` and `not` of a value.
/// @param op Operator before the value.
/// @param value What it is given.
/// @param unsigned_bits Width of an unsigned type, whose `~` stays positive.
/// @return The value; nothing for operators that the type does not have.
[[nodiscard]] std::optional<hir::ConstValue> fold_unary(ast::UnaryOp op,
                                                        const hir::ConstValue& value,
                                                        std::optional<std::uint32_t> unsigned_bits);

} // namespace slang::sema

#endif // SLANG_LIB_SEMA_CONSTANT_OPERATORS_HPP
