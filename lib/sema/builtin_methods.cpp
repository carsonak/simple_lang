/// @file
/// @brief Methods that the compiler knows: of regions, tasks, and strings.

#include "arguments.hpp"
#include "bounds.hpp"
#include "builtins.hpp"
#include "calls.hpp"
#include "channels.hpp"
#include "constants.hpp"
#include "generics.hpp"
#include "module_analyzer.hpp"
#include "operator_methods.hpp"
#include "place.hpp"

#include "slang/ast/expressions.hpp"
#include "slang/diag/codes.hpp"
#include "slang/hir/expressions.hpp"
#include "slang/support/format.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <memory>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>

namespace slang::sema {

using namespace slang::hir;

std::unique_ptr<HirExpr> Builtins::lower_split(std::unique_ptr<HirExpr> slice,
                                               const ast::CallExpr& call, source::SourceSpan span) {
  if (call.args.size() != 1) {
    a_.report_once(Code::S0016, "'split_at' takes one number, the length of the first part", span);
    return a_.error_expr(span);
  }
  // `v[..]` of a container that may change gives two parts that may change, as for an array.
  if (auto* range = std::get_if<HirCall>(&slice->kind);
      range != nullptr && !OperatorMethods::reading_operator(*range).empty()) {
    const auto* lent = std::get_if<HirAddrOf>(&range->args[0]->kind);
    if (lent != nullptr &&
        find_read_only(a_.mod_.types, *a_.cur_fn_, lent->target.get()).writable())
      OperatorMethods(a_).make_writable(*slice);
  }
  const TypeId part = slice->type;
  HirCall split;
  split.callee_name = "$slang_split_at";
  split.args.push_back(std::move(slice));
  split.args.push_back(a_.lower_expr(call.args[0], a_.mod_.types.usize_ty()));
  return std::make_unique<HirExpr>(HirExpr{
      .type = a_.mod_.types.intern_tuple({part, part}),
      .span = span,
      .kind = std::move(split),
  });
}

std::unique_ptr<HirExpr> Builtins::lower_builtin_method(std::unique_ptr<HirExpr>& recv,
                                                        TypeId recv_ty, std::string_view method,
                                                        const ast::CallExpr& call,
                                                        source::SourceSpan span) {
  if (recv_ty == a_.mod_.types.region_ty() && method == "alloc" && call.args.size() == 1)
    return lower_region_alloc(std::move(recv), call.args[0], span);
  const auto value_of = [this](std::unique_ptr<HirExpr> e) {
    const bool is_pointer = std::holds_alternative<PointerType>(a_.mod_.types.get(e->type).kind);
    return is_pointer ? a_.deref(std::move(e)) : std::move(e);
  };
  // Built-in `.len()` on slice / array / str
  if (method == "len" && call.args.empty() &&
      (std::holds_alternative<SliceType>(a_.mod_.types.get(recv_ty).kind) ||
       std::holds_alternative<ArrayType>(a_.mod_.types.get(recv_ty).kind) ||
       std::holds_alternative<StrType>(a_.mod_.types.get(recv_ty).kind))) {
    HirCall hc;
    hc.callee_name = "$slang_slice_len";
    hc.args.push_back(value_of(std::move(recv)));
    return std::make_unique<HirExpr>(HirExpr{
        .type = a_.mod_.types.usize_ty(),
        .span = span,
        .kind = std::move(hc),
    });
  }
  if (method == "split_at" && std::holds_alternative<SliceType>(a_.mod_.types.get(recv_ty).kind))
    return lower_split(value_of(std::move(recv)), call, span);
  // Cutting text without stopping the program: `get`, `is_char_boundary` and `char_start` of `str`
  // are functions of `std.core`.
  if (std::holds_alternative<StrType>(a_.mod_.types.get(recv_ty).kind)) {
    static constexpr std::array<std::pair<std::string_view, std::string_view>, 3> kTextMethods{
        {{"get", "std.core.text_get"},
         {"is_char_boundary", "std.core.text_is_boundary"},
         {"char_start", "std.core.text_char_start"}}};
    for (const auto& [name, target] : kTextMethods) {
      if (method != name)
        continue;
      const std::size_t wanted = name == "get" ? 2 : 1;
      const auto sig = a_.fn_sigs_.find(std::string(target));
      if (call.args.size() != wanted || sig == a_.fn_sigs_.end()) {
        a_.report_once(Code::S0016,
                       support::format("'{}' takes {} number(s) of bytes", name, wanted), span);
        return a_.error_expr(span);
      }
      HirCall hc;
      hc.callee_name = std::string(target);
      hc.args.push_back(value_of(std::move(recv)));
      for (const ast::Expr* arg : call.args)
        hc.args.push_back(a_.lower_expr(arg, a_.mod_.types.usize_ty()));
      return std::make_unique<HirExpr>(HirExpr{
          .type = sig->second.ret_type,
          .span = span,
          .kind = std::move(hc),
      });
    }
  }
  // `num()` and `den()` of a `bigrat`, `bit_len()` of a `bigint`.
  {
    const auto& rk = a_.mod_.types.get(recv_ty).kind;
    const bool rat = std::holds_alternative<BigRatType>(rk) && (method == "num" || method == "den");
    const bool bits = std::holds_alternative<BigIntType>(rk) && method == "bit_len";
    if ((rat || bits) && call.args.empty()) {
      HirCall hc;
      hc.callee_name =
          bits ? "slang_rt_bigint_bit_len" : support::format("slang_rt_bigrat_{}", method);
      hc.args.push_back(value_of(std::move(recv)));
      return std::make_unique<HirExpr>(HirExpr{
          .type = bits ? a_.mod_.types.usize_ty() : a_.mod_.types.bigint_ty(),
          .span = span,
          .kind = std::move(hc),
      });
    }
  }
  // `sqrt`, `exp`, and the logarithms of a `bigfloat`. Only `log` takes a second number, the base.
  if (std::string name = support::format("slang_rt_bigfloat_{}", method);
      std::holds_alternative<BigFloatType>(a_.mod_.types.get(recv_ty).kind) &&
      hir::is_bigfloat_method(name)) {
    if (const std::size_t wanted = method == "log" ? 1 : 0; call.args.size() != wanted) {
      a_.report_once(
          Code::S0016,
          support::format("'{}' expects {} argument(s), got {}", method, wanted, call.args.size()),
          span, wanted == 1 ? "give the base: 'x.log(base)'" : "");
      return a_.error_expr(span);
    }
    HirCall hc;
    hc.callee_name = std::move(name);
    hc.args.push_back(value_of(std::move(recv)));
    for (const ast::Expr* arg : call.args) {
      auto base = a_.lower_expr(arg, a_.mod_.types.bigfloat_ty());
      if (!a_.is_type_compatible(base->type, a_.mod_.types.bigfloat_ty())) {
        a_.report_once(Code::S0010,
                       support::format("the base of a logarithm must be a 'bigfloat', not '{}'",
                                       a_.mod_.types.to_string(base->type)),
                       base->span, "convert it: 'x as bigfloat'");
        return a_.error_expr(span);
      }
      hc.args.push_back(std::move(base));
    }
    return std::make_unique<HirExpr>(HirExpr{
        .type = a_.mod_.types.bigfloat_ty(),
        .span = span,
        .kind = std::move(hc),
    });
  }
  if (std::holds_alternative<ChanType>(a_.mod_.types.get(recv_ty).kind) && method != "dup")
    return Channels(a_).lower_method(value_of(std::move(recv)), method, call, span);
  if (std::holds_alternative<TaskType>(a_.mod_.types.get(recv_ty).kind))
    return lower_task_method(value_of(std::move(recv)), method, call, span);
  return nullptr;
}

std::unique_ptr<HirExpr> Builtins::lower_task_group_call(std::string_view method,
                                                         const ast::CallExpr& call,
                                                         source::SourceSpan span) {
  const std::string in_std =
      method == "all" ? "std.collections.all_tasks" : "std.collections.first_of_tasks";
  if (!a_.fn_sigs_.contains(in_std)) {
    a_.report_once(Code::S0030, support::format("'Task.{}' needs a 'Vec' of tasks", method), span,
                   "import std.collections");
    return a_.error_expr(span);
  }
  return Calls(a_).build_direct_call(
      in_std, nullptr, CallSite{.args = call.args, .options = call.options, .span = span});
}

std::unique_ptr<HirExpr> Builtins::lower_task_method(std::unique_ptr<HirExpr> task,
                                                     std::string_view method,
                                                     const ast::CallExpr& call,
                                                     source::SourceSpan span) {
  if (method == "wait_timeout") {
    const std::string in_std = "std.time.wait_timeout";
    if (!a_.fn_sigs_.contains(in_std)) {
      a_.report_once(Code::S0030, "'wait_timeout' needs a length of time", span,
                     "import std.time, and give it for example time.seconds(1)");
      return a_.error_expr(span);
    }
    const TypeId result = std::get<TaskType>(a_.mod_.types.get(task->type).kind).result;
    const std::string target = Generics(a_).instantiate_generic_fun(in_std, {result}, span);
    if (target.empty())
      return a_.error_expr(span);
    // The task is an ordinary first parameter there, not a `self`, and is moved.
    if (auto* const name = std::get_if<HirLocalRef>(&task->kind)) {
      a_.local_states_[name->local_id].moved = true;
      name->is_move = true;
    }
    CallSite site{.args = call.args, .span = span};
    if (!bind_arguments(site, a_.fn_sigs_.at(target).ast->params.subspan(1), false, method,
                        a_.derived_code_, a_.diag_))
      return a_.error_expr(span);
    return Calls(a_).build_direct_call(target, std::move(task), std::move(site));
  }
  // Only for the function above, which says what a time limit is.
  const bool is_timed = method == "is_done_within" && a_.cur_module_prefix_.starts_with("std.");
  static constexpr std::array<std::string_view, 3> kMethods{"is_done", "cancel", "detach"};
  if (!is_timed && (std::ranges::find(kMethods, method) == kMethods.end() || !call.args.empty())) {
    a_.report_once(Code::S0030, support::format("a task has no method '{}'", method), span,
                   method == "wait" ? "write 'wait task'"
                                    : "it has is_done(), cancel(), detach(), and "
                                      "wait_timeout(time)");
    return a_.error_expr(span);
  }
  if (method == "cancel" || is_timed)
    a_.cur_fn_->is_suspending = true;
  HirCall hc;
  hc.callee_name =
      is_timed ? "slang_rt_task_done_within" : support::format("slang_rt_task_{}", method);
  hc.args.push_back(std::move(task));
  if (is_timed)
    hc.args.push_back(a_.lower_expr(call.args[0], a_.mod_.types.i64_ty()));
  return std::make_unique<HirExpr>(HirExpr{
      .type = method == "is_done" || is_timed ? a_.mod_.types.bool_ty() : a_.mod_.types.void_ty(),
      .span = span,
      .kind = std::move(hc),
  });
}

std::unique_ptr<HirExpr> Builtins::view_string(std::unique_ptr<HirExpr> target, bool as_bytes,
                                               source::SourceSpan span) {
  if (const auto* pt = std::get_if<PointerType>(&a_.mod_.types.get(target->type).kind)) {
    const TypeId pointee = pt->pointee;
    const auto at = target->span;
    target = std::make_unique<HirExpr>(HirExpr{
        .type = pointee,
        .span = at,
        .kind = HirDeref{.target = std::move(target)},
    });
  }
  auto view = a_.lend_string(std::move(target));
  if (!as_bytes)
    return view;
  HirCall hc;
  hc.callee_name = "$slang_str_as_bytes";
  hc.args.push_back(std::move(view));
  return std::make_unique<HirExpr>(HirExpr{
      .type = a_.mod_.types.intern_slice(a_.mod_.types.intern_unsigned(8)),
      .span = span,
      .kind = std::move(hc),
  });
}

std::unique_ptr<HirExpr> Builtins::lower_region_alloc(std::unique_ptr<HirExpr> recv,
                                                      const ast::Expr* arg,
                                                      source::SourceSpan span) {
  if (!std::holds_alternative<PointerType>(a_.mod_.types.get(recv->type).kind)) {
    a_.report_once(Code::S0039,
                   "a stored Region must be activated before it can take "
                   "allocations",
                   span, "write 'region r(from: pool.&mut) { ... }'");
    return a_.error_expr(span);
  }
  auto value = a_.lower_expr(arg, kInvalidTypeId);
  const TypeId type = value->type;
  std::set<TypeId> seen;
  if (a_.drop_sees_reference(type, seen))
    a_.report_once(Code::S0044,
                   support::format("'{}' has a destructor and holds "
                                   "references, so it cannot be kept in a "
                                   "region",
                                   a_.mod_.types.to_string(type)),
                   span,
                   "a destructor could reach a value the region already "
                   "destroyed");
  HirCall hc;
  hc.callee_name = "$slang_region_alloc";
  hc.args.push_back(std::move(recv));
  hc.args.push_back(std::move(value));
  return std::make_unique<HirExpr>(HirExpr{
      .type = a_.mod_.types.intern_pointer(type, false),
      .span = span,
      .kind = std::move(hc),
  });
}

} // namespace slang::sema
