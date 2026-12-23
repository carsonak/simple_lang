/// @file
/// @brief Computes constant expressions, and checks that numbers fit their types.

#include "constant_types.hpp"
#include "constants.hpp"
#include "integer_ranges.hpp"
#include "lengths.hpp"
#include "module_analyzer.hpp"

#include "slang/ast/expressions.hpp"
#include "slang/ast/operators.hpp"
#include "slang/diag/codes.hpp"
#include "slang/support/format.hpp"
#include "slang/support/target_features.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <type_traits>
#include <utility>
#include <variant>

namespace slang::sema {

using namespace slang::hir;

namespace {

/// Largest power worked out while compiling: far past the widest type, and small enough that a
/// mistake does not stall the compiler.
constexpr std::int64_t kMaxConstBits = std::int64_t{1} << 20;

/// @brief Tests whether a value is one of a type; only integers can be too large.
bool fits_type(const TypeTable& types, const ConstValue& value, TypeId type) {
  const auto* number = std::get_if<BigInt>(&value);
  const auto& kind = types.get(type).kind;
  if (number == nullptr)
    return true;
  if (const auto* s = std::get_if<SignedIntType>(&kind))
    return fits_signed_bits(*number, s->bits);
  const auto* u = std::get_if<UnsignedIntType>(&kind);
  return u == nullptr || fits_unsigned_bits(*number, u->bits);
}

/// @brief Computes with floats as the program would.
/// @param op Operator between the two.
/// @param lhs A float, or a whole number that is written beside one.
/// @param rhs As @p lhs.
/// @param is_f32 Whether the result has the precision of an `f32`.
/// @return The value; nothing for operators that floats do not have here.
std::optional<ConstValue> fold_floats(ast::BinaryOp op, const ConstValue& lhs,
                                      const ConstValue& rhs, bool is_f32) {
  const auto real = [is_f32](const ConstValue& value) -> std::optional<double> {
    if (const auto* number = std::get_if<BigInt>(&value))
      return is_f32 ? static_cast<double>(number->to_float()) : number->to_double();
    const auto* given = std::get_if<double>(&value);
    return given == nullptr ? std::nullopt : std::optional(*given);
  };
  const auto a = real(lhs);
  const auto b = real(rhs);
  if (!a || !b)
    return std::nullopt;
  const auto rounded = [is_f32](double value) {
    return ConstValue{is_f32 ? static_cast<double>(static_cast<float>(value)) : value};
  };
  switch (op) {
  case ast::BinaryOp::Add:
    return rounded(*a + *b);
  case ast::BinaryOp::Sub:
    return rounded(*a - *b);
  case ast::BinaryOp::Mul:
    return rounded(*a * *b);
  case ast::BinaryOp::Div:
    // What that gives is seldom meant; a program can still compute it.
    return *b == 0 ? std::nullopt : std::optional(rounded(*a / *b));
  case ast::BinaryOp::Lt:
    return ConstValue{*a < *b};
  case ast::BinaryOp::Le:
    return ConstValue{*a <= *b};
  case ast::BinaryOp::Gt:
    return ConstValue{*a > *b};
  case ast::BinaryOp::Ge:
    return ConstValue{*a >= *b};
  default:
    return std::nullopt;
  }
}

} // namespace

std::optional<ConstValue> Constants::eval_const_expr(const ast::Expr* expr, TypeId expected) {
  if (expr == nullptr)
    return std::nullopt;
  return std::visit(
      [this, expected](const auto& e) -> std::optional<ConstValue> {
        using T = std::decay_t<decltype(e)>;
        if constexpr (std::is_same_v<T, ast::IntLitExpr>) {
          return ConstValue{e.value};
        } else if constexpr (std::is_same_v<T, ast::FloatLitExpr>) {
          return ConstValue{expected == a_.mod_.types.f32_ty() ? static_cast<double>(e.value_f32)
                                                               : e.value};
        } else if constexpr (std::is_same_v<T, ast::BoolLitExpr>) {
          return ConstValue{e.value};
        } else if constexpr (std::is_same_v<T, ast::CharLitExpr>) {
          return ConstValue{e.codepoint};
        } else if constexpr (std::is_same_v<T, ast::StringLitExpr>) {
          if (e.is_bytes)
            return std::nullopt;
          return ConstValue{std::string(e.value)};
        } else if constexpr (std::is_same_v<T, ast::IdentExpr>) {
          const std::string name(e.name);
          if (const auto* loc = a_.lookup_local(name)) {
            // Also without a value: it hides a constant of that name.
            return loc->is_const ? loc->const_val : std::nullopt;
          }
          if (auto length = Lengths(a_).number(name))
            return ConstValue{std::move(*length)};
          return const_value_of(a_.resolve_local_or_qualified(name));
        } else if constexpr (std::is_same_v<T, ast::FieldExpr>) {
          // `module.NAME`; a local of that name hides the module.
          const auto* base = std::get_if<ast::IdentExpr>(&e.target->kind);
          if (base == nullptr || a_.lookup_local(std::string(base->name)) != nullptr)
            return std::nullopt;
          const std::string* imported = a_.find_import(base->name, e.target->span);
          return imported == nullptr
                     ? std::nullopt
                     : const_value_of(a_.imported_item(*imported, e.field, e.target->span));
        } else if constexpr (std::is_same_v<T, ast::CastExpr>) {
          if (e.is_fits)
            return std::nullopt;
          ConstantTypes types(a_);
          const TypeId from = types.of(e.operand);
          const auto inner = eval_const_expr(e.operand, from);
          if (!inner || (from != kInvalidTypeId && !fits_type(a_.mod_.types, *inner, from)))
            return std::nullopt;
          return types.cast(*inner, types.target(e.target_type));
        } else if constexpr (std::is_same_v<T, ast::UnaryExpr>) {
          auto inner = eval_const_expr(e.operand, expected);
          if (!inner)
            return std::nullopt;
          if (e.op == ast::UnaryOp::Neg) {
            if (auto* bi = std::get_if<BigInt>(&*inner))
              return ConstValue{-(*bi)};
            if (auto* d = std::get_if<double>(&*inner))
              return ConstValue{-(*d)};
          } else if (e.op == ast::UnaryOp::Pos) {
            return inner;
          } else if (e.op == ast::UnaryOp::Not) {
            if (auto* b = std::get_if<bool>(&*inner))
              return ConstValue{!(*b)};
          } else if (e.op == ast::UnaryOp::BitNot && expected != kInvalidTypeId) {
            const auto* bits = std::get_if<BigInt>(&*inner);
            if (bits == nullptr)
              return std::nullopt;
            const auto* u = std::get_if<UnsignedIntType>(&a_.mod_.types.get(expected).kind);
            // Flips the bits that the type has.
            return u == nullptr ? ConstValue{~*bits}
                                : ConstValue{(BigInt(1) << u->bits) - BigInt(1) - *bits};
          }
          return std::nullopt;
        } else if constexpr (std::is_same_v<T, ast::BinaryExpr>) {
          const bool compares = e.op == ast::BinaryOp::Eq || e.op == ast::BinaryOp::Ne ||
                                e.op == ast::BinaryOp::Lt || e.op == ast::BinaryOp::Le ||
                                e.op == ast::BinaryOp::Gt || e.op == ast::BinaryOp::Ge;
          const TypeId operand = compares ? kInvalidTypeId : expected;
          auto lv = eval_const_expr(e.lhs, operand);
          auto rv = eval_const_expr(e.rhs, operand);
          if (!lv || !rv)
            return std::nullopt;
          if (std::holds_alternative<double>(*lv) || std::holds_alternative<double>(*rv))
            return fold_floats(e.op, *lv, *rv, expected == a_.mod_.types.f32_ty());
          if (auto* l = std::get_if<BigInt>(&*lv)) {
            if (auto* r = std::get_if<BigInt>(&*rv)) {
              switch (e.op) {
              case ast::BinaryOp::Add:
                return ConstValue{*l + *r};
              case ast::BinaryOp::Sub:
                return ConstValue{*l - *r};
              case ast::BinaryOp::Mul:
                return ConstValue{*l * *r};
              case ast::BinaryOp::Div: {
                auto d = l->checked_div(*r);
                return d ? std::optional<ConstValue>{*d} : std::nullopt;
              }
              case ast::BinaryOp::Mod: {
                auto m = l->checked_mod(*r);
                return m ? std::optional<ConstValue>{*m} : std::nullopt;
              }
              case ast::BinaryOp::Pow: {
                auto p = l->checked_pow(*r, kMaxConstBits);
                return p ? std::optional<ConstValue>{*p} : std::nullopt;
              }
              case ast::BinaryOp::Eq:
                return ConstValue{*l == *r};
              case ast::BinaryOp::Ne:
                return ConstValue{*l != *r};
              case ast::BinaryOp::Lt:
                return ConstValue{*l < *r};
              case ast::BinaryOp::Le:
                return ConstValue{*l <= *r};
              case ast::BinaryOp::Gt:
                return ConstValue{*l > *r};
              case ast::BinaryOp::Ge:
                return ConstValue{*l >= *r};
              case ast::BinaryOp::BitAnd:
                return ConstValue{*l & *r};
              case ast::BinaryOp::BitOr:
                return ConstValue{*l | *r};
              case ast::BinaryOp::BitXor:
                return ConstValue{*l ^ *r};
              case ast::BinaryOp::Shl:
              case ast::BinaryOp::Shr: {
                if (r->is_negative() || *r > BigInt(kMaxConstBits))
                  return std::nullopt;
                const std::size_t count = std::stoull(r->to_string());
                return ConstValue{e.op == ast::BinaryOp::Shl ? *l << count : *l >> count};
              }
              default:
                return std::nullopt;
              }
            }
          }
          if (auto* l = std::get_if<bool>(&*lv)) {
            if (auto* r = std::get_if<bool>(&*rv)) {
              if (e.op == ast::BinaryOp::And)
                return ConstValue{*l && *r};
              if (e.op == ast::BinaryOp::Or)
                return ConstValue{*l || *r};
              if (e.op == ast::BinaryOp::Eq)
                return ConstValue{*l == *r};
              if (e.op == ast::BinaryOp::Ne)
                return ConstValue{*l != *r};
            }
          }
          return std::nullopt;
        } else if constexpr (std::is_same_v<T, ast::CallExpr>) {
          const auto* id = std::get_if<ast::IdentExpr>(&e.callee->kind);
          if (id != nullptr && id->name == "target_has" && id->generic_args.empty() &&
              e.args.size() == 1) {
            const auto arg = eval_const_expr(e.args[0], a_.mod_.types.str_ty());
            const auto* feat = arg ? std::get_if<std::string>(&*arg) : nullptr;
            if (feat != nullptr && support::is_known_target_feature(*feat))
              return ConstValue{a_.cur_target_features_.contains(*feat)};
          }
          // Only `std.target` asks this way.
          if (id != nullptr && id->name == "__target_value" && e.args.size() == 1) {
            const auto arg = eval_const_expr(e.args[0], a_.mod_.types.str_ty());
            const auto* name = arg ? std::get_if<std::string>(&*arg) : nullptr;
            if (name != nullptr)
              if (const auto value = support::target_value(a_.target_info_, *name))
                return ConstValue{BigInt(static_cast<std::int64_t>(*value))};
          }
          return std::nullopt;
        } else {
          return std::nullopt;
        }
      },
      expr->kind);
}

TypeId Constants::default_int_type_for_literal(const BigInt& val) const {
  if (fits_signed_bits(val, 64))
    return a_.mod_.types.i64_ty();
  // Auto-promote unannotated integer literals exceeding i64 to bigint.
  return a_.mod_.types.bigint_ty();
}

void Constants::validate_int_fits_type(const BigInt& val, TypeId target, source::SourceSpan span) {
  const auto& tk = a_.mod_.types.get(target).kind;
  if (const auto* s = std::get_if<SignedIntType>(&tk)) {
    if (!fits_signed_bits(val, s->bits)) {
      a_.diag_.report(Code::S0004,
                      support::format("integer literal {} overflows signed type '{}'",
                                      val.to_string(), a_.mod_.types.to_string(target)),
                      span);
    }
  } else if (const auto* u = std::get_if<UnsignedIntType>(&tk)) {
    if (!fits_unsigned_bits(val, u->bits)) {
      a_.diag_.report(Code::S0004,
                      support::format("integer literal {} does not fit unsigned type '{}'",
                                      val.to_string(), a_.mod_.types.to_string(target)),
                      span);
    }
  }
}

} // namespace slang::sema
