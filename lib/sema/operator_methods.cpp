/// @file
/// @brief Operators that types define, and the comparisons they get for free.

#include "operator_methods.hpp"

#include "slang/support/format.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace slang::sema {

using namespace slang::hir;

namespace {

/// Start of the name of every operator method.
constexpr std::string_view kPrefix = "op ";
/// Name of `op -` with one operand.
constexpr std::string_view kNegate = "op unary -";

/// @brief Returns whether evaluating an expression twice is the same as once.
/// @param expr Target of an assignment, or an index in it.
/// @return `true` when it calls nothing.
bool is_repeatable(const ast::Expr* expr)
{
    if (const auto* field = std::get_if<ast::FieldExpr>(&expr->kind))
        return is_repeatable(field->target);
    if (const auto* deref = std::get_if<ast::DerefExpr>(&expr->kind))
        return is_repeatable(deref->target);
    if (const auto* index = std::get_if<ast::IndexExpr>(&expr->kind))
        return is_repeatable(index->target) && is_repeatable(index->index);
    return std::holds_alternative<ast::IdentExpr>(expr->kind) ||
           std::holds_alternative<ast::SelfExpr>(expr->kind) ||
           std::holds_alternative<ast::IntLitExpr>(expr->kind);
}

} // namespace

const ast::Attribute*
OperatorMethods::derive_mark(std::span<const ast::Attribute> attrs)
{
    const auto mark = std::ranges::find(attrs, "derive", &ast::Attribute::name);
    return mark == attrs.end() || mark->arg != "Ord" ? nullptr : &*mark;
}

void OperatorMethods::report_underived(TypeId type, source::SourceSpan span)
{
    sema_.report_once(Code::S0052,
                      support::format("'{}' cannot be ordered by its parts",
                                      sema_.mod_.types.to_string(type)),
                      span, hint(ast::BinaryOp::Order, type));
}

void OperatorMethods::check_signature(const FnSig& sig)
{
    if (sig.ast == nullptr || !sig.ast->name.starts_with(kPrefix))
        return;
    const ast::FunDecl& m = *sig.ast;
    const auto type_of = [](const auto& types, const std::string& name) {
        const auto it = types.find(name);
        return it == types.end() ? kInvalidTypeId : it->second;
    };
    TypeId self = type_of(sema_.struct_name_to_type_, sig.owner_struct);
    if (self == kInvalidTypeId)
        self = type_of(sema_.enum_name_to_type_, sig.owner_struct);

    const bool is_unary = m.name == kNegate || m.name == "op ~";
    const bool is_equal = m.name == "op ==";
    const bool is_order = m.name == "op <=>";
    const bool changes = !is_equal && !is_order && m.name.ends_with('=');
    const std::string_view symbol =
        m.name == kNegate ? "-" : m.name.substr(kPrefix.size());

    auto& types = sema_.mod_.types;
    const TypeId ret =
        is_equal   ? types.bool_ty()
        : is_order ? type_of(sema_.enum_name_to_type_, "std.core.Ordering")
        : changes  ? types.void_ty()
                   : self;
    std::vector<TypeId> params{types.intern_pointer(self, changes)};
    if (!is_unary)
        params.push_back(types.intern_pointer(self, false));
    const auto has_default = [](const ast::Param& p) {
        return p.default_value != nullptr;
    };
    if (m.generics.empty() && !m.params.empty() && m.params[0].is_self &&
        sig.param_types == params && sig.ret_type == ret &&
        std::ranges::none_of(m.params, has_default))
        return;
    sema_.report_once(
        Code::S0060,
        support::format("'op {}' cannot have this signature", symbol), m.span,
        support::format("write 'op {}(self: *{}Self{}){}'", symbol,
                        changes ? "mut " : "", is_unary ? "" : ", other: *Self",
                        is_equal   ? " -> bool"
                        : is_order ? " -> Ordering"
                        : changes  ? ""
                                   : " -> Self"));
}

