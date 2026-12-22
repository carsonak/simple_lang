/// @file
/// @brief Operators that types define, and the comparisons they get for free.

#include "outside_methods.hpp"
#include "operator_methods.hpp"

#include "slang/hir/drop_info.hpp"
#include "slang/support/format.hpp"
#include "syntax_queries.hpp"

#include <algorithm>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>
#include "slang/diag/codes.hpp"
#include "slang/ast/declarations.hpp"
#include "slang/ast/expressions.hpp"
#include "slang/ast/operators.hpp"
#include "slang/ast/statements.hpp"
#include "slang/ast/types.hpp"
#include "slang/hir/expressions.hpp"
#include "slang/hir/items.hpp"
#include "calls.hpp"

namespace slang::sema {

using namespace slang::hir;

namespace {

/// Start of the name of every operator method.
constexpr std::string_view kPrefix = "op ";
/// Name of `op -` with one operand.
constexpr std::string_view kNegate = "op unary -";

/// What makes a type an iterator.
constexpr std::string_view kNextHint =
    "it needs 'pub fun next(self: *mut Self) -> Option![T]'";

/// @brief The signature that an operator must have.
struct Form {
    std::vector<TypeId> params = {}; ///< Types of the parameters.
    TypeId ret = kInvalidTypeId;     ///< Type of the result.
    std::string_view text = {};      ///< As it is written.
};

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

