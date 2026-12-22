/// @file
/// @brief HIR verifier: types, functions and statements. The rules are in
///        `docs/hir.md`.

#include "verifier_pass.hpp"

#include "slang/hir/verifier.hpp"

#include "slang/hir/drop_info.hpp"
#include "slang/support/format.hpp"

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>
#include "slang/ast/operators.hpp"
#include "slang/ast/types.hpp"
#include "slang/hir/expressions.hpp"
#include "slang/hir/module.hpp"

namespace slang::hir {

std::optional<std::string> Verifier::run()
{
    for (const auto& fn : mod_.functions)
        functions_.emplace(fn.name, &fn);
    for (const auto& constant : mod_.consts)
        constants_.emplace(constant.name);
    for (const auto& fn : mod_.functions) {
        check_function(fn);
        if (broken_.has_value())
            break;
    }
    return std::move(broken_);
}

void Verifier::broken(std::string_view rule, std::string_view what,
                      source::SourceSpan span)
{
    if (broken_.has_value())
        return;
    broken_ = support::format("rule {} of the HIR: {}", rule, what);
    if (fn_ != nullptr)
        *broken_ += support::format(" in '{}'", fn_->name);
    if (span.start.line != 0)
        *broken_ += support::format(", line {}", span.start.line);
}

void Verifier::check_type(TypeId type, source::SourceSpan span)
{
    if (type != kInvalidTypeId && !checked_types_.insert(type).second)
        return;
    const auto all = [&](const std::vector<TypeId>& types) {
        for (const TypeId t : types)
            check_type(t, span);
    };
    if (type == kInvalidTypeId || type == mod_.types.error_ty() ||
        type == mod_.types.untyped_int_ty() ||
        type == mod_.types.untyped_float_ty() ||
        as<TypeParamType>(type) != nullptr) {
        broken("T1",
               type == kInvalidTypeId
                   ? "a type is missing"
                   : support::format("'{}' is left as a type", name(type)),
               span);
        return;
    }
    if (const auto* st = as<StructType>(type)) {
        if (st->struct_id >= mod_.structs.size()) {
            broken("T1", "a struct that does not exist", span);
            return;
        }
        for (const auto& field : mod_.structs[st->struct_id].fields)
            check_type(field.type, field.span);
    } else if (const auto* et = as<EnumType>(type)) {
        if (et->enum_id >= mod_.enums.size()) {
            broken("T1", "an enum that does not exist", span);
            return;
        }
        for (const auto& variant : mod_.enums[et->enum_id].variants)
            all(variant.payload);
    } else if (const auto* pointer = as<PointerType>(type)) {
        check_type(pointer->pointee, span);
    } else if (const auto* slice = as<SliceType>(type)) {
        check_type(slice->elem, span);
    } else if (const auto* array = as<ArrayType>(type)) {
        check_type(array->elem, span);
    } else if (const auto* simd = as<SimdType>(type)) {
        check_type(simd->elem, span);
        if (simd->lanes_param != kInvalidTypeId ||
            !mod_.types.is_valid_simd_elem(simd->elem) ||
            !TypeTable::is_valid_simd_lanes(simd->lanes))
            broken("T1", support::format("invalid SIMD type '{}'", name(type)),
                   span);
    } else if (const auto* tuple = as<TupleType>(type)) {
        all(tuple->elems);
    } else if (const auto* fn = as<FunctionType>(type)) {
        all(fn->params);
        check_type(fn->ret, span);
    } else if (const auto* task = as<TaskType>(type)) {
        check_type(task->result, span);
    } else if (const auto* chan = as<ChanType>(type)) {
        check_type(chan->elem, span);
    } else if (const auto* sum = as<UnionType>(type)) {
        all(sum->members);
    }
}

bool Verifier::fits(TypeId value, TypeId wanted) const
{
    if (value == wanted || value == mod_.types.never_ty())
        return true;
    const auto* from = as<PointerType>(value);
    const auto* to = as<PointerType>(wanted);
    if (from != nullptr && to != nullptr)
        return from->pointee == to->pointee && from->is_mut && !to->is_mut;
    const auto* slice = as<SliceType>(value);
    const auto* as_slice = as<SliceType>(wanted);
    return slice != nullptr && as_slice != nullptr &&
           slice->elem == as_slice->elem && slice->is_mut &&
           !as_slice->is_mut;
}

void Verifier::expect(const HirExpr* value, TypeId wanted, std::string_view what)
{
    if (value != nullptr && !fits(value->type, wanted))
        broken("T2",
               support::format("{} is '{}' instead of '{}'", what,
                               name(value->type), name(wanted)),
               value->span);
}

void Verifier::expect_owned(const HirExpr* value, std::string_view what)
{
    if (value == nullptr || !is_borrowed_value(*value) ||
        !needs_drop(value->type) ||
        !handle_clone_fn(mod_.types, value->type).empty())
        return;
    const auto* part = std::get_if<HirField>(&value->kind);
    const auto* tuple = part == nullptr || part->target == nullptr
                            ? nullptr
                            : std::get_if<HirLocalRef>(&part->target->kind);
    if (tuple != nullptr && tuple->local_id < fn_->locals.size() &&
        fn_->locals[tuple->local_id].gives_parts)
        return;
    broken("O1",
           support::format("{} of type '{}' is taken without a move", what,
                           name(value->type)),
           value->span);
}

bool Verifier::needs_drop(TypeId type)
{
    const auto [entry, is_new] = needs_drop_.try_emplace(type, false);
    if (is_new)
        entry->second = type_needs_drop(mod_, type);
    return entry->second;
}

void Verifier::check_function(const HirFunction& fn)
{
    fn_ = &fn;
    check_type(fn.ret_type, fn.span);
    is_defined_.assign(fn.locals.size(), false);
    declared_.clear();
    frames_.clear();
    for (std::size_t i = 0; i < fn.locals.size(); ++i) {
        check_type(fn.locals[i].type, fn.locals[i].span);
        if (fn.locals[i].id != i)
            broken("L1", support::format("local {} has number {}", i,
                                         fn.locals[i].id),
                   fn.locals[i].span);
    }
    for (const LocalId id : fn.params)
        define(id, fn.span);
    for (const LocalId id : fn.capture_unpack_locals)
        define(id, fn.span);
    if (fn.is_extern || !fn.intrinsic_name.empty() || fn.is_cached_foreign) {
        if (fn.body != nullptr)
            broken("F1", "a function that is elsewhere has a body", fn.span);
        return;
    }
    if (fn.body == nullptr) {
        broken("F1", "no body", fn.span);
        return;
    }
    is_reachable_ = true;
    visit_block(fn.body.get());
    if (is_reachable_ && has_values(fn.ret_type))
        broken("J3", "the end can be reached without a 'return'", fn.span);
    fn_ = nullptr;
}

bool Verifier::has_values(TypeId type) const
{
    return type != mod_.types.void_ty() && type != mod_.types.never_ty();
}

void Verifier::define(LocalId id, source::SourceSpan span)
{
    if (id >= is_defined_.size()) {
        broken("L1", support::format("there is no local {}", id), span);
        return;
    }
    if (is_defined_[id])
        broken("L2",
               support::format("'{}' is set up twice", fn_->locals[id].name),
               span);
    is_defined_[id] = true;
    declared_.push_back(id);
}

void Verifier::end_scope(std::size_t mark)
{
    for (std::size_t i = mark; i < declared_.size(); ++i)
        is_defined_[declared_[i]] = false;
    declared_.resize(mark);
}

void Verifier::visit_block(const HirBlock* block)
{
    if (block == nullptr)
        return;
    const std::size_t mark = declared_.size();
    for (const auto& stmt : block->stmts) {
        if (stmt == nullptr) {
            broken("B1", "a statement is missing", block->span);
            return;
        }
        std::visit([&](const auto& s) { visit_stmt(s, stmt->span); },
                   stmt->kind);
    }
    if (block->is_scope)
        end_scope(mark);
}

void Verifier::visit_stmt(const HirLocalInit& s, source::SourceSpan span)
{
    // Without a value it starts as zero.
    if (s.init != nullptr)
        visit(s.init.get(), "the first value", span);
    define(s.local_id, span);
    if (s.local_id >= fn_->locals.size())
        return;
    const HirLocal& local = fn_->locals[s.local_id];
    expect(s.init.get(), local.type, "the first value");
    if (local.needs_drop)
        expect_owned(s.init.get(), "the first value");
}

void Verifier::visit_stmt(const HirAssign& s, source::SourceSpan span)
{
    visit(s.value.get(), "an assigned value", span);
    visit(s.target.get(), "what is assigned to", span);
    if (s.target == nullptr || s.value == nullptr)
        return;
    if (!is_borrowed_value(*s.target))
        broken("E1", "something that is no place is assigned to", span);
    if (s.op != ast::AssignOp::Assign)
        return;
    expect(s.value.get(), s.target->type, "the assigned value");
    expect_owned(s.value.get(), "the assigned value");
}

void Verifier::visit_stmt(const HirChanSend& s, source::SourceSpan span)
{
    visit(s.channel.get(), "a channel", span);
    visit(s.value.get(), "a sent value", span);
    check_sent(s.channel.get(), s.value.get(), span);
}

void Verifier::check_sent(const HirExpr* channel, const HirExpr* value,
                          source::SourceSpan span)
{
    const auto* chan =
        channel != nullptr ? as<ChanType>(channel->type) : nullptr;
    if (chan == nullptr) {
        broken("E2", "something that is no channel is sent to", span);
        return;
    }
    expect(value, chan->elem, "the sent value");
    expect_owned(value, "the sent value");
}

void Verifier::visit_stmt(const HirReturn& s, source::SourceSpan span)
{
    if (s.value != nullptr) {
        visit(s.value.get(), "the returned value", span);
        expect(s.value.get(), fn_->ret_type, "the returned value");
        expect_owned(s.value.get(), "the returned value");
    } else if (has_values(fn_->ret_type)) {
        broken("J3", "'return' without a value", span);
    }
    is_reachable_ = false;
}

void Verifier::visit_stmt(const HirBreak& s, source::SourceSpan span)
{
    if (Frame* frame = find_frame(s.label, true, "break", span))
        frame->is_left = frame->is_left || is_reachable_;
    is_reachable_ = false;
}

void Verifier::visit_stmt(const HirContinue& s, source::SourceSpan span)
{
    (void)find_frame(s.label, true, "continue", span);
    is_reachable_ = false;
}

void Verifier::visit_stmt(const HirYield& s, source::SourceSpan span)
{
    if (s.value != nullptr)
        visit(s.value.get(), "the yielded value", span);
    if (Frame* frame = find_frame(s.label, false, "yield", span)) {
        frame->is_left = frame->is_left || is_reachable_;
        if (s.value != nullptr) {
            expect(s.value.get(), frame->type, "the yielded value");
            expect_owned(s.value.get(), "the yielded value");
        } else if (has_values(frame->type)) {
            broken("J2", "'yield' without a value", span);
        }
    }
    is_reachable_ = false;
}

Verifier::Frame* Verifier::find_frame(std::string_view label, bool to_loop,
                                      std::string_view jump,
                                      source::SourceSpan span)
{
    for (std::size_t i = frames_.size(); i > 0; --i) {
        Frame& frame = frames_[i - 1];
        if (label.empty() ? frame.is_loop == to_loop : frame.label == label)
            return &frame;
    }
    broken("J1", support::format("'{}' leads nowhere", jump), span);
    return nullptr;
}

void Verifier::visit_stmt(const HirExprStmt& s, source::SourceSpan span)
{
    visit(s.expr.get(), "an expression", span);
}

void Verifier::visit_stmt(const HirFor& f, source::SourceSpan span)
{
    const std::size_t mark = declared_.size();
    if (f.init != nullptr)
        std::visit([&](const auto& s) { visit_stmt(s, f.init->span); },
                   f.init->kind);
    if (f.mode == HirFor::Mode::Range)
        check_range(f, span);
    if (f.condition != nullptr) {
        visit(f.condition.get(), "a condition", span);
        expect(f.condition.get(), mod_.types.bool_ty(), "a condition");
    }
    const bool may_end =
        is_reachable_ &&
        (f.condition != nullptr || f.mode == HirFor::Mode::Range);
    if (f.index_local.has_value())
        define(*f.index_local, span);
    if (f.item_local.has_value())
        define(*f.item_local, span);
    frames_.push_back({.label = f.label, .is_loop = true});
    visit_block(f.body.get());
    if (f.post != nullptr)
        std::visit([&](const auto& s) { visit_stmt(s, f.post->span); },
                   f.post->kind);
    const bool is_left = frames_.back().is_left;
    frames_.pop_back();
    is_reachable_ = may_end;
    visit_block(f.then_block.get());
    is_reachable_ = is_reachable_ || is_left;
    visit_block(f.finally_block.get());
    end_scope(mark);
}

void Verifier::check_range(const HirFor& f, source::SourceSpan span)
{
    visit(f.iterable.get(), "what a loop goes through", span);
    if (f.iterable == nullptr)
        return;
    const TypeId type = f.iterable->type;
    const TypeId item = f.item_local.has_value() &&
                                *f.item_local < fn_->locals.size()
                            ? fn_->locals[*f.item_local].type
                            : kInvalidTypeId;
    TypeId given = kInvalidTypeId;
    if (f.range_end != nullptr) {
        visit(f.range_end.get(), "the end of a range", span);
        expect(f.range_end.get(), type, "the end of a range");
        if (mod_.types.is_fixed_int(type))
            given = type;
    } else if (const auto* chan = as<ChanType>(type);
               chan != nullptr && f.iterable_is_channel) {
        given = chan->elem;
    } else if (const auto* array = as<ArrayType>(type)) {
        given = array->elem;
    } else if (const auto* slice = as<SliceType>(type)) {
        given = slice->elem;
    }
    if (given == kInvalidTypeId || (item != kInvalidTypeId && item != given))
        broken("E2",
               support::format("a loop over '{}' cannot give '{}'",
                               name(type), name(item)),
               span);
}

std::optional<std::string> find_broken_rule(const HirModule& mod)
{
    return Verifier(mod).run();
}

} // namespace slang::hir
