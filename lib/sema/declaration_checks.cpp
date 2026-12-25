/// @file
/// @brief Checks of declarations that need no types: names, marks, and functions that the
///        language calls.

#include "bounds.hpp"
#include "constants.hpp"
#include "module_analyzer.hpp"
#include "outside_methods.hpp"

#include "slang/ast/declarations.hpp"
#include "slang/ast/types.hpp"
#include "slang/diag/codes.hpp"
#include "slang/support/format.hpp"
#include "slang/support/spelling.hpp"
#include "slang/support/target_features.hpp"

#include <algorithm>
#include <array>
#include <map>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

namespace slang::sema {

using namespace slang::hir;

void ModuleAnalyzer::check_signature_names(const ast::FunDecl& decl) {
  check_unique(decl.generics, "type parameter");
  check_unique(decl.params, "parameter");
}

void ModuleAnalyzer::check_function_marks(const ast::FunDecl& decl, bool may_test, bool is_in_std) {
  static constexpr std::array<std::string_view, 8> kFunctionMarks{
      "inline", "noinline", "no_profile", "intrinsic", "test", "traps", "unsafe", "target_feature"};
  for (const ast::Attribute& mark : decl.attrs) {
    if (mark.name == "unsafe" && !mark.arg.empty() && mark.arg != "call") {
      diag_.report(Code::S0052,
                   support::format("'@[unsafe]' takes only 'call', not '{}'", mark.arg), mark.span,
                   "write '@[unsafe(call)]' or '@[unsafe]'");
      continue;
    }
    if (mark.name == "target_feature") {
      std::string bad;
      if (!support::parse_target_feature_list(mark.arg, bad)) {
        support::Closest near(bad);
        support::offer_target_features(near);
        diag_.report(
            Code::S0052,
            bad.empty()
                ? std::string(
                      "'@[target_feature]' requires a non-empty comma-separated feature list")
                : support::format("unknown target feature '{}'", bad),
            mark.span,
            bad.empty() ? std::string("write for example '@[target_feature(\"aes,pclmul\")]'")
                        : near.hint());
      }
      continue;
    }
    if (std::ranges::contains(kFunctionMarks, mark.name)) {
      const bool takes_argument =
          mark.name == "intrinsic" || mark.name == "traps" || mark.name == "unsafe";
      if (!takes_argument && !mark.arg.empty())
        diag_.report(Code::S0052, support::format("'@[{}]' takes no argument", mark.name),
                     mark.span, support::format("write '@[{}]'", mark.name));
      continue;
    }
    // Says that the runtime has the functions which stop and resume a coroutine for this one; a
    // program cannot provide them.
    if (mark.name == "suspends" && decl.is_extern && is_in_std)
      continue;
    support::Closest near(mark.name);
    for (const std::string_view known : kFunctionMarks)
      near.offer(known);
    diag_.report(Code::S0052, support::format("a function has no mark '{}'", mark.name), mark.span,
                 near.hint());
  }
  const auto find = [&decl](std::string_view name) {
    return std::ranges::find(decl.attrs, name, &ast::Attribute::name);
  };
  const auto test = find("test");
  const auto traps = find("traps");
  if (traps != decl.attrs.end()) {
    const auto code = diag::find_code(traps->arg);
    if (test == decl.attrs.end())
      diag_.report(Code::S0045, "'@[traps]' is only for tests", traps->span, "add '@[test]'");
    else if (!code || diag::info(*code).kind != diag::CodeKind::Trap)
      diag_.report(Code::S0045, support::format("'{}' is not the code of a trap", traps->arg),
                   traps->span, "write for example '@[traps(\"RT0010\")]'");
  }
  if (test == decl.attrs.end())
    return;
  if (!may_test)
    diag_.report(Code::S0045,
                 "a test is a function of its own in a file named "
                 "'*_test.sl'",
                 test->span);
  else if (!decl.generics.empty())
    diag_.report(Code::S0045, "a test cannot have type parameters", test->span,
                 "call the generic function from a test");
  else if (!decl.params.empty())
    diag_.report(Code::S0045, "a test takes no parameters", test->span);
}

void ModuleAnalyzer::check_struct_marks(const ast::StructDecl& decl) {
  const auto names = [](const ast::TypeNode* type, std::string_view name) {
    const auto* named = std::get_if<ast::NamedType>(&type->kind);
    return named != nullptr && named->path.size() == 1 && named->path[0] == name;
  };
  const bool has_raw =
      std::ranges::any_of(decl.fields, [&](const auto& f) { return names(f.type, "RawPtr"); });
  const bool is_unsafe_author = std::ranges::any_of(decl.methods, [](const ast::FunDecl* m) {
    return std::ranges::contains(m->attrs, "unsafe", &ast::Attribute::name);
  });
  for (const ast::Attribute& mark : decl.attrs) {
    std::string why;
    std::string hint;
    if (mark.name == "cell") {
      if (!is_unsafe_author)
        why = "only a struct with '@[unsafe]' methods can change "
              "through a '*T'";
    } else if (mark.name == "layout") {
      if (mark.arg != "C")
        why = "write '@[layout(C)]', to keep the fields in the order "
              "they are written";
      else if (decl.is_packed)
        why = "a packed struct keeps its order already";
    } else if (mark.name == "derive") {
      if (mark.arg != "Ord")
        why = "write '@[derive(Ord)]', for '<' and '<=>' by fields; "
              "'==' needs no mark";
    } else if (mark.name == "no_dup") {
      if (!mark.arg.empty())
        why = "write '@[no_dup]' with no arguments";
    } else if (mark.name != "coroutines") {
      why = support::format("a struct has no mark '{}'", mark.name);
      support::Closest near(mark.name);
      for (const std::string_view known : {"cell", "layout", "derive", "coroutines", "no_dup"})
        near.offer(known);
      hint = near.hint();
    } else if (mark.arg != "any" && mark.arg != "one") {
      why = "write '@[coroutines(any)]' or '@[coroutines(one)]'";
    } else if (has_raw == (mark.arg == "one")) {
      why = has_raw ? "a struct with a 'RawPtr' stays in one coroutine "
                      "without this mark"
                    : "this mark only changes a struct with a 'RawPtr' "
                      "field";
    }
    if (!why.empty())
      diag_.report(Code::S0052, std::move(why), mark.span, std::move(hint));
  }
}

void ModuleAnalyzer::check_called_by_language(const FnSig& sig) {
  const ast::FunDecl& m = *sig.ast;
  const bool is_drop = m.name == "drop";
  if (!is_drop && m.name != "fmt" && m.name != "repr")
    return;
  const auto is_wanted = [&] {
    // With bounds on the type, the signature is not known yet.
    if (!m.generics.empty() || (sig.is_generic && is_drop))
      return false;
    if (sig.is_generic)
      return true;
    if (m.params.size() != (is_drop ? 1U : 2U) || !m.params[0].is_self ||
        sig.ret_type != mod_.types.void_ty())
      return false;
    const auto* self = std::get_if<PointerType>(&mod_.types.get(sig.param_types[0]).kind);
    return self != nullptr && self->is_mut == is_drop &&
           (is_drop || sig.param_types[1] == mod_.types.intern_pointer(
                                                 struct_name_to_type_.at("std.core.FmtBuf"), true));
  };
  if (is_wanted())
    return;
  diag_.report(Code::S0055,
               support::format("'{}' cannot have this signature, since the language "
                               "calls it by itself",
                               m.name),
               m.span,
               is_drop ? "write 'fun drop(self: *mut Self)'"
                       : support::format("write 'fun {}(self: *Self, buf: *mut FmtBuf)', "
                                         "or take another name",
                                         m.name));
}

} // namespace slang::sema
