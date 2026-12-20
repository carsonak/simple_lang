/// @file
/// @brief `match`, patterns in `if`, and `select`.

#include "module_analyzer.hpp"
#include "interface_values.hpp"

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
#include "slang/diag/codes.hpp"
#include "slang/ast/expressions.hpp"
#include "slang/ast/patterns.hpp"
#include "slang/ast/types.hpp"
#include "slang/hir/expressions.hpp"
#include "slang/hir/items.hpp"

namespace slang::sema {

namespace {

/// @brief Finds a variant of @p owner near a misspelled one.
/// @param owner The enum that was matched.
/// @param name The variant as written.
/// @return A hint such as `did you mean 'Green'?`, or an empty string.
std::string near_variant(const HirEnum& owner, std::string_view name)
{
    support::Closest near(name);
    for (const auto& variant : owner.variants)
        near.offer(variant.name);
    return near.hint();
}

} // namespace

using namespace slang::hir;

void ModuleAnalyzer::bind_match_pattern(const ast::Pattern* pat, bool is_const,
                                        TypeId scrut_ty, HirMatchArm& ha,
                                        source::SourceSpan span)
{
    if (pat == nullptr)
        return;
    const auto reject = [&](std::string message, std::string hint = {}) {
        diag_.report(Code::S0027, std::move(message), pat->span,
                     std::move(hint));
    };
    // A name is declared where the pattern writes it, so that a warning
    // about it points there, not at the whole statement or arm.
    const auto name_span = [&](std::string_view name) {
        return source::SourceSpan{pat->span.start, name.size()};
    };
    // A plain name matches everything and refers to the whole value.
    const auto bind_whole = [&](std::string_view name) {
        ha.is_wildcard = true;
        ha.bound_locals.push_back(
            declare_local(name, scrut_ty, is_const, false, name_span(name),
                          std::nullopt, std::nullopt, std::nullopt));
    };
    if (scrut_ty == mod_.types.error_ty()) {
        // Nothing is known about the value, so neither is about its parts.
        const auto bind_names = [&](const auto& self,
                                    const ast::Pattern& p) -> void {
            if (const auto* typed = std::get_if<ast::TypePattern>(&p.kind)) {
                bind_whole(typed->binding);
            } else if (const auto* path =
                           std::get_if<ast::PathPattern>(&p.kind)) {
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
                           mod_.types.to_string(scrut_ty)));
    };
    std::visit(
        [&](const auto& p) {
            using P = std::decay_t<decltype(p)>;
            if constexpr (std::is_same_v<P, ast::WildcardPattern>) {
                ha.is_wildcard = true;
            } else if constexpr (std::is_same_v<P, ast::IntPattern>) {
                if (!mod_.types.is_numeric(scrut_ty)) {
                    reject_type("a number");
                    return;
                }
                validate_int_fits_type(p.value, scrut_ty, pat->span);
                if (has_word_tag(scrut_ty)) {
                    // Values past the i64 range only occur for u64 and
                    // wrap around, like the tag that codegen compares.
                    const std::string digits = p.value.to_string();
                    ha.tag_value =
                        digits.starts_with('-')
                            ? std::strtoll(digits.c_str(), nullptr, 10)
                            : static_cast<std::int64_t>(std::strtoull(
                                  digits.c_str(), nullptr, 10));
                    return;
                }
                ha.literal = std::make_unique<HirExpr>(
                    HirExpr{.type = scrut_ty,
                            .span = pat->span,
                            .kind = HirIntLit{.value = p.value}});
            } else if constexpr (std::is_same_v<P, ast::StringPattern>) {
                if (scrut_ty != mod_.types.str_ty()) {
                    reject_type("a string");
                    return;
                }
                ha.literal = std::make_unique<HirExpr>(HirExpr{
                    .type = scrut_ty,
                    .span = pat->span,
                    .kind = HirStringLit{.value = std::string(p.value)}});
            } else if constexpr (std::is_same_v<P, ast::CharPattern>) {
                if (scrut_ty != mod_.types.char_ty())
                    reject_type("a character");
                ha.tag_value = static_cast<std::int64_t>(p.codepoint);
            } else if constexpr (std::is_same_v<P, ast::BoolPattern>) {
                if (scrut_ty != mod_.types.bool_ty())
                    reject_type("'true' or 'false'");
                ha.tag_value = p.value ? 1 : 0;
            } else if constexpr (std::is_same_v<P, ast::TypePattern>) {
                if (const auto* et = std::get_if<EnumType>(
                        &mod_.types.get(scrut_ty).kind)) {
                    const auto& he = mod_.enums[et->enum_id];
                    std::string_view vname;
                    if (const auto* nt =
                            std::get_if<ast::NamedType>(&p.type->kind);
                        nt != nullptr && !nt->path.empty()) {
                        vname = nt->path.back();
                    }
                    for (const auto& v : he.variants) {
                        if (v.name == vname) {
                            ha.tag_value =
                                static_cast<std::int64_t>(v.tag);
                            if (!v.payload.empty()) {
                                ha.bound_locals.push_back(declare_local(
                                    p.binding, v.payload[0], is_const,
                                    false, name_span(p.binding), std::nullopt,
                                    std::nullopt, std::nullopt));
                                ha.bound_payload_indices.push_back(0);
                            }
                            return;
                        }
                    }
                    reject(support::format("'{}' has no variant '{}'", he.name,
                                           vname),
                           near_variant(he, vname));
                    return;
                }
                const TypeId target_ty = resolve_type(
                    p.type, *cur_type_env_, cur_owner_struct_);
                if (InterfaceValues(*this).behind(target_ty) != kInvalidTypeId) {
                    if (InterfaceValues(*this).match_arm(target_ty, scrut_ty, ha,
                                                         pat->span))
                        ha.bound_locals.push_back(declare_local(
                            p.binding, target_ty, is_const, false,
                            name_span(p.binding), std::nullopt, std::nullopt,
                            std::nullopt));
                    return;
                }
                ha.is_type_match = true;
                ha.match_type = target_ty;
                if (const auto* ut = std::get_if<UnionType>(
                        &mod_.types.get(scrut_ty).kind)) {
                    for (std::size_t i = 0; i < ut->members.size(); ++i) {
                        if (ut->members[i] == target_ty) {
                            ha.tag_value = static_cast<std::int64_t>(i);
                            break;
                        }
                    }
                    if (!ha.tag_value)
                        reject_type(support::format(
                            "type '{}'", mod_.types.to_string(target_ty)));
                } else if (scrut_ty != mod_.types.any_ty()) {
                    reject_type("a type pattern");
                }
                ha.bound_locals.push_back(declare_local(
                    p.binding, target_ty, is_const, false,
                    name_span(p.binding), std::nullopt, std::nullopt,
                    std::nullopt));
            } else if constexpr (std::is_same_v<P, ast::PathPattern>) {
                if (const auto* et = std::get_if<EnumType>(
                        &mod_.types.get(scrut_ty).kind)) {
                    const auto& he = mod_.enums[et->enum_id];
                    const std::string_view vname = p.path.back();
                    const bool is_variant = std::ranges::any_of(
                        he.variants,
                        [&](const auto& v) { return v.name == vname; });
                    if (!is_variant) {
                        if (p.path.size() == 1 && !p.has_parens)
                            bind_whole(p.path[0]);
                        else
                            reject(support::format("'{}' has no variant '{}'",
                                                   he.name, vname),
                                   near_variant(he, vname));
                        return;
                    }
                    for (const auto& v : he.variants) {
                        if (v.name == vname) {
                            if (p.has_parens &&
                                p.subpatterns.size() != v.payload.size()) {
                                reject(support::format(
                                    "'{}' holds {} value(s), but the pattern names {}",
                                    vname, v.payload.size(),
                                    p.subpatterns.size()));
                                return;
                            }
                            ha.tag_value =
                                static_cast<std::int64_t>(v.tag);
                            for (std::size_t i = 0;
                                 i < p.subpatterns.size() &&
                                 i < v.payload.size();
                                 ++i) {
                                if (const auto* sub =
                                        std::get_if<ast::PathPattern>(
                                            &p.subpatterns[i]->kind)) {
                                    if (sub->path.size() == 1 &&
                                        !sub->has_parens) {
                                        ha.bound_locals.push_back(
                                            declare_local(
                                                sub->path[0],
                                                v.payload[i], is_const,
                                                false,
                                                p.subpatterns[i]->span,
                                                std::nullopt,
                                                std::nullopt,
                                                std::nullopt));
                                        ha.bound_payload_indices.push_back(
                                            static_cast<std::uint32_t>(i));
                                        continue;
                                    }
                                }
                                if (!std::holds_alternative<
                                        ast::WildcardPattern>(
                                        p.subpatterns[i]->kind)) {
                                    diag_.report(
                                        Code::S0027,
                                        "a variant payload pattern must be a name or '_'",
                                        span,
                                        "bind the payload and match on it separately");
                                }
                            }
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

std::unique_ptr<HirExpr>
ModuleAnalyzer::lower_pattern_if_expr(const ast::IfExpr& ie, std::size_t idx,
                                      YieldInfo& yields,
                                      source::SourceSpan span)
{
    if (idx >= ie.branches.size()) {
        auto blk = ie.else_block != nullptr
                       ? lower_block(ie.else_block, ie.label, false, false,
                                     std::nullopt, &yields)
                       : std::make_unique<HirBlock>();
        return std::make_unique<HirExpr>(HirExpr{
            .type = result_type(yields),
            .span = span,
            .kind = HirBlockExpr{.label = std::string(ie.label),
                                 .body = std::move(blk)},
        });
    }

    // Runs when branch `idx` is not taken.
    const auto lower_rest = [&] {
        auto rest = lower_pattern_if_expr(ie, idx + 1, yields, span);
        auto blk = std::make_unique<HirBlock>();
        blk->span = span;
        HirStmt stmt{.span = span, .kind = HirExprStmt{}};
        if (rest->type != mod_.types.void_ty())
            stmt.kind = HirYield{.label = std::string(ie.label),
                                 .value = std::move(rest)};
        else
            stmt.kind = HirExprStmt{.expr = std::move(rest)};
        blk->stmts.push_back(std::make_unique<HirStmt>(std::move(stmt)));
        return blk;
    };

    const auto& br = ie.branches[idx];
    if (br.is_pattern_branch) {
        HirMatch hm;
        hm.label = std::string(ie.label);
        hm.scrutinee = lend_string(lower_expr(br.scrutinee, kInvalidTypeId));

        HirMatchArm then_arm;
        then_arm.pattern_span = br.pattern->span;
        push_scope(ie.label, false, false, std::nullopt, &yields);
        bind_match_pattern(br.pattern, !br.is_mut, hm.scrutinee->type,
                           then_arm, br.span);
        then_arm.body = lower_block(br.body, ie.label, false, false,
                                    std::nullopt, &yields);
        pop_scope();
        hm.arms.push_back(std::move(then_arm));

        HirMatchArm else_arm;
        else_arm.is_wildcard = true;
        else_arm.body = lower_rest();
        hm.arms.push_back(std::move(else_arm));

        return std::make_unique<HirExpr>(HirExpr{
            .type = result_type(yields),
            .span = span,
            .kind = std::move(hm),
        });
    }

    HirIf hi;
    hi.label = std::string(ie.label);
    auto cond = lower_expr(br.condition, mod_.types.bool_ty());
    auto body = lower_block(br.body, ie.label, false, false, std::nullopt,
                            &yields);
    hi.branches.push_back(HirIfBranch{
        .condition = std::move(cond),
        .body = std::move(body),
    });
    hi.else_block = lower_rest();
    return std::make_unique<HirExpr>(HirExpr{
        .type = result_type(yields),
        .span = span,
        .kind = std::move(hi),
    });
}

std::unique_ptr<HirExpr>
ModuleAnalyzer::lower_select_expr(const ast::SelectExpr& se, TypeId expected,
                                  source::SourceSpan span)
{
    HirSelect hs;
    YieldInfo yields{.type = expected};
    for (const auto& arm : se.arms) {
        HirSelectArm hsa;
        bool is_recv = (arm.kind == ast::SelectArmKind::Recv);
        const ast::Expr* recv_chan_expr = arm.chan;
        if (arm.kind == ast::SelectArmKind::Send && arm.chan != nullptr) {
            if (const auto* id =
                    std::get_if<ast::IdentExpr>(&arm.chan->kind)) {
                const auto* loc = lookup_local(id->name);
                const bool lhs_is_chan =
                    loc != nullptr &&
                    std::holds_alternative<ChanType>(
                        mod_.types.get(loc->type).kind);
                if (!lhs_is_chan) {
                    is_recv = true;
                    recv_chan_expr = arm.send_val;
                }
            }
        }
        if (arm.kind == ast::SelectArmKind::Default) {
            hsa.kind = HirSelectArmKind::Default;
            hsa.body = lower_block(arm.body, {}, false, false, std::nullopt,
                                   &yields);
        } else if (is_recv) {
            hsa.kind = HirSelectArmKind::Recv;
            hsa.chan = lower_expr(recv_chan_expr, kInvalidTypeId);
            TypeId elem_ty = mod_.types.error_ty();
            if (const auto* ct = std::get_if<ChanType>(
                    &mod_.types.get(hsa.chan->type).kind)) {
                elem_ty = ct->elem;
            }
            hsa.elem_type = elem_ty;
            push_scope({}, false, false, std::nullopt, &yields);
            hsa.recv_local = declare_local(
                arm.recv_name, elem_ty, true, false, arm.span,
                std::nullopt, std::nullopt, std::nullopt);
            if (!arm.ok_name.empty()) {
                hsa.ok_local = declare_local(
                    arm.ok_name, mod_.types.bool_ty(), true, false,
                    arm.span, std::nullopt, std::nullopt, std::nullopt);
            }
            hsa.body = lower_block(arm.body, {}, false, false, std::nullopt,
                                   &yields);
            pop_scope();
        } else {
            hsa.kind = HirSelectArmKind::Send;
            hsa.chan = lower_expr(arm.chan, kInvalidTypeId);
            TypeId elem_ty = mod_.types.error_ty();
            if (const auto* ct = std::get_if<ChanType>(
                    &mod_.types.get(hsa.chan->type).kind)) {
                elem_ty = ct->elem;
            }
            hsa.elem_type = elem_ty;
            hsa.send_val = lower_expr(arm.send_val, elem_ty);
            hsa.body = lower_block(arm.body, {}, false, false, std::nullopt,
                                   &yields);
        }
        hs.arms.push_back(std::move(hsa));
    }
    return std::make_unique<HirExpr>(HirExpr{
        .type = result_type(yields),
        .span = span,
        .kind = std::move(hs),
    });
}

void ModuleAnalyzer::check_match_arms(const HirMatch& hm,
                                      source::SourceSpan span)
{
    const TypeId type = hm.scrutinee->type;
    if (type == mod_.types.error_ty())
        return;
    std::set<std::int64_t> seen;
    std::set<std::string> seen_literals;
    const auto is_repeated = [&](const HirMatchArm& arm) {
        // An interface arm takes the members that fit and are still left.
        for (const auto& [tag, _] : arm.fitting)
            seen.insert(tag);
        if (arm.tag_value)
            return !seen.insert(*arm.tag_value).second;
        if (arm.literal == nullptr)
            return false;
        if (const auto* text = std::get_if<HirStringLit>(&arm.literal->kind))
            return !seen_literals.insert(text->value).second;
        const auto* number = std::get_if<HirIntLit>(&arm.literal->kind);
        return number != nullptr &&
               !seen_literals.insert(number->value.to_string()).second;
    };
    bool catch_all = false;
    for (const auto& arm : hm.arms) {
        if (catch_all || is_repeated(arm)) {
            diag_.report(Code::S0033, "an earlier arm already matches this",
                         arm.pattern_span);
        }
        catch_all = catch_all || arm.is_wildcard;
    }
    if (catch_all)
        return;

    std::vector<std::string> names;
    const auto& kind = mod_.types.get(type).kind;
    if (const auto* et = std::get_if<EnumType>(&kind)) {
        for (const auto& v : mod_.enums[et->enum_id].variants)
            names.push_back(v.name);
    } else if (const auto* ut = std::get_if<UnionType>(&kind)) {
        for (const TypeId m : ut->members)
            names.push_back(mod_.types.to_string(m));
    } else if (type == mod_.types.bool_ty()) {
        names = {"false", "true"};
    }
    std::string missing;
    for (std::size_t i = 0; i < names.size(); ++i) {
        if (!seen.contains(static_cast<std::int64_t>(i)))
            missing += support::format("{}'{}'", missing.empty() ? "" : ", ",
                                   names[i]);
    }
    if (names.empty())
        missing = support::format("all values of type '{}'",
                              mod_.types.to_string(type));
    if (!missing.empty()) {
        diag_.report(
            Code::S0033, support::format("'match' does not handle {}", missing), span,
            "add the missing arms, or '_' for everything else");
    }
}

std::unique_ptr<HirExpr>
ModuleAnalyzer::lower_match_expr(const ast::MatchExpr& me, TypeId expected,
                                 source::SourceSpan span, bool discarded)
{
    // On a parameter whose type is a type parameter, each instance keeps one arm.
    if (auto decided = InterfaceValues(*this).decided_match(me, expected, span, discarded))
        return decided;
    HirMatch hm;
    hm.label = std::string(me.label);
    hm.scrutinee = lend_string(lower_expr(me.scrutinee, kInvalidTypeId));
    YieldInfo yields{.type = expected};

    for (const auto& arm : me.arms) {
        HirMatchArm ha;
        ha.pattern_span = arm.pattern->span;
        push_scope(me.label, false, false, std::nullopt, &yields);
        bind_match_pattern(arm.pattern, true, hm.scrutinee->type, ha,
                           arm.span);

        if (arm.block_body != nullptr) {
            ha.body = lower_block(arm.block_body, me.label, false, false,
                                  std::nullopt, &yields);
        } else if (arm.expr_body != nullptr) {
            HirStmt stmt{.span = arm.span, .kind = HirExprStmt{}};
            if (discarded) {
                auto value = lower_expr(arm.expr_body, kInvalidTypeId);
                check_used_result(*value);
                stmt.kind = HirExprStmt{.expr = std::move(value)};
            } else
                stmt.kind =
                    HirYield{.label = std::string(me.label),
                             .value = lower_yielded(arm.expr_body, yields)};
            ha.body = std::make_unique<HirBlock>();
            ha.body->span = arm.span;
            ha.body->stmts.push_back(
                std::make_unique<HirStmt>(std::move(stmt)));
        }
        pop_scope();
        hm.arms.push_back(std::move(ha));
    }
    check_match_arms(hm, span);

    return std::make_unique<HirExpr>(HirExpr{
        .type = result_type(yields),
        .span = span,
        .kind = std::move(hm),
    });
}

} // namespace slang::sema
