/// @file
/// @brief Places that a type finds by itself: `x[k]`, `x[a..b]` and `o.*`.
///
/// An expression does not say whether its place will be changed; what stands
/// around it does. So each is lowered to the operator that reads, and
/// make_writable() exchanges that for the one that writes where it is needed.

#include "operator_methods.hpp"

#include "slang/support/format.hpp"
#include "syntax_queries.hpp"

#include <algorithm>
#include <array>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>
#include "slang/ast/expressions.hpp"
#include "slang/ast/types.hpp"
#include "slang/hir/expressions.hpp"
#include "slang/hir/items.hpp"

namespace slang::sema {

using namespace slang::hir;

namespace {

/// Operators that read, each with the one that gives a place to change.
constexpr std::array kPairs{
    std::pair<std::string_view, std::string_view>{"op []", "op []mut"},
    std::pair<std::string_view, std::string_view>{"op [..]", "op [..]mut"},
    std::pair<std::string_view, std::string_view>{"op deref", "op deref_mut"},
};

/// @brief Returns the operator that an expression calls to find a place.
/// @param expr Expression.
/// @return The call, or null.
HirCall* finding_call(HirExpr& expr)
{
    auto* call = std::get_if<HirCall>(&expr.kind);
    if (call == nullptr || call->args.empty() || call->args[0] == nullptr)
        return nullptr;
    return OperatorMethods::reading_operator(*call).empty() ? nullptr : call;
}

} // namespace

std::string_view OperatorMethods::reading_operator(const HirCall& call)
{
    const std::string_view name = call.callee_name;
    for (const auto& [reads, writes] : kPairs) {
        if (name.ends_with(reads) &&
            name.substr(0, name.size() - reads.size()).ends_with('.'))
            return reads;
    }
    return {};
}

std::string_view OperatorMethods::writing_operator(std::string_view reads)
{
    const auto* pair = std::ranges::find(
        kPairs, reads, &std::pair<std::string_view, std::string_view>::first);
    return pair == kPairs.end() ? std::string_view{} : pair->second;
}

std::string_view OperatorMethods::read_by(std::string_view writes)
{
    const auto* pair = std::ranges::find(
        kPairs, writes, &std::pair<std::string_view, std::string_view>::second);
    return pair == kPairs.end() ? std::string_view{} : pair->first;
}

bool OperatorMethods::calls_operator(const HirExpr& place)
{
    const HirExpr* at = &place;
    while (at != nullptr) {
        if (const auto* call = std::get_if<HirCall>(&at->kind))
            return !reading_operator(*call).empty();
        if (const auto* field = std::get_if<HirField>(&at->kind))
            at = field->target.get();
        else if (const auto* index = std::get_if<HirIndex>(&at->kind))
            at = index->target.get();
        else if (const auto* deref = std::get_if<HirDeref>(&at->kind))
            at = deref->target.get();
        else if (const auto* slice = std::get_if<HirSlice>(&at->kind))
            at = slice->target.get();
        else
            return false;
    }
    return false;
}

std::unique_ptr<HirExpr>
OperatorMethods::pointed_at(std::unique_ptr<HirExpr> value)
{
    const auto* pointer =
        std::get_if<PointerType>(&sema_.mod_.types.get(value->type).kind);
    return pointer == nullptr ? std::move(value)
                              : sema_.deref(std::move(value));
}

std::unique_ptr<HirExpr> OperatorMethods::lower_position(const ast::Expr* index,
                                                         TypeId wanted)
{
    auto& types = sema_.mod_.types;
    if (wanted != types.usize_ty())
        return sema_.lower_expr(index, wanted);
    // As for an array, any integer will do; a negative one is out of range.
    auto value = sema_.lower_expr(index, wanted);
    const auto* sign = std::get_if<SignedIntType>(&types.get(value->type).kind);
    const auto* plain =
        std::get_if<UnsignedIntType>(&types.get(value->type).kind);
    if (value->type == wanted || (sign == nullptr && plain == nullptr) ||
        (sign != nullptr ? sign->bits : plain->bits) > 64)
        return value;
    const auto span = value->span;
    return std::make_unique<HirExpr>(
        HirExpr{.type = wanted,
                .span = span,
                .kind = HirCast{.operand = std::move(value)}});
}

std::unique_ptr<HirExpr>
OperatorMethods::lower_index(std::unique_ptr<HirExpr>& target,
                             const ast::Expr* index, source::SourceSpan span)
{
    const Method own = find(target->type, "op []");
    if (own.name.empty())
        return nullptr;
    const auto& params = sema_.fn_sigs_.at(own.name).param_types;
    if (params.size() != 2)
        return sema_.error_expr(span); // Reported at the declaration.
    const TypeId wanted = params[1];
    std::vector<std::unique_ptr<HirExpr>> args;
    args.push_back(lend(std::move(target), false));
    args.push_back(lower_position(index, wanted));
    return pointed_at(call(own.name, std::move(args), span));
}

bool OperatorMethods::gives_slice(TypeId target, TypeId slice)
{
    const TypeId part = result_of(find(target, "op [..]"));
    if (part == kInvalidTypeId)
        return false;
    const auto& types = sema_.mod_.types;
    const auto* given = std::get_if<SliceType>(&types.get(part).kind);
    const auto* wanted = std::get_if<SliceType>(&types.get(slice).kind);
    return given != nullptr && wanted != nullptr && given->elem == wanted->elem;
}

std::unique_ptr<HirExpr>
OperatorMethods::lower_slice(std::unique_ptr<HirExpr>& target,
                             const ast::SliceExpr& range,
                             source::SourceSpan span)
{
    const Method own = find(target->type, "op [..]");
    if (own.name.empty())
        return nullptr;
    auto& types = sema_.mod_.types;
    const TypeId shared = types.intern_pointer(target->type, false);
    const Method length = find(target->type, "len");
    if (range.end == nullptr && length.name.empty())
        return sema_.error_expr(span); // Reported at the declaration.
    std::vector<std::unique_ptr<HirExpr>> args;
    args.push_back(lend(std::move(target), false));
    if (range.start != nullptr) {
        args.push_back(lower_position(range.start, types.usize_ty()));
    } else {
        args.push_back(std::make_unique<HirExpr>(
            HirExpr{.type = types.usize_ty(),
                    .span = span,
                    .kind = HirIntLit{.value = BigInt(0)}}));
    }
    if (range.end != nullptr) {
        args.push_back(lower_position(range.end, types.usize_ty()));
    } else {
        std::vector<std::unique_ptr<HirExpr>> self;
        self.push_back(std::make_unique<HirExpr>(
            HirExpr{.type = shared,
                    .span = span,
                    .kind = HirArgumentRef{.index = 0, .is_lent = false}}));
        args.push_back(call(length.name, std::move(self), span));
    }
    return call(own.name, std::move(args), span);
}

std::unique_ptr<HirExpr>
OperatorMethods::lower_deref(std::unique_ptr<HirExpr>& target,
                             source::SourceSpan span)
{
    const Method own = find(target->type, "op deref");
    if (own.name.empty())
        return nullptr;
    std::vector<std::unique_ptr<HirExpr>> args;
    args.push_back(lend(std::move(target), false));
    return pointed_at(call(own.name, std::move(args), span));
}

void OperatorMethods::make_writable(HirExpr& place)
{
    auto& types = sema_.mod_.types;
    if (auto* field = std::get_if<HirField>(&place.kind)) {
        // What a pointer leads to does not depend on where the pointer is.
        if (!field->auto_deref && field->target != nullptr)
            make_writable(*field->target);
        return;
    }
    if (auto* index = std::get_if<HirIndex>(&place.kind)) {
        if (index->target != nullptr)
            make_writable(*index->target);
        return;
    }
    if (auto* slice = std::get_if<HirSlice>(&place.kind)) {
        const auto* array = slice->target == nullptr
                                ? nullptr
                                : std::get_if<ArrayType>(
                                      &types.get(slice->target->type).kind);
        if (array != nullptr) {
            // The type check says it when the array cannot be changed.
            const TypeId elem = array->elem;
            if (calls_operator(*slice->target))
                make_writable(*slice->target);
            place.type = types.intern_slice(elem, true);
        }
        return;
    }
    if (auto* deref = std::get_if<HirDeref>(&place.kind)) {
        if (deref->target != nullptr &&
            finding_call(*deref->target) != nullptr)
            make_writable(*deref->target);
        return;
    }
    HirCall* found = finding_call(place);
    if (found == nullptr)
        return;
    const std::string_view reads = reading_operator(*found);
    auto* lent = std::get_if<HirAddrOf>(&found->args[0]->kind);
    if (lent == nullptr)
        return;
    const TypeId owner = lent->target->type;
    const Method own = find(owner, writing_operator(reads));
    if (own.name.empty())
        return; // The type check says that it can only be read.
    make_writable(*lent->target);
    lent->is_mut = true;
    found->args[0]->type = types.intern_pointer(owner, true);
    found->callee_name = own.name;
    place.type = sema_.fn_sigs_.at(own.name).ret_type;
    sema_.call_edges_[sema_.cur_fn_->name].insert(own.name);
}

std::unique_ptr<HirExpr> OperatorMethods::lower_container(const ast::Expr* expr,
                                                          std::string_view brackets)
{
    auto value = sema_.lower_expr(expr, kInvalidTypeId);
    if (auto inner = look_inside(value, brackets, expr->span))
        value = std::move(inner);
    const auto* pointer =
        std::get_if<PointerType>(&sema_.mod_.types.get(value->type).kind);
    if (pointer == nullptr ||
        std::holds_alternative<PointerType>(
            sema_.mod_.types.get(pointer->pointee).kind))
        return value;
    return sema_.deref(std::move(value));
}

std::unique_ptr<HirExpr>
OperatorMethods::look_inside(std::unique_ptr<HirExpr>& value,
                             std::string_view member, source::SourceSpan span)
{
    TypeId type = value->type;
    const auto* pointer = std::get_if<PointerType>(&sema_.mod_.types.get(type).kind);
    if (pointer != nullptr)
        type = pointer->pointee;
    const auto* st = std::get_if<StructType>(&sema_.mod_.types.get(type).kind);
    if (st == nullptr ||
        !sema_.fn_sigs_.contains(support::format("{}.op deref", st->name)))
        return nullptr;
    const bool is_inside = module_prefix_of(st->name) == sema_.cur_module_prefix_;
    const auto method = sema_.fn_sigs_.find(support::format("{}.{}", st->name, member));
    if (method != sema_.fn_sigs_.end() &&
        (is_inside || method->second.ast == nullptr || method->second.ast->is_pub))
        return nullptr;
    const auto& fields = sema_.mod_.structs[st->struct_id].fields;
    const auto field = std::ranges::find(fields, member, &HirStructField::name);
    if (field != fields.end() && (is_inside || field->is_pub))
        return nullptr;
    if (pointer != nullptr)
        value = sema_.deref(std::move(value));
    return lower_deref(value, span);
}

} // namespace slang::sema
