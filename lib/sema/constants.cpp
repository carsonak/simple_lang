/// @file
/// @brief Defines constants, and looks them up where a type or an expression needs one.

#include "constants.hpp"

#include "constant_types.hpp"
#include "integer_ranges.hpp"
#include "module_analyzer.hpp"

#include "slang/ast/declarations.hpp"
#include "slang/ast/expressions.hpp"
#include "slang/diag/codes.hpp"
#include "slang/hir/items.hpp"
#include "slang/support/format.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

namespace slang::sema {

using namespace slang::hir;

namespace {

/// @brief Tests whether @p text is well-formed UTF-8, without overlong forms, surrogates, or code
///        points past U+10FFFF.
bool is_utf8(std::string_view text) {
  for (std::size_t i = 0; i < text.size();) {
    const auto lead = static_cast<unsigned char>(text[i]);
    std::size_t length = 1;
    std::uint32_t low = 0;
    std::uint32_t code = lead;
    if (lead >= 0x80) {
      if (lead >= 0xC2 && lead <= 0xDF) {
        length = 2;
        low = 0x80;
        code = lead & 0x1FU;
      } else if (lead >= 0xE0 && lead <= 0xEF) {
        length = 3;
        low = 0x800;
        code = lead & 0x0FU;
      } else if (lead >= 0xF0 && lead <= 0xF4) {
        length = 4;
        low = 0x10000;
        code = lead & 0x07U;
      } else {
        return false;
      }
    }
    if (text.size() - i < length)
      return false;
    for (std::size_t k = 1; k < length; ++k) {
      const auto next = static_cast<unsigned char>(text[i + k]);
      if ((next & 0xC0U) != 0x80U)
        return false;
      code = (code << 6U) | (next & 0x3FU);
    }
    if (code < low || code > 0x10FFFF || (code >= 0xD800 && code <= 0xDFFF))
      return false;
    i += length;
  }
  return true;
}

} // namespace

void Constants::resolve_top_const(const std::string& name, const ast::ConstDecl* decl) {
  if (a_.resolved_consts_.contains(name))
    return;
  if (!a_.resolving_consts_.insert(name).second) {
    a_.diag_.report(Code::S0002, support::format("cyclic const initializer for '{}'", name),
                    decl->span);
    a_.resolved_consts_[name] = {a_.mod_.types.error_ty(), std::monostate{}};
    return;
  }

  // Names in the initializer are looked up in the constant's module.
  const auto dot = name.rfind('.');
  const std::string outer = std::exchange(
      a_.cur_module_prefix_, dot == std::string::npos ? std::string{} : name.substr(0, dot));
  const bool outer_failed = std::exchange(a_.const_failed_, false);
  define_const(name, decl);
  a_.const_failed_ = outer_failed;

  // The error has been reported; using the constant is not another one.
  a_.resolved_consts_.try_emplace(name, a_.mod_.types.error_ty(), std::monostate{});
  a_.cur_module_prefix_ = outer;
  a_.resolving_consts_.erase(name);
}

void Constants::report_not_constant(std::string_view name, source::SourceSpan span) {
  if (a_.const_failed_)
    return;
  a_.diag_.report(Code::S0003,
                  support::format("module const '{}' requires a compile-time "
                                  "constant initializer",
                                  name),
                  span);
}

TypeId Constants::const_value_type(const ConstValue& value) const {
  if (const auto* number = std::get_if<BigInt>(&value))
    return default_int_type_for_literal(*number);
  if (std::holds_alternative<double>(value))
    return a_.mod_.types.f64_ty();
  if (std::holds_alternative<bool>(value))
    return a_.mod_.types.bool_ty();
  if (std::holds_alternative<std::uint32_t>(value))
    return a_.mod_.types.char_ty();
  if (std::holds_alternative<std::string>(value))
    return a_.mod_.types.str_ty();
  return a_.mod_.types.error_ty();
}

void Constants::require_const_type(const ConstValue& value, TypeId type, std::string_view what,
                                   source::SourceSpan span) {
  if (const auto* text = std::get_if<std::string>(&value))
    require_text(*text, span);
  if (type == a_.mod_.types.error_ty())
    return;
  const TypeTable& types = a_.mod_.types;
  const bool fits = std::visit(
      [&](const auto& v) {
        using V = std::decay_t<decltype(v)>;
        if constexpr (std::is_same_v<V, BigInt>)
          return types.is_numeric(type);
        else if constexpr (std::is_same_v<V, double>)
          return types.is_float(type);
        else if constexpr (std::is_same_v<V, bool>)
          return type == types.bool_ty();
        else if constexpr (std::is_same_v<V, std::uint32_t>)
          return type == types.char_ty();
        else if constexpr (std::is_same_v<V, std::string>)
          return type == types.str_ty();
        else
          return true;
      },
      value);
  if (!fits) {
    a_.diag_.report(Code::S0010,
                    support::format("{} is not a '{}'", what, a_.mod_.types.to_string(type)), span);
  } else if (const auto* number = std::get_if<BigInt>(&value)) {
    validate_int_fits_type(*number, type, span);
  }
}

void Constants::define_const(const std::string& name, const ast::ConstDecl* decl) {
  const TypeId expected =
      decl->type != nullptr ? a_.resolve_type(decl->type, {}, {}) : kInvalidTypeId;
  if (const auto* list = std::get_if<ast::ArrayLitExpr>(&decl->init->kind)) {
    define_const_array(name, decl, *list, expected);
    return;
  }

  const TypeId own = ConstantTypes(a_).of(decl->init);
  if (own == a_.mod_.types.error_ty())
    return;
  auto val = eval_const_expr(decl->init, expected != kInvalidTypeId ? expected : own);
  if (!val.has_value()) {
    report_not_constant(name, decl->span);
    return;
  }

  if (expected != kInvalidTypeId && own != kInvalidTypeId && own != expected) {
    if (expected != a_.mod_.types.error_ty())
      a_.diag_.report(Code::S0010,
                      support::format("'{}' must be '{}', not '{}'", name,
                                      a_.mod_.types.to_string(expected),
                                      a_.mod_.types.to_string(own)),
                      decl->init->span, "convert it with 'as'");
    return;
  }
  const TypeId type = expected != kInvalidTypeId ? expected
                      : own != kInvalidTypeId    ? own
                                                 : const_value_type(*val);
  require_const_type(*val, type, support::format("the value of '{}'", name), decl->init->span);
  a_.resolved_consts_[name] = std::pair<TypeId, ConstValue>{type, *val};
  a_.mod_.consts.push_back(HirConst{
      .name = name,
      .is_pub = decl->is_pub,
      .type = type,
      .value = std::move(*val),
  });
}

void Constants::define_const_array(const std::string& name, const ast::ConstDecl* decl,
                                   const ast::ArrayLitExpr& list, TypeId expected) {
  if (expected == a_.mod_.types.error_ty())
    return;
  TypeId elem = kInvalidTypeId;
  std::optional<std::uint64_t> wanted;
  if (expected != kInvalidTypeId) {
    const auto* array = std::get_if<ArrayType>(&a_.mod_.types.get(expected).kind);
    if (array == nullptr) {
      a_.diag_.report(Code::S0010,
                      support::format("'{}' is given an array, not a '{}'", name,
                                      a_.mod_.types.to_string(expected)),
                      decl->init->span, "write its type as '[N]T'");
      return;
    }
    elem = array->elem;
    wanted = array->length;
  }

  std::vector<ConstValue> values;
  for (const ast::Expr* item : list.elements) {
    // `0 as u8` states the element type.
    const TypeId own = ConstantTypes(a_).of(item);
    if (elem == kInvalidTypeId)
      elem = own;
    if (own != kInvalidTypeId && own != elem) {
      if (own != a_.mod_.types.error_ty() && elem != a_.mod_.types.error_ty())
        a_.diag_.report(Code::S0010,
                        support::format("an element of '{}' must be '{}', not '{}'", name,
                                        a_.mod_.types.to_string(elem),
                                        a_.mod_.types.to_string(own)),
                        item->span, "convert it with 'as'");
      return;
    }
    auto folded = eval_const_expr(item, elem);
    if (!folded.has_value()) {
      report_not_constant(name, item->span);
      return;
    }
    if (elem == kInvalidTypeId)
      elem = const_value_type(*folded);
    require_const_type(*folded, elem, support::format("an element of '{}'", name), item->span);
    values.push_back(std::move(*folded));
  }
  if (elem == kInvalidTypeId) {
    a_.diag_.report(Code::S0010, support::format("'{}' needs a type", name), decl->span,
                    "write its type as '[0]T'");
    return;
  }
  const auto& kind = a_.mod_.types.get(elem).kind;
  if (!std::holds_alternative<SignedIntType>(kind) &&
      !std::holds_alternative<UnsignedIntType>(kind) && !std::holds_alternative<FloatType>(kind) &&
      elem != a_.mod_.types.bool_ty() && elem != a_.mod_.types.char_ty() &&
      elem != a_.mod_.types.str_ty()) {
    if (elem != a_.mod_.types.error_ty())
      a_.diag_.report(
          Code::S0003,
          support::format("a constant array cannot hold '{}'", a_.mod_.types.to_string(elem)),
          decl->init->span, "use numbers, 'bool', 'char', or 'str'");
    return;
  }

  std::uint64_t length = values.size();
  if (list.repeat != nullptr) {
    const auto repeat = array_length(list.repeat);
    if (!repeat)
      return;
    length = *repeat;
  }
  if (wanted.has_value() && *wanted != length) {
    a_.diag_.report(Code::S0010,
                    support::format("'{}' has {} element(s), not {}", name, length, *wanted),
                    decl->init->span);
    return;
  }
  const TypeId type = a_.mod_.types.intern_array(elem, length);
  a_.resolved_consts_[name] = std::pair<TypeId, ConstValue>{type, std::monostate{}};
  a_.mod_.consts.push_back(HirConst{
      .name = name,
      .is_pub = decl->is_pub,
      .type = type,
      .value = std::monostate{},
      .elements = std::move(values),
  });
}

std::optional<std::uint64_t> Constants::array_length(const ast::Expr* expr) {
  const bool outer_failed = std::exchange(a_.const_failed_, false);
  const auto value = eval_const_expr(expr, a_.mod_.types.usize_ty());
  const bool reported = std::exchange(a_.const_failed_, outer_failed);
  if (reported) {
    a_.const_failed_ = true;
    return std::nullopt;
  }
  const auto* number = value ? std::get_if<BigInt>(&*value) : nullptr;
  if (number == nullptr) {
    a_.report_once(Code::S0007, "array length must be a compile-time constant integer", expr->span,
                   "write a number, a constant, or a length parameter on its "
                   "own");
    return std::nullopt;
  }
  if (number->is_negative() || !fits_unsigned_bits(*number, 32)) {
    a_.report_once(Code::S0007, "array length must be a non-negative u32", expr->span);
    return std::nullopt;
  }
  return std::stoull(number->to_string());
}

std::optional<ConstValue> Constants::const_value_of(const std::string& name) {
  const auto decl = a_.const_decls_.find(name);
  if (decl == a_.const_decls_.end())
    return std::nullopt;
  resolve_top_const(name, decl->second);
  const auto& [type, value] = a_.resolved_consts_.at(name);
  if (type == a_.mod_.types.error_ty())
    a_.const_failed_ = true;
  // An array has no single value to fold.
  else if (!std::holds_alternative<std::monostate>(value))
    return value;
  return std::nullopt;
}

void Constants::require_text(std::string_view text, source::SourceSpan span) {
  if (!is_utf8(text))
    a_.report_once(Code::S0040,
                   "a 'str' holds text, and these bytes are not "
                   "UTF-8",
                   span, "write 'b\"...\"' for arbitrary bytes");
}

} // namespace slang::sema
