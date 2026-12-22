/// @file
/// @brief Implementation of the `check_types` pass.

#include "type_check.hpp"
#include "operator_methods.hpp"
#include "place.hpp"

#include <set>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <unordered_map>
#include <variant>
#include <vector>

#include "slang/hir/drop_info.hpp"
#include "slang/support/format.hpp"
#include "slang/diag/codes.hpp"
#include "slang/ast/operators.hpp"
#include "slang/ast/types.hpp"
#include "slang/hir/expressions.hpp"
#include "slang/hir/module.hpp"

namespace slang::sema {

using diag::Code;

namespace {

using namespace slang::hir;

/// @brief Walks all functions of one module.
class TypeChecker {
public:
    TypeChecker(const HirModule& mod, const TypeCompatibility& compatible,
                diag::DiagnosticEngine& diag)
        : mod_(mod), compatible_(compatible), diag_(diag)
    {
        for (const auto& fn : mod_.functions)
            functions_.emplace(fn.name, &fn);
    }

    void run();

private:
    /// @brief Construct that a `yield` may hand its value to.
    struct Target {
        std::string_view label;
        bool is_loop = false;
        TypeId type = kInvalidTypeId;
    };

    /// @brief Reports an error once, however often a generic body is instantiated.
    void mismatch(std::string message, source::SourceSpan span,
                  std::string hint = {});

    /// @brief Shows how a value becomes one of an interface.
    /// @param have Type of the value.
    /// @param want Type where it goes.
    /// @return A hint, or an empty string.
    [[nodiscard]] std::string interface_hint(TypeId have, TypeId want) const;

    /// @brief Shows the `as` that gives a value the type it needs.
    /// @param value Value of another type.
    /// @param want Type where it goes.
    /// @return A hint, or an empty string.
    [[nodiscard]] std::string conversion_hint(const HirExpr& value,
                                              TypeId want) const;

    /// @copydoc mismatch
    /// @param code Diagnostic code.
    void report(Code code, std::string message, source::SourceSpan span,
                std::string hint = {});

    /// @brief Checks a value against the type its receiver needs.
    /// @param value Value handed over; may be null.
    /// @param want Required type.
    /// @param what Subject of the error message, such as `argument 1 of 'f'`.
    void require(const HirExpr* value, TypeId want, std::string_view what);

    template <typename Kind>
    [[nodiscard]] const Kind* type_as(const HirExpr* expr) const;

    [[nodiscard]] bool is_error(const HirExpr* expr) const;

    /// @brief Reports an operand that has no such operation (`S0013`).
    void reject(const HirExpr* operand, std::string_view action,
                std::string hint = {});

    /// @brief Says how a type of the program can be used in a loop.
    /// @param type Type that cannot.
    /// @return A hint, or an empty string.
    [[nodiscard]] std::string loop_hint(TypeId type) const;

    /// @brief Checks a subscript or slice bound.
    void require_integer(const HirExpr* index);

    /// @brief Reports a change to something immutable (`S0005`).
    /// @param place Assigned or mutably borrowed expression.
    /// @param span Span of the change.
    void require_mutable(const HirExpr* place, source::SourceSpan span);

    void visit_block(const HirBlock* blk);

    void visit_all(const std::vector<std::unique_ptr<HirExpr>>& exprs);

    /// @brief Visits a block whose `yield` statements produce a @p type.
    void visit_value_block(const HirBlock* blk, std::string_view label,
                           TypeId type);

    void visit(const HirStmt* stmt);

    void visit(const HirExpr* expr);

    // ------------------------------------------------------------------
    // Statements
    // ------------------------------------------------------------------

    void check(const HirLocalInit& s, source::SourceSpan);

    void check(const HirAssign& s, source::SourceSpan);

    void check(const HirChanSend& s, source::SourceSpan);

    void check(const HirReturn& s, source::SourceSpan span);

    void check(const HirBreak& s, source::SourceSpan);

    void check(const HirContinue&, source::SourceSpan);

    void check(const HirYield& s, source::SourceSpan);

    void check(const HirExprStmt& s, source::SourceSpan);

    void check(const HirBlock& s, source::SourceSpan);

    void check(const HirFor& f, source::SourceSpan);

    // ------------------------------------------------------------------
    // Expressions
    // ------------------------------------------------------------------

    /// @brief Literals and names have nothing to check.
    template <typename T>
    void check(const T&, const HirExpr&);

