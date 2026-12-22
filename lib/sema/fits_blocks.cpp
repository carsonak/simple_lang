/// @file
/// @brief `fits I for T { ... }` blocks, interfaces in patterns, and `fits`
///        tests.

#include "bounds.hpp"
#include "calls.hpp"
#include "interface_values.hpp"

#include "slang/support/format.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <map>
#include <string>
#include <string_view>
#include <variant>
#include <vector>
#include "slang/diag/codes.hpp"
#include "slang/ast/declarations.hpp"
#include "slang/ast/expressions.hpp"
#include "slang/ast/patterns.hpp"
#include "slang/ast/types.hpp"
#include "slang/hir/expressions.hpp"

namespace slang::sema {

using namespace slang::hir;

void InterfaceValues::check_fits_blocks(
    std::span<const ast::Program* const> programs,
    std::span<const ImportedModule> imports)
{
    for (const auto& imp : imports)
        for (const ast::Program* prog : imp.programs)
            for (const ast::FitsDecl& fits : prog->fits)
                check_fits(fits, imp.canonical_name);
    for (const ast::Program* prog : programs)
        for (const ast::FitsDecl& fits : prog->fits)
            check_fits(fits, {});
}

void InterfaceValues::check_fits(const ast::FitsDecl& fits, const std::string& prefix)
{
    ModuleAnalyzer& s = sema_;
    if (fits.iface == nullptr || fits.owner.empty())
        return;
    const ScopedModulePrefix in_module(s.cur_module_prefix_, prefix);
    const auto outer_bounds = s.param_bounds_;
    std::map<std::string, TypeId> env;
    (void)Bounds(s).declare_params(fits.owner_generics, env);
    const auto bound = Bounds(s).resolve_bound(fits.iface, env);
    const auto done = [&] { s.param_bounds_ = outer_bounds; };
    if (!bound) {
        done();
        return;
    }
    if (bound->kind != Bound::Interface) {
        s.report_once(Code::S0008,
                      "only an interface is fitted with a 'fits' block",
                      fits.iface->span,
                      "the compiler decides by itself which types are "
                      "'Numeric', 'Ord', 'Eq', 'Hash', 'Copy' or 'Word'");
        done();
        return;
    }
    const auto iface_id =
        std::get<InterfaceType>(s.mod_.types.get(bound->iface).kind).iface_id;
    const std::string iface_name = s.mod_.types.to_string(bound->iface);
    // The block states which methods make the fit, so each one must be
    // there, and nothing else may: a method meant for another purpose would
    // read as part of the interface.
    std::vector<std::string> missing;
    for (const auto& m : s.mod_.interfaces[iface_id].methods)
        if (std::ranges::none_of(fits.methods, [&](const ast::FunDecl* f) {
                return f->name == m.name;
            }))
            missing.push_back(support::format("'{}'", m.name));
    std::vector<std::string> extra;
    for (const ast::FunDecl* f : fits.methods)
        if (std::ranges::none_of(s.mod_.interfaces[iface_id].methods,
                                 [&](const auto& m) { return m.name == f->name; }))
            extra.push_back(support::format("'{}'", f->name));
    const auto join = [](const std::vector<std::string>& names) {
        std::string out;
        for (const std::string& n : names)
            out += (out.empty() ? "" : ", ") + n;
        return out;
    };
    std::string detail;
    if (!missing.empty())
        detail = support::format("add {}", join(missing));
    if (!extra.empty())
        detail += support::format("{}move {} out of the block: {} not part of '{}'",
                                  detail.empty() ? "" : "; ", join(extra),
                                  extra.size() == 1 ? "it is" : "they are",
                                  iface_name);
    // A type with parameters is checked for each instance where it is used.
    if (detail.empty() && fits.owner_generics.empty()) {
        const std::string owner = s.qualify_name(prefix, fits.owner);
        TypeId type = kInvalidTypeId;
        if (const auto st = s.struct_name_to_type_.find(owner);
            st != s.struct_name_to_type_.end())
            type = st->second;
        else if (const auto en = s.enum_name_to_type_.find(owner);
                 en != s.enum_name_to_type_.end())
            type = en->second;
        if (type != kInvalidTypeId)
            for (const std::string& p : Bounds(s).interface_problems(type, *bound))
                detail += (detail.empty() ? "" : "; ") + p;
    }
    if (!detail.empty())
        s.report_once(Code::S0008,
                      support::format("'{}' does not fit '{}' as its block says",
                                      fits.owner, iface_name),
                      fits.span, std::move(detail));
    done();
}

bool InterfaceValues::match_arm(TypeId target, TypeId scrutinee,
                                HirMatchArm& arm, source::SourceSpan span)
{
    ModuleAnalyzer& s = sema_;
    auto& types = s.mod_.types;
    const auto* pointer = std::get_if<PointerType>(&types.get(target).kind);
    if (pointer == nullptr || pointer->is_mut) {
        s.diag_.report(Code::S0027, "an interface pattern binds a '*I'", span,
                       "write 's: *Shape'; the value stays where it is");
        return false;
    }
    const TypeId iface = pointer->pointee;
    const auto& it = std::get<InterfaceType>(types.get(iface).kind);
    const Bound bound{.kind = Bound::Interface,
                      .iface = s.interface_name_to_type_.at(it.name),
                      .args = it.args};
    arm.is_type_match = true;
    arm.match_type = target;
    arm.by_interface = iface;
    if (scrutinee == types.any_ty()) {
        s.matched_ifaces_.insert(iface);
        return true;
    }
    if (const auto* ut = std::get_if<UnionType>(&types.get(scrutinee).kind)) {
        for (std::size_t i = 0; i < ut->members.size(); ++i) {
            const TypeId m = ut->members[i];
            const auto& kind = types.get(m).kind;
            if ((std::holds_alternative<StructType>(kind) ||
                 std::holds_alternative<EnumType>(kind)) &&
                Bounds(s).check_bound(m, bound, std::nullopt))
                arm.fitting.emplace_back(static_cast<std::int64_t>(i), m);
        }
        return true;
    }
    s.diag_.report(Code::S0027,
                   support::format("a value of type '{}' always has that type, "
                                   "so no interface pattern can choose",
                                   types.to_string(scrutinee)),
                   span, "match an 'Any' or a 'Union'; or call the methods directly");
    return false;
}

bool InterfaceValues::close_any_fits()
{
    ModuleAnalyzer& s = sema_;
    auto& types = s.mod_.types;
    bool found = false;
    // Copied: deciding makes methods, which may meet more types.
    const auto ifaces = s.matched_ifaces_;
    const auto sources = s.any_sources_;
    for (const TypeId iface : ifaces) {
        const auto& it = std::get<InterfaceType>(types.get(iface).kind);
        const Bound bound{.kind = Bound::Interface,
                          .iface = s.interface_name_to_type_.at(it.name),
                          .args = it.args};
        for (const TypeId type : sources) {
            if (!s.any_fits_decided_.emplace(iface, type).second)
                continue;
            const auto& kind = types.get(type).kind;
            if (!std::holds_alternative<StructType>(kind) &&
                !std::holds_alternative<EnumType>(kind))
                continue;
            if (!Bounds(s).check_bound(type, bound, std::nullopt))
                continue;
            if (Bounds(s).is_dup_interface(bound.iface)) {
                const std::string& owner =
                    std::holds_alternative<StructType>(kind)
                        ? s.mod_.structs[std::get<StructType>(kind).struct_id].name
                        : s.mod_.enums[std::get<EnumType>(kind).enum_id].name;
                if (!s.fn_sigs_.contains(owner + ".dup"))
                    (void)Calls(s).ensure_derived_dup(type, {});
            }
            s.mod_.any_fits[iface].push_back(type);
            found = true;
        }
    }
    return found;
}

std::optional<std::pair<TypeId, Bound>>
InterfaceValues::type_test(const ast::CastExpr& e)
{
    ModuleAnalyzer& s = sema_;
    if (!e.is_fits || !Calls(s).names_type(e.operand))
        return std::nullopt;
    const ast::TypeNode* written = type_written(e.operand);
    if (written == nullptr)
        return std::nullopt;
    const auto& env = *s.cur_type_env_;
    const TypeId type = s.resolve_type(written, env, s.cur_owner_struct_);
    const auto bound = Bounds(s).resolve_bound(e.target_type, env);
    if (!bound || type == s.mod_.types.error_ty())
        return std::nullopt;
    return std::pair{type, *bound};
}

const ast::TypeNode* InterfaceValues::type_written(const ast::Expr* expr)
{
    auto& arena = sema_.derived_code_;
    std::vector<std::string_view> path;
    std::span<const ast::TypeNode*> args;
    if (const auto* id = std::get_if<ast::IdentExpr>(&expr->kind)) {
        path.push_back(id->name);
        args = id->generic_args;
    } else if (const auto* field = std::get_if<ast::FieldExpr>(&expr->kind)) {
        const auto* mod = std::get_if<ast::IdentExpr>(&field->target->kind);
        if (mod == nullptr)
            return nullptr;
        path = {mod->name, field->field};
        args = field->generic_args;
    } else {
        return nullptr;
    }
    return arena.make<ast::TypeNode>(ast::TypeNode{
        .span = expr->span,
        .kind = ast::NamedType{.path = arena.alloc_span(path), .generic_args = args}});
}

std::unique_ptr<HirExpr> InterfaceValues::fits(const ast::CastExpr& e,
                                               source::SourceSpan span)
{
    ModuleAnalyzer& s = sema_;
    auto& types = s.mod_.types;
    if (Calls(s).names_type(e.operand)) {
        // A type fits or not whatever the program does, so the answer is a
        // constant; in an instance of a generic function, for its arguments.
        const auto test = type_test(e);
        const bool ok = test && Bounds(s).check_bound(test->first, test->second, std::nullopt);
        return std::make_unique<HirExpr>(HirExpr{
            .type = types.bool_ty(), .span = span, .kind = HirBoolLit{.value = ok}});
    }
    // `x fits I` is exactly `match x { _: *I => true, _ => false }`.
    auto& arena = s.derived_code_;
    const auto* pointer = arena.make<ast::TypeNode>(ast::TypeNode{
        .span = e.target_type->span,
        .kind = ast::PointerType{.is_mut = false, .pointee = e.target_type}});
    const auto literal = [&](bool value) {
        return arena.make<ast::Expr>(
            ast::Expr{.span = span, .kind = ast::BoolLitExpr{.value = value}});
    };
    std::vector<ast::MatchArm> arms{
        ast::MatchArm{
            .pattern = arena.make<ast::Pattern>(ast::Pattern{
                .span = e.target_type->span,
                .kind = ast::TypePattern{.binding = "_", .type = pointer}}),
            .block_body = nullptr,
            .expr_body = literal(true),
            .span = span},
        ast::MatchArm{
            .pattern = arena.make<ast::Pattern>(
                ast::Pattern{.span = span, .kind = ast::WildcardPattern{}}),
            .block_body = nullptr,
            .expr_body = literal(false),
            .span = span},
    };
    const auto* match = arena.make<ast::Expr>(ast::Expr{
        .span = span,
        .kind = ast::MatchExpr{.label = {}, .scrutinee = e.operand,
                               .arms = arena.alloc_span(arms)}});
    return s.lower_expr(match, types.bool_ty());
}

} // namespace slang::sema
