/// @file
/// @brief The check of `fits I for T { ... }` blocks.

#include "interface_values.hpp"

#include "slang/support/format.hpp"

#include <algorithm>
#include <map>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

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
    (void)s.declare_params(fits.owner_generics, env);
    const auto bound = s.resolve_bound(fits.iface, env);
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
            for (const std::string& p : s.interface_problems(type, *bound))
                detail += (detail.empty() ? "" : "; ") + p;
    }
    if (!detail.empty())
        s.report_once(Code::S0008,
                      support::format("'{}' does not fit '{}' as its block says",
                                      fits.owner, iface_name),
                      fits.span, std::move(detail));
    done();
}

} // namespace slang::sema