    void check(const HirClosure& e, const HirExpr&);

    void check(const HirUnary& e, const HirExpr&);

    void check(const HirBinary& e, const HirExpr&);

    void check(const HirCast& e, const HirExpr&);

    void check(const HirCall& e, const HirExpr& expr);

    void check(const HirIndex& e, const HirExpr&);

    void check(const HirSlice& e, const HirExpr& expr);

    void check(const HirField& e, const HirExpr&);

    void check(const HirDeref& e, const HirExpr& expr);

    void check(const HirAddrOf& e, const HirExpr& expr);

    void check(const HirTry& e, const HirExpr&);

    void check(const HirStructLit& e, const HirExpr&);

    void check(const HirEnumLit& e, const HirExpr&);

    void check(const HirArrayLit& e, const HirExpr& expr);

    void check(const HirTupleLit& e, const HirExpr& expr);

    void check(const HirFormatExpr& e, const HirExpr&);

    void check(const HirIf& e, const HirExpr& expr);

    void check(const HirMatch& e, const HirExpr& expr);

    void check(const HirSelect& e, const HirExpr& expr);

    void check(const HirBoxAny& e, const HirExpr&);

    void check(const HirInterfaceValue& e, const HirExpr&);

    void check(const HirUnionWrap& e, const HirExpr&);

    void check(const HirBlockExpr& e, const HirExpr& expr);

    void check(const HirRegionExpr& e, const HirExpr& expr);

