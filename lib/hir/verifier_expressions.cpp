/// @file
/// @brief HIR verifier: expressions.

#include "verifier_pass.hpp"

#include "slang/hir/packed.hpp"
#include "slang/support/format.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <set>
#include <string_view>
#include <variant>
#include <vector>
#include "slang/ast/operators.hpp"
#include "slang/ast/types.hpp"
#include "slang/hir/expressions.hpp"
#include "slang/hir/items.hpp"

namespace slang::hir {

namespace {

/// Operations with a name of their own that code generation makes. Those whose
/// names start with `__slang_` are too many to list.
constexpr std::array<std::string_view, 24> kOperations{
    "print", "println", "eprint", "eprintln", "dbg",
    "slang_rt_region_new", "slang_rt_region_with_cap", "slang_rt_chan_new",
    "slang_rt_chan_close", "slang_rt_chan_is_closed", "slang_rt_chan_try_recv",
    "slang_rt_task_wait", "slang_rt_task_is_done", "slang_rt_task_done_within",
    "slang_rt_task_cancel", "slang_rt_task_detach", "slang_rt_coro_yield", "slang_rt_bigrat_from_i64",
    "slang_rt_bigfloat_from_i64", "slang_rt_bigfloat_sqrt",
    "slang_rt_bigrat_num", "slang_rt_bigrat_den", "slang_rt_bigint_bit_len",
    "slang_rt_bigfloat_from_bigint"};

} // namespace

void Verifier::visit(const HirExpr* expr, std::string_view what,
                     source::SourceSpan near)
{
    if (broken_.has_value())
        return;
    if (expr == nullptr) {
        broken("B1", support::format("{} is missing", what), near);
        return;
    }
    check_type(expr->type, expr->span);
    std::visit([&](const auto& e) { check(e, *expr); }, expr->kind);
    if (expr->type == mod_.types.never_ty())
        is_reachable_ = false;
}

void Verifier::visit_all(const std::vector<std::unique_ptr<HirExpr>>& exprs,
                         std::string_view what,
                         source::SourceSpan near)
{
    for (const auto& e : exprs)
        visit(e.get(), what, near);
}

void Verifier::visit_blocks(const std::vector<const HirBlock*>& blocks,
                            std::string_view label, const HirExpr& expr,
                            bool may_skip)
{
    frames_.push_back({.label = label, .type = expr.type});
    const bool is_entered = is_reachable_;
    bool is_passed = may_skip && is_entered;
    for (const HirBlock* block : blocks) {
        is_reachable_ = is_entered;
        visit_block(block);
        is_passed = is_passed || is_reachable_;
    }
    if (is_passed && has_values(expr.type))
        broken("J2",
               support::format("a path gives no '{}'", name(expr.type)),
               expr.span);
    is_reachable_ = is_passed || frames_.back().is_left;
    frames_.pop_back();
}

void Verifier::check(const HirLocalRef& e, const HirExpr& expr)
{
    if (e.local_id >= fn_->locals.size()) {
        broken("L1", support::format("there is no local {}", e.local_id),
               expr.span);
        return;
    }
    if (!is_defined_[e.local_id])
        broken("L2",
               support::format("'{}' is used outside its block", e.name),
               expr.span);
    if (fn_->locals[e.local_id].type != expr.type)
        broken("L3",
               support::format("'{}' is read as '{}' but holds '{}'", e.name,
                               name(expr.type),
                               name(fn_->locals[e.local_id].type)),
               expr.span);
}

void Verifier::check(const HirGlobalRef& e, const HirExpr& expr)
{
    if (e.is_const ? !constants_.contains(e.name)
                   : !functions_.contains(e.name))
        broken("F2", support::format("'{}' does not exist", e.name),
               expr.span);
}

void Verifier::check(const HirUnary& e, const HirExpr& expr)
{
    visit(e.operand.get(), "an operand", expr.span);
    if (e.operand == nullptr)
        return;
    const TypeId type = e.operand->type;
    TypeId result = type;
    if (e.op == ast::UnaryOp::Wait) {
        const auto* task = as<TaskType>(type);
        result = task != nullptr ? task->result : kInvalidTypeId;
    } else if (e.op == ast::UnaryOp::ChanRecv) {
        const auto* chan = as<ChanType>(type);
        result = chan != nullptr ? chan->elem : kInvalidTypeId;
    }
    if (result != expr.type && type != mod_.types.never_ty())
        broken("E2",
               support::format("an operator makes '{}' from '{}'",
                               name(expr.type), name(type)),
               expr.span);
}

void Verifier::check(const HirBinary& e, const HirExpr& expr)
{
    visit(e.lhs.get(), "an operand", expr.span);
    const bool is_reachable = is_reachable_;
    visit(e.rhs.get(), "an operand", expr.span);
    if (e.op == ast::BinaryOp::And || e.op == ast::BinaryOp::Or)
        is_reachable_ = is_reachable;
    if (e.lhs == nullptr || e.rhs == nullptr)
        return;
    if (!fits(e.lhs->type, e.rhs->type) && !fits(e.rhs->type, e.lhs->type))
        broken("E2",
               support::format("an operator between '{}' and '{}'",
                               name(e.lhs->type), name(e.rhs->type)),
               expr.span);
    const auto* order = std::get_if<EnumType>(&mod_.types.get(expr.type).kind);
    const bool is_ordering =
        order != nullptr && order->name == "std.core.Ordering";
    if (e.op == ast::BinaryOp::Order
            ? !is_ordering
            : expr.type != mod_.types.bool_ty() &&
                  !fits(e.lhs->type, expr.type))
        broken("E2",
               support::format("an operator makes '{}' from '{}'",
                               name(expr.type), name(e.lhs->type)),
               expr.span);
}

void Verifier::check(const HirCast& e, const HirExpr& expr)
{
    visit(e.operand.get(), "a converted value", expr.span);
}

void Verifier::check(const HirArgumentRef& e, const HirExpr& expr)
{
    const HirCall* outer = calls_.size() < 2 ? nullptr : calls_[calls_.size() - 2];
    const auto place = [&](auto&& is_it) {
        const auto order = in_order(outer->order, outer->args.size());
        return std::ranges::find_if(order, is_it) - order.begin();
    };
    const auto is_inner = [&](std::uint32_t i) {
        const auto* call = std::get_if<HirCall>(&outer->args[i]->kind);
        return call == calls_.back();
    };
    if (outer == nullptr || e.index >= outer->args.size() ||
        place([&](std::uint32_t i) { return i == e.index; }) >= place(is_inner)) {
        broken("F4",
               support::format("argument {} is not computed yet", e.index),
               expr.span);
        return;
    }
    const TypeId type = outer->args[e.index]->type;
    const auto* pointer = as<PointerType>(expr.type);
    if (e.is_lent ? pointer == nullptr || pointer->is_mut ||
                        pointer->pointee != type
                  : !fits(type, expr.type) || needs_drop(type))
        broken("F4",
               support::format("argument {} is a '{}', not a '{}'", e.index,
                               name(type), name(expr.type)),
               expr.span);
}

void Verifier::check(const HirCall& e, const HirExpr& expr)
{
    if (e.callee_expr != nullptr)
        visit(e.callee_expr.get(), "a function value", expr.span);
    if (e.region_override != nullptr)
        visit(e.region_override.get(), "a region", expr.span);
    if (e.type_arg != kInvalidTypeId)
        check_type(e.type_arg, expr.span);
    check_order(e.order, e.args.size(), expr);
    calls_.push_back(&e);
    visit_all(e.args, "an argument", expr.span);
    calls_.pop_back();
    if (broken_.has_value())
        return;
    std::vector<TypeId> params;
    TypeId result = kInvalidTypeId;
    bool takes_args = true;
    if (e.callee_expr != nullptr) {
        const auto* type = as<FunctionType>(e.callee_expr->type);
        if (type == nullptr) {
            broken("F2",
                   support::format("a '{}' is called",
                                   name(e.callee_expr->type)),
                   expr.span);
            return;
        }
        params = type->params;
        result = type->ret;
    } else if (const auto found = functions_.find(e.callee_name);
               found != functions_.end()) {
        const HirFunction& callee = *found->second;
        for (const LocalId id : callee.params)
            params.push_back(callee.locals[id].type);
        result = callee.ret_type;
        takes_args = !callee.is_extern && callee.intrinsic_name.empty();
    } else if (e.callee_name == kInterfaceCall) {
        const auto* type = as<FunctionType>(e.type_arg);
        const auto* self = type == nullptr || type->params.empty()
                               ? nullptr
                               : as<PointerType>(type->params[0]);
        const auto* iface =
            self == nullptr ? nullptr : as<InterfaceType>(self->pointee);
        if (iface == nullptr ||
            e.interface_method >= mod_.interfaces[iface->iface_id].methods.size()) {
            broken("F2", "an interface has no such method", expr.span);
            return;
        }
        params = type->params;
        result = type->ret;
    } else {
        if (!e.callee_name.starts_with("__slang_") &&
            !std::ranges::contains(kOperations, e.callee_name))
            broken("F2",
                   support::format("'{}' does not exist", e.callee_name),
                   expr.span);
        return;
    }
    if (params.size() != e.args.size()) {
        broken("F3",
               support::format("{} arguments for {} parameters",
                               e.args.size(), params.size()),
               expr.span);
        return;
    }
    for (std::size_t i = 0; i < params.size(); ++i) {
        expect(e.args[i].get(), params[i], "an argument");
        if (takes_args)
            expect_owned(e.args[i].get(), "an argument");
    }
    if (const auto* task = as<TaskType>(expr.type);
        e.is_coro_spawn && task != nullptr)
        result = fits(result, task->result) ? expr.type : result;
    if (!fits(result, expr.type))
        broken("F3",
               support::format("a call gives '{}' instead of '{}'",
                               name(result), name(expr.type)),
               expr.span);
}

void Verifier::check(const HirIndex& e, const HirExpr& expr)
{
    visit(e.target.get(), "what is indexed", expr.span);
    visit(e.index.get(), "an index", expr.span);
    if (e.target == nullptr || e.index == nullptr)
        return;
    const auto* array = as<ArrayType>(e.target->type);
    const auto* slice = as<SliceType>(e.target->type);
    const TypeId elem = array != nullptr   ? array->elem
                        : slice != nullptr ? slice->elem
                                           : kInvalidTypeId;
    if (elem != expr.type)
        broken("E2",
               support::format("an element of '{}' is '{}'",
                               name(e.target->type), name(expr.type)),
               expr.span);
    expect_integer(e.index.get());
}

void Verifier::expect_integer(const HirExpr* index)
{
    if (index != nullptr && !mod_.types.is_fixed_int(index->type) &&
        index->type != mod_.types.never_ty())
        broken("E2", support::format("an index is '{}'", name(index->type)),
               index->span);
}

void Verifier::check(const HirSlice& e, const HirExpr& expr)
{
    visit(e.target.get(), "what is sliced", expr.span);
    for (const auto* bound : {e.start.get(), e.end.get()}) {
        if (bound != nullptr)
            visit(bound, "a bound", expr.span);
        expect_integer(bound);
    }
    if (e.target == nullptr)
        return;
    const auto* made = as<SliceType>(expr.type);
    const auto* array = as<ArrayType>(e.target->type);
    const bool is_right =
        array != nullptr ? made != nullptr && made->elem == array->elem
                         : fits(e.target->type, expr.type);
    if (!is_right)
        broken("E2",
               support::format("a part of '{}' is '{}'",
                               name(e.target->type), name(expr.type)),
               expr.span);
}

void Verifier::check(const HirField& e, const HirExpr& expr)
{
    visit(e.target.get(), "what has a field", expr.span);
    if (e.target == nullptr)
        return;
    TypeId owner = e.target->type;
    if (const auto* pointer = as<PointerType>(owner);
        (pointer != nullptr) != e.auto_deref) {
        broken("E2",
               support::format("field '{}' of '{}'", e.field_name,
                               name(owner)),
               expr.span);
        return;
    } else if (pointer != nullptr) {
        owner = pointer->pointee;
    }
    TypeId field = kInvalidTypeId;
    if (const auto* st = as<StructType>(owner)) {
        const auto& fields = mod_.structs[st->struct_id].fields;
        if (e.field_index < fields.size())
            field = fields[e.field_index].type;
    } else if (const auto* tuple = as<TupleType>(owner)) {
        if (e.field_index < tuple->elems.size())
            field = tuple->elems[e.field_index];
    }
    if (field != expr.type)
        broken("E2",
               support::format("field '{}' of '{}' is '{}'", e.field_name,
                               name(owner), name(expr.type)),
               expr.span);
}

void Verifier::check(const HirDeref& e, const HirExpr& expr)
{
    visit(e.target.get(), "a pointer", expr.span);
    if (e.target == nullptr)
        return;
    const auto* pointer = as<PointerType>(e.target->type);
    if (pointer == nullptr || pointer->pointee != expr.type)
        broken("E2",
               support::format("'{}' leads to '{}'", name(e.target->type),
                               name(expr.type)),
               expr.span);
}

void Verifier::check(const HirAddrOf& e, const HirExpr& expr)
{
    visit(e.target.get(), "what is lent", expr.span);
    if (e.target == nullptr)
        return;
    const auto* pointer = as<PointerType>(expr.type);
    if (pointer == nullptr || pointer->pointee != e.target->type ||
        pointer->is_mut != e.is_mut)
        broken("E2",
               support::format("a pointer to '{}' is '{}'",
                               name(e.target->type), name(expr.type)),
               expr.span);
    if (packed_owner(mod_, *e.target) != nullptr)
        broken("E4", "a field of a packed struct is lent", expr.span);
}

void Verifier::check(const HirTry& e, const HirExpr& expr)
{
    visit(e.target.get(), "what '?' takes apart", expr.span);
    if (e.target == nullptr)
        return;
    const auto* type = as<EnumType>(e.target->type);
    const auto* returned = as<EnumType>(fn_->ret_type);
    if (type == nullptr || returned == nullptr) {
        broken("E2", "'?' needs an Option or Result", expr.span);
        return;
    }
    const auto& variants = mod_.enums[type->enum_id].variants;
    if (e.ok_tag >= variants.size() || e.err_tag >= variants.size())
        broken("E2", "'?' knows no such variant", expr.span);
    else if (!variants[e.ok_tag].payload.empty() &&
             variants[e.ok_tag].payload[0] != expr.type)
        broken("E2", "'?' gives another type than the value has", expr.span);
}

void Verifier::check_order(const std::vector<std::uint32_t>& order,
                           std::size_t count, const HirExpr& expr)
{
    auto sorted = order;
    std::ranges::sort(sorted);
    bool is_whole = order.empty() || order.size() == count;
    for (std::size_t i = 0; i < sorted.size(); ++i)
        is_whole = is_whole && sorted[i] == i;
    if (!is_whole)
        broken("B2", "parts are evaluated twice or not at all", expr.span);
}

void Verifier::check_parts(const std::vector<std::unique_ptr<HirExpr>>& parts,
                           const std::vector<TypeId>& types, const HirExpr& expr)
{
    visit_all(parts, "a part of a literal", expr.span);
    if (parts.size() != types.size()) {
        broken("E3",
               support::format("{} parts for '{}', which has {}",
                               parts.size(), name(expr.type), types.size()),
               expr.span);
        return;
    }
    for (std::size_t i = 0; i < parts.size(); ++i) {
        expect(parts[i].get(), types[i], "a part of a literal");
        expect_owned(parts[i].get(), "a part of a literal");
    }
}

void Verifier::check(const HirStructLit& e, const HirExpr& expr)
{
    const auto* type = as<StructType>(expr.type);
    if (type == nullptr || type->struct_id != e.struct_id) {
        broken("E3", "a literal of another struct", expr.span);
        return;
    }
    std::vector<TypeId> types;
    for (const auto& field : mod_.structs[e.struct_id].fields)
        types.push_back(field.type);
    check_parts(e.fields, types, expr);
    check_order(e.order, e.fields.size(), expr);
}

void Verifier::check(const HirEnumLit& e, const HirExpr& expr)
{
    const auto* type = as<EnumType>(expr.type);
    if (type == nullptr || type->enum_id != e.enum_id ||
        e.variant_index >= mod_.enums[e.enum_id].variants.size()) {
        broken("E3", "a literal of another enum", expr.span);
        return;
    }
    check_parts(e.payload,
                mod_.enums[e.enum_id].variants[e.variant_index].payload,
                expr);
}

void Verifier::check(const HirArrayLit& e, const HirExpr& expr)
{
    const auto* array = as<ArrayType>(expr.type);
    if (array == nullptr ||
        (e.repeat != 0 ? e.repeat != array->length || e.elements.size() != 1
                       : e.elements.size() != array->length)) {
        broken("E3",
               support::format("{} elements for '{}'", e.elements.size(),
                               name(expr.type)),
               expr.span);
        return;
    }
    check_parts(e.elements,
                std::vector(e.elements.size(), array->elem), expr);
}

void Verifier::check(const HirTupleLit& e, const HirExpr& expr)
{
    const auto* tuple = as<TupleType>(expr.type);
    // `()` is the only value of a type without values.
    if (e.elements.empty() && expr.type == mod_.types.void_ty())
        return;
    if (tuple == nullptr)
        broken("E3", "a tuple of another type", expr.span);
    else
        check_parts(e.elements, tuple->elems, expr);
}

void Verifier::check(const HirFormatExpr& e, const HirExpr& expr)
{
    for (const auto& part : e.parts) {
        if (part.is_expr)
            visit(part.expr.get(), "a part of a text", expr.span);
    }
    if (expr.type != mod_.types.string_ty())
        broken("E3", "a text that is no String", expr.span);
}

void Verifier::check(const HirClosure& e, const HirExpr& expr)
{
    visit_all(e.captures, "a captured value", expr.span);
    const auto found = functions_.find(e.lifted_fn_name);
    if (found == functions_.end() || !found->second->is_closure_lifted) {
        broken("F2", "the function of a closure does not exist", expr.span);
        return;
    }
    const HirFunction& body = *found->second;
    if (body.capture_unpack_locals.size() != e.captures.size()) {
        broken("F3", "a closure captures another number of values",
               expr.span);
        return;
    }
    for (std::size_t i = 0; i < e.captures.size(); ++i) {
        expect(e.captures[i].get(),
               body.locals[body.capture_unpack_locals[i]].type,
               "a captured value");
        expect_owned(e.captures[i].get(), "a captured value");
    }
    const auto* type = as<FunctionType>(expr.type);
    if (type == nullptr || type->ret != body.ret_type ||
        body.params.empty() ||
        // The first one is what it captured.
        !std::ranges::equal(type->params, std::span(body.params).subspan(1),
                            {}, {},
                            [&](LocalId id) { return body.locals[id].type; }))
        broken("F3", "a closure has another type than its function",
               expr.span);
}

void Verifier::check(const HirIf& e, const HirExpr& expr)
{
    std::vector<const HirBlock*> blocks;
    for (const auto& branch : e.branches) {
        visit(branch.condition.get(), "a condition", expr.span);
        expect(branch.condition.get(), mod_.types.bool_ty(), "a condition");
        blocks.push_back(branch.body.get());
    }
    if (e.else_block != nullptr)
        blocks.push_back(e.else_block.get());
    visit_blocks(blocks, e.label, expr, e.else_block == nullptr);
}

void Verifier::check(const HirMatch& e, const HirExpr& expr)
{
    visit(e.scrutinee.get(), "what is matched", expr.span);
    if (e.scrutinee == nullptr)
        return;
    check_covered(e, expr.span);
    const std::size_t mark = declared_.size();
    std::vector<const HirBlock*> blocks;
    for (const auto& arm : e.arms) {
        if (arm.literal != nullptr)
            visit(arm.literal.get(), "a pattern", expr.span);
        check_bindings(arm, *e.scrutinee);
        blocks.push_back(arm.body.get());
    }
    visit_blocks(blocks, e.label, expr);
    end_scope(mark);
}

void Verifier::check_covered(const HirMatch& e, source::SourceSpan span)
{
    const TypeId type = e.scrutinee->type;
    std::size_t wanted = SIZE_MAX;
    if (const auto* en = as<EnumType>(type))
        wanted = mod_.enums[en->enum_id].variants.size();
    else if (const auto* sum = as<UnionType>(type))
        wanted = sum->members.size();
    else if (type == mod_.types.bool_ty())
        wanted = 2;
    std::set<std::int64_t> tags;
    for (const auto& arm : e.arms) {
        if (arm.is_wildcard)
            return;
        for (const auto& [tag, _] : arm.fitting)
            tags.insert(tag);
        if (arm.tag_value.has_value()) {
            tags.insert(*arm.tag_value);
            if (wanted != SIZE_MAX &&
                (*arm.tag_value < 0 ||
                 static_cast<std::size_t>(*arm.tag_value) >= wanted))
                broken("M1", "an arm for a variant that does not exist",
                       span);
        }
    }
    if (tags.size() != wanted && type != mod_.types.never_ty())
        broken("M1",
               support::format("no arm for some value of '{}'", name(type)),
               span);
}

void Verifier::check_bindings(const HirMatchArm& arm, const HirExpr& scrutinee)
{
    for (const LocalId id : arm.bound_locals)
        define(id, scrutinee.span);
    const auto* type = as<EnumType>(scrutinee.type);
    if (broken_.has_value() || type == nullptr || !arm.tag_value.has_value())
        return;
    const auto& payload = mod_.enums[type->enum_id]
                              .variants[static_cast<std::size_t>(*arm.tag_value)]
                              .payload;
    if (arm.bound_payload_indices.size() != arm.bound_locals.size()) {
        broken("M2", "a name in a pattern has no place", scrutinee.span);
        return;
    }
    for (std::size_t i = 0; i < arm.bound_locals.size(); ++i) {
        const std::uint32_t at = arm.bound_payload_indices[i];
        if (at >= payload.size() ||
            payload[at] != fn_->locals[arm.bound_locals[i]].type)
            broken("M2", "a name in a pattern has another type",
                   scrutinee.span);
    }
}

void Verifier::check(const HirSelect& e, const HirExpr& expr)
{
    const std::size_t mark = declared_.size();
    std::vector<const HirBlock*> blocks;
    for (const auto& arm : e.arms) {
        if (arm.kind != HirSelectArmKind::Default) {
            visit(arm.chan.get(), "a channel", expr.span);
            const auto* chan = arm.chan != nullptr
                                   ? as<ChanType>(arm.chan->type)
                                   : nullptr;
            if (chan == nullptr || chan->elem != arm.elem_type)
                broken("E2", "an arm waits for another type", expr.span);
        }
        if (arm.kind == HirSelectArmKind::Send) {
            visit(arm.send_val.get(), "a sent value", expr.span);
            check_sent(arm.chan.get(), arm.send_val.get(), expr.span);
        }
        if (arm.recv_local != kInvalidLocalId)
            define(arm.recv_local, expr.span);
        if (arm.ok_local != kInvalidLocalId)
            define(arm.ok_local, expr.span);
        blocks.push_back(arm.body.get());
    }
    visit_blocks(blocks, {}, expr);
    end_scope(mark);
}

void Verifier::check(const HirBoxAny& e, const HirExpr& expr)
{
    visit(e.value.get(), "a value for Any", expr.span);
    expect(e.value.get(), e.source_type, "a value for Any");
    expect_owned(e.value.get(), "a value for Any");
    if (expr.type != mod_.types.any_ty())
        broken("E2", "a boxed value is no Any", expr.span);
}

void Verifier::check(const HirInterfaceValue& e, const HirExpr& expr)
{
    visit(e.value.get(), "a value for an interface", expr.span);
    expect_owned(e.value.get(), "a value for an interface");
    const auto* from = as<PointerType>(e.value->type);
    const auto* to = as<PointerType>(expr.type);
    if (as<InterfaceType>(e.interface) == nullptr)
        broken("E2", "a value gets the table of something else", expr.span);
    else if (to != nullptr && (from == nullptr || to->pointee != e.interface ||
                               from->pointee != e.source_type ||
                               (to->is_mut && !from->is_mut)))
        broken("E2", "a pointer to an interface comes from another type",
               expr.span);
}

void Verifier::check(const HirUnionWrap& e, const HirExpr& expr)
{
    visit(e.value.get(), "a value for a union", expr.span);
    expect(e.value.get(), e.source_type, "a value for a union");
    expect_owned(e.value.get(), "a value for a union");
    const auto* sum = as<UnionType>(expr.type);
    if (sum == nullptr || e.member_index >= sum->members.size() ||
        sum->members[e.member_index] != e.source_type)
        broken("E2", "a union has no such member", expr.span);
}

void Verifier::check(const HirBlockExpr& e, const HirExpr& expr)
{
    visit_blocks({e.body.get()}, e.label, expr);
}

void Verifier::check(const HirRegionExpr& e, const HirExpr& expr)
{
    if (e.cap != nullptr)
        visit(e.cap.get(), "a capacity", expr.span);
    if (e.from != nullptr)
        visit(e.from.get(), "a region", expr.span);
    const std::size_t mark = declared_.size();
    if (e.region_local.has_value())
        define(*e.region_local, expr.span);
    visit_blocks({e.body.get()}, e.label, expr);
    end_scope(mark);
}

} // namespace slang::hir
