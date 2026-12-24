/// @file
/// @brief Closures: what they capture, and the function made for them.

#include "bounds.hpp"
#include "builtins.hpp"
#include "calls.hpp"
#include "constants.hpp"
#include "literals.hpp"
#include "module_analyzer.hpp"
#include "patterns.hpp"

#include "slang/ast/expressions.hpp"
#include "slang/diag/codes.hpp"
#include "slang/hir/expressions.hpp"
#include "slang/hir/items.hpp"
#include "slang/support/format.hpp"

#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace slang::sema {

using namespace slang::hir;

std::unique_ptr<HirExpr> ModuleAnalyzer::lower_closure(const ast::ClosureExpr& cl,
                                                       source::SourceSpan span) {
  HirClosure hc;
  hc.lifted_fn_name = support::format("{}{}closure_{}", cur_fn_->name, kInstanceMark,
                                      closure_counts_[cur_fn_->name]++);
  std::vector<std::string> cap_names;
  for (const auto& cap : cl.captures) {
    if (lookup_local(cap.name) == nullptr) {
      diag_.report(Code::S0006,
                   support::format("closure captures unresolved identifier '{}'", cap.name),
                   cap.span);
      continue;
    }
    hc.captures.push_back(lower_expr(cap.value, kInvalidTypeId));
    cap_names.emplace_back(cap.name);
  }
  FunctionType ft;
  for (const auto& p : cl.params)
    ft.params.push_back(resolve_type(p.type, *cur_type_env_, cur_owner_struct_));
  ft.ret = cl.ret_type != nullptr ? resolve_type(cl.ret_type, *cur_type_env_, cur_owner_struct_)
                                  : mod_.types.void_ty();

  // Lift closure body into a real HirFunction taking `(__env: *u8, params...)`.
  HirFunction lifted;
  lifted.name = hc.lifted_fn_name;
  lifted.ret_type = ft.ret;
  lifted.span = span;
  lifted.is_closure_lifted = true;
  // Callers of a function value pass the region unconditionally.
  lifted.allocates = true;

  HirFunction* saved_fn = cur_fn_;
  auto saved_scopes = std::move(scopes_);
  auto saved_locals = std::move(local_states_);
  const std::size_t saved_reg_depth = cur_region_depth_;
  const bool saved_declares_return = cur_declares_return_;
  // Its parameters are not those of the function around it.
  const ast::FunDecl* saved_decl = std::exchange(cur_decl_, nullptr);

  auto saved_active_regions = std::exchange(active_regions_, {});
  cur_fn_ = &lifted;
  cur_declares_return_ = cl.ret_type != nullptr;
  scopes_.clear();
  local_states_.clear();
  cur_region_depth_ = 0;

  push_scope({}, false, false, std::nullopt);
  const LocalId env_lid = declare_local("__env", mod_.types.raw_ptr_ty(), true, true, span,
                                        std::nullopt, std::nullopt, std::nullopt);
  lifted.params.push_back(env_lid);

  for (std::size_t i = 0; i < cl.params.size(); ++i) {
    const LocalId plid = declare_local(cl.params[i].name, ft.params[i], true, true,
                                       cl.params[i].span, std::nullopt, std::nullopt, std::nullopt);
    lifted.params.push_back(plid);
  }

  for (std::size_t i = 0; i < cap_names.size(); ++i) {
    // All copies of the closure share what it captured, and other coroutines may hold one, so its
    // body cannot change it.
    const LocalId clid =
        declare_local(cap_names[i], hc.captures[i]->type, true, false, hc.captures[i]->span,
                      std::nullopt, std::nullopt, std::nullopt);
    // A capture may only keep a value alive, and has to repeat the name of the variable it takes:
    // it is never reported as unused.
    local_states_[clid].used = true;
    lifted.capture_unpack_locals.push_back(clid);
  }

  lifted.body = lower_block(cl.body, {}, false, false, std::nullopt, nullptr);
  pop_scope();

  cur_fn_ = saved_fn;
  scopes_ = std::move(saved_scopes);
  local_states_ = std::move(saved_locals);
  cur_region_depth_ = saved_reg_depth;
  active_regions_ = std::move(saved_active_regions);
  cur_declares_return_ = saved_declares_return;
  cur_decl_ = saved_decl;

  lifted.module = cur_module_prefix_;
  mod_.functions.push_back(std::move(lifted));

  return std::make_unique<HirExpr>(HirExpr{
      .type = mod_.types.intern_function(std::move(ft)),
      .span = span,
      .kind = std::move(hc),
  });
}

} // namespace slang::sema
