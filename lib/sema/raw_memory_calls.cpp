/// @file
/// @brief Functions that work on raw memory, as only `std` uses them.

#include "bounds.hpp"
#include "builtins.hpp"
#include "calls.hpp"
#include "constants.hpp"
#include "generics.hpp"
#include "module_analyzer.hpp"

#include "slang/ast/expressions.hpp"
#include "slang/diag/codes.hpp"
#include "slang/hir/drop_info.hpp"
#include "slang/hir/expressions.hpp"
#include "slang/support/format.hpp"

#include <algorithm>
#include <array>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>

namespace slang::sema {

using namespace slang::hir;

std::unique_ptr<HirExpr> Builtins::lower_raw_memory_call(const ast::IdentExpr& id,
                                                         const ast::CallExpr& call,
                                                         source::SourceSpan span) {
  static constexpr std::array<std::string_view, 11> kRawMemory{
      "ptr_offset",        "ptr_read",     "ptr_write",   "drop_in_place",
      "slice_from_raw",    "str_from_raw", "slice_ptr",   "str_ptr",
      "relocate_in_place", "forget",       "fmt_in_place"};
  if (std::ranges::find(kRawMemory, id.name) == kRawMemory.end())
    return nullptr;
  if (!a_.require_unsafe(support::format("'{}'", id.name), span))
    return a_.error_expr(span);
  const auto address = [&](const ast::Expr* arg) {
    const TypeId want = a_.mod_.types.raw_ptr_ty();
    auto value = a_.lower_expr(arg, want);
    if (value->type == want || value->type == a_.mod_.types.error_ty())
      return value;
    a_.report_once(Code::S0010,
                   support::format("'{}' takes a 'RawPtr', not '{}'", id.name,
                                   a_.mod_.types.to_string(value->type)),
                   value->span, "convert it with 'as RawPtr'");
    return a_.error_expr(value->span);
  };
  if (id.name == "ptr_offset" && call.args.size() == 2) {
    auto p = address(call.args[0]);
    auto off = a_.lower_expr(call.args[1], a_.mod_.types.usize_ty());
    HirCall hc;
    hc.callee_name = "$slang_ptr_offset";
    hc.args.push_back(std::move(p));
    hc.args.push_back(std::move(off));
    return std::make_unique<HirExpr>(HirExpr{
        .type = a_.mod_.types.raw_ptr_ty(),
        .span = span,
        .kind = std::move(hc),
    });
  }
  if (id.name == "ptr_read" && id.generic_args.size() == 1 && call.args.size() == 1) {
    const TypeId target_ty =
        a_.resolve_type(id.generic_args[0], *a_.cur_type_env_, a_.cur_owner_struct_);
    HirCall hc;
    hc.callee_name = "$slang_ptr_read";
    hc.args.push_back(address(call.args[0]));
    return std::make_unique<HirExpr>(HirExpr{
        .type = target_ty,
        .span = span,
        .kind = std::move(hc),
    });
  }
  if (id.name == "ptr_write" && id.generic_args.size() == 1 && call.args.size() == 2) {
    const TypeId target_ty =
        a_.resolve_type(id.generic_args[0], *a_.cur_type_env_, a_.cur_owner_struct_);
    HirCall hc;
    hc.callee_name = "$slang_ptr_write";
    hc.args.push_back(address(call.args[0]));
    hc.args.push_back(a_.lower_expr(call.args[1], target_ty));
    return std::make_unique<HirExpr>(HirExpr{
        .type = a_.mod_.types.void_ty(),
        .span = span,
        .kind = std::move(hc),
    });
  }
  if (id.name == "drop_in_place" && id.generic_args.size() == 1 && call.args.size() == 1) {
    HirCall hc;
    hc.callee_name = "$slang_drop_in_place";
    hc.args.push_back(address(call.args[0]));
    hc.type_arg = a_.resolve_type(id.generic_args[0], *a_.cur_type_env_, a_.cur_owner_struct_);
    return std::make_unique<HirExpr>(HirExpr{
        .type = a_.mod_.types.void_ty(),
        .span = span,
        .kind = std::move(hc),
    });
  }
  if (id.name == "fmt_in_place" && id.generic_args.size() == 1 && call.args.size() == 2) {
    HirCall hc;
    hc.callee_name = "$slang_fmt_in_place";
    for (const ast::Expr* a : call.args)
      hc.args.push_back(address(a));
    hc.type_arg = a_.resolve_type(id.generic_args[0], *a_.cur_type_env_, a_.cur_owner_struct_);
    return std::make_unique<HirExpr>(HirExpr{
        .type = a_.mod_.types.void_ty(),
        .span = span,
        .kind = std::move(hc),
    });
  }
  if (id.name == "forget" && call.args.size() == 1) {
    HirCall hc;
    hc.callee_name = "$slang_forget";
    hc.args.push_back(a_.lower_expr(call.args[0], kInvalidTypeId));
    hc.returns_nothing = true;
    return std::make_unique<HirExpr>(HirExpr{
        .type = a_.mod_.types.void_ty(),
        .span = span,
        .kind = std::move(hc),
    });
  }
  if (id.name == "relocate_in_place" && id.generic_args.size() == 1 && call.args.size() == 3) {
    HirCall hc;
    hc.callee_name = "$slang_relocate_in_place";
    for (const ast::Expr* a : call.args)
      hc.args.push_back(address(a));
    hc.type_arg = a_.resolve_type(id.generic_args[0], *a_.cur_type_env_, a_.cur_owner_struct_);
    return std::make_unique<HirExpr>(HirExpr{
        .type = a_.mod_.types.void_ty(),
        .span = span,
        .kind = std::move(hc),
    });
  }
  if (id.name == "slice_from_raw" && id.generic_args.size() == 1 && call.args.size() == 2) {
    const TypeId elem_ty =
        a_.resolve_type(id.generic_args[0], *a_.cur_type_env_, a_.cur_owner_struct_);
    HirCall hc;
    hc.callee_name = "$slang_slice_from_raw";
    hc.args.push_back(address(call.args[0]));
    hc.args.push_back(a_.lower_expr(call.args[1], a_.mod_.types.usize_ty()));
    return std::make_unique<HirExpr>(HirExpr{
        .type = a_.mod_.types.intern_slice(elem_ty, true),
        .span = span,
        .kind = std::move(hc),
    });
  }
  if (id.name == "str_from_raw" && call.args.size() == 2) {
    HirCall hc;
    hc.callee_name = "$slang_slice_from_raw";
    hc.args.push_back(address(call.args[0]));
    hc.args.push_back(a_.lower_expr(call.args[1], a_.mod_.types.usize_ty()));
    return std::make_unique<HirExpr>(HirExpr{
        .type = a_.mod_.types.str_ty(),
        .span = span,
        .kind = std::move(hc),
    });
  }
  if ((id.name == "slice_ptr" || id.name == "str_ptr") && call.args.size() == 1) {
    auto s =
        a_.lower_expr(call.args[0], id.name == "str_ptr" ? a_.mod_.types.str_ty() : kInvalidTypeId);
    HirCall hc;
    hc.callee_name = "$slang_slice_ptr";
    hc.args.push_back(std::move(s));
    return std::make_unique<HirExpr>(HirExpr{
        .type = a_.mod_.types.raw_ptr_ty(),
        .span = span,
        .kind = std::move(hc),
    });
  }
  return nullptr;
}

std::unique_ptr<HirExpr> Builtins::lower_drop_call(const ast::CallExpr& call,
                                                   source::SourceSpan span) {
  auto arg = a_.lower_expr(call.args[0], kInvalidTypeId);
  if (arg->type != a_.mod_.types.error_ty() && !a_.is_type_param(arg->type) &&
      !type_needs_drop(a_.mod_, arg->type)) {
    a_.diag_.report(
        Code::S0015,
        support::format("cannot call drop() on trivial type '{}' (does not implement Drop)",
                        a_.mod_.types.to_string(arg->type)),
        span);
  }
  HirCall hc;
  hc.callee_name = "$slang_drop";
  hc.args.push_back(std::move(arg));
  return std::make_unique<HirExpr>(HirExpr{
      .type = a_.mod_.types.void_ty(),
      .span = span,
      .kind = std::move(hc),
  });
}

} // namespace slang::sema
