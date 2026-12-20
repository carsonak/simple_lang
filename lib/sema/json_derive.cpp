/// @file
/// @brief Implementation of the `derive_to_json` expansion.

#include "json_derive.hpp"

#include "slang/support/format.hpp"

#include <variant>
#include "slang/ast/expressions.hpp"
#include "slang/ast/patterns.hpp"
#include "slang/ast/statements.hpp"
#include "slang/ast/types.hpp"
#include "slang/hir/module.hpp"

namespace slang::sema {

using namespace hir;

namespace {

/// @brief Builds syntax nodes that all carry the same span.
class CodeBuilder {
public:
    CodeBuilder(ast::BumpArena& arena, source::SourceSpan span)
        : arena_(arena), span_(span)
    {
    }

    /// @brief Wraps one expression kind in a node.
    const ast::Expr* expr(ast::Expr::Kind kind)
    {
        return arena_.make<ast::Expr>(
            ast::Expr{.span = span_, .kind = std::move(kind)});
    }

    /// @brief Builds `target.name`.
    const ast::Expr* field(const ast::Expr* target, std::string_view name)
    {
        return expr(ast::FieldExpr{
            .target = target, .field = arena_.intern(name), .generic_args = {}});
    }

    /// @brief Builds `target.&`.
    const ast::Expr* address(const ast::Expr* target)
    {
        return expr(ast::AddrOfExpr{.target = target, .is_mut = false});
    }

    /// @brief Builds `name`.
    const ast::Expr* ident(std::string_view name)
    {
        return expr(
            ast::IdentExpr{.name = arena_.intern(name), .generic_args = {}});
    }

    /// @brief Builds `operand as name`.
    const ast::Expr* cast(const ast::Expr* operand, std::string_view name)
    {
        return expr(
            ast::CastExpr{.operand = operand, .target_type = type(name)});
    }

    /// @brief Builds a type name.
    const ast::TypeNode* type(std::string_view name)
    {
        std::vector<std::string_view> path{arena_.intern(name)};
        return arena_.make<ast::TypeNode>(ast::TypeNode{
            .span = span_,
            .kind = ast::NamedType{.path = arena_.alloc_span(path),
                                   .generic_args = {}}});
    }

    /// @brief Builds `callee(args...)?`.
    const ast::Expr* try_call(const ast::Expr* callee,
                              std::vector<const ast::Expr*> args)
    {
        return expr(ast::TryExpr{
            .target = expr(ast::CallExpr{.callee = callee,
                                         .options = {},
                                         .args = arena_.alloc_span(args)})});
    }

    /// @brief Builds `{ exprs[0]; exprs[1]; ... }`.
    const ast::BlockStmt* block(const std::vector<const ast::Expr*>& exprs)
    {
        std::vector<const ast::Stmt*> stmts;
        stmts.reserve(exprs.size());
        for (const ast::Expr* e : exprs) {
            stmts.push_back(arena_.make<ast::Stmt>(
                ast::Stmt{.span = span_, .kind = ast::ExprStmt{.expr = e}}));
        }
        return arena_.make<ast::BlockStmt>(
            ast::BlockStmt{.label = {},
                           .stmts = arena_.alloc_span(stmts),
                           .span = span_});
    }

    /// @brief Builds `match scrutinee { binding: types[0] => blocks[0] ... }`.
    const ast::Expr*
    match_types(const ast::Expr* scrutinee, std::string_view binding,
                const std::vector<std::string>& types,
                const std::vector<const ast::BlockStmt*>& blocks)
    {
        std::vector<ast::MatchArm> arms;
        for (std::size_t i = 0; i < types.size(); ++i) {
            const auto* pattern = arena_.make<ast::Pattern>(ast::Pattern{
                .span = span_,
                .kind = ast::TypePattern{.binding = arena_.intern(binding),
                                         .type = type(types[i])}});
            arms.push_back(ast::MatchArm{.pattern = pattern,
                                         .block_body = blocks[i],
                                         .expr_body = nullptr,
                                         .span = span_});
        }
        return expr(ast::MatchExpr{.label = {},
                                   .scrutinee = scrutinee,
                                   .arms = arena_.alloc_span(arms)});
    }