OperatorMethods::Method OperatorMethods::find(TypeId type, std::string_view name)
{
    const auto& kind = sema_.mod_.types.get(type).kind;
    const auto* st = std::get_if<StructType>(&kind);
    const auto* en = std::get_if<EnumType>(&kind);
    if (st == nullptr && en == nullptr)
        return {};
    std::string method = support::format(
        "{}.{}", st != nullptr ? st->name : en->name, name);
    const auto sig = sema_.fn_sigs_.find(method);
    if (sig == sema_.fn_sigs_.end())
        return {};
    if (ModuleAnalyzer::has_owner_bounds(*sig->second.ast)) {
        if (!sema_.meets_owner_bounds(method, std::nullopt))
            return {.is_declared = true};
        sema_.make_bounded_method(method, sig->second.ast->span);
    }
    return {.is_declared = true, .name = std::move(method)};
}

std::vector<TypeId> OperatorMethods::parts_of(TypeId type) const
{
    const auto& kind = sema_.mod_.types.get(type).kind;
    std::vector<TypeId> parts;
    if (const auto* st = std::get_if<StructType>(&kind)) {
        for (const auto& field : sema_.mod_.structs[st->struct_id].fields)
            parts.push_back(field.type);
    } else if (const auto* en = std::get_if<EnumType>(&kind)) {
        for (const auto& variant : sema_.mod_.enums[en->enum_id].variants)
            parts.insert(parts.end(), variant.payload.begin(),
                         variant.payload.end());
    } else if (const auto* tuple = std::get_if<TupleType>(&kind)) {
        parts = tuple->elems;
    } else if (const auto* array = std::get_if<ArrayType>(&kind)) {
        parts = {array->elem};
    } else if (const auto* slice = std::get_if<SliceType>(&kind)) {
        parts = {slice->elem};
    }
    return parts;
}

bool OperatorMethods::hides_content(TypeId type) const
{
    const auto* st =
        std::get_if<StructType>(&sema_.mod_.types.get(type).kind);
    if (st == nullptr)
        return false;
    const HirStruct& owner = sema_.mod_.structs[st->struct_id];
    return owner.is_cell ||
           std::ranges::contains(owner.fields, sema_.mod_.types.raw_ptr_ty(),
                                 &HirStructField::type);
}

bool OperatorMethods::meets(TypeId type, Need need, std::set<TypeId>& seen)
{
    const auto& types = sema_.mod_.types;
    if (type == types.error_ty() || type == types.void_ty() ||
        type == types.bool_ty() || type == types.char_ty() ||
        type == types.str_ty() || type == types.string_ty())
        return true;
    if (sema_.is_type_param(type))
        return sema_.has_bound(type, need == Need::Equal ? Bound::Eq : Bound::Ord);
    if (types.is_numeric(type))
        return need == Need::Equal || !types.is_float(type);
    const auto& kind = types.get(type).kind;
    if (type == types.raw_ptr_ty() || std::holds_alternative<PointerType>(kind))
        return need == Need::Equal;

    const bool is_struct = std::holds_alternative<StructType>(kind);
    const bool is_enum = std::holds_alternative<EnumType>(kind);
    if (!is_struct && !is_enum && !std::holds_alternative<TupleType>(kind) &&
        !std::holds_alternative<ArrayType>(kind) &&
        !std::holds_alternative<SliceType>(kind))
        return false;
    const Method own = find(type, need == Need::Equal ? "op ==" : "op <=>");
    if (own.is_declared)
        return !own.name.empty();
    if (need == Need::Equal && hides_content(type))
        return false;
    if (need == Need::Order) {
        if (const auto* st = std::get_if<StructType>(&kind);
            st != nullptr && !sema_.mod_.structs[st->struct_id].derives_order)
            return false;
        if (const auto* en = std::get_if<EnumType>(&kind);
            en != nullptr && !sema_.mod_.enums[en->enum_id].derives_order)
            return false;
    }
    // A type inside itself is as comparable as the rest of it.
    if (!seen.insert(type).second)
        return true;
    return std::ranges::all_of(
        parts_of(type), [&](TypeId part) { return meets(part, need, seen); });
}

