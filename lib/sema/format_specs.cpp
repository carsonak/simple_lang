/// @file
/// @brief Which values understand which format specifiers.

#include "format_specs.hpp"

#include "type_queries.hpp"

#include "slang/ast/operators.hpp"
#include "slang/diag/codes.hpp"
#include "slang/support/format.hpp"

#include <string>
#include <string_view>
#include <variant>

namespace slang::sema {

using namespace slang::hir;

namespace {

/// @brief What the specifier of a value may contain besides a width.
struct SpecRules {
  std::string_view kinds;      ///< Letters that it may end with.
  bool is_number = false;      ///< Takes a sign, and zeros in front.
  bool has_precision = false;  ///< Takes a number of digits after the point.
  std::string_view shown = {}; ///< What to say about the letters.
};

/// @brief Returns the rules for a type.
/// @param types Table with the type.
/// @param type Type of the value.
/// @return Rules of its specifiers.
SpecRules rules_of(const TypeTable& types, TypeId type) {
  if (types.is_integer(type))
    return {.kinds = "dxXboz", .is_number = true, .shown = "d, x, X, b, o, or z"};
  if (type == types.bigfloat_ty())
    return {.kinds = "f", .is_number = true, .has_precision = true, .shown = "f"};
  if (types.is_float(type))
    return {.kinds = "feEg", .is_number = true, .has_precision = true, .shown = "f, e, E, or g"};
  if (type == types.bigrat_ty())
    return {.kinds = "", .is_number = true};
  if (type == types.str_ty() || type == types.string_ty())
    return {.kinds = "s", .shown = "s"};
  return {.kinds = ""};
}

} // namespace

void FormatSpecs::check(const ast::FormatSpec& spec, TypeId type, bool refers_to_value) {
  auto& mod = queries_.mod_;
  // What an instance puts there decides for a type parameter.
  if (type == mod.types.error_ty() || queries_.is_type_param(type))
    return;
  const SpecRules rules = rules_of(mod.types, type);
  const std::string name = mod.types.to_string(type);
  std::string what;
  std::string hint;
  const auto& kind = mod.types.get(type).kind;
  const bool has_address = refers_to_value || std::holds_alternative<PointerType>(kind) ||
                           std::holds_alternative<RawPtrType>(kind);
  if (spec.type == 'p' && !has_address) {
    what = support::format("a value of type '{}' has no address to show", name);
    hint = "'p' is for pointers and for types with 'op deref'; 'x.&' is a pointer to 'x'";
  } else if (spec.type != '\0' && spec.type != 'r' && spec.type != 'p' &&
             !rules.kinds.contains(spec.type)) {
    what = support::format("the format '{}' is not for values of type '{}'", spec.type, name);
    hint = rules.shown.empty() ? "only a width and 'r' are possible here"
                               : support::format("it takes {}", rules.shown);
    if (mod.types.is_integer(type) && std::string_view("feEg").contains(spec.type))
      hint += "; 'x as f64' makes a number with a fraction";
  } else if (spec.precision.has_value() && !rules.has_precision) {
    what = support::format("a value of type '{}' has no digits after a point", name);
    hint = "only numbers with a fraction take a precision";
  } else if (spec.precision.has_value() && spec.type == 'r') {
    what = "'r' shows a value as it is written in a program, so it takes "
           "no precision";
  } else if ((spec.sign != '\0' || spec.zero_pad) && !rules.is_number) {
    what = support::format("a value of type '{}' has no sign and no leading "
                           "zeros",
                           name);
    hint = "another character fills the width with an alignment: ':0>8'";
  } else if (spec.alternate &&
             (spec.type == '\0' || !std::string_view("xXboz").contains(spec.type))) {
    what = "'#' adds the prefix of a base, and there is none here";
    hint = "use it with x, X, b, o, or z, as in ':#x'";
  } else if (spec.zero_pad && spec.align != '\0') {
    what = "leading zeros leave no room for an alignment";
    hint = "leave out the '0' before the width or the alignment";
  } else if (spec.zero_pad && !spec.width.has_value()) {
    what = "leading zeros need a width";
    hint = "write ':08' for eight characters";
  }
  if (!what.empty())
    queries_.report_once(Code::S0058, std::move(what), spec.span, std::move(hint));
}

} // namespace slang::sema
