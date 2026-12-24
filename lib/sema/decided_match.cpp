/// @file
/// @brief Type patterns on a parameter whose type is a type parameter: in each instance of a
///        generic function, only the arm that applies is made.

#include "bounds.hpp"
#include "interface_values.hpp"

#include "slang/ast/declarations.hpp"
#include "slang/ast/expressions.hpp"
#include "slang/ast/patterns.hpp"
#include "slang/ast/statements.hpp"
#include "slang/ast/types.hpp"
#include "slang/diag/codes.hpp"
#include "slang/hir/expressions.hpp"
#include "slang/hir/statements.hpp"
#include "slang/support/format.hpp"

#include <algorithm>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <variant>
#include <vector>

namespace slang::sema {

using namespace slang::hir;

std::optional<InterfaceValues::GenericParam> InterfaceValues::generic_param(const ast::Expr* expr) {
  ModuleAnalyzer& s = sema_;
  const auto* id = std::get_if<ast::IdentExpr>(&expr->kind);
  if (id == nullptr || !id->generic_args.empty() || s.cur_decl_ == nullptr ||
      s.cur_fn_ == nullptr || s.cur_type_env_ == nullptr)
    return std::nullopt;
  const ast::FunDecl& decl = *s.cur_decl_;
  for (std::size_t i = 0; i < decl.params.size() && i < s.cur_fn_->params.size(); ++i) {
    const ast::Param& p = decl.params[i];
    if (p.is_self || p.name != id->name || p.type == nullptr)
      continue;

    // The name must still mean this parameter, not a later local.
    const ScopeLocal* local = s.lookup_local(id->name);
    if (local == nullptr || local->id != s.cur_fn_->params[i])
      return std::nullopt;
    const ast::TypeNode* written = p.type;
    bool is_pointer = false;
    if (const auto* ptr = std::get_if<ast::PointerType>(&written->kind)) {
      written = ptr->pointee;
      is_pointer = true;
    }
    const auto* named = std::get_if<ast::NamedType>(&written->kind);
    if (named == nullptr || named->path.size() != 1 || !named->generic_args.empty())
      return std::nullopt;
    const auto param = s.cur_type_env_->find(std::string(named->path[0]));
    if (param == s.cur_type_env_->end())
      return std::nullopt;
    return GenericParam{.type = local->type, .base = param->second, .is_pointer = is_pointer};
  }
  return std::nullopt;
}

bool InterfaceValues::is_for_other_instances(const ast::Expr* scrutinee, const ast::MatchArm& arm,
                                             TypeId type) {
  ModuleAnalyzer& s = sema_;
  const auto* members = std::get_if<UnionType>(&s.mod_.types.get(type).kind);
  const auto* typed = std::get_if<ast::TypePattern>(&arm.pattern->kind);
  if (members == nullptr || typed == nullptr || !generic_param(scrutinee))
    return false;
  const TypeId wanted = s.resolve_type(typed->type, *s.cur_type_env_, s.cur_owner_struct_);
  return wanted != s.mod_.types.error_ty() && behind(wanted) == kInvalidTypeId &&
         !std::ranges::contains(members->members, wanted);
}

std::unique_ptr<HirExpr> InterfaceValues::decided_match(const ast::MatchExpr& me, TypeId expected,
                                                        source::SourceSpan span, bool discarded) {
  ModuleAnalyzer& s = sema_;
  auto& types = s.mod_.types;
  bool has_type_pattern = false;
  for (const auto& arm : me.arms)
    has_type_pattern =
        has_type_pattern || std::holds_alternative<ast::TypePattern>(arm.pattern->kind);
  if (!has_type_pattern)
    return nullptr;
  const auto param = generic_param(me.scrutinee);
  if (!param)
    return nullptr;
  const bool generic = s.is_type_param(param->base);
  // An instance for `Any` or a `Union` matches while the program runs.
  if (!generic && (param->base == types.any_ty() ||
                   std::holds_alternative<UnionType>(types.get(param->base).kind)))
    return nullptr;

  auto& arena = s.derived_code_;
  const auto expr = [&](ast::Expr::Kind kind, source::SourceSpan at) {
    return arena.make<ast::Expr>(ast::Expr{.span = at, .kind = std::move(kind)});
  };
  YieldInfo yields{.type = expected};
  // Lowers an arm's body, with `binding` declared first: from `init` in an instance, or as a value
  // of type `type` that the generic body only checks.
  const auto lower_arm = [&](const ast::MatchArm& arm, std::string_view binding, TypeId type,
                             const ast::Expr* init) {
    std::vector<const ast::Stmt*> stmts;
    s.push_scope(me.label, false, false, std::nullopt, &yields);
    if (!binding.empty() && binding != "_") {
      if (init != nullptr)
        stmts.push_back(arena.make<ast::Stmt>(ast::Stmt{.span = arm.pattern->span,
                                                        .kind = ast::VarDeclStmt{.is_const = true,
                                                                                 .name = binding,
                                                                                 .tuple_names = {},
                                                                                 .type = nullptr,
                                                                                 .init = init}}));
      else
        (void)s.declare_local(binding, type, true, true,
                              source::SourceSpan{arm.pattern->span.start, binding.size()},
                              std::nullopt, std::nullopt, std::nullopt);
    }
    if (arm.block_body != nullptr) {
      for (const ast::Stmt* st : arm.block_body->stmts)
        stmts.push_back(st);
    } else if (discarded) {
      stmts.push_back(arena.make<ast::Stmt>(
          ast::Stmt{.span = arm.span, .kind = ast::ExprStmt{.expr = arm.expr_body}}));
    } else {
      stmts.push_back(arena.make<ast::Stmt>(ast::Stmt{
          .span = arm.span, .kind = ast::YieldStmt{.label = me.label, .value = arm.expr_body}}));
    }
    const auto* block = arena.make<ast::BlockStmt>(
        ast::BlockStmt{.label = {}, .stmts = arena.alloc_span(stmts), .span = arm.span});
    auto body = s.lower_block(block, me.label, false, false, std::nullopt, &yields);
    s.pop_scope();
    return body;
  };

  HirIf hi;
  hi.label = std::string(me.label);
  bool catch_all = false;
  bool kept = false;
  std::set<TypeId> matched;
  for (const auto& arm : me.arms) {
    const ast::Pattern& pat = *arm.pattern;
    if (catch_all) {
      s.report_once(Code::S0033, "an earlier arm already matches this", pat.span);
      continue;
    }
    std::string_view binding;
    TypeId bound_type = param->type;
    const ast::Expr* init = me.scrutinee;
    bool applies = true;
    if (std::holds_alternative<ast::WildcardPattern>(pat.kind)) {
      catch_all = true;
    } else if (const auto* path = std::get_if<ast::PathPattern>(&pat.kind);
               path != nullptr && path->path.size() == 1 && !path->has_parens) {
      catch_all = true;
      binding = path->path[0];
    } else if (const auto* typed = std::get_if<ast::TypePattern>(&pat.kind)) {
      binding = typed->binding;
      bound_type = s.resolve_type(typed->type, *s.cur_type_env_, s.cur_owner_struct_);
      if (bound_type == types.error_ty())
        return s.error_expr(span);
      // Two type parameters may well be the same type in one instance.
      if (!matched.insert(bound_type).second && generic) {
        s.report_once(Code::S0033, "an earlier arm already matches this", pat.span);
        continue;
      }
      if (const TypeId iface = behind(bound_type); iface != kInvalidTypeId) {
        const auto* pointer = std::get_if<PointerType>(&types.get(bound_type).kind);
        if (pointer == nullptr || pointer->is_mut) {
          s.diag_.report(Code::S0027, "an interface pattern binds a '*I'", pat.span,
                         "write 's: *Shape'; the value stays where it is");
          return s.error_expr(span);
        }
        const auto& it = std::get<InterfaceType>(types.get(iface).kind);
        const Bound bound{.kind = Bound::Interface,
                          .iface = s.interface_name_to_type_.at(it.name),
                          .args = it.args};
        const auto& kind = types.get(param->base).kind;
        applies =
            !generic &&
            (std::holds_alternative<StructType>(kind) || std::holds_alternative<EnumType>(kind)) &&
            Bounds(s).check_bound(param->base, bound, std::nullopt);
        const ast::Expr* place =
            param->is_pointer
                ? me.scrutinee
                : expr(ast::AddrOfExpr{.target = me.scrutinee, .is_mut = false}, pat.span);
        init = expr(ast::CastExpr{.operand = place, .target_type = typed->type, .is_fits = false},
                    pat.span);
      } else {
        applies = !generic && bound_type == param->type;
      }
    } else {
      s.diag_.report(Code::S0027,
                     "only type patterns, a name and '_' match a value whose type "
                     "is a type parameter",
                     pat.span, "match on a type with 'n: i64' or 's: *Shape'");
      return s.error_expr(span);
    }
    if (generic) {
      // The generic body checks every arm; no instance is made from it.
      auto body = lower_arm(arm, binding, bound_type, nullptr);
      if (catch_all) {
        hi.else_block = std::move(body);
        continue;
      }
      hi.branches.push_back(HirIfBranch{
          .condition = std::make_unique<HirExpr>(HirExpr{
              .type = types.bool_ty(), .span = pat.span, .kind = HirBoolLit{.value = false}}),
          .body = std::move(body)});
      continue;
    }
    if (!applies || kept) {
      s.left_out_branch_ = true;
      continue;
    }
    kept = true;
    hi.else_block = lower_arm(arm, binding, bound_type, init);
  }
  if (!catch_all) {
    s.report_once(Code::S0033,
                  support::format("'match' does not handle all values of type '{}'",
                                  types.to_string(param->type)),
                  span, "add '_' for every other type");
    if (hi.else_block == nullptr && hi.branches.empty())
      return s.error_expr(span);
  }
  if (hi.branches.empty()) {
    auto body = hi.else_block != nullptr ? std::move(hi.else_block) : std::make_unique<HirBlock>();
    body->span = span;
    return std::make_unique<HirExpr>(HirExpr{
        .type = s.result_type(yields),
        .span = span,
        .kind = HirBlockExpr{.label = std::string(me.label), .body = std::move(body)},
    });
  }
  return std::make_unique<HirExpr>(
      HirExpr{.type = s.result_type(yields), .span = span, .kind = std::move(hi)});
}

} // namespace slang::sema
