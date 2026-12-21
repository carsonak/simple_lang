/// @file
/// @brief Scopes, locals, blocks, and the values that blocks yield.

#include "constants.hpp"
#include "module_analyzer.hpp"
#include "name_case.hpp"

#include "syntax_queries.hpp"
#include "slang/support/format.hpp"

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <variant>
#include "slang/diag/codes.hpp"
#include "slang/ast/expressions.hpp"
#include "slang/ast/statements.hpp"
#include "slang/ast/types.hpp"
#include "slang/hir/expressions.hpp"
#include "slang/hir/items.hpp"

namespace slang::sema {

using namespace slang::hir;

void ModuleAnalyzer::push_scope(std::string_view label, bool is_loop,
                                bool is_region,
                                std::optional<LocalId> region_local,
                                YieldInfo* yields)
{
    scopes_.push_back(ScopeFrame{
        .label = std::string(label),
        .is_loop = is_loop,
        .is_region = is_region,
        .region_local = region_local,
        .yields = yields,
    });
    if (is_region)
        ++cur_region_depth_;
}

void ModuleAnalyzer::pop_scope()
{
    if (scopes_.empty())
        return;
    if (scopes_.back().is_region && cur_region_depth_ > 0)
        --cur_region_depth_;
    // Functions that the analyzer derives, such as the one that checks a
    // default (`f$default$x`), are not written by anyone.
    const bool derived = cur_fn_ != nullptr && cur_fn_->name.contains('$');
    for (const LocalId id : scopes_.back().declared_locals) {
        if (derived)
            break;
        const ScopeLocal& local = local_states_[id];
        const HirLocal& declared = cur_fn_->locals[id];
        // `_name` says that it is unused on purpose; names the analyzer makes
        // itself start with `__`, and parameters are part of a signature.
        if (local.used || declared.is_param || local.name.starts_with('_') ||
            local.name == "self" || local.name.contains(' '))
            continue;
        report_once(Code::W0001,
                    support::format("'{}' is never used", local.name),
                    declared.span,
                    support::format("remove it; or call it '_{}' if it is kept "
                                    "on purpose, such as for its destructor",
                                    local.name));
    }
    scopes_.pop_back();
}

LocalId
ModuleAnalyzer::declare_local(std::string_view name, TypeId type, bool is_const,
                              bool is_param, source::SourceSpan span,
                              std::optional<std::size_t> region_depth,
                              std::optional<LocalId> region_local,
                              std::optional<ConstValue> const_val)
{
    // Parameters are checked with their declaration.
    if (!is_param && !scopes_.empty() && name != "_" &&
        !name.starts_with("__")) {
        for (const LocalId other : scopes_.back().declared_locals) {
            if (local_states_[other].name == name)
                report_once(Code::S0001,
                            support::format("'{}' is already declared in this "
                                        "scope",
                                        name),
                            span);
        }
    }
    if (name != "self" && !name.starts_with("__") &&
        !cur_fn_->name.contains('$') &&
        respell(name, NameCase::Snake) != name &&
        std::ranges::all_of(name, [](char c) {
            return std::isalnum(static_cast<unsigned char>(c)) || c == '_';
        }))
        report_once(Code::W0005,
                    support::format("'{}' is not written in snake_case", name),
                    span,
                    support::format("write '{}'",
                                    respell(name, NameCase::Snake)));
    const auto id = static_cast<LocalId>(cur_fn_->locals.size());
    cur_fn_->locals.push_back(HirLocal{
        .id = id,
        .name = std::string(name),
        .type = type,
        .is_const = is_const,
        .is_param = is_param,
        .span = span,
    });
    local_states_.push_back(ScopeLocal{
        .id = id,
        .name = std::string(name),
        .type = type,
        .is_const = is_const,
        .moved = false,
        .origin_region_depth = region_depth,
        .origin_region_local = region_local,
        .const_val = std::move(const_val),
    });
    if (!scopes_.empty())
        scopes_.back().declared_locals.push_back(id);
    return id;
}

ScopeLocal* ModuleAnalyzer::lookup_local(std::string_view name) noexcept
{
    for (std::size_t s = scopes_.size(); s > 0; --s) {
        const auto& frame = scopes_[s - 1];
        for (std::size_t i = frame.declared_locals.size(); i > 0; --i) {
            auto& loc = local_states_[frame.declared_locals[i - 1]];
            if (loc.name == name) {
                loc.used = true;
                return &loc;
            }
        }
    }
    return nullptr;
}

std::unique_ptr<HirBlock>
ModuleAnalyzer::lower_block(const ast::BlockStmt* blk, std::string_view label,
                            bool is_loop, bool is_region,
                            std::optional<LocalId> region_local,
                            YieldInfo* yields)
{
    auto out = std::make_unique<HirBlock>();
    out->label = std::string(!label.empty() ? label
                                            : (blk ? blk->label : ""));
    out->span = blk != nullptr ? blk->span : source::SourceSpan{};

    push_scope(out->label, is_loop, is_region, region_local, yields);

    if (blk != nullptr) {
        // Set once a statement always leaves the block; what follows never runs.
        bool left = false;
        for (const ast::Stmt* stmt : blk->stmts) {
            if (left && (cur_fn_ == nullptr || !cur_fn_->name.contains('$'))) {
                report_once(Code::W0003, "this code never runs", stmt->span,
                            "the statement before it always leaves the block");
                left = false; // Once per block.
            }
            auto lowered = lower_stmt(stmt);
            if (lowered == nullptr)
                continue;
            const auto& kind = lowered->kind;
            const auto* expr = std::get_if<HirExprStmt>(&kind);
            if (std::holds_alternative<HirReturn>(kind) ||
                std::holds_alternative<HirBreak>(kind) ||
                std::holds_alternative<HirContinue>(kind) ||
                std::holds_alternative<HirYield>(kind) ||
                (expr != nullptr && expr->expr != nullptr &&
                 expr->expr->type == mod_.types.never_ty()))
                left = true;
            out->stmts.push_back(std::move(lowered));
        }
    }

    pop_scope();
    return out;
}

TypeId ModuleAnalyzer::result_type(const YieldInfo& yields) const
{
    return yields.type != kInvalidTypeId ? yields.type
                                         : mod_.types.void_ty();
}

std::unique_ptr<HirExpr> ModuleAnalyzer::lower_yielded(const ast::Expr* value,
                                                       YieldInfo& yields)
{
    const bool undecided =
        yields.type == kInvalidTypeId || !yields.literals.empty();
    if (value == nullptr || !undecided)
        return lower_expr(value, yields.type);

    const bool is_literal = is_number_literal(value);
    auto val = lower_expr(value, is_literal ? yields.type : kInvalidTypeId);
    if (val->type == mod_.types.never_ty())
        return val; // Another path decides.
    const bool adapt = mod_.types.is_numeric(val->type);
    for (HirExpr* lit : yields.literals) {
        const auto* number = std::get_if<HirIntLit>(&lit->kind);
        if (!adapt || (number == nullptr && !mod_.types.is_float(val->type)))
            continue;
        if (number != nullptr)
            Constants(*this).validate_int_fits_type(number->value, val->type, lit->span);
        lit->type = val->type;
    }
    if (is_literal)
        yields.literals.push_back(val.get());
    else
        yields.literals.clear();
    yields.type = val->type;
    return val;
}

std::optional<std::size_t>
ModuleAnalyzer::find_target_scope(std::string_view label, bool must_be_loop,
                                  source::SourceSpan span, std::string_view kw)
{
    for (std::size_t s = scopes_.size(); s > 0; --s) {
        const auto& f = scopes_[s - 1];
        const bool is_target = must_be_loop ? f.is_loop : f.yields != nullptr;
        if (is_target && (label.empty() || f.label == label))
            return s - 1;
    }
    diag_.report(
        Code::S0011,
        label.empty()
            ? support::format("'{}' used outside enclosing target block/loop", kw)
            : support::format("'{}' references unknown label ':{}'", kw, label),
        span);
    return std::nullopt;
}

void ModuleAnalyzer::report_active_region(source::SourceSpan span)
{
    report_once(Code::S0039,
                "the region of a 'region' block stays in that block: it "
                "cannot be returned, yielded, moved, or stored",
                span,
                "lend it with '@(region: r)'; to keep memory for reuse, "
                "store a 'Region' and write 'region r(from: pool.&mut)'");
}

bool ModuleAnalyzer::reject_region(const HirExpr& value)
{
    const auto* ref = std::get_if<HirLocalRef>(&value.kind);
    if (ref == nullptr || !active_regions_.contains(ref->local_id))
        return false;
    report_active_region(value.span);
    return true;
}

std::unique_ptr<HirExpr>
ModuleAnalyzer::lower_region_option(const ast::Expr* value)
{
    // Lending the active region to a call is safe in every function.
    const auto* call = std::get_if<ast::CallExpr>(&value->kind);
    const auto* name =
        call != nullptr ? std::get_if<ast::IdentExpr>(&call->callee->kind)
                        : nullptr;
    const bool is_lent = name != nullptr && name->name == "active_region";
    const bool was_unsafe = std::exchange(cur_unsafe_, cur_unsafe_ || is_lent);
    auto reg = lower_expr(value, kInvalidTypeId);
    cur_unsafe_ = was_unsafe;
    const TypeId region = mod_.types.region_ty();
    if (const auto* pt =
            std::get_if<PointerType>(&mod_.types.get(reg->type).kind);
        pt != nullptr && pt->pointee == region) {
        const auto span = reg->span;
        return std::make_unique<HirExpr>(HirExpr{
            .type = region,
            .span = span,
            .kind = HirDeref{.target = std::move(reg)},
        });
    }
    if (reg->type == region) {
        report_once(Code::S0039,
                    "a stored 'Region' must be activated before it can "
                    "take allocations",
                    reg->span,
                    "write 'region r(from: pool.&mut) { f@(region: r)(...); }'");
    } else if (reg->type != mod_.types.raw_ptr_ty() &&
               reg->type != mod_.types.error_ty()) {
        report_once(Code::S0010,
                    support::format("the option 'region' takes a region, not "
                                    "'{}'",
                                    mod_.types.to_string(reg->type)),
                    reg->span);
    }
    return reg;
}

bool ModuleAnalyzer::require_unsafe(std::string_view what,
                                    source::SourceSpan span)
{
    if (cur_unsafe_)
        return true;
    // One report for each place: a call and its result may both ask.
    if (unsafe_reported_
            .emplace(span.start.file, span.start.offset, span.length)
            .second)
        report_once(Code::S0038,
                    support::format("{} needs a function marked '@[unsafe]'",
                                what),
                    span,
                    "the author of such a function, not the compiler, "
                    "guarantees that it is correct");
    return false;
}

} // namespace slang::sema