    /// @brief Builds `"text"`.
    const ast::Expr* text(std::string_view value)
    {
        return expr(ast::StringLitExpr{.value = arena_.intern(value)});
    }

    /// @brief Builds `match scrutinee { names[0](bindings[0]...) => blocks[0] ... }`.
    const ast::Expr*
    match_variants(const ast::Expr* scrutinee,
                   const std::vector<std::string_view>& names,
                   const std::vector<std::vector<std::string_view>>& bindings,
                   const std::vector<const ast::BlockStmt*>& blocks)
    {
        const auto path_pattern = [this](std::string_view name,
                                         std::vector<const ast::Pattern*> subs) {
            std::vector<std::string_view> path{arena_.intern(name)};
            const bool has_parens = !subs.empty();
            return arena_.make<ast::Pattern>(ast::Pattern{
                .span = span_,
                .kind = ast::PathPattern{.path = arena_.alloc_span(path),
                                         .subpatterns = arena_.alloc_span(subs),
                                         .has_parens = has_parens}});
        };
        std::vector<ast::MatchArm> arms;
        for (std::size_t i = 0; i < names.size(); ++i) {
            std::vector<const ast::Pattern*> subs;
            for (const std::string_view binding : bindings[i])
                subs.push_back(path_pattern(binding, {}));
            arms.push_back(
                ast::MatchArm{.pattern = path_pattern(names[i], std::move(subs)),
                              .block_body = blocks[i],
                              .expr_body = nullptr,
                              .span = span_});
        }
        return expr(ast::MatchExpr{.label = {},
                                   .scrutinee = scrutinee,
                                   .arms = arena_.alloc_span(arms)});
    }

private:
    ast::BumpArena& arena_;
    source::SourceSpan span_;
};

/// @brief Names the method of the writer for a scalar type, with the type its
///        argument must be converted to.
/// @return Empty method name when @p id is not a scalar.
std::pair<std::string_view, std::string_view> scalar_method(const TypeTable& types,
                                                            TypeId id)
{
    if (id == types.str_ty())
        return {"write_str", ""};
    if (id == types.string_ty())
        return {"write_str", "str"};
    if (id == types.bool_ty())
        return {"write_bool", ""};
    if (id == types.bigint_ty())
        return {"write_bigint", ""};
    if (id == types.f64_ty())
        return {"write_f64", ""};
    if (id == types.f32_ty())
        return {"write_f64", "f64"};
    const auto& kind = types.get(id).kind;
    if (const auto* s = std::get_if<SignedIntType>(&kind); s && s->bits <= 64)
        return {"write_i64", "i64"};
    if (const auto* u = std::get_if<UnsignedIntType>(&kind); u && u->bits <= 64)
        return {"write_u64", "u64"};
    return {};
}

} // namespace

JsonDerivation derive_json(ast::BumpArena& arena, const HirModule& mod,
                           const JsonDeriveQueries& queries,
                           const ast::Expr* writer, const ast::Expr* value,
                           TypeId type, source::SourceSpan span)
{
    CodeBuilder b(arena, span);
    JsonDerivation out;

    const ast::Expr* place = value;
    while (const auto* ptr = std::get_if<PointerType>(&mod.types.get(type).kind)) {
        place = b.expr(ast::DerefExpr{.target = place});
        type = ptr->pointee;
    }

    std::vector<const ast::Expr*> steps;
    const auto on_writer = [&](std::string_view method,
                               std::vector<const ast::Expr*> args) {
        steps.push_back(b.try_call(b.field(writer, method), std::move(args)));
    };
    const auto finish = [&] {
        out.code =
            b.expr(ast::BlockExpr{.label = {}, .block = b.block(steps)});
        return out;
    };

    if (const auto [method, cast] = scalar_method(mod.types, type);
        !method.empty()) {
        on_writer(method, {cast.empty() ? place : b.cast(place, cast)});
        return finish();
    }
    if (type == mod.types.void_ty()) {
        on_writer("write_null", {});
        return finish();
    }

    // Copied: building code never changes the table, but keeps this obvious.
    const auto kind = mod.types.get(type).kind;
    if (std::holds_alternative<SliceType>(kind) ||
        std::holds_alternative<ArrayType>(kind)) {
        const auto* all = b.expr(
            ast::SliceExpr{.target = place, .start = nullptr, .end = nullptr});
        steps.push_back(b.try_call(b.ident("write_slice"), {writer, all}));
        return finish();
    }
    if (const auto* tup = std::get_if<TupleType>(&kind)) {
        on_writer("begin_array", {});
        for (std::size_t i = 0; i < tup->elems.size(); ++i)
            on_writer("write", {b.address(b.field(place, std::to_string(i)))});
        on_writer("end_array", {});
        return finish();
    }
    if (const auto* un = std::get_if<UnionType>(&kind)) {
        std::vector<std::string> names;
        std::vector<const ast::BlockStmt*> arms;
        for (std::size_t i = 0; i < un->members.size(); ++i) {
            // `$` cannot appear in source, so these cannot hide a real type.
            names.push_back(support::format("$json{}", i));
            out.type_names.emplace_back(names.back(), un->members[i]);
            arms.push_back(b.block({b.try_call(
                b.field(writer, "write"), {b.address(b.ident("$member"))})}));
        }
        steps.push_back(b.match_types(place, "$member", names, arms));
        return finish();
    }

    std::string_view name;
    const auto* st = std::get_if<StructType>(&kind);
    if (st != nullptr)
        name = st->name;
    else if (const auto* en = std::get_if<EnumType>(&kind))
        name = en->name;
    else
        return out;

    if (queries.has_to_json(name)) {
        steps.push_back(b.try_call(b.field(place, "to_json"), {writer}));
        return finish();
    }

    const std::string_view base = queries.generic_base(type);
    std::string_view helper;
    if (name == "std.json.JsonValue")
        helper = "write_value";
    else if (base == "std.core.Option")
        helper = "write_option";
    else if (base == "std.collections.Vec")
        helper = "write_vec";
    else if (base == "std.collections.HashMap" &&
             queries.first_arg(type) == mod.types.str_ty())
        helper = "write_map";
    else if (base == "std.collections.HashMap" &&
             queries.first_arg(type) == mod.types.string_ty())
        helper = "write_string_map";
    if (!helper.empty()) {
        steps.push_back(
            b.try_call(b.ident(helper), {writer, b.address(place)}));
        return finish();
    }

    // Fields of other std types are internals such as raw buffers.
    if (name.starts_with("std."))
        return out;
    if (st == nullptr) {
        // `{"type": "Variant", "value": ...}`: the value is left out for a
        // variant that holds nothing, and is an array for several values.
        const auto& variants =
            mod.enums[std::get<EnumType>(kind).enum_id].variants;
        std::vector<std::string_view> names;
        std::vector<std::vector<std::string_view>> bindings;
        std::vector<const ast::BlockStmt*> arms;
        for (const auto& variant : variants) {
            std::vector<std::string_view> held;
            for (std::size_t i = 0; i < variant.payload.size(); ++i) {
                // `$` cannot appear in source, so these hide nothing.
                held.push_back(arena.intern(support::format("$held{}", i)));
            }
            std::vector<const ast::Expr*> calls;
            const auto call = [&](std::string_view method,
                                  std::vector<const ast::Expr*> args) {
                calls.push_back(
                    b.try_call(b.field(writer, method), std::move(args)));
            };
            call("begin_object", {});
            call("field", {b.text("type"), b.text(variant.name)});
            if (held.size() == 1) {
                call("field",
                     {b.text("value"), b.address(b.ident(held.front()))});
            } else if (held.size() > 1) {
                call("key", {b.text("value")});
                call("begin_array", {});
                for (const std::string_view binding : held)
                    call("write", {b.address(b.ident(binding))});
                call("end_array", {});
            }
            call("end_object", {});
            names.push_back(variant.name);
            bindings.push_back(std::move(held));
            arms.push_back(b.block(calls));
        }
        steps.push_back(b.match_variants(place, names, bindings, arms));
        return finish();
    }
    on_writer("begin_object", {});
    const HirStruct& owner = mod.structs[st->struct_id];
    for (const auto& f : owner.fields) {
        const ast::Expr* member = b.field(place, f.name);
        on_writer("field", {b.expr(ast::StringLitExpr{
                                .value = arena.intern(f.name)}),
                            // A packed field has no address; it is small.
                            owner.is_packed ? member : b.address(member)});
    }
    on_writer("end_object", {});
    return finish();
}

} // namespace slang::sema
