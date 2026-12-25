/// @file
/// @brief Arguments that a call leaves out.

#include "bounds.hpp"
#include "builtins.hpp"
#include "calls.hpp"
#include "constants.hpp"
#include "generics.hpp"
#include "module_analyzer.hpp"
#include "outside_methods.hpp"
#include "syntax_queries.hpp"
#include "zero_needs.hpp"

#include "slang/ast/declarations.hpp"
#include "slang/ast/expressions.hpp"
#include "slang/ast/statements.hpp"
#include "slang/diag/codes.hpp"
#include "slang/hir/drop_info.hpp"
#include "slang/hir/expressions.hpp"
#include "slang/support/format.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <map>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace slang::sema {

using namespace slang::hir;

std::unique_ptr<HirExpr> Calls::lower_default(const FnSig& callee, std::size_t index,
                                              source::SourceSpan call) {
  const ast::Param& param = callee.ast->params[index];
  const TypeId type = callee.param_types[index];
  if (default_reads_params(*callee.ast, index)) {
    if (const auto args = a_.method_type_envs_.find(callee.name);
        args != a_.method_type_envs_.end()) {
      const ZeroUser used{.function = callee.ast, .default_of = index};
      ZeroNeedCheck needs(a_);
      needs.note_use(used, args->second, call);
      if (!needs.are_met(used, args->second, call))
        return a_.error_expr(call);
    }
    HirCall made;
    made.callee_name = declare_default(callee.name, index);
    const FnSig& computes = a_.fn_sigs_.at(made.callee_name);
    for (std::size_t i = 0; i < index; ++i) {
      made.args.push_back(std::make_unique<HirExpr>(HirExpr{
          .type = computes.param_types[i],
          .span = param.default_value->span,
          .kind = HirArgumentRef{.index = static_cast<std::uint32_t>(i),
                                 .is_lent = computes.lent_params[i]},
      }));
    }
    a_.call_edges_[a_.cur_fn_->name].insert(made.callee_name);
    return std::make_unique<HirExpr>(
        HirExpr{.type = type, .span = param.default_value->span, .kind = std::move(made)});
  }
  const ScopedModulePrefix in_module(a_.cur_module_prefix_, callee.module_prefix);
  static const std::map<std::string, TypeId> kNoParams;
  const auto env = a_.method_type_envs_.find(callee.name);
  const auto* outer_env = std::exchange(
      a_.cur_type_env_, env != a_.method_type_envs_.end() ? &env->second : &kNoParams);
  auto outer_owner = std::exchange(a_.cur_owner_struct_, callee.owner_struct);
  auto outer_scopes = std::exchange(a_.scopes_, {});
  const bool outer_unsafe =
      std::exchange(a_.cur_unsafe_, std::ranges::any_of(callee.ast->attrs, [](const auto& attr) {
                      return attr.name == "unsafe";
                    }));
  // The outermost call is the one that the program wrote.
  const auto outer_use = a_.default_used_at_;
  a_.default_used_at_ = outer_use.value_or(call);
  auto lowered = a_.lower_expr(param.default_value, type);
  a_.default_used_at_ = outer_use;
  a_.cur_unsafe_ = outer_unsafe;
  a_.scopes_ = std::move(outer_scopes);
  a_.cur_owner_struct_ = std::move(outer_owner);
  a_.cur_type_env_ = outer_env;
  return lowered;
}

std::string Calls::declare_default(const std::string& function, std::size_t index) {
  const FnSig& whole = a_.fn_sigs_.at(function); // std::map: stable reference
  const ast::Param& param = whole.ast->params[index];
  std::string name = support::format("{}$default${}", function, param.name);
  if (a_.fn_sigs_.contains(name))
    return name;

  FnSig sig{
      .name = name,
      .owner_struct = whole.owner_struct,
      .module_prefix = whole.module_prefix,
      .ret_type = whole.param_types[index],
      .later_params = whole.ast->params.subspan(index),
  };
  for (std::size_t i = 0; i < index; ++i) {
    // Read-only, whatever the function itself may do with it.
    const TypeId type = whole.param_types[i];
    const auto kind = a_.mod_.types.get(type).kind;
    const auto* pointer = std::get_if<PointerType>(&kind);
    const auto* slice = std::get_if<SliceType>(&kind);
    const bool is_copied =
        pointer != nullptr || slice != nullptr || std::holds_alternative<StrType>(kind);
    sig.lent_params.push_back(!is_copied);
    sig.param_types.push_back(
        pointer != nullptr
            ? a_.mod_.types.intern_pointer(pointer->pointee, false, pointer->is_region_fat)
        : slice != nullptr ? a_.mod_.types.intern_slice(slice->elem, false)
        : is_copied        ? type
                           : a_.mod_.types.intern_pointer(type, false));
  }
  if (type_holds_reference(a_.mod_, sig.ret_type) && sig.ret_type != a_.mod_.types.error_ty())
    a_.report_once(Code::S0041,
                   support::format("the default of '{}' is computed from another "
                                   "parameter, so it cannot be a '{}', which "
                                   "may hold a reference to it",
                                   param.name, a_.mod_.types.to_string(sig.ret_type)),
                   param.default_value->span,
                   "use a type that owns its value, or compute it in the body");

  const auto* result = a_.derived_code_.make<ast::Stmt>(ast::Stmt{
      .span = param.default_value->span, .kind = ast::ReturnStmt{.value = param.default_value}});
  ast::FunDecl decl = *whole.ast;
  decl.name = a_.derived_code_.intern(name);
  decl.is_pub = false;
  decl.generics = {};
  decl.params = whole.ast->params.first(index);
  decl.ret_type = param.type;
  decl.span = param.span;
  decl.body = a_.derived_code_.make<ast::BlockStmt>(
      ast::BlockStmt{.label = {},
                     .stmts = a_.derived_code_.alloc_span(std::vector{result}),
                     .span = param.default_value->span});
  std::vector<ast::Attribute> attrs;
  std::ranges::copy_if(whole.ast->attrs, std::back_inserter(attrs),
                       [](const auto& a) { return a.name == "unsafe"; });
  decl.attrs = a_.derived_code_.alloc_span(attrs);
  sig.ast = a_.derived_code_.make<ast::FunDecl>(decl);

  const auto env = a_.method_type_envs_.find(function);
  auto types = env != a_.method_type_envs_.end() ? env->second : std::map<std::string, TypeId>{};
  a_.method_type_envs_[name] = types;
  a_.pending_mono_funs_.push_back(PendingMonoFun{
      .canonical_name = name,
      .ast = sig.ast,
      .owner_struct = sig.owner_struct,
      .type_env = std::move(types),
      .requested_at = a_.requested_at_,
  });
  a_.fn_sigs_[name] = std::move(sig);
  return name;
}

} // namespace slang::sema