bool OperatorMethods::is_equatable(TypeId type)
{
    std::set<TypeId> seen;
    return type != sema_.mod_.types.void_ty() && meets(type, Need::Equal, seen);
}

bool OperatorMethods::is_ordered(TypeId type)
{
    std::set<TypeId> seen;
    return type != sema_.mod_.types.void_ty() && meets(type, Need::Order, seen);
}

std::string OperatorMethods::hint(ast::BinaryOp op, TypeId type)
{
    using enum ast::BinaryOp;
    const auto& types = sema_.mod_.types;
    const auto& kind = types.get(type).kind;
    const bool is_own = std::holds_alternative<StructType>(kind) ||
                        std::holds_alternative<EnumType>(kind);
    const bool is_equal = op == Eq || op == Ne;
    const bool is_order =
        op == Lt || op == Le || op == Gt || op == Ge || op == Order;
    if (!is_equal && !is_order)
        return is_own ? support::format("'{}' has no 'op {}'",
                                        types.to_string(type), ast::to_string(op))
                      : "";
    if (is_order && types.is_float(type))
        return "a float may be NaN, which has no place in an order";
    const std::string_view name = is_equal ? "op ==" : "op <=>";
    if (find(type, name).is_declared)
        return support::format("its '{}' asks for more of the type parameters",
                               name);
    if (is_equal && hides_content(type))
        return "its fields do not say whether two values are equal; "
               "give it an 'op =='";
    for (const TypeId part : parts_of(type)) {
        std::set<TypeId> seen{type};
        if (!meets(part, is_equal ? Need::Equal : Need::Order, seen)) {
            const std::string deeper = hint(op, part);
            return support::format("it contains '{}'{}{}", types.to_string(part),
                                   deeper.empty() ? "" : ": ", deeper);
        }
    }
    if (is_order && is_own)
        return "give it an 'op <=>', or mark it '@[derive(Ord)]' to compare its "
               "parts in order";
    return "";
}

std::unique_ptr<HirExpr> OperatorMethods::lend(std::unique_ptr<HirExpr> place,
                                               bool is_mut)
{
    sema_.require_address(*place);
    const TypeId type = sema_.mod_.types.intern_pointer(place->type, is_mut);
    const auto span = place->span;
    return std::make_unique<HirExpr>(HirExpr{
        .type = type,
        .span = span,
        .kind = HirAddrOf{.target = std::move(place), .is_mut = is_mut},
    });
}

std::unique_ptr<HirExpr>
OperatorMethods::call(const std::string& method,
                      std::vector<std::unique_ptr<HirExpr>> args,
                      source::SourceSpan span)
{
    const FnSig& sig = sema_.fn_sigs_.at(method);
    HirCall call;
    call.callee_name = method;
    call.args = std::move(args);
    call.returns_nothing = sig.ast->ret_type == nullptr;
    sema_.call_edges_[sema_.cur_fn_->name].insert(method);
    return std::make_unique<HirExpr>(
        HirExpr{.type = sig.ret_type, .span = span, .kind = std::move(call)});
}

std::unique_ptr<HirExpr>
OperatorMethods::lower_binary(ast::BinaryOp op, std::unique_ptr<HirExpr>& lhs,
                              std::unique_ptr<HirExpr>& rhs,
                              source::SourceSpan span)
{
    using enum ast::BinaryOp;
    if (lhs->type != rhs->type || op == Eq || op == Order)
        return nullptr;
    const Method own =
        find(lhs->type, support::format("op {}", ast::to_string(op)));
    if (own.name.empty())
        return nullptr;
    std::vector<std::unique_ptr<HirExpr>> args;
    args.push_back(lend(std::move(lhs), false));
    args.push_back(lend(std::move(rhs), false));
    return call(own.name, std::move(args), span);
}

