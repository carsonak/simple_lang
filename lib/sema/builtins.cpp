/// @file
/// @brief Calls that the compiler provides itself.

#include "builtins.hpp"

#include "arguments.hpp"
#include "bounds.hpp"
#include "calls.hpp"
#include "constants.hpp"
#include "generics.hpp"
#include "json_derive.hpp"
#include "module_analyzer.hpp"

#include "slang/ast/expressions.hpp"
#include "slang/diag/codes.hpp"
#include "slang/hir/expressions.hpp"
#include "slang/support/format.hpp"
#include "slang/support/spelling.hpp"
#include "slang/support/target_features.hpp"

#include <memory>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>

namespace slang::sema {

using namespace slang::hir;

std::unique_ptr<HirExpr> Builtins::lower_builtin_call(const ast::IdentExpr& id,
                                                      const ast::CallExpr& call,
                                                      source::SourceSpan span) {
  if ((id.name == "size_of" || id.name == "align_of") && id.generic_args.size() == 1 &&
      call.args.empty()) {
    const TypeId target_ty =
        a_.resolve_type(id.generic_args[0], *a_.cur_type_env_, a_.cur_owner_struct_);
    HirCall hc;
    hc.callee_name = id.name == "size_of" ? "__slang_size_of" : "__slang_align_of";
    hc.type_arg = target_ty;
    return std::make_unique<HirExpr>(HirExpr{
        .type = a_.mod_.types.usize_ty(),
        .span = span,
        .kind = std::move(hc),
    });
  }
  if (id.name == "type_name" && id.generic_args.size() == 1 && call.args.empty()) {
    const TypeId type =
        a_.resolve_type(id.generic_args[0], *a_.cur_type_env_, a_.cur_owner_struct_);
    return std::make_unique<HirExpr>(
        HirExpr{.type = a_.mod_.types.str_ty(),
                .span = span,
                .kind = HirStringLit{.value = a_.mod_.types.to_code(type)}});
  }
  if (id.name == "active_region" && call.args.empty()) {
    a_.cur_fn_->allocates = true;
    HirCall hc;
    hc.callee_name = "__slang_active_region";
    return std::make_unique<HirExpr>(HirExpr{
        .type = a_.mod_.types.raw_ptr_ty(),
        .span = span,
        .kind = std::move(hc),
    });
  }
  if ((id.name == "target_has" || id.name == "cpu_has") && a_.lookup_local(id.name) == nullptr) {
    if (!id.generic_args.empty()) {
      a_.diag_.report(
          Code::S0009,
          support::format("'{}' expects 0 type arguments, got {}", id.name, id.generic_args.size()),
          span);
      return a_.error_expr(span);
    }
    if (call.args.size() != 1) {
      a_.diag_.report(Code::S0016,
                      support::format("'{}' expects 1 argument, got {}", id.name, call.args.size()),
                      span);
      return a_.error_expr(span);
    }
    const auto val = Constants(a_).eval_const_expr(call.args[0], a_.mod_.types.str_ty());
    const auto* feat = val ? std::get_if<std::string>(&*val) : nullptr;
    if (feat == nullptr) {
      a_.diag_.report(
          Code::S0003, support::format("'{}' requires a compile-time feature name string", id.name),
          call.args[0]->span, support::format("write for example '{}(\"avx2\")'", id.name));
      return a_.error_expr(span);
    }
    if (!support::is_known_target_feature(*feat)) {
      support::Closest near(*feat);
      support::offer_target_features(near);
      a_.diag_.report(Code::S0013, support::format("unknown target feature '{}'", *feat),
                      call.args[0]->span, near.hint());
      return a_.error_expr(span);
    }
    if (id.name == "target_has") {
      return std::make_unique<HirExpr>(HirExpr{
          .type = a_.mod_.types.bool_ty(),
          .span = span,
          .kind = HirBoolLit{.value = a_.cur_target_features_.contains(*feat)},
      });
    }
    HirCall hc;
    hc.callee_name = "__slang_cpu_has";
    hc.args.push_back(std::make_unique<HirExpr>(HirExpr{
        .type = a_.mod_.types.str_ty(),
        .span = call.args[0]->span,
        .kind = HirStringLit{.value = *feat},
    }));
    return std::make_unique<HirExpr>(HirExpr{
        .type = a_.mod_.types.bool_ty(),
        .span = span,
        .kind = std::move(hc),
    });
  }
  if ((id.name == "panic" || id.name == "assert" || id.name == "check") &&
      a_.lookup_local(id.name) == nullptr)
    return lower_stop_call(id.name, call, span);
  if (id.name == "derive_to_json" && call.args.size() == 2)
    return lower_derive_to_json(call, span);
  return nullptr;
}

std::unique_ptr<HirExpr> Builtins::lower_stop_call(std::string_view name, const ast::CallExpr& call,
                                                   source::SourceSpan span) {
  const bool is_panic = name == "panic";
  if (name == "check" && !a_.test_files_.contains(span.start.file)) {
    a_.diag_.report(Code::S0045, "'check' is only for files named '*_test.sl'", span,
                    "'assert' stops the program, also outside of tests");
    return a_.error_expr(span);
  }
  CallSite site{.args = call.args, .span = span};
  if (is_panic
          ? !bind_builtin_arguments(site, {"message"}, {}, name, a_.derived_code_, a_.diag_)
          : !bind_builtin_arguments(site, {"condition"}, {"msg"}, name, a_.derived_code_, a_.diag_))
    return a_.error_expr(span);
  HirCall hc;
  hc.callee_name = support::format("__slang_{}", name);
  hc.returns_nothing = !is_panic;
  for (const ast::Expr* arg : site.args) {
    if (arg == nullptr)
      continue;
    const TypeId want =
        is_panic || !hc.args.empty() ? a_.mod_.types.str_ty() : a_.mod_.types.bool_ty();
    auto value = a_.lower_expr(arg, want);
    if (want == a_.mod_.types.str_ty())
      value = a_.lend_string(std::move(value)); // A message is only printed.
    if (!a_.is_type_compatible(value->type, want)) {
      a_.diag_.report(Code::S0010,
                      support::format("this argument of '{}' must be '{}', not '{}'", name,
                                      a_.mod_.types.to_string(want),
                                      a_.mod_.types.to_string(value->type)),
                      value->span);
      return a_.error_expr(span);
    }
    hc.args.push_back(std::move(value));
  }
  return std::make_unique<HirExpr>(HirExpr{
      .type = is_panic ? a_.mod_.types.never_ty() : a_.mod_.types.void_ty(),
      .span = span,
      .kind = std::move(hc),
  });
}

std::unique_ptr<HirExpr> Builtins::lower_static_builtin_call(const ast::IdentExpr& id,
                                                             std::string_view method,
                                                             const ast::CallExpr& call,
                                                             source::SourceSpan span) {
  const std::string ename = a_.resolve_local_or_qualified(id.name);
  if (ename == "str" && method == "from_utf8")
    return Calls(a_).build_direct_call(
        "std.core.text_of", nullptr,
        CallSite{.args = call.args, .options = call.options, .span = span});
  if (ename == "Task" && (method == "all" || method == "race"))
    return lower_task_group_call(method, call, span);
  if (ename == "bigrat" && method == "from_i64" && call.args.size() == 2) {
    HirCall hc;
    hc.callee_name = "slang_rt_bigrat_from_i64";
    hc.args.push_back(a_.lower_expr(call.args[0], a_.mod_.types.i64_ty()));
    hc.args.push_back(a_.lower_expr(call.args[1], a_.mod_.types.i64_ty()));
    return std::make_unique<HirExpr>(HirExpr{
        .type = a_.mod_.types.bigrat_ty(),
        .span = span,
        .kind = std::move(hc),
    });
  }
  if (ename == "bigfloat" &&
      (method == "from_i64" || method == "from_f64" || method == "from_bigint") &&
      call.args.size() == 2) {
    HirCall hc;
    hc.callee_name = support::format("slang_rt_bigfloat_{}", method);
    TypeId arg0_ty = a_.mod_.types.i64_ty();
    if (method == "from_f64")
      arg0_ty = a_.mod_.types.f64_ty();
    else if (method == "from_bigint")
      arg0_ty = a_.mod_.types.bigint_ty();
    hc.args.push_back(a_.lower_expr(call.args[0], arg0_ty));
    hc.args.push_back(a_.lower_expr(call.args[1], a_.mod_.types.i64_ty()));
    return std::make_unique<HirExpr>(HirExpr{
        .type = a_.mod_.types.bigfloat_ty(),
        .span = span,
        .kind = std::move(hc),
    });
  }
  return nullptr;
}

std::unique_ptr<HirExpr> Builtins::lower_derive_to_json(const ast::CallExpr& call,
                                                        source::SourceSpan span) {
  const TypeId type = a_.lower_expr(call.args[1], kInvalidTypeId)->type;
  TypeId pointee = type;
  while (const auto* ptr = std::get_if<PointerType>(&a_.mod_.types.get(pointee).kind))
    pointee = ptr->pointee;

  // Errors were reported where they came from, and an unknown type is derived in each instance.
  if (pointee == a_.mod_.types.error_ty() || Bounds(a_).mentions_param(pointee))
    return a_.error_expr(span);
  const JsonDeriveQueries queries{
      .generic_base = [this](TypeId id) -> std::string_view {
        const auto it = a_.generic_origins_.find(id);
        return it == a_.generic_origins_.end() ? std::string_view{}
                                               : std::string_view(it->second.base);
      },
      .first_arg = [this](TypeId id) { return a_.generic_origins_.at(id).args.front(); },
      .has_to_json =
          [this](std::string_view name) {
            return a_.fn_sigs_.contains(support::format("{}.to_json", name));
          },
  };
  const auto derived =
      derive_json(a_.derived_code_, a_.mod_, queries, call.args[0], call.args[1], type, span);
  if (derived.code == nullptr) {
    a_.diag_.report(
        Code::S0031,
        support::format("type '{}' cannot be written as JSON", a_.mod_.types.to_string(type)),
        a_.requested_at_.value_or(span),
        "give it a method 'fun to_json![W: io.Writer](self: *Self, w: *mut json.JsonWriter![W]) -> "
        "Result![(), io.IoError]'");
    return a_.error_expr(span);
  }
  auto env = *a_.cur_type_env_;
  for (const auto& [name, id] : derived.type_names)
    env[name] = id;
  const auto* saved = std::exchange(a_.cur_type_env_, &env);
  auto out = a_.lower_expr(derived.code, kInvalidTypeId);
  a_.cur_type_env_ = saved;
  return out;
}

} // namespace slang::sema