    const HirModule& mod_;
    const TypeCompatibility& compatible_;
    diag::DiagnosticEngine& diag_;
    std::unordered_map<std::string_view, const HirFunction*> functions_;
    std::set<std::tuple<std::uint32_t, std::size_t, std::size_t, std::string>>
        reported_;
    const HirFunction* fn_ = nullptr;
    const HirExpr* statement_ = nullptr; ///< Expression used as a statement.
    std::vector<Target> targets_;
};

void TypeChecker::run()
{
    for (const auto& fn : mod_.functions) {
        fn_ = &fn;
        targets_.clear();
        visit_block(fn.body.get());
    }
}

void TypeChecker::mismatch(std::string message, source::SourceSpan span,
              std::string hint)
{
    report(Code::S0010, std::move(message), span, std::move(hint));
}

std::string TypeChecker::interface_hint(TypeId have, TypeId want) const
{
    const auto* to = std::get_if<PointerType>(&mod_.types.get(want).kind);
    const auto* from = std::get_if<PointerType>(&mod_.types.get(have).kind);
    if (to == nullptr || !std::holds_alternative<InterfaceType>(
                             mod_.types.get(to->pointee).kind))
        return {};
    const std::string wanted = mod_.types.to_string(want);
    if (from != nullptr && from->pointee == to->pointee)
        return support::format("take a '{}' to change the value", wanted);
    return support::format("write 'x{} as {}'",
                           from != nullptr ? "" : to->is_mut ? ".&mut" : ".&",
                           wanted);
}

std::string TypeChecker::conversion_hint(const HirExpr& value,
                                          TypeId want) const
{
    const auto& to = mod_.types.get(want).kind;
    const std::string wanted = mod_.types.to_string(want);
    if (value.type == mod_.types.string_ty() &&
        want == mod_.types.str_ty())
        return "write 'x as str' to lend the text; to hand it out of the "
               "function, return a 'String'";
    if (const auto* slice = std::get_if<SliceType>(&to)) {
        const auto* array = type_as<ArrayType>(&value);
        const auto* from = type_as<SliceType>(&value);
        if ((array != nullptr && array->elem == slice->elem) ||
            (from != nullptr && from->elem == slice->elem &&
             from->is_mut))
            return support::format("write 'x as {}'", wanted);
    }
    const auto* pointer = std::get_if<PointerType>(&to);
    const auto* from = type_as<PointerType>(&value);
    if (pointer != nullptr && from != nullptr && from->is_mut &&
        from->pointee == pointer->pointee)
        return support::format("write 'x as {}'", wanted);
    return interface_hint(value.type, want);
}

void TypeChecker::report(Code code, std::string message, source::SourceSpan span,
            std::string hint)
{
    if (reported_
            .emplace(span.start.file, span.start.offset, span.length,
                     message)
            .second)
        diag_.report(code, std::move(message), span,
                     std::move(hint));
}

void TypeChecker::require(const HirExpr* value, TypeId want, std::string_view what)
{
    if (value == nullptr || want == kInvalidTypeId ||
        value->type == kInvalidTypeId)
        return;
    if (compatible_(value->type, want))
        return;
    mismatch(support::format("{} must be '{}', not '{}'", what,
                         mod_.types.to_string(want),
                         mod_.types.to_string(value->type)),
             value->span, conversion_hint(*value, want));
}

template <typename Kind>
const Kind* TypeChecker::type_as(const HirExpr* expr) const
{
    return expr != nullptr
               ? std::get_if<Kind>(&mod_.types.get(expr->type).kind)
               : nullptr;
}

bool TypeChecker::is_error(const HirExpr* expr) const
{
    return expr == nullptr || expr->type == mod_.types.error_ty();
}

void TypeChecker::reject(const HirExpr* operand, std::string_view action,
            std::string hint)
{
    if (!is_error(operand))
        report(Code::S0013,
               support::format("cannot {} a value of type '{}'", action,
                           mod_.types.to_string(operand->type)),
               operand->span, std::move(hint));
}

std::string TypeChecker::loop_hint(TypeId type) const
{
    const auto& kind = mod_.types.get(type).kind;
    if (!std::holds_alternative<StructType>(kind) &&
        !std::holds_alternative<EnumType>(kind))
        return {};
    return "its type needs 'op iter', 'op [..]', or 'pub fun next(self: "
           "*mut Self) -> Option![T]'";
}

void TypeChecker::require_integer(const HirExpr* index)
{
    if (!is_error(index) && !mod_.types.is_fixed_int(index->type))
        mismatch(support::format("an index must be an integer, not '{}'",
                             mod_.types.to_string(index->type)),
                 index->span);
}

void TypeChecker::require_mutable(const HirExpr* place, source::SourceSpan span)
{
    const ReadOnly why = find_read_only(mod_.types, *fn_, place);
    if (why.constant != nullptr) {
        report(Code::S0005,
               support::format("cannot change '{}': it is immutable",
                           *why.constant),
               span,
               why.is_global     ? "copy it into a 'var' to change the copy"
               : why.is_captured ? std::string(kCaptureHint)
                                 : "declare it with 'var'");
    } else if (const auto* call =
                   why.through == nullptr
                       ? nullptr
                       : std::get_if<HirCall>(&why.through->kind);
               call != nullptr &&
               !OperatorMethods::reading_operator(*call).empty()) {
        const std::string_view reads =
            OperatorMethods::reading_operator(*call);
        const auto* self = type_as<PointerType>(call->args[0].get());
        report(Code::S0005,
               support::format("what is in a '{}' can only be read",
                               mod_.types.to_string(self->pointee)),
               span,
               support::format("the type has no '{}'",
                               OperatorMethods::writing_operator(reads)));
    } else if (why.through != nullptr) {
        report(Code::S0005,
               support::format("cannot change a value through a '{}'",
                           mod_.types.to_string(why.through->type)),
               span,
               type_as<SliceType>(why.through) != nullptr
                   ? "take a '[]mut' slice"
                   : "take a '*mut' pointer");
    }
}

void TypeChecker::visit_block(const HirBlock* blk)
{
    if (blk == nullptr)
        return;
    for (const auto& stmt : blk->stmts)
        visit(stmt.get());
}

void TypeChecker::visit_all(const std::vector<std::unique_ptr<HirExpr>>& exprs)
{
    for (const auto& e : exprs)
        visit(e.get());
}

void TypeChecker::visit_value_block(const HirBlock* blk, std::string_view label,
                       TypeId type)
{
    targets_.push_back(Target{.label = label, .type = type});
    visit_block(blk);
    targets_.pop_back();
}

void TypeChecker::visit(const HirStmt* stmt)
{
    if (stmt == nullptr)
        return;
    std::visit([&](const auto& s) { check(s, stmt->span); }, stmt->kind);
}

void TypeChecker::visit(const HirExpr* expr)
{
    if (expr == nullptr)
        return;
    std::visit([&](const auto& e) { check(e, *expr); }, expr->kind);
}

void TypeChecker::check(const HirLocalInit& s, source::SourceSpan)
{
    visit(s.init.get());
    const HirLocal& loc = fn_->locals[s.local_id];
    require(s.init.get(), loc.type, support::format("'{}'", loc.name));
}

void TypeChecker::check(const HirAssign& s, source::SourceSpan)
{
    visit(s.target.get());
    visit(s.value.get());
    if (s.target != nullptr && !is_error(s.target.get())) {
        if (!is_borrowed_value(*s.target))
            report(Code::S0005, "only a variable, field, element, or pointee "
                            "can be assigned to",
                   s.target->span);
        else if (!std::holds_alternative<HirLocalRef>(s.target->kind))
            require_mutable(s.target.get(), s.target->span);
    }
    // Operands of compound assignments were checked like any operator.
    if (s.target != nullptr && s.op == ast::AssignOp::Assign)
        require(s.value.get(), s.target->type, "the assigned value");
}

void TypeChecker::check(const HirChanSend& s, source::SourceSpan)
{
    visit(s.channel.get());
    visit(s.value.get());
    if (const auto* ch = type_as<ChanType>(s.channel.get()))
        require(s.value.get(), ch->elem, "the sent value");
    else
        reject(s.channel.get(), "send to");
}

void TypeChecker::check(const HirReturn& s, source::SourceSpan span)
{
    visit(s.value.get());
    if (s.value != nullptr) {
        require(s.value.get(), fn_->ret_type, "the returned value");
    } else if (fn_->ret_type != mod_.types.void_ty() &&
               fn_->ret_type != mod_.types.error_ty()) {
        mismatch(support::format("'return' needs a value of type '{}'",
                             mod_.types.to_string(fn_->ret_type)),
                 span);
    }
}

void TypeChecker::check(const HirBreak& s, source::SourceSpan)
{ visit(s.value.get()); }

void TypeChecker::check(const HirContinue&, source::SourceSpan)
{}

void TypeChecker::check(const HirYield& s, source::SourceSpan)
{
    visit(s.value.get());
    for (std::size_t i = targets_.size(); i > 0; --i) {
        const Target& t = targets_[i - 1];
        if (s.label.empty() ? t.is_loop : t.label != s.label)
            continue;
        require(s.value.get(), t.type, "the yielded value");
        return;
    }
}

void TypeChecker::check(const HirExprStmt& s, source::SourceSpan)
{
    // Here, and only here, a call may produce nothing.
    statement_ = s.expr.get();
    visit(s.expr.get());
}

void TypeChecker::check(const HirBlock& s, source::SourceSpan)
{ visit_block(&s); }

void TypeChecker::check(const HirFor& f, source::SourceSpan)
{
    visit(f.init.get());
    visit(f.iterable.get());
    visit(f.range_end.get());
    visit(f.range_step.get());
    visit(f.condition.get());
    require(f.condition.get(), mod_.types.bool_ty(), "a condition");
    if (f.range_end != nullptr) {
        if (!is_error(f.iterable.get()) &&
            !mod_.types.is_fixed_int(f.iterable->type))
            reject(f.iterable.get(), "count from");
        require(f.range_end.get(), f.iterable->type, "the end of a range");
    } else if (f.iterable != nullptr &&
        type_as<ArrayType>(f.iterable.get()) == nullptr &&
        type_as<SliceType>(f.iterable.get()) == nullptr &&
        type_as<ChanType>(f.iterable.get()) == nullptr)
        reject(f.iterable.get(), "iterate over", loop_hint(f.iterable->type));
    targets_.push_back(Target{.label = f.label, .is_loop = true});
    visit(f.post.get());
    visit_block(f.body.get());
    targets_.pop_back();
    visit_block(f.then_block.get());
    visit_block(f.finally_block.get());
}

template <typename T>
void TypeChecker::check(const T&, const HirExpr&)
{
    static_assert(
        std::is_same_v<T, HirIntLit> || std::is_same_v<T, HirFloatLit> ||
        std::is_same_v<T, HirCharLit> || std::is_same_v<T, HirStringLit> ||
        std::is_same_v<T, HirBoolLit> || std::is_same_v<T, HirLocalRef> ||
        std::is_same_v<T, HirGlobalRef> ||
        std::is_same_v<T, HirArgumentRef>);
}

void TypeChecker::check(const HirClosure& e, const HirExpr&)
{ visit_all(e.captures); }

void TypeChecker::check(const HirUnary& e, const HirExpr&)
{
    const HirExpr* operand = e.operand.get();
    visit(operand);
    if (is_error(operand))
        return;
    const TypeTable& types = mod_.types;
    switch (e.op) {
    case ast::UnaryOp::Neg:
    case ast::UnaryOp::Pos:
        // Lowering checks type parameters against their bounds.
        if (!types.is_numeric(operand->type) &&
            !std::holds_alternative<SimdType>(
                types.get(operand->type).kind) &&
            !std::holds_alternative<TypeParamType>(
                types.get(operand->type).kind))
            reject(operand, "negate");
        break;
    case ast::UnaryOp::BitNot: {
        const auto* sv = std::get_if<SimdType>(&types.get(operand->type).kind);
        const bool is_int_simd =
            sv != nullptr &&
            !std::holds_alternative<FloatType>(types.get(sv->elem).kind);
        if (!types.is_fixed_int(operand->type) &&
            operand->type != types.bigint_ty() && !is_int_simd)
            reject(operand, "invert the bits of");
        break;
    }
    case ast::UnaryOp::Not:
        require(operand, types.bool_ty(), "the operand of 'not'");
        break;
    case ast::UnaryOp::Wait:
        if (type_as<TaskType>(operand) == nullptr)
            reject(operand, "wait for");
        break;
    case ast::UnaryOp::ChanRecv:
        if (type_as<ChanType>(operand) == nullptr)
            reject(operand, "receive from");
        break;
    default:
        break;
    }
}

void TypeChecker::check(const HirBinary& e, const HirExpr&)
{
    visit(e.lhs.get());
    visit(e.rhs.get());
    if (e.op == ast::BinaryOp::And || e.op == ast::BinaryOp::Or) {
        require(e.lhs.get(), mod_.types.bool_ty(), "a condition");
        require(e.rhs.get(), mod_.types.bool_ty(), "a condition");
    }
}

void TypeChecker::check(const HirCast& e, const HirExpr&)
{ visit(e.operand.get()); }

void TypeChecker::check(const HirCall& e, const HirExpr& expr)
{
    if (e.returns_nothing && &expr != statement_)
        mismatch("this call returns nothing, so it has no value to use",
                 expr.span, "call it on a line of its own");
    visit(e.callee_expr.get());
    visit(e.region_override.get());
    visit_all(e.args);
    if (const auto it = functions_.find(e.callee_name);
        it != functions_.end()) {
        const HirFunction& fn = *it->second;
        for (std::size_t i = 0; i < e.args.size() && i < fn.params.size();
             ++i) {
            const HirLocal& param = fn.locals[fn.params[i]];
            require(e.args[i].get(), param.type,
                    support::format("'{}' of '{}'", param.name,
                                    written_name(fn, mod_.types)));
        }
    } else if (e.callee_expr != nullptr || e.callee_name == kInterfaceCall) {
        const auto* ft = std::get_if<FunctionType>(
            &mod_.types
                 .get(e.callee_expr != nullptr ? e.callee_expr->type
                                               : e.type_arg)
                 .kind);
        for (std::size_t i = 0;
             ft != nullptr && i < e.args.size() && i < ft->params.size();
             ++i)
            require(e.args[i].get(), ft->params[i],
                    support::format("argument {}", i + 1));
        if (ft == nullptr)
            reject(e.callee_expr.get(), "call");
        else if (e.args.size() != ft->params.size())
            report(Code::S0016,
                   support::format("expected {} argument(s), got {}",
                               ft->params.size(), e.args.size()),
                   expr.span);
    }
}

void TypeChecker::check(const HirIndex& e, const HirExpr&)
{
    visit(e.target.get());
    visit(e.index.get());
    require_integer(e.index.get());
}

void TypeChecker::check(const HirSlice& e, const HirExpr& expr)
{
    const auto* slice =
        std::get_if<SliceType>(&mod_.types.get(expr.type).kind);
    if (slice != nullptr && slice->is_mut &&
        type_as<ArrayType>(e.target.get()) != nullptr)
        require_mutable(e.target.get(), expr.span);
    visit(e.target.get());
    visit(e.start.get());
    visit(e.end.get());
    require_integer(e.start.get());
    require_integer(e.end.get());
}

void TypeChecker::check(const HirField& e, const HirExpr&)
{ visit(e.target.get()); }

void TypeChecker::check(const HirDeref& e, const HirExpr& expr)
{
    visit(e.target.get());
    // Lending it again, and calling its methods, need no such node.
    if (std::holds_alternative<InterfaceType>(mod_.types.get(expr.type).kind))
        report(Code::S0062,
               support::format("the value behind a '{}' cannot be read or "
                               "replaced, only lent",
                               mod_.types.to_string(e.target->type)),
               expr.span, "its type is not known here; call its methods");
}

void TypeChecker::check(const HirAddrOf& e, const HirExpr& expr)
{
    visit(e.target.get());
    if (e.is_mut)
        require_mutable(e.target.get(), expr.span);
}

void TypeChecker::check(const HirTry& e, const HirExpr&)
{ visit(e.target.get()); }

void TypeChecker::check(const HirStructLit& e, const HirExpr&)
{
    visit_all(e.fields);
    const auto& fields = mod_.structs[e.struct_id].fields;
    for (std::size_t i = 0; i < e.fields.size() && i < fields.size(); ++i)
        require(e.fields[i].get(), fields[i].type,
                support::format("field '{}'", fields[i].name));
}

void TypeChecker::check(const HirEnumLit& e, const HirExpr&)
{
    visit_all(e.payload);
    const auto& variant = mod_.enums[e.enum_id].variants[e.variant_index];
    for (std::size_t i = 0;
         i < e.payload.size() && i < variant.payload.size(); ++i)
        require(e.payload[i].get(), variant.payload[i],
                support::format("the value in '{}'", variant.name));
}

void TypeChecker::check(const HirArrayLit& e, const HirExpr& expr)
{
    visit_all(e.elements);
    const auto& kind = mod_.types.get(expr.type).kind;
    TypeId elem = kInvalidTypeId;
    if (const auto* arr = std::get_if<ArrayType>(&kind))
        elem = arr->elem;
    else if (const auto* sl = std::get_if<SliceType>(&kind))
        elem = sl->elem;
    for (const auto& value : e.elements)
        require(value.get(), elem, "an array element");
}

void TypeChecker::check(const HirTupleLit& e, const HirExpr& expr)
{
    visit_all(e.elements);
    const auto* tt =
        std::get_if<TupleType>(&mod_.types.get(expr.type).kind);
    for (std::size_t i = 0;
         tt != nullptr && i < e.elements.size() && i < tt->elems.size();
         ++i)
        require(e.elements[i].get(), tt->elems[i],
                support::format("tuple element {}", i));
}

void TypeChecker::check(const HirFormatExpr& e, const HirExpr&)
{
    for (const auto& part : e.parts)
        visit(part.expr.get());
}

void TypeChecker::check(const HirIf& e, const HirExpr& expr)
{
    for (const auto& br : e.branches) {
        visit(br.condition.get());
        require(br.condition.get(), mod_.types.bool_ty(), "a condition");
        visit_value_block(br.body.get(), e.label, expr.type);
    }
    visit_value_block(e.else_block.get(), e.label, expr.type);
}

void TypeChecker::check(const HirMatch& e, const HirExpr& expr)
{
    visit(e.scrutinee.get());
    for (const auto& arm : e.arms)
        visit_value_block(arm.body.get(), e.label, expr.type);
}

void TypeChecker::check(const HirSelect& e, const HirExpr& expr)
{
    for (const auto& arm : e.arms) {
        visit(arm.chan.get());
        visit(arm.send_val.get());
        if (arm.chan != nullptr && type_as<ChanType>(arm.chan.get()) == nullptr)
            reject(arm.chan.get(), arm.kind == HirSelectArmKind::Send
                                       ? "send to"
                                       : "receive from");
        require(arm.send_val.get(), arm.elem_type, "the sent value");
        visit_value_block(arm.body.get(), {}, expr.type);
    }
}

void TypeChecker::check(const HirBoxAny& e, const HirExpr&)
{ visit(e.value.get()); }

void TypeChecker::check(const HirInterfaceValue& e, const HirExpr&)
{
    visit(e.value.get());
}

void TypeChecker::check(const HirUnionWrap& e, const HirExpr&)
{ visit(e.value.get()); }

void TypeChecker::check(const HirBlockExpr& e, const HirExpr& expr)
{
    visit_value_block(e.body.get(), e.label, expr.type);
}

void TypeChecker::check(const HirRegionExpr& e, const HirExpr& expr)
{
    visit(e.cap.get());
    visit(e.from.get());
    visit_value_block(e.body.get(), e.label, expr.type);
}

} // namespace

void check_types(const HirModule& mod, const TypeCompatibility& compatible,
                 diag::DiagnosticEngine& diag)
{
    TypeChecker(mod, compatible, diag).run();
}

} // namespace slang::sema
