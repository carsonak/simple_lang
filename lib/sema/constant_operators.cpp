/// @file
/// @brief Computes the operators of constant expressions on values of known types.

#include "constant_operators.hpp"

#include "integer_ranges.hpp"

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <type_traits>
#include <variant>

namespace slang::sema {

using namespace slang::hir;

namespace {

/// Largest power worked out while compiling: far past the widest type, and small enough that a
/// mistake does not stall the compiler.
constexpr std::int64_t kMaxConstBits = std::int64_t{1} << 20;

/// @brief Compares two values of one type.
/// @param op Any operator.
/// @param a Left side.
/// @param b Right side.
/// @return The result; nothing when @p op does not compare.
template <typename T> std::optional<ConstValue> compare(ast::BinaryOp op, const T& a, const T& b) {
  switch (op) {
  case ast::BinaryOp::Eq:
    return ConstValue{a == b};
  case ast::BinaryOp::Ne:
    return ConstValue{!(a == b)};
  case ast::BinaryOp::Lt:
    return ConstValue{a < b};
  case ast::BinaryOp::Le:
    return ConstValue{a <= b};
  case ast::BinaryOp::Gt:
    return ConstValue{a > b};
  case ast::BinaryOp::Ge:
    return ConstValue{a >= b};
  default:
    return std::nullopt;
  }
}

std::optional<ConstValue> fold_floats(ast::BinaryOp op, double a, double b, bool is_f32) {
  const auto rounded = [is_f32](double value) {
    return ConstValue{is_f32 ? static_cast<double>(static_cast<float>(value)) : value};
  };
  switch (op) {
  case ast::BinaryOp::Add:
    return rounded(a + b);
  case ast::BinaryOp::Sub:
    return rounded(a - b);
  case ast::BinaryOp::Mul:
    return rounded(a * b);
  case ast::BinaryOp::Div:
    // What that gives is seldom meant; a program can still compute it.
    return b == 0 ? std::nullopt : std::optional(rounded(a / b));
  default:
    return compare(op, a, b);
  }
}

std::optional<ConstValue> fold_shift(ast::BinaryOp op, const BigInt& value, const BigInt& by) {
  if (by.is_negative() || by > BigInt(kMaxConstBits))
    return std::nullopt;
  const std::size_t count = std::stoull(by.to_string());
  return ConstValue{op == ast::BinaryOp::Shl ? value << count : value >> count};
}

std::optional<ConstValue> fold_integers(ast::BinaryOp op, const BigInt& a, const BigInt& b) {
  const auto known = [](const auto& result) {
    return result ? std::optional<ConstValue>{*result} : std::nullopt;
  };
  switch (op) {
  case ast::BinaryOp::Add:
    return ConstValue{a + b};
  case ast::BinaryOp::Sub:
    return ConstValue{a - b};
  case ast::BinaryOp::Mul:
    return ConstValue{a * b};
  case ast::BinaryOp::Div:
    return known(a.checked_div(b));
  case ast::BinaryOp::Mod:
    return known(a.checked_mod(b));
  case ast::BinaryOp::Pow:
    return known(a.checked_pow(b, kMaxConstBits));
  case ast::BinaryOp::BitAnd:
    return ConstValue{a & b};
  case ast::BinaryOp::BitOr:
    return ConstValue{a | b};
  case ast::BinaryOp::BitXor:
    return ConstValue{a ^ b};
  case ast::BinaryOp::Shl:
  case ast::BinaryOp::Shr:
    return fold_shift(op, a, b);
  default:
    return compare(op, a, b);
  }
}

} // namespace

BigInt keep_low_bits(const BigInt& value, std::uint32_t bits, bool is_signed) {
  const BigInt range = BigInt(1) << bits;
  const BigInt low = value & (range - BigInt(1));
  return is_signed && low >= (BigInt(1) << (bits - 1)) ? low - range : low;
}

BigInt to_whole(double value, std::optional<std::uint32_t> bits, bool is_signed) {
  if (std::isnan(value))
    return BigInt(0);
  const auto closest = [&](BigInt number) {
    if (!bits)
      return number;
    const BigInt end = BigInt(1) << (is_signed ? *bits - 1 : *bits);
    const BigInt least = is_signed ? -end : BigInt(0);
    if (number < least)
      return least;
    return number >= end ? end - BigInt(1) : number;
  };
  // More than any fixed width, and enough for an infinity.
  if (std::isinf(value))
    return closest(value < 0 ? -(BigInt(1) << kMaxConstBits) : BigInt(1) << kMaxConstBits);
  constexpr int kMantissaBits = std::numeric_limits<double>::digits;
  int exponent = 0;
  const double fraction = std::frexp(std::trunc(value), &exponent);
  const BigInt mantissa(static_cast<std::int64_t>(std::ldexp(fraction, kMantissaBits)));
  const int shift = exponent - kMantissaBits;
  if (shift >= 0)
    return closest(mantissa << static_cast<std::size_t>(shift));
  // The bits that go are all zero, since the fraction is gone already.
  return closest(mantissa.is_negative() ? -(-mantissa >> static_cast<std::size_t>(-shift))
                                        : mantissa >> static_cast<std::size_t>(-shift));
}

bool is_comparison(ast::BinaryOp op) {
  return op == ast::BinaryOp::Eq || op == ast::BinaryOp::Ne || op == ast::BinaryOp::Lt ||
         op == ast::BinaryOp::Le || op == ast::BinaryOp::Gt || op == ast::BinaryOp::Ge;
}

std::optional<ConstValue> fold_binary(ast::BinaryOp op, const ConstValue& lhs,
                                      const ConstValue& rhs, bool is_f32) {
  if (lhs.index() != rhs.index())
    return std::nullopt;
  return std::visit(
      [&](const auto& a) -> std::optional<ConstValue> {
        using T = std::decay_t<decltype(a)>;
        const T& b = std::get<T>(rhs);
        if constexpr (std::is_same_v<T, BigInt>) {
          return fold_integers(op, a, b);
        } else if constexpr (std::is_same_v<T, double>) {
          return fold_floats(op, a, b, is_f32);
        } else if constexpr (std::is_same_v<T, bool>) {
          if (op == ast::BinaryOp::And)
            return ConstValue{a && b};
          if (op == ast::BinaryOp::Or)
            return ConstValue{a || b};
          return compare(op, a, b);
        } else if constexpr (std::is_same_v<T, std::uint32_t>) {
          return compare(op, a, b);
        } else {
          return std::nullopt;
        }
      },
      lhs);
}

std::optional<ConstValue> fold_unary(ast::UnaryOp op, const ConstValue& value,
                                     std::optional<std::uint32_t> unsigned_bits) {
  if (op == ast::UnaryOp::Pos)
    return value;
  if (const auto* flag = std::get_if<bool>(&value); flag != nullptr && op == ast::UnaryOp::Not)
    return ConstValue{!*flag};
  if (const auto* real = std::get_if<double>(&value); real != nullptr && op == ast::UnaryOp::Neg)
    return ConstValue{-*real};
  const auto* number = std::get_if<BigInt>(&value);
  if (number == nullptr)
    return std::nullopt;
  if (op == ast::UnaryOp::Neg)
    return ConstValue{-*number};
  if (op != ast::UnaryOp::BitNot)
    return std::nullopt;
  // Flips the bits that the type has.
  return ConstValue{unsigned_bits ? (BigInt(1) << *unsigned_bits) - BigInt(1) - *number : ~*number};
}

} // namespace slang::sema