std::unique_ptr<HirExpr>
OperatorMethods::lower_unary(ast::UnaryOp op, std::unique_ptr<HirExpr>& operand,
                             source::SourceSpan span)
{
    if (op != ast::UnaryOp::Neg && op != ast::UnaryOp::BitNot)
        return nullptr;
    const Method own =
        find(operand->type, op == ast::UnaryOp::Neg ? kNegate : "op ~");
    if (own.name.empty())
        return nullptr;
    std::vector<std::unique_ptr<HirExpr>> args;
    args.push_back(lend(std::move(operand), false));
    return call(own.name, std::move(args), span);
}

std::unique_ptr<HirStmt>
OperatorMethods::lower_assign(const ast::AssignStmt& s,
                              std::unique_ptr<HirExpr>& target,
                              std::unique_ptr<HirExpr>& value,
                              source::SourceSpan span)
{
    if (s.op == ast::AssignOp::Assign || target->type != value->type)
        return nullptr;
    const std::string_view symbol =
        ast::to_string(ast::compound_operator(s.op));
    // As for numbers, the value is computed first, and then the place found.
    const auto value_first = [&](const std::string& method,
                                 std::unique_ptr<HirExpr> lhs,
                                 std::unique_ptr<HirExpr> rhs) {
        std::vector<std::unique_ptr<HirExpr>> args;
        args.push_back(std::move(lhs));
        args.push_back(std::move(rhs));
        auto result = call(method, std::move(args), span);
        std::get<HirCall>(result->kind).order = {1, 0};
        return result;
    };
    if (const Method own = find(target->type, support::format("op {}=", symbol));
        !own.name.empty()) {
        const auto* local = std::get_if<HirLocalRef>(&target->kind);
        if (local != nullptr && sema_.local_states_[local->local_id].is_const)
            return std::make_unique<HirStmt>(HirStmt{
                .span = span,
                .kind = HirExprStmt{.expr = std::move(value)}}); // Reported.
        auto changed = lend(std::move(target), true);
        return std::make_unique<HirStmt>(HirStmt{
            .span = span,
            .kind = HirExprStmt{.expr = value_first(own.name, std::move(changed),
                                                    lend(std::move(value), false))},
        });
    }
    const Method own = find(target->type, support::format("op {}", symbol));
    if (own.name.empty())
        return nullptr;

    // `a = a + b`
    const TypeId type = target->type;
    if (is_repeatable(s.target)) {
        auto read = lend(sema_.lower_expr(s.target, kInvalidTypeId), false);
        return std::make_unique<HirStmt>(HirStmt{
            .span = span,
            .kind = HirAssign{.op = ast::AssignOp::Assign,
                              .target = std::move(target),
                              .value = value_first(own.name, std::move(read),
                                                   lend(std::move(value), false))},
        });
    }
    // A target that calls something is found once, and kept as a pointer.
    HirBlock block;
    block.is_scope = false;
    const auto keep = [&](std::string_view name, std::unique_ptr<HirExpr> init) {
        const TypeId pointer = init->type;
        const LocalId id =
            sema_.declare_local(name, pointer, true, false, span, std::nullopt,
                                std::nullopt, std::nullopt);
        block.stmts.push_back(std::make_unique<HirStmt>(HirStmt{
            .span = span,
            .kind = HirLocalInit{.local_id = id, .init = std::move(init)}}));
        return [id, pointer, span, name = std::string(name)] {
            return std::make_unique<HirExpr>(HirExpr{
                .type = pointer,
                .span = span,
                .kind = HirLocalRef{.local_id = id, .name = name},
            });
        };
    };
    const auto added = keep("__value", lend(std::move(value), false));
    const auto place = keep("__target", lend(std::move(target), true));
    const auto at_place = [&] {
        return std::make_unique<HirExpr>(HirExpr{
            .type = type, .span = span, .kind = HirDeref{.target = place()}});
    };
    auto changed = at_place();
    block.stmts.push_back(std::make_unique<HirStmt>(HirStmt{
        .span = span,
        .kind = HirAssign{.op = ast::AssignOp::Assign,
                          .target = std::move(changed),
                          .value = value_first(own.name, lend(at_place(), false),
                                               added())},
    }));
    return std::make_unique<HirStmt>(
        HirStmt{.span = span, .kind = std::move(block)});
}

} // namespace slang::sema
