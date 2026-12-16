/// @file
/// @brief Scopes, locals, blocks, and the values that blocks yield.

#include "module_analyzer.hpp"

#include "syntax_queries.hpp"
#include "slang/support/format.hpp"

#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <variant>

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
            if (loc.name == name)
                return &loc;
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
        for (const ast::Stmt* stmt : blk->stmts) {
            if (auto lowered = lower_stmt(stmt))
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
            validate_int_fits_type(number->value, val->type, lit->span);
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

bool ModuleAnalyzer::is_zero_initializable(TypeId ty) const
{
    return std::visit(
        [this](const auto& k) -> bool {
            using T = std::decay_t<decltype(k)>;
            if constexpr (std::is_same_v<T, VoidType> ||
                          std::is_same_v<T, BoolType> ||
                          std::is_same_v<T, CharType> ||
                          std::is_same_v<T, SignedIntType> ||
                          std::is_same_v<T, UnsignedIntType> ||
                          std::is_same_v<T, FloatType> ||
                          std::is_same_v<T, StrType> ||
                          std::is_same_v<T, SliceType> ||
                          std::is_same_v<T, BigIntType> ||
                          std::is_same_v<T, BigRatType> ||
                          std::is_same_v<T, BigFloatType> ||
                          std::is_same_v<T, StringType> ||
                          std::is_same_v<T, TypeParamType> ||
                          std::is_same_v<T, ErrorType>) {
                // A type parameter is judged in each instance.
                return true;
            } else if constexpr (std::is_same_v<T, ArrayType>) {
                return is_zero_initializable(k.elem);
            } else if constexpr (std::is_same_v<T, TupleType>) {
                for (TypeId el : k.elems) {
                    if (!is_zero_initializable(el))
                        return false;
                }
                return true;
            } else if constexpr (std::is_same_v<T, StructType>) {
                const std::string ctor = support::format("{}.new", k.name);
                if (fn_sigs_.contains(ctor)) {
                    const auto& sig = fn_sigs_.at(ctor);
                    bool has_zero_arg = true;
                    for (std::size_t i = 0; i < sig.ast->params.size(); ++i) {
                        if (sig.ast->params[i].default_value == nullptr) {
                            has_zero_arg = false;
                            break;
                        }
                    }
                    if (has_zero_arg)
                        return true;
                }
                for (const auto& f : mod_.structs[k.struct_id].fields) {
                    if (!is_zero_initializable(f.type))
                        return false;
                }
                return true;
            } else {
                return false;
            }
        },
        mod_.types.get(ty).kind);
}

std::unique_ptr<HirExpr>
ModuleAnalyzer::synthesize_default_init(TypeId ty, source::SourceSpan span)
{
    if (ty == mod_.types.bigint_ty()) {
        return std::make_unique<HirExpr>(HirExpr{
            .type = ty,
            .span = span,
            .kind = HirIntLit{.value = BigInt(0)},
        });
    }
    if (const auto* st =
            std::get_if<StructType>(&mod_.types.get(ty).kind)) {
        const std::string ctor = support::format("{}.new", st->name);
        if (fn_sigs_.contains(ctor)) {
            const auto& sig = fn_sigs_.at(ctor);
            bool can_call = true;
            for (const auto& p : sig.ast->params) {
                if (p.default_value == nullptr) {
                    can_call = false;
                    break;
                }
            }
            if (can_call) {
                HirCall hc;
                hc.callee_name = ctor;
                for (std::size_t i = 0; i < sig.ast->params.size(); ++i) {
                    hc.args.push_back(lower_expr(
                        sig.ast->params[i].default_value,
                        sig.param_types[i]));
                }
                call_edges_[cur_fn_->name].insert(ctor);
                hc.region_override = region_of_construction(ctor, span);
                return std::make_unique<HirExpr>(HirExpr{
                    .type = ty,
                    .span = span,
                    .kind = std::move(hc),
                });
            }
        }
    }
    if (!is_zero_initializable(ty)) {
        diag_.report(
            Code::S0020,
            support::format(
                "type '{}' cannot be zero-initialized; provide an explicit initializer or wrap in Option![T]",
                mod_.types.to_string(ty)),
            span);
    }
    return nullptr;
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
    auto reg = lower_expr(value, kInvalidTypeId);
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
    }
    return reg;
}

void ModuleAnalyzer::require_unsafe(std::string_view what,
                                    source::SourceSpan span)
{
    if (!cur_unsafe_)
        report_once(Code::S0038,
                    support::format("{} needs a function marked '@[unsafe]'",
                                what),
                    span,
                    "the author of such a function, not the compiler, "
                    "guarantees that it is correct");
}

} // namespace slang::sema
