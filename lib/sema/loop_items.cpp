/// @file
/// @brief Loops over types that hand out their elements themselves.

#include "loop_items.hpp"

#include "slang/support/format.hpp"
#include "syntax_queries.hpp"

#include <algorithm>
#include <iterator>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace slang::sema {

using namespace slang::hir;

bool LoopItems::find_iterator(std::unique_ptr<HirExpr>& value)
{
    auto& types = sema_.mod_.types;
    // At most a pointer to a guard: no value leads on for ever.
    for (int step = 0; step < 4; ++step) {
        const auto span = value->span;
        const auto& kind = types.get(value->type).kind;
        if (std::holds_alternative<PointerType>(kind)) {
            value = sema_.deref(std::move(value));
            continue;
        }
        if (const auto iter = operators_.find(value->type, "op iter");
            !iter.name.empty()) {
            std::vector<std::unique_ptr<HirExpr>> args;
            args.push_back(operators_.lend(std::move(value), false));
            value = operators_.call(iter.name, std::move(args), span);
            return operators_.item_of(value->type, true) != kInvalidTypeId;
        }
        if (auto slice =
                operators_.lower_slice(value, ast::SliceExpr{}, span)) {
            value = std::move(slice);
            return false;
        }
        if (operators_.item_of(value->type, false) != kInvalidTypeId)
            return true;
        auto inside = operators_.lower_deref(value, span);
        if (inside == nullptr)
            return false;
        value = std::move(inside);
    }
    return false;
}

std::unique_ptr<HirExpr> LoopItems::hidden(std::string_view name, TypeId type,
                                           source::SourceSpan span)
{
    const LocalId id =
        sema_.declare_local(name, type, false, false, span, std::nullopt,
                            std::nullopt, std::nullopt);
    return std::make_unique<HirExpr>(
        HirExpr{.type = type,
                .span = span,
                .kind = HirLocalRef{.local_id = id, .name = std::string(name)}});
}

std::unique_ptr<HirExpr> LoopItems::again(const HirExpr& variable)
{
    return std::make_unique<HirExpr>(
        HirExpr{.type = variable.type,
                .span = variable.span,
                .kind = std::get<HirLocalRef>(variable.kind)});
}

std::unique_ptr<HirStmt> LoopItems::first_value(const HirExpr& variable,
                                                std::unique_ptr<HirExpr> value)
{
    return std::make_unique<HirStmt>(HirStmt{
        .span = variable.span,
        .kind = HirLocalInit{
            .local_id = std::get<HirLocalRef>(variable.kind).local_id,
            .init = std::move(value)}});
}

std::unique_ptr<HirExpr> LoopItems::ask_found(std::string_view method,
                                              bool is_mut)
{
    std::vector<std::unique_ptr<HirExpr>> args;
    args.push_back(operators_.lend(again(*found_), is_mut));
    return operators_.call(operators_.find(found_->type, method).name,
                           std::move(args), found_->span);
}

void LoopItems::declare_item(std::string_view name,
                             std::unique_ptr<HirExpr> value)
{
    const auto* pointer =
        std::get_if<PointerType>(&sema_.mod_.types.get(value->type).kind);
    const bool is_lent = pointer != nullptr && !pointer->is_mut;
    const LocalId id = sema_.declare_local(name, value->type, true, false,
                                           value->span, std::nullopt,
                                           std::nullopt, std::nullopt);
    sema_.local_states_[id].is_lent = is_lent;
    const auto span = value->span;
    first_.push_back(std::make_unique<HirStmt>(HirStmt{
        .span = span,
        .kind = HirLocalInit{.local_id = id, .init = std::move(value)}}));
}

