/// @file
/// @brief Expressions that hold blocks: `if`, blocks, and regions.

#include "bounds.hpp"
#include "builtins.hpp"
#include "calls.hpp"
#include "constants.hpp"
#include "interface_values.hpp"
#include "literals.hpp"
#include "module_analyzer.hpp"
#include "patterns.hpp"
#include "syntax_queries.hpp"

#include "slang/ast/expressions.hpp"
#include "slang/diag/codes.hpp"
#include "slang/hir/expressions.hpp"
#include "slang/hir/items.hpp"
#include "slang/support/format.hpp"
#include "slang/support/target_features.hpp"

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

namespace slang::sema {

using namespace slang::hir;

std::unique_ptr<HirExpr> ModuleAnalyzer::lower_if_expr(const ast::IfExpr& e, TypeId expected,
                                                       source::SourceSpan span) {
  bool has_pat_branch = false;
  for (const auto& br : e.branches) {
    if (br.is_pattern_branch) {
      has_pat_branch = true;
      break;
    }
  }
  if (has_pat_branch) {
    YieldInfo yields{.type = expected};
    return Patterns(*this).lower_pattern_if_expr(e, 0, yields, span);
  }

  // `if target_has("...")` dead-branch pruning, mirroring `if T fits I`.
  std::function<std::optional<bool>(const ast::Expr*)> eval_target_cond;
  eval_target_cond = [&](const ast::Expr* cond) -> std::optional<bool> {
    if (cond == nullptr)
      return std::nullopt;
    if (const auto* call = std::get_if<ast::CallExpr>(&cond->kind)) {
      const auto* id = std::get_if<ast::IdentExpr>(&call->callee->kind);
      if (id != nullptr && id->name == "target_has" && lookup_local(id->name) == nullptr &&
          id->generic_args.empty() && call->args.size() == 1) {
        const auto val = Constants(*this).eval_const_expr(call->args[0], mod_.types.str_ty());
        const auto* feat = val ? std::get_if<std::string>(&*val) : nullptr;
        if (feat != nullptr && support::is_known_target_feature(*feat))
          return cur_target_features_.contains(*feat);
      }
      return std::nullopt;
    }
    if (const auto* un = std::get_if<ast::UnaryExpr>(&cond->kind);
        un != nullptr && un->op == ast::UnaryOp::Not) {
      if (auto inner = eval_target_cond(un->operand))
        return !(*inner);
      return std::nullopt;
    }
    if (const auto* bin = std::get_if<ast::BinaryExpr>(&cond->kind);
        bin != nullptr && (bin->op == ast::BinaryOp::And || bin->op == ast::BinaryOp::Or)) {
      const auto lhs = eval_target_cond(bin->lhs);
      if (bin->op == ast::BinaryOp::And && lhs && !*lhs)
        return false;
      if (bin->op == ast::BinaryOp::Or && lhs && *lhs)
        return true;
      const auto rhs = eval_target_cond(bin->rhs);
      if (lhs && rhs)
        return bin->op == ast::BinaryOp::And ? (*lhs && *rhs) : (*lhs || *rhs);
    }
    return std::nullopt;
  };

  HirIf hi;
  hi.label = std::string(e.label);
  YieldInfo yields{.type = expected};
  for (const auto& br : e.branches) {
    if (const auto target_val = eval_target_cond(br.condition)) {
      if (!*target_val) {
        left_out_branch_ = true;
        continue;
      }
      left_out_branch_ = left_out_branch_ || &br != &e.branches.back() || e.else_block != nullptr;
      hi.else_block = lower_block(br.body, e.label, false, false, std::nullopt, &yields);
      break;
    }
    if (is_written_constant(br.condition))
      report_once(Code::W0004, "this condition is always the same", br.condition->span,
                  "remove the test; or give the value a name with "
                  "'const' if it is a switch");

    // `if T fits I`: in generic code, the branch may use the methods of `I`; in an instance, only
    // the branch that applies is made.
    const auto* test = std::get_if<ast::CastExpr>(&br.condition->kind);
    const auto type_test = test != nullptr ? InterfaceValues(*this).type_test(*test) : std::nullopt;
    if (type_test && !is_type_param(type_test->first)) {
      if (!Bounds(*this).check_bound(type_test->first, type_test->second, std::nullopt)) {
        left_out_branch_ = true;
        continue;
      }
      left_out_branch_ = left_out_branch_ || &br != &e.branches.back() || e.else_block != nullptr;
      hi.else_block = lower_block(br.body, e.label, false, false, std::nullopt, &yields);
      break;
    }
    const auto outer_bounds = param_bounds_;
    if (type_test)
      param_bounds_[type_test->first].push_back(type_test->second);
    auto cond = lower_expr(br.condition, mod_.types.bool_ty());
    auto body = lower_block(br.body, e.label, false, false, std::nullopt, &yields);
    param_bounds_ = outer_bounds;
    hi.branches.push_back(HirIfBranch{
        .condition = std::move(cond),
        .body = std::move(body),
    });
  }
  if (hi.else_block != nullptr) {
    // A branch that always applies took the place of what follows.
  } else if (e.else_block != nullptr) {
    hi.else_block = lower_block(e.else_block, e.label, false, false, std::nullopt, &yields);
  }
  if (hi.branches.empty()) {
    // Only `T fits I` tests, decided: what remains is one block.
    auto body = hi.else_block != nullptr ? std::move(hi.else_block) : std::make_unique<HirBlock>();
    body->span = span;
    return std::make_unique<HirExpr>(HirExpr{
        .type = result_type(yields),
        .span = span,
        .kind = HirBlockExpr{.label = std::string(e.label), .body = std::move(body)},
    });
  }
  return std::make_unique<HirExpr>(HirExpr{
      .type = result_type(yields),
      .span = span,
      .kind = std::move(hi),
  });
}

std::unique_ptr<HirExpr> ModuleAnalyzer::lower_block_expr(const ast::BlockExpr& e, TypeId expected,
                                                          source::SourceSpan span) {
  YieldInfo yields{.type = expected};
  auto blk = lower_block(e.block, e.label, false, false, std::nullopt, &yields);
  return std::make_unique<HirExpr>(HirExpr{
      .type = result_type(yields),
      .span = span,
      .kind = HirBlockExpr{.label = std::string(e.label), .body = std::move(blk)},
  });
}

std::unique_ptr<HirExpr> ModuleAnalyzer::lower_region_expr(const ast::RegionExpr& e,
                                                           TypeId expected,
                                                           source::SourceSpan span) {
  cur_fn_->allocates = true;
  HirRegionExpr hre;
  hre.label = std::string(e.label);
  if (e.cap != nullptr)
    hre.cap = lower_expr(e.cap, mod_.types.usize_ty());
  const TypeId lent_region = mod_.types.intern_pointer(mod_.types.region_ty(), true);
  if (e.from != nullptr) {
    hre.from = lower_expr(e.from, lent_region);
    if (hre.from->type != lent_region && hre.from->type != mod_.types.error_ty()) {
      report_once(Code::S0010,
                  support::format("'from' takes a '*mut Region', not '{}'",
                                  mod_.types.to_string(hre.from->type)),
                  hre.from->span, "write 'region r(from: pool.&mut)'");
    }
  }

  YieldInfo yields{.type = expected};
  push_scope(e.label, false, true, std::nullopt, &yields);
  if (!e.name.empty()) {
    // `r` lends the block's region; the block itself owns it.
    const LocalId rloc = declare_local(e.name, lent_region, true, false, span, std::nullopt,
                                       std::nullopt, std::nullopt);
    // The block allocates in it, and options need a name: never unused.
    local_states_[rloc].used = true;
    scopes_.back().region_local = rloc;
    hre.region_local = rloc;
    active_regions_.insert(rloc);
  }
  hre.body = lower_block(e.body, {}, false, false, hre.region_local, &yields);
  pop_scope();

  return std::make_unique<HirExpr>(HirExpr{
      .type = result_type(yields),
      .span = span,
      .kind = std::move(hre),
  });
}

} // namespace slang::sema
