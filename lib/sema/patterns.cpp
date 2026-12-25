/// @file
/// @brief `match`, patterns in `if`, and `select`.

#include "patterns.hpp"

#include "constants.hpp"
#include "interface_values.hpp"
#include "module_analyzer.hpp"
#include "place.hpp"
#include "syntax_queries.hpp"

#include "slang/ast/expressions.hpp"
#include "slang/ast/patterns.hpp"
#include "slang/ast/types.hpp"
#include "slang/diag/codes.hpp"
#include "slang/hir/drop_info.hpp"
#include "slang/hir/expressions.hpp"
#include "slang/hir/items.hpp"
#include "slang/support/format.hpp"
#include "slang/support/spelling.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

namespace slang::sema {

namespace {

/// @brief Finds a variant of @p owner near a misspelled one.
/// @param owner The enum that was matched.
/// @param name The variant as written.
/// @return A hint such as `did you mean 'Green'?`, or an empty string.
std::string near_variant(const HirEnum& owner, std::string_view name) {
  support::Closest near(name);
  for (const auto& variant : owner.variants)
    near.offer(variant.name);
  return near.hint();
}

} // namespace

using namespace slang::hir;

std::unique_ptr<HirExpr> Patterns::lower_matched(const ast::Expr* value) {
  auto matched = a_.lend_string(a_.lower_expr(value, kInvalidTypeId));
  lent_as_mut_.reset();
  const auto* pointer = std::get_if<PointerType>(&a_.mod_.types.get(matched->type).kind);
  if (pointer == nullptr)
    return matched;
  const auto& target = a_.mod_.types.get(pointer->pointee).kind;
  if (!std::holds_alternative<EnumType>(target) && !std::holds_alternative<UnionType>(target))
    return matched;
  lent_as_mut_ = pointer->is_mut;
  return std::make_unique<HirExpr>(HirExpr{
      .type = pointer->pointee,
      .span = matched->span,
      .kind = HirDeref{.target = std::move(matched), .check_gen_required = pointer->is_region_fat},
  });
}

void Patterns::bind_part(HirMatchArm& arm, std::string_view name, TypeId type, bool is_const,
                         source::SourceSpan span) {
  const auto declare = [&](std::string_view as, TypeId of, bool is_fixed) {
    return a_.declare_local(as, of, is_fixed, false, span, std::nullopt, std::nullopt,
                            std::nullopt);
  };
  if (!lent_as_mut_.has_value()) {
    arm.bound_locals.push_back(declare(name, type, is_const));
    return;
  }
  const LocalId part = declare(support::format("__part_{}", name), type, false);
  a_.cur_fn_->locals[part].names_place = true;
  arm.bound_locals.push_back(part);
  const TypeId pointer = a_.mod_.types.intern_pointer(type, *lent_as_mut_);
  pointers_.push_back({.pointer = declare(name, pointer, is_const), .part = part});
}

void Patterns::take_pointers(HirMatchArm& arm) {
  for (const PartPointer& made : std::exchange(pointers_, {})) {
    const HirLocal& part = a_.cur_fn_->locals[made.part];
    const HirLocal& pointer = a_.cur_fn_->locals[made.pointer];
    auto place = std::make_unique<HirExpr>(HirExpr{
        .type = part.type,
        .span = part.span,
        .kind = HirLocalRef{.local_id = made.part, .name = part.name},
    });
    const bool is_mut = std::get<PointerType>(a_.mod_.types.get(pointer.type).kind).is_mut;
    auto address = std::make_unique<HirExpr>(HirExpr{
        .type = pointer.type,
        .span = part.span,
        .kind = HirAddrOf{.target = std::move(place), .is_mut = is_mut},
    });
    arm.body->stmts.insert(
        arm.body->stmts.begin(),
        std::make_unique<HirStmt>(HirStmt{
            .span = part.span,
            .kind = HirLocalInit{.local_id = made.pointer, .init = std::move(address)},
        }));
  }
}

void Patterns::bind_match_pattern(const ast::Pattern* pat, bool is_const, TypeId scrut_ty,
                                  HirMatchArm& ha, source::SourceSpan span) {
  if (pat == nullptr)
    return;
  const auto reject = [&](std::string message, std::string hint = {}) {
    a_.diag_.report(Code::S0027, std::move(message), pat->span, std::move(hint));
  };
  // A name is declared where the pattern writes it, so that a warning about it points there, not at
  // the whole statement or arm.
  const auto name_span = [&](std::string_view name) {
    return source::SourceSpan{pat->span.start, name.size()};
  };
  // A plain name matches everything and refers to the whole value.
  const auto bind_whole = [&](std::string_view name) {
    ha.is_wildcard = true;
    bind_part(ha, name, scrut_ty, is_const, name_span(name));
  };
  if (scrut_ty == a_.mod_.types.error_ty()) {
    // Nothing is known about the value, so neither is about its parts.
    const auto bind_names = [&](const auto& self, const ast::Pattern& p) -> void {
      if (const auto* typed = std::get_if<ast::TypePattern>(&p.kind)) {
        bind_whole(typed->binding);
      } else if (const auto* path = std::get_if<ast::PathPattern>(&p.kind)) {
        if (path->path.size() == 1 && !path->has_parens)
          bind_whole(path->path[0]);
        for (const ast::Pattern* sub : path->subpatterns)
          self(self, *sub);
      }
    };
    bind_names(bind_names, *pat);
    return;
  }
  const auto reject_type = [&](std::string_view what) {
    reject(support::format("{} cannot match a value of type '{}'", what,
                           a_.mod_.types.to_string(scrut_ty)));
  };
  std::visit(
      [&](const auto& p) {
        using P = std::decay_t<decltype(p)>;
        if constexpr (std::is_same_v<P, ast::WildcardPattern>) {
          ha.is_wildcard = true;
        } else if constexpr (std::is_same_v<P, ast::IntPattern>) {
          if (!a_.mod_.types.is_numeric(scrut_ty)) {
            reject_type("a number");
            return;
          }
          Constants(a_).validate_int_fits_type(p.value, scrut_ty, pat->span);
          if (a_.has_word_tag(scrut_ty)) {
            // Values past the i64 range only occur for u64 and wrap around, like the tag that
            // codegen compares.
            const std::string digits = p.value.to_string();
            ha.tag_value =
                digits.starts_with('-')
                    ? std::strtoll(digits.c_str(), nullptr, 10)
                    : static_cast<std::int64_t>(std::strtoull(digits.c_str(), nullptr, 10));
            return;
          }
          ha.literal = std::make_unique<HirExpr>(
              HirExpr{.type = scrut_ty, .span = pat->span, .kind = HirIntLit{.value = p.value}});
        } else if constexpr (std::is_same_v<P, ast::StringPattern>) {
          if (scrut_ty != a_.mod_.types.str_ty()) {
            reject_type("a string");
            return;
          }
          ha.literal = std::make_unique<HirExpr>(
              HirExpr{.type = scrut_ty,
                      .span = pat->span,
                      .kind = HirStringLit{.value = std::string(p.value)}});
        } else if constexpr (std::is_same_v<P, ast::CharPattern>) {
          if (scrut_ty != a_.mod_.types.char_ty())
            reject_type("a character");
          ha.tag_value = static_cast<std::int64_t>(p.codepoint);
        } else if constexpr (std::is_same_v<P, ast::BoolPattern>) {
          if (scrut_ty != a_.mod_.types.bool_ty())
            reject_type("'true' or 'false'");
          ha.tag_value = p.value ? 1 : 0;
        } else if constexpr (std::is_same_v<P, ast::TypePattern>) {
          if (const auto* et = std::get_if<EnumType>(&a_.mod_.types.get(scrut_ty).kind)) {
            const auto& he = a_.mod_.enums[et->enum_id];
            std::string_view vname;
            if (const auto* nt = std::get_if<ast::NamedType>(&p.type->kind);
                nt != nullptr && !nt->path.empty()) {
              vname = nt->path.back();
              if (!names_enum(nt->path, scrut_ty, pat->span)) {
                reject_type(support::format("a variant of '{}'", nt->path[nt->path.size() - 2]));
                return;
              }
            }
            for (const auto& v : he.variants) {
              if (v.name == vname) {
                ha.tag_value = static_cast<std::int64_t>(v.tag);
                if (!v.payload.empty()) {
                  bind_part(ha, p.binding, v.payload[0], is_const, name_span(p.binding));
                  ha.bound_payload_indices.push_back(0);
                }
                return;
              }
            }
            reject(support::format("'{}' has no variant '{}'", he.name, vname),
                   near_variant(he, vname));
            return;
          }
          const TypeId target_ty = a_.resolve_type(p.type, *a_.cur_type_env_, a_.cur_owner_struct_);
          if (InterfaceValues(a_).behind(target_ty) != kInvalidTypeId) {
            if (InterfaceValues(a_).match_arm(target_ty, scrut_ty, ha, pat->span))
              ha.bound_locals.push_back(a_.declare_local(p.binding, target_ty, is_const, false,
                                                         name_span(p.binding), std::nullopt,
                                                         std::nullopt, std::nullopt));
            return;
          }
          ha.is_type_match = true;
          ha.match_type = target_ty;
          if (const auto* ut = std::get_if<UnionType>(&a_.mod_.types.get(scrut_ty).kind)) {
            for (std::size_t i = 0; i < ut->members.size(); ++i) {
              if (ut->members[i] == target_ty) {
                ha.tag_value = static_cast<std::int64_t>(i);
                break;
              }
            }
            if (!ha.tag_value)
              reject_type(support::format("type '{}'", a_.mod_.types.to_string(target_ty)));
          } else if (scrut_ty != a_.mod_.types.any_ty()) {
            reject_type("a type pattern");
          }
          bind_part(ha, p.binding, target_ty, is_const, name_span(p.binding));
        } else if constexpr (std::is_same_v<P, ast::PathPattern>) {
          if (const auto* et = std::get_if<EnumType>(&a_.mod_.types.get(scrut_ty).kind)) {
            const auto& he = a_.mod_.enums[et->enum_id];
            const std::string_view vname = p.path.back();
            if (!names_enum(p.path, scrut_ty, pat->span)) {
              reject_type(support::format("a variant of '{}'", p.path[p.path.size() - 2]));
              return;
            }
            const bool is_variant =
                std::ranges::any_of(he.variants, [&](const auto& v) { return v.name == vname; });
            if (!is_variant) {
              if (p.path.size() == 1 && !p.has_parens)
                bind_whole(p.path[0]);
              else
                reject(support::format("'{}' has no variant '{}'", he.name, vname),
                       near_variant(he, vname));
              return;
            }
            for (const auto& v : he.variants) {
              if (v.name == vname) {
                if (p.has_parens && p.subpatterns.size() != v.payload.size()) {
                  reject(support::format("'{}' holds {} value(s), but the pattern names {}", vname,
                                         v.payload.size(), p.subpatterns.size()));
                  return;
                }
                bind_variant_payload(p, v, is_const, ha, span);
              }
            }
          } else if (p.path.size() == 1 && !p.has_parens) {
            bind_whole(p.path[0]);
          } else {
            reject_type("a variant pattern");
          }
        }
      },
      pat->kind);
}

void Patterns::bind_variant_payload(const ast::PathPattern& p, const HirEnumVariant& v,
                                    bool is_const, HirMatchArm& ha, source::SourceSpan span) {
  ha.tag_value = static_cast<std::int64_t>(v.tag);
  for (std::size_t i = 0; i < p.subpatterns.size() && i < v.payload.size(); ++i) {
    if (const auto* sub = std::get_if<ast::PathPattern>(&p.subpatterns[i]->kind)) {
      if (sub->path.size() == 1 && !sub->has_parens) {
        bind_part(ha, sub->path[0], v.payload[i], is_const, p.subpatterns[i]->span);
        ha.bound_payload_indices.push_back(static_cast<std::uint32_t>(i));
        continue;
      }
    }
    if (!std::holds_alternative<ast::WildcardPattern>(p.subpatterns[i]->kind)) {
      a_.diag_.report(Code::S0027, "a variant payload pattern must be a name or '_'", span,
                      "bind the payload and match on it separately");
    }
  }
}

std::unique_ptr<HirExpr> Patterns::lower_pattern_if_expr(const ast::IfExpr& ie, std::size_t idx,
                                                         YieldInfo& yields,
                                                         source::SourceSpan span) {
  if (idx >= ie.branches.size()) {
    auto blk = ie.else_block != nullptr
                   ? a_.lower_block(ie.else_block, ie.label, false, false, std::nullopt, &yields)
                   : std::make_unique<HirBlock>();
    return std::make_unique<HirExpr>(HirExpr{
        .type = a_.result_type(yields),
        .span = span,
        .kind = HirBlockExpr{.label = std::string(ie.label), .body = std::move(blk)},
    });
  }

  // Runs when branch `idx` is not taken.
  const auto lower_rest = [&] {
    auto rest = lower_pattern_if_expr(ie, idx + 1, yields, span);
    auto blk = std::make_unique<HirBlock>();
    blk->span = span;
    HirStmt stmt{.span = span, .kind = HirExprStmt{}};
    if (rest->type != a_.mod_.types.void_ty())
      stmt.kind = HirYield{.label = std::string(ie.label), .value = std::move(rest)};
    else
      stmt.kind = HirExprStmt{.expr = std::move(rest)};
    blk->stmts.push_back(std::make_unique<HirStmt>(std::move(stmt)));
    return blk;
  };

  const auto& br = ie.branches[idx];
  if (br.is_pattern_branch) {
    HirMatch hm;
    hm.label = std::string(ie.label);
    hm.scrutinee = lower_matched(br.scrutinee);

    HirMatchArm then_arm;
    then_arm.pattern_span = br.pattern->span;
    a_.push_scope(ie.label, false, false, std::nullopt, &yields);
    bind_match_pattern(br.pattern, !br.is_mut, hm.scrutinee->type, then_arm, br.span);
    mark_shared_parts(a_.mod_, *a_.cur_fn_, *hm.scrutinee, then_arm.bound_locals);
    if (br.is_mut && !lent_as_mut_.has_value())
      check_copies(*hm.scrutinee, then_arm);
    // The body may match other values.
    const auto pointers = std::exchange(pointers_, {});
    then_arm.body = a_.lower_block(br.body, ie.label, false, false, std::nullopt, &yields);
    pointers_ = pointers;
    take_pointers(then_arm);
    a_.pop_scope();
    hm.arms.push_back(std::move(then_arm));

    HirMatchArm else_arm;
    else_arm.is_wildcard = true;
    else_arm.body = lower_rest();
    hm.arms.push_back(std::move(else_arm));

    return std::make_unique<HirExpr>(HirExpr{
        .type = a_.result_type(yields),
        .span = span,
        .kind = std::move(hm),
    });
  }

  HirIf hi;
  hi.label = std::string(ie.label);
  auto cond = a_.lower_expr(br.condition, a_.mod_.types.bool_ty());
  auto body = a_.lower_block(br.body, ie.label, false, false, std::nullopt, &yields);
  hi.branches.push_back(HirIfBranch{
      .condition = std::move(cond),
      .body = std::move(body),
  });
  hi.else_block = lower_rest();
  return std::make_unique<HirExpr>(HirExpr{
      .type = a_.result_type(yields),
      .span = span,
      .kind = std::move(hi),
  });
}

bool Patterns::names_enum(std::span<const std::string_view> path, TypeId type,
                          source::SourceSpan span) {
  if (path.size() < 2)
    return true;
  std::string name;
  if (path.size() == 2) {
    name = a_.resolve_local_or_qualified(path[0]);
  } else {
    const std::string* imported = path.size() == 3 ? a_.find_import(path[0], span) : nullptr;
    if (imported == nullptr)
      return false;
    name = a_.imported_item(*imported, path[1], span);
  }
  if (const auto alias = a_.alias_decls_.find(name); alias != a_.alias_decls_.end()) {
    // An alias with parameters does not say which instance is meant.
    if (!alias->second->generics.empty())
      return true;
    const ScopedModulePrefix in_module(a_.cur_module_prefix_, module_prefix_of(name));
    return a_.resolve_type(alias->second->target, {}, {}) == type;
  }
  const auto origin = a_.generic_origins_.find(type);
  const std::string& wanted =
      origin != a_.generic_origins_.end()
          ? origin->second.base
          : a_.mod_.enums[std::get<EnumType>(a_.mod_.types.get(type).kind).enum_id].name;
  return name == wanted;
}

void Patterns::check_match_arms(const HirMatch& hm, source::SourceSpan span) {
  const TypeId type = hm.scrutinee->type;
  if (type == a_.mod_.types.error_ty())
    return;
  std::set<std::int64_t> seen;
  std::set<std::string> seen_literals;
  std::set<TypeId> seen_types; // of an `Any`
  // In an instance of a generic function, an arm may be there for the other instances.
  const bool is_instance = a_.cur_type_env_ != nullptr && !a_.cur_type_env_->empty();
  const auto case_count = [&]() -> std::size_t {
    const auto& kind = a_.mod_.types.get(type).kind;
    if (const auto* et = std::get_if<EnumType>(&kind))
      return a_.mod_.enums[et->enum_id].variants.size();
    if (const auto* ut = std::get_if<UnionType>(&kind))
      return ut->members.size();
    return type == a_.mod_.types.bool_ty() ? 2 : 0;
  }();
  const bool is_union = std::holds_alternative<UnionType>(a_.mod_.types.get(type).kind);
  const auto is_repeated = [&](const HirMatchArm& arm) {
    // An interface arm takes the members that fit and are still left.
    bool takes_one = false;
    for (const auto& [tag, _] : arm.fitting)
      takes_one = seen.insert(tag).second || takes_one;
    if (is_union && arm.by_interface != kInvalidTypeId)
      return !takes_one && !is_instance;
    if (arm.tag_value)
      return !seen.insert(*arm.tag_value).second && !is_instance;
    if (arm.is_type_match)
      return !seen_types.insert(arm.match_type).second && !is_instance;
    if (arm.is_wildcard)
      return !is_instance && case_count != 0 && seen.size() == case_count;
    if (arm.literal == nullptr)
      return false;
    if (const auto* text = std::get_if<HirStringLit>(&arm.literal->kind))
      return !seen_literals.insert(text->value).second;
    const auto* number = std::get_if<HirIntLit>(&arm.literal->kind);
    return number != nullptr && !seen_literals.insert(number->value.to_string()).second;
  };
  bool catch_all = false;
  for (const auto& arm : hm.arms) {
    const bool fits_none = is_union && arm.by_interface != kInvalidTypeId && arm.fitting.empty();
    if (catch_all || is_repeated(arm)) {
      a_.diag_.report(Code::S0033,
                      fits_none && !catch_all ? "no member of the union fits this"
                                              : "an earlier arm already matches this",
                      arm.pattern_span);
    }
    catch_all = catch_all || arm.is_wildcard;
  }
  if (catch_all)
    return;

  std::vector<std::string> names;
  const auto& kind = a_.mod_.types.get(type).kind;
  if (const auto* et = std::get_if<EnumType>(&kind)) {
    for (const auto& v : a_.mod_.enums[et->enum_id].variants)
      names.push_back(v.name);
  } else if (const auto* ut = std::get_if<UnionType>(&kind)) {
    for (const TypeId m : ut->members)
      names.push_back(a_.mod_.types.to_string(m));
  } else if (type == a_.mod_.types.bool_ty()) {
    names = {"false", "true"};
  }
  std::string missing;
  for (std::size_t i = 0; i < names.size(); ++i) {
    if (!seen.contains(static_cast<std::int64_t>(i)))
      missing += support::format("{}'{}'", missing.empty() ? "" : ", ", names[i]);
  }
  if (names.empty())
    missing = support::format("all values of type '{}'", a_.mod_.types.to_string(type));
  if (!missing.empty()) {
    a_.diag_.report(Code::S0033, support::format("'match' does not handle {}", missing), span,
                    "add the missing arms, or '_' for everything else");
  }
}

void Patterns::check_copies(const HirExpr& whole, const HirMatchArm& arm) {
  if (!is_borrowed_value(whole))
    return;
  for (const LocalId id : arm.bound_locals) {
    const HirLocal& local = a_.cur_fn_->locals[id];
    if (!type_needs_drop(a_.mod_, local.type))
      continue;
    a_.diag_.report(Code::S0005,
                    support::format("'{}' would be a copy, and a '{}' is not copied by itself",
                                    local.name, a_.mod_.types.to_string(local.type)),
                    local.span,
                    "to change the original, write 'if const' and match '.&mut' of the value");
  }
}

std::unique_ptr<HirExpr> Patterns::lower_match_expr(const ast::MatchExpr& me, TypeId expected,
                                                    source::SourceSpan span, bool discarded) {
  // On a parameter whose type is a type parameter, each instance keeps one arm.
  if (auto decided = InterfaceValues(a_).decided_match(me, expected, span, discarded))
    return decided;
  HirMatch hm;
  hm.label = std::string(me.label);
  hm.scrutinee = lower_matched(me.scrutinee);
  const auto lent_as_mut = lent_as_mut_;
  YieldInfo yields{.type = expected};

  for (const auto& arm : me.arms) {
    if (InterfaceValues(a_).is_for_other_instances(me.scrutinee, arm, hm.scrutinee->type)) {
      a_.left_out_branch_ = true;
      continue;
    }
    HirMatchArm ha;
    ha.pattern_span = arm.pattern->span;
    a_.push_scope(me.label, false, false, std::nullopt, &yields);
    lent_as_mut_ = lent_as_mut;
    bind_match_pattern(arm.pattern, true, hm.scrutinee->type, ha, arm.span);
    mark_shared_parts(a_.mod_, *a_.cur_fn_, *hm.scrutinee, ha.bound_locals);
    const auto pointers = std::exchange(pointers_, {});

    if (arm.block_body != nullptr) {
      ha.body = a_.lower_block(arm.block_body, me.label, false, false, std::nullopt, &yields);
    } else if (arm.expr_body != nullptr) {
      HirStmt stmt{.span = arm.span, .kind = HirExprStmt{}};
      if (discarded) {
        auto value = a_.lower_expr(arm.expr_body, kInvalidTypeId);
        a_.check_used_result(*value);
        stmt.kind = HirExprStmt{.expr = std::move(value)};
      } else {
        stmt.kind = HirYield{.label = std::string(me.label),
                             .value = a_.lower_yielded(arm.expr_body, yields)};
      }
      ha.body = std::make_unique<HirBlock>();
      ha.body->span = arm.span;
      ha.body->stmts.push_back(std::make_unique<HirStmt>(std::move(stmt)));
    }
    pointers_ = pointers;
    if (ha.body != nullptr)
      take_pointers(ha);
    a_.pop_scope();
    hm.arms.push_back(std::move(ha));
  }
  check_match_arms(hm, span);

  return std::make_unique<HirExpr>(HirExpr{
      .type = a_.result_type(yields),
      .span = span,
      .kind = std::move(hm),
  });
}

} // namespace slang::sema
