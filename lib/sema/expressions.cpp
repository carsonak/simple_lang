/// @file
/// @brief Expressions that have no file of their own.

#include "slang/ast/expressions.hpp"

#include "bounds.hpp"
#include "builtins.hpp"
#include "calls.hpp"
#include "channels.hpp"
#include "constants.hpp"
#include "interface_values.hpp"
#include "literals.hpp"
#include "module_analyzer.hpp"
#include "patterns.hpp"
#include "syntax_queries.hpp"

#include "slang/diag/codes.hpp"
#include "slang/hir/expressions.hpp"
#include "slang/hir/items.hpp"
#include "slang/support/format.hpp"

#include <cstdint>
#include <memory>
#include <string>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

namespace slang::sema {

using namespace slang::hir;

std::unique_ptr<HirExpr> ModuleAnalyzer::lower_expr(const ast::Expr* expr, TypeId expected) {
  auto res = lower_expr_inner(expr, expected);
  // Modules, types, and functions such as `print` have no type of their own.
  if (const auto* name = std::get_if<HirGlobalRef>(&res->kind);
      name != nullptr && !name->is_const && res->type == mod_.types.void_ty()) {
    report_once(Code::S0047, support::format("'{}' is a name, not a value", name->name),
                expr->span);
    return error_expr(expr->span);
  }
  if (res->type == mod_.types.raw_ptr_ty() && !require_unsafe("using a 'RawPtr'", expr->span))
    return error_expr(expr->span);
  return wrap_implicit_conversion(std::move(res), expected);
}

std::unique_ptr<HirExpr> ModuleAnalyzer::lower_expr_inner(const ast::Expr* expr, TypeId expected) {
  if (expr == nullptr) {
    return std::make_unique<HirExpr>(HirExpr{
        .type = mod_.types.error_ty(),
        .span = {},
        .kind = HirBoolLit{.value = false},
    });
  }

  return std::visit(
      [this, expr, expected](const auto& e) -> std::unique_ptr<HirExpr> {
        using T = std::decay_t<decltype(e)>;
        if constexpr (std::is_same_v<T, ast::IntLitExpr>) {
          return Literals(*this).lower_int_lit(e, expected, expr->span);
        } else if constexpr (std::is_same_v<T, ast::FloatLitExpr>) {
          return Literals(*this).lower_float_lit(e, expected, expr->span);
        } else if constexpr (std::is_same_v<T, ast::CharLitExpr>) {
          return std::make_unique<HirExpr>(HirExpr{
              .type = mod_.types.char_ty(),
              .span = expr->span,
              .kind = HirCharLit{.codepoint = e.codepoint},
          });
        } else if constexpr (std::is_same_v<T, ast::StringLitExpr>) {
          return Literals(*this).lower_string_lit(e, expr->span);
        } else if constexpr (std::is_same_v<T, ast::FormatStringExpr>) {
          return Literals(*this).lower_format_string(e, expr->span);
        } else if constexpr (std::is_same_v<T, ast::BoolLitExpr>) {
          return std::make_unique<HirExpr>(HirExpr{
              .type = mod_.types.bool_ty(),
              .span = expr->span,
              .kind = HirBoolLit{.value = e.value},
          });
        } else if constexpr (std::is_same_v<T, ast::SelfExpr>) {
          return lower_self_expr(expr->span);
        } else if constexpr (std::is_same_v<T, ast::IdentExpr>) {
          return lower_ident_expr(e, expr->span);
        } else if constexpr (std::is_same_v<T, ast::UnaryExpr>) {
          return lower_unary_expr(e, expected, expr->span);
        } else if constexpr (std::is_same_v<T, ast::BinaryExpr>) {
          return lower_binary_expr(e, expected, expr->span);
        } else if constexpr (std::is_same_v<T, ast::CastExpr>) {
          return lower_cast_expr(e, expr->span);
        } else if constexpr (std::is_same_v<T, ast::NamedArgExpr>) {
          report_once(Code::S0056,
                      support::format("this call has no parameter '{}': it "
                                      "takes its arguments by their place",
                                      e.name),
                      expr->span, "leave the name out");
          return lower_expr(e.value, expected);
        } else if constexpr (std::is_same_v<T, ast::SpreadExpr>) {
          report_once(Code::S0016, "'...' can only spread into a function with a '...' parameter",
                      expr->span, "pass the value directly");
          return lower_expr(e.value, expected);
        } else if constexpr (std::is_same_v<T, ast::CallExpr>) {
          return Calls(*this).lower_call_expr(e, expected, expr->span, false);
        } else if constexpr (std::is_same_v<T, ast::IndexExpr>) {
          return lower_index_expr(e, expr->span);
        } else if constexpr (std::is_same_v<T, ast::SliceExpr>) {
          return lower_slice_expr(e, expr->span);
        } else if constexpr (std::is_same_v<T, ast::FieldExpr>) {
          return lower_field_expr(e, expected, expr->span);
        } else if constexpr (std::is_same_v<T, ast::DerefExpr>) {
          return lower_deref_expr(e, expr->span);
        } else if constexpr (std::is_same_v<T, ast::AddrOfExpr>) {
          return lower_addr_of_expr(e, expr->span);
        } else if constexpr (std::is_same_v<T, ast::TryExpr>) {
          return lower_try_expr(e, expr->span);
        } else if constexpr (std::is_same_v<T, ast::StructLitExpr>) {
          return Literals(*this).lower_struct_lit(e, expected, expr->span);
        } else if constexpr (std::is_same_v<T, ast::ArrayLitExpr>) {
          return Literals(*this).lower_array_lit(e, expected, expr->span);
        } else if constexpr (std::is_same_v<T, ast::TupleLitExpr>) {
          return Literals(*this).lower_tuple_lit(e, expected, expr->span);
        } else if constexpr (std::is_same_v<T, ast::ClosureExpr>) {
          return lower_closure(e, expr->span);
        } else if constexpr (std::is_same_v<T, ast::IfExpr>) {
          return lower_if_expr(e, expected, expr->span);
        } else if constexpr (std::is_same_v<T, ast::MatchExpr>) {
          return Patterns(*this).lower_match_expr(e, expected, expr->span);
        } else if constexpr (std::is_same_v<T, ast::SelectExpr>) {
          return Channels(*this).lower_select(e, expected, expr->span);
        } else if constexpr (std::is_same_v<T, ast::BlockExpr>) {
          return lower_block_expr(e, expected, expr->span);
        } else if constexpr (std::is_same_v<T, ast::RegionExpr>) {
          return lower_region_expr(e, expected, expr->span);
        } else {
          return std::make_unique<HirExpr>(HirExpr{
              .type = mod_.types.error_ty(),
              .span = expr->span,
              .kind = HirBoolLit{.value = false},
          });
        }
      },
      expr->kind);
}

std::unique_ptr<HirExpr> ModuleAnalyzer::lower_self_expr(source::SourceSpan span) {
  if (const auto* loc = lookup_local("self"))
    return Calls(*this).read_local(*loc, span);
  diag_.report(Code::S0006, "'self' not in scope", span);
  return std::make_unique<HirExpr>(HirExpr{
      .type = mod_.types.error_ty(),
      .span = span,
      .kind = HirBoolLit{.value = false},
  });
}

std::unique_ptr<HirExpr> ModuleAnalyzer::lower_cast_expr(const ast::CastExpr& e,
                                                         source::SourceSpan span) {
  if (e.is_fits)
    return InterfaceValues(*this).fits(e, span);
  const TypeId dst = resolve_type(e.target_type, *cur_type_env_, cur_owner_struct_);

  // Fold integer literal casts to fixed-width integers at compile time (wrapping mod 2^N) so wide
  // literals like `big as u256` never allocate a runtime bigint.
  if (const auto* il = std::get_if<ast::IntLitExpr>(&e.operand->kind)) {
    const auto& dk = mod_.types.get(dst).kind;
    if (const auto* ui = std::get_if<UnsignedIntType>(&dk)) {
      const bigint::BigInt mask = (bigint::BigInt(1) << ui->bits) - bigint::BigInt(1);
      return std::make_unique<HirExpr>(HirExpr{
          .type = dst,
          .span = span,
          .kind = HirIntLit{.value = il->value & mask},
      });
    }
    if (const auto* si = std::get_if<SignedIntType>(&dk)) {
      const bigint::BigInt mod = bigint::BigInt(1) << si->bits;
      const bigint::BigInt half = bigint::BigInt(1) << (si->bits - 1);
      bigint::BigInt v = il->value & (mod - bigint::BigInt(1));
      if (v >= half)
        v = v - mod;
      return std::make_unique<HirExpr>(HirExpr{
          .type = dst,
          .span = span,
          .kind = HirIntLit{.value = std::move(v)},
      });
    }
  }
  // A literal takes the target type itself, so nothing is
  // lost on the way there.
  const bool is_exact = is_number_literal(e.operand) &&
                        (dst == mod_.types.bigint_ty() || dst == mod_.types.bigrat_ty() ||
                         dst == mod_.types.bigfloat_ty());

  // So does a list that is written where a slice is needed.
  const bool is_list = std::holds_alternative<SliceType>(mod_.types.get(dst).kind) &&
                       std::holds_alternative<ast::ArrayLitExpr>(e.operand->kind);
  auto op = lower_expr(e.operand, is_exact || is_list ? dst : kInvalidTypeId);
  if (op->type == dst)
    return op;
  if (lend_as(op, dst, span) && op->type == dst)
    return op;
  if (dst == mod_.types.any_ty() || std::holds_alternative<UnionType>(mod_.types.get(dst).kind)) {
    op = wrap_implicit_conversion(std::move(op), dst);
    if (op->type == dst)
      return op;
  }
  if (InterfaceValues values(*this); values.behind(dst) != kInvalidTypeId)
    return values.convert(std::move(op), dst, span);

  // The address without the table, or as another type, would be of no use.
  const bool from_interface = InterfaceValues(*this).behind(op->type) != kInvalidTypeId;
  if (from_interface || !is_castable(op->type, dst)) {
    report_once(Code::S0034,
                support::format("cannot convert '{}' to '{}'", mod_.types.to_string(op->type),
                                mod_.types.to_string(dst)),
                span);
    return error_expr(span);
  }
  if (const auto* to = std::get_if<PointerType>(&mod_.types.get(dst).kind)) {
    const auto* from = std::get_if<PointerType>(&mod_.types.get(op->type).kind);
    if (from == nullptr) {
      (void)require_unsafe("making a pointer from an address", span);
    } else if (to->is_mut && !from->is_mut) {
      // A `*T` may be passed as `noalias readonly`: writing through it would be undefined, so not
      // even @[unsafe] code may make one.
      report_once(Code::S0066,
                  support::format("cannot make '{}' from '{}', which "
                                  "only reads",
                                  mod_.types.to_string(dst), mod_.types.to_string(op->type)),
                  span);
      return error_expr(span);
    } else if (from->pointee != to->pointee || (to->is_mut && !from->is_mut)) {
      (void)require_unsafe("changing what a pointer points to", span);
    }
  }
  return std::make_unique<HirExpr>(HirExpr{
      .type = dst,
      .span = span,
      .kind = HirCast{.operand = std::move(op)},
  });
}

std::unique_ptr<HirExpr> ModuleAnalyzer::lower_try_expr(const ast::TryExpr& e,
                                                        source::SourceSpan span) {
  auto tgt = lower_expr(e.target, kInvalidTypeId);
  if (tgt->type == mod_.types.error_ty())
    return error_expr(span);
  // By their types: other enums may have variants of the same names, in another order or with
  // another meaning.
  const bool is_option = is_core_enum(tgt->type, "Option");
  if (!is_option && !is_core_enum(tgt->type, "Result")) {
    diag_.report(
        Code::S0018,
        support::format("'?' requires Option or Result, got '{}'", mod_.types.to_string(tgt->type)),
        span);
    return error_expr(span);
  }
  TypeId ok_ty = mod_.types.void_ty();
  std::uint32_t ok_tag = 0;
  std::uint32_t err_tag = 0;
  const auto& kind = std::get<EnumType>(mod_.types.get(tgt->type).kind);
  for (const auto& v : mod_.enums[kind.enum_id].variants) {
    if (v.name != (is_option ? "Some" : "Ok")) {
      err_tag = v.tag;
      continue;
    }
    ok_tag = v.tag;
    if (!v.payload.empty())
      ok_ty = v.payload[0];
  }
  check_try_propagation(tgt->type, is_option, span);
  return std::make_unique<HirExpr>(HirExpr{
      .type = ok_ty,
      .span = span,
      .kind = HirTry{.target = std::move(tgt),
                     .ok_tag = ok_tag,
                     .err_tag = err_tag,
                     .is_option = is_option},
  });
}

std::unique_ptr<HirExpr> ModuleAnalyzer::error_expr(source::SourceSpan span) {
  return std::make_unique<HirExpr>(HirExpr{
      .type = mod_.types.error_ty(),
      .span = span,
      .kind = HirIntLit{.value = BigInt(0)},
  });
}

} // namespace slang::sema