    auto& types = sema_.mod_.types;
    const TypeId shared = types.intern_pointer(self, false);
    const TypeId changed = types.intern_pointer(self, true);
    Form form;
    if (m.name == "op ==") {
        form = {{shared, shared}, types.bool_ty(),
                "(self: *Self, other: *Self) -> bool"};
    } else if (m.name == "op <=>") {
        form = {{shared, shared},
                type_of(sema_.enum_name_to_type_, "std.core.Ordering"),
                "(self: *Self, other: *Self) -> Ordering"};
    } else if (m.name == "op hash") {
        const TypeId hasher =
            type_of(sema_.struct_name_to_type_, "std.core.Hasher");
        form = {{shared, types.intern_pointer(hasher, true)}, types.void_ty(),
                "(self: *Self, h: *mut Hasher)"};
    } else if (m.name == "op borrow") {
        const auto* slice = std::get_if<SliceType>(&types.get(sig.ret_type).kind);
        const bool is_view = sig.ret_type == types.str_ty() ||
                             (slice != nullptr && !slice->is_mut);
        form = {{shared}, is_view ? sig.ret_type : kInvalidTypeId,
                "(self: *Self) -> str', or '-> []T"};
    } else if (m.name.starts_with("op iter")) {
        const bool is_given = m.name == "op iter_move";
        // Whether it has 'next' is checked once all methods are known.
        const auto& made = types.get(sig.ret_type).kind;
        const bool has_methods = std::holds_alternative<StructType>(made) ||
                                 std::holds_alternative<EnumType>(made);
        form = {{is_given ? self : shared},
                has_methods ? sig.ret_type : kInvalidTypeId,
                is_given
                    ? "(self: Self) -> I', where 'I' has 'next(self: *mut I) -> "
                      "Option![T]"
                    : "(self: *Self) -> I', where 'I' has 'next(self: *mut I) -> "
                "Option![T]"};
    } else if (m.name == "op []" || m.name == "op []mut" ||
               m.name.starts_with("op deref")) {
        // Both operators of a pair lead to the same place.
        const bool is_mut = m.name.ends_with("mut");
        const bool has_key = m.name.starts_with("op [");
        const std::string_view other =
            is_mut ? read_by(m.name) : writing_operator(m.name);
        const auto* result = std::get_if<PointerType>(&types.get(sig.ret_type).kind);
        const auto pair =
            sema_.fn_sigs_.find(support::format("{}.{}", sig.owner_struct, other));
        TypeId key = sig.param_types.size() == 2 ? sig.param_types[1]
                                                 : kInvalidTypeId;
        TypeId value = result == nullptr ? kInvalidTypeId : result->pointee;
        if (pair != sema_.fn_sigs_.end() && !pair->second.is_generic) {
            const auto& made = pair->second;
            if (const auto* to = std::get_if<PointerType>(
                    &types.get(made.ret_type).kind))
                value = to->pointee;
            if (made.param_types.size() == 2)
                key = made.param_types[1];
        }
        form.params = {is_mut ? changed : shared};
        if (has_key)
            form.params.push_back(key);
        form.ret = value == kInvalidTypeId ? value
                                           : types.intern_pointer(value, is_mut);
        form.text = !has_key ? (is_mut ? "(self: *mut Self) -> *mut T"
                                       : "(self: *Self) -> *T")
                    : is_mut ? "(self: *mut Self, key: K) -> *mut V"
                             : "(self: *Self, key: K) -> *V";
    } else if (m.name == "op [..]" || m.name == "op [..]mut") {
        const bool is_mut = m.name.ends_with("mut");
        const auto* slice = std::get_if<SliceType>(&types.get(sig.ret_type).kind);
        const bool is_view = (slice != nullptr && slice->is_mut == is_mut) ||
                             (!is_mut && sig.ret_type == types.str_ty());
        form = {{is_mut ? changed : shared, types.usize_ty(), types.usize_ty()},
                is_view ? sig.ret_type : kInvalidTypeId,
                is_mut ? "(self: *mut Self, from: usize, to: usize) -> []mut T"
                       : "(self: *Self, from: usize, to: usize) -> []T"};
    } else if (m.name == kNegate || m.name == "op ~") {
        form = {{shared}, self, "(self: *Self) -> Self"};
    } else if (m.name.ends_with('=')) {
        form = {{changed, shared}, types.void_ty(),
                "(self: *mut Self, other: *Self)"};
    } else {
        form = {{shared, shared}, self, "(self: *Self, other: *Self) -> Self"};
    }
    const auto has_default = [](const ast::Param& p) {
        return p.default_value != nullptr;
    };
    if (m.generics.empty() && !m.params.empty() && m.params[0].is_self &&
        sig.param_types == form.params && sig.ret_type == form.ret &&
        std::ranges::none_of(m.params, has_default))
        return;
    const std::string_view symbol =
        m.name == kNegate ? "-" : m.name.substr(kPrefix.size());
    sema_.report_once(
        Code::S0060,
        support::format("'op {}' cannot have this signature", symbol), m.span,
        support::format("write 'op {}{}'", symbol, form.text));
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
    if (OutsideMethods::has_owner_bounds(*sig->second.ast)) {
        if (!OutsideMethods(sema_).meets_owner_bounds(method, std::nullopt))
            return {.is_declared = true};
        OutsideMethods(sema_).make_bounded_method(method, sig->second.ast->span);
    }
    return {.is_declared = true, .name = std::move(method)};
}

TypeId OperatorMethods::item_of(TypeId type, bool is_offered)
{
    const auto next = find(type, "next");
    if (next.name.empty())
        return kInvalidTypeId;
    const FnSig& sig = sema_.fn_sigs_.at(next.name);
    auto& types = sema_.mod_.types;
    const bool is_usable =
        sig.ast != nullptr && sig.ast->generics.empty() &&
        (is_offered || sig.ast->is_pub || sig.module_prefix == sema_.cur_module_prefix_);
    const auto* found = std::get_if<EnumType>(&types.get(sig.ret_type).kind);
    if (!is_usable || found == nullptr ||
        !found->name.starts_with("std.core.Option") ||
        sig.param_types != std::vector{types.intern_pointer(type, true)})
        return kInvalidTypeId;
    const auto& variants = sema_.mod_.enums[found->enum_id].variants;
    const auto some =
        std::ranges::find(variants, "Some", &HirEnumVariant::name);
    return some == variants.end() || some->payload.empty() ? kInvalidTypeId
                                                           : some->payload[0];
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

TypeId OperatorMethods::result_of(const Method& method) const
{
    return method.name.empty() ? kInvalidTypeId
                               : sema_.fn_sigs_.at(method.name).ret_type;
}

bool OperatorMethods::meets(TypeId type, Need need)
{
    const auto& types = sema_.mod_.types;
    if (type == types.error_ty() || type == types.void_ty() ||
        type == types.bool_ty() || type == types.char_ty() ||
        type == types.str_ty())
        return true;
    if (sema_.is_type_param(type))
        return sema_.has_bound(type, need == Need::Equal   ? Bound::Eq
                                     : need == Need::Order ? Bound::Ord
                                                           : Bound::Hash);
    if (types.is_fixed_int(type))
        return true;
    if (types.is_numeric(type))
        return need == Need::Equal ||
               (need == Need::Order && !types.is_float(type));
    const auto& kind = types.get(type).kind;
    if (const auto* sv = std::get_if<SimdType>(&kind)) {
        if (need == Need::Equal)
            return true;
        if (need == Need::Hash)
            return types.is_fixed_int(sv->elem);
        return false;
    }
    if (type == types.raw_ptr_ty() || std::holds_alternative<PointerType>(kind))
        return need == Need::Equal;
    if (!std::holds_alternative<StructType>(kind) &&
        !std::holds_alternative<EnumType>(kind) &&
        !std::holds_alternative<TupleType>(kind) &&
        !std::holds_alternative<ArrayType>(kind) &&
        !std::holds_alternative<SliceType>(kind))
        return false;
    // A type inside itself is as comparable as the rest of it.
    const auto entry = sema_.deciding_.emplace(type, static_cast<int>(need));
    if (!entry.second)
        return true;
    const bool result = meets_by_parts(type, need);
    sema_.deciding_.erase(entry.first);
    return result;
}

bool OperatorMethods::meets_by_parts(TypeId type, Need need)
{
    if (const Method form = find(type, "op borrow"); form.is_declared)
        return !form.name.empty() && meets(result_of(form), need);
    const Method own = find(type, need == Need::Equal   ? "op =="
                                  : need == Need::Order ? "op <=>"
                                                        : "op hash");
    if (own.is_declared)
        return !own.name.empty();
    // Equal values must have equal hashes, which only their type can promise.
    if (need == Need::Hash && find(type, "op ==").is_declared)
        return false;
    if (need != Need::Order && hides_content(type))
        return false;
    if (need == Need::Order) {
        const auto& kind = sema_.mod_.types.get(type).kind;
        if (const auto* st = std::get_if<StructType>(&kind);
            st != nullptr && !sema_.mod_.structs[st->struct_id].derives_order)
            return false;
        if (const auto* en = std::get_if<EnumType>(&kind);
            en != nullptr && !sema_.mod_.enums[en->enum_id].derives_order)
            return false;
    }
    return std::ranges::all_of(
        parts_of(type), [&](TypeId part) { return meets(part, need); });
}

bool OperatorMethods::is_equatable(TypeId type)
{
    return type != sema_.mod_.types.void_ty() && meets(type, Need::Equal);
}

bool OperatorMethods::is_ordered(TypeId type)
{
    return type != sema_.mod_.types.void_ty() && meets(type, Need::Order);
}

bool OperatorMethods::is_hashable(TypeId type)
{
    return type != sema_.mod_.types.void_ty() && meets(type, Need::Hash);
}

TypeId OperatorMethods::borrowed_type(TypeId type)
{
    const TypeId form = result_of(find(type, "op borrow"));
    if (form != kInvalidTypeId)
        return form;
    // Comparing only looks at the elements.
    const auto* slice =
        std::get_if<SliceType>(&sema_.mod_.types.get(type).kind);
    return slice != nullptr && slice->is_mut
               ? sema_.mod_.types.intern_slice(slice->elem, false)
               : type;
}

std::unique_ptr<HirExpr>
OperatorMethods::borrowed(std::unique_ptr<HirExpr> value)
{
    const Method form = find(value->type, "op borrow");
    if (form.name.empty()) {
        const TypeId type = borrowed_type(value->type);
        return sema_.wrap_implicit_conversion(std::move(value), type);
    }
    const auto span = value->span;
    std::vector<std::unique_ptr<HirExpr>> args;
    args.push_back(lend(std::move(value), false));
    return call(form.name, std::move(args), span);
}

TypeId OperatorMethods::lent_type(TypeId key)
{
    auto& types = sema_.mod_.types;
    if (key == types.error_ty())
        return key;
    if (sema_.is_type_param(key)) {
        if (sema_.has_bound(key, Bound::Copy))
            return key;
        return types.intern_type_param(
            support::format("Lent![{}]", types.to_string(key)));
    }
    if (!type_needs_drop(sema_.mod_, key) && !type_holds_mut(sema_.mod_, key))
        return key;
    const TypeId form = borrowed_type(key);
    return form != key ? form : types.intern_pointer(key, false);
}

void OperatorMethods::check_borrowed(
    const std::string& type, std::span<const ast::FunDecl* const> methods)
{
    if (module_prefix_of(type) != sema_.cur_module_prefix_)
        return;
    const auto all = OutsideMethods(sema_).methods_of(type, methods);
    const auto has = [&](std::string_view name) {
        return std::ranges::contains(all, name, &ast::FunDecl::name);
    };
    for (const ast::FunDecl* m : all) {
        const auto sig =
            sema_.fn_sigs_.find(support::format("{}.{}", type, m->name));
        if (m->name.starts_with("op iter") && sig != sema_.fn_sigs_.end() &&
            !sig->second.is_generic &&
            (std::holds_alternative<StructType>(
                 sema_.mod_.types.get(sig->second.ret_type).kind) ||
             std::holds_alternative<EnumType>(
                 sema_.mod_.types.get(sig->second.ret_type).kind)) &&
            item_of(sig->second.ret_type, true) == kInvalidTypeId)
            sema_.report_once(
                Code::S0060,
                support::format("'{}' cannot be gone through",
                                sema_.mod_.types.to_string(sig->second.ret_type)),
                m->span, std::string(kNextHint));
        const std::string_view reads = read_by(m->name);
        if (!reads.empty() && !has(reads))
            sema_.report_once(Code::S0060,
                              support::format("'{}' without '{}'", m->name, reads),
                              m->span,
                              "what can be changed can be read; define both");
        if (m->name == "op [..]" && !has("len"))
            sema_.report_once(
                Code::S0060, "'op [..]' without a method 'len'", m->span,
                "'x[a..]' ends at 'x.len()'; add 'fun len(self: *Self) -> usize'");
    }
    if (!has("op borrow"))
        return;
    for (const ast::FunDecl* m : all) {
        if (m->name == "op ==" || m->name == "op <=>" || m->name == "op hash")
            sema_.report_once(
                Code::S0061,
                support::format("'{}' beside 'op borrow'", m->name), m->span,
                "a type with 'op borrow' is compared by what that returns; "
                "leave out one of them");
    }
}

std::string OperatorMethods::hint(ast::BinaryOp op, TypeId type)
{
    using enum ast::BinaryOp;
    if (op == Eq || op == Ne)
        return why_not(type, Need::Equal);
    if (op == Lt || op == Le || op == Gt || op == Ge || op == Order)
        return why_not(type, Need::Order);
    const auto& types = sema_.mod_.types;
    const auto& kind = types.get(type).kind;
    const bool is_own = std::holds_alternative<StructType>(kind) ||
                        std::holds_alternative<EnumType>(kind);
    return is_own ? support::format("'{}' has no 'op {}'", types.to_string(type),
                                    ast::to_string(op))
                  : "";
}

std::string OperatorMethods::hash_hint(TypeId type)
{
    return why_not(type, Need::Hash);
}

std::string OperatorMethods::why_not(TypeId type, Need need)
{
    const auto& types = sema_.mod_.types;
    const auto& kind = types.get(type).kind;
    if (types.is_float(type) && need == Need::Order)
        return "a float may be NaN, which has no place in an order";
    if (types.is_float(type) && need == Need::Hash)
        return "a float may be NaN, which is not even equal to itself";
    if (std::holds_alternative<SimdType>(kind) && need == Need::Order)
        return "SIMD vectors have no total order";
    if (std::holds_alternative<SimdType>(kind) && need == Need::Hash)
        return "a float SIMD vector may hold NaN, which is not even equal to itself";
    if (std::holds_alternative<PointerType>(kind) && need == Need::Hash)
        return "a pointer is an address; use what it leads to";
    const std::string_view name = need == Need::Equal   ? "op =="
                                  : need == Need::Order ? "op <=>"
                                                        : "op hash";
    if (find(type, name).is_declared || find(type, "op borrow").is_declared)
        return "its operator asks for more of the type parameters";
    if (need == Need::Hash && find(type, "op ==").is_declared)
        return "it has an 'op ==' of its own, so it needs an 'op hash' that "
               "gives equal values the same hash";
    if (need != Need::Order && hides_content(type))
        return support::format("its fields do not say whether two values are "
                               "equal; give it an '{}'",
                               name);
    const auto entry = sema_.deciding_.emplace(type, static_cast<int>(need));
    std::string hint;
    for (const TypeId part : parts_of(type)) {
        if (!entry.second || meets(part, need))
            continue;
        const std::string deeper = why_not(part, need);
        hint = support::format("it contains '{}'{}{}", types.to_string(part),
                               deeper.empty() ? "" : ": ", deeper);
        break;
    }
    if (entry.second)
        sema_.deciding_.erase(entry.first);
    const bool is_own = std::holds_alternative<StructType>(kind) ||
                        std::holds_alternative<EnumType>(kind);
    if (hint.empty() && need == Need::Order && is_own)
        return "give it an 'op <=>', or mark it '@[derive(Ord)]' to compare its "
               "parts in order";
    return hint;
}

std::unique_ptr<HirExpr> OperatorMethods::lend(std::unique_ptr<HirExpr> place,
                                               bool is_mut)
{
    if (is_mut)
        make_writable(*place);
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
    call.returns_held = Calls(sema_).returns_held(sig);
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
    if (is_repeatable(s.target) && !calls_operator(*target)) {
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