void LoopItems::declare_names(TypeId item, const ast::ForRange& names,
                              source::SourceSpan span)
{
    auto& types = sema_.mod_.types;
    auto taken = ask_found("unwrap_next", true);
    if (names.index_var.empty()) {
        declare_item(names.item_var, std::move(taken));
        return;
    }
    const auto* pair = std::get_if<TupleType>(&types.get(item).kind);
    if (pair == nullptr || pair->elems.size() != 2) {
        const TypeId usize = types.usize_ty();
        const auto number = [&](int value) {
            return std::make_unique<HirExpr>(
                HirExpr{.type = usize,
                        .span = span,
                        .kind = HirIntLit{.value = BigInt(value)}});
        };
        const auto count = hidden("loop count", usize, span);
        before_.push_back(first_value(*count, number(0)));
        declare_item(names.index_var, again(*count));
        first_.push_back(std::make_unique<HirStmt>(
            HirStmt{.span = span,
                    .kind = HirAssign{.op = ast::AssignOp::AddAssign,
                                      .target = again(*count),
                                      .value = number(1)}}));
        declare_item(names.item_var, std::move(taken));
        return;
    }
    const std::vector<TypeId> parts = pair->elems;
    const auto both = hidden("__tuple parts", item, span);
    sema_.cur_fn_->locals[std::get<HirLocalRef>(both->kind).local_id]
        .gives_parts = true;
    first_.push_back(first_value(*both, std::move(taken)));
    const auto part = [&](std::uint32_t index) {
        return std::make_unique<HirExpr>(
            HirExpr{.type = parts[index],
                    .span = span,
                    .kind = HirField{.target = again(*both),
                                     .field_name = std::to_string(index),
                                     .field_index = index,
                                     .auto_deref = false}});
    };
    declare_item(names.index_var, part(0));
    declare_item(names.item_var, part(1));
}

bool LoopItems::open(std::unique_ptr<HirExpr>& iterable,
                     const ast::ForRange& names, HirFor& loop,
                     source::SourceSpan span)
{
    if (!find_iterator(iterable))
        return false;
    const TypeId owner = iterable->type;
    const TypeId item = operators_.item_of(owner, true);
    const std::string next = operators_.find(owner, "next").name;
    const TypeId found_type = sema_.fn_sigs_.at(next).ret_type;
    const auto where = iterable->span;

    found_ = hidden("loop item", found_type, where);
    before_.push_back(first_value(*found_, nullptr)); // Zero bytes are `None`.

    auto lent = operators_.lend(std::move(iterable), true);
    const auto iterator = hidden("loop iterator", lent->type, where);
    loop.mode = HirFor::Mode::ThreeClause;
    loop.init = first_value(*iterator, std::move(lent));
    loop.init_lasts = true;

    std::vector<std::unique_ptr<HirExpr>> args;
    args.push_back(again(*iterator));
    auto step = std::make_unique<HirBlock>();
    step->span = where;
    step->stmts.push_back(std::make_unique<HirStmt>(HirStmt{
        .span = where,
        .kind = HirAssign{.op = ast::AssignOp::Assign,
                          .target = again(*found_),
                          .value = operators_.call(next, std::move(args), where)}}));
    step->stmts.push_back(std::make_unique<HirStmt>(
        HirStmt{.span = where,
                .kind = HirYield{.value = ask_found("is_some", false)}}));
    loop.condition = std::make_unique<HirExpr>(
        HirExpr{.type = sema_.mod_.types.bool_ty(),
                .span = where,
                .kind = HirBlockExpr{.label = {}, .body = std::move(step)}});
    declare_names(item, names, span);
    return true;
}

std::unique_ptr<HirStmt> LoopItems::close(HirFor loop, source::SourceSpan span)
{
    auto& body = loop.body->stmts;
    body.insert(body.begin(), std::make_move_iterator(first_.begin()),
                std::make_move_iterator(first_.end()));
    HirBlock all;
    all.span = span;
    all.stmts = std::move(before_);
    all.stmts.push_back(std::make_unique<HirStmt>(
        HirStmt{.span = span, .kind = std::move(loop)}));
    return std::make_unique<HirStmt>(
        HirStmt{.span = span, .kind = std::move(all)});
}

} // namespace slang::sema
