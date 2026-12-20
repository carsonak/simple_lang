/// @file
/// @brief Implementation of bind_arguments().

#include "arguments.hpp"

#include "slang/support/format.hpp"
#include "slang/support/spelling.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <variant>
#include <vector>
#include "slang/diag/codes.hpp"
#include "slang/ast/expressions.hpp"

namespace slang::sema {
namespace {

using diag::Code;

/// @brief Binds the arguments of one call.
class Binder {
public:
    /// @brief Prepares the parameters.
    /// @param site The call.
    /// @param params Parameters that it can give.
    /// @param name What is called.
    /// @param diag Receives errors.
    Binder(const CallSite& site, std::vector<const ast::Param*> params,
           std::string_view name, diag::DiagnosticEngine& diag)
        : site_(site), params_(std::move(params)), name_(name), diag_(diag),
          bound_(params_.size(), nullptr)
    {
        for (std::size_t i = 0; i < params_.size(); ++i) {
            if (params_[i]->default_value == nullptr)
                required_.push_back(i);
        }
    }

    /// @brief Binds every argument.
    /// @return Whether all fit.
    bool run()
    {
        for (const ast::Expr* arg : site_.args) {
            if (const auto* named = std::get_if<ast::NamedArgExpr>(&arg->kind))
                bind_name(*named, arg->span);
            else
                bind_place(arg);
            if (!is_right_)
                return false;
        }
        const auto missing = std::ranges::find_if(
            required_, [this](std::size_t i) { return bound_[i] == nullptr; });
        if (missing != required_.end()) {
            error(Code::S0016,
                  support::format("'{}' needs an argument for '{}'", name_,
                                  params_[*missing]->name),
                  site_.span);
            return false;
        }
        return true;
    }

    [[nodiscard]] const std::vector<const ast::Expr*>& bound() const { return bound_; }
    [[nodiscard]] const std::vector<std::uint32_t>& order() const { return order_; }

private:
    void error(Code code, std::string message, source::SourceSpan span,
               std::string hint = {})
    {
        is_right_ = false;
        diag_.report(code, std::move(message), span, std::move(hint));
    }

    void give(std::size_t param, const ast::Expr* value)
    {
        bound_[param] = value;
        order_.push_back(static_cast<std::uint32_t>(param));
    }

    void bind_name(const ast::NamedArgExpr& arg, source::SourceSpan span)
    {
        has_name_ = true;
        const auto found = std::ranges::find(params_, arg.name, &ast::Param::name);
        if (found == params_.end()) {
            support::Closest near(arg.name);
            for (const ast::Param* param : params_)
                near.offer(param->name);
            return error(Code::S0056,
                         support::format("'{}' has no parameter '{}'", name_,
                                         arg.name),
                         span, near.hint());
        }
        const auto at = static_cast<std::size_t>(found - params_.begin());
        if (bound_[at] != nullptr)
            return error(Code::S0056,
                         support::format("'{}' is given twice", arg.name), span);
        give(at, arg.value);
    }

    void bind_place(const ast::Expr* arg)
    {
        if (has_name_)
            return error(Code::S0056,
                         "an argument without a name cannot follow one with a "
                         "name",
                         arg->span);
        if (next_ < required_.size())
            return give(required_[next_++], arg);
        const auto optional = std::ranges::find_if(params_, [](const auto* p) {
            return p->default_value != nullptr;
        });
        if (optional != params_.end())
            return error(Code::S0016,
                         support::format("'{}' takes {} argument(s) without a "
                                         "name",
                                         name_, required_.size()),
                         arg->span,
                         support::format("parameters with a default are given by "
                                         "name: '{}: value'",
                                         (*optional)->name));
        error(Code::S0016,
              support::format("'{}' expects {} argument(s), got {}", name_,
                              params_.size(), site_.args.size()),
              site_.span);
    }

    const CallSite& site_;
    std::vector<const ast::Param*> params_;
    std::string_view name_;
    diag::DiagnosticEngine& diag_;

    std::vector<const ast::Expr*> bound_;  ///< For each parameter.
    std::vector<std::uint32_t> order_;     ///< Parameters, as written.
    std::vector<std::size_t> required_;    ///< Parameters without a default.
    std::size_t next_ = 0;                 ///< In `required_`.
    bool has_name_ = false;
    bool is_right_ = true;
};

} // namespace

bool bind_arguments(CallSite& site, std::span<const ast::Param> params,
                    bool has_receiver, std::string_view name,
                    ast::BumpArena& arena, diag::DiagnosticEngine& diag)
{
    if (site.is_bound)
        return true;
    std::vector<const ast::Param*> formals;
    for (const ast::Param& p : params) {
        if (!p.is_self || !has_receiver)
            formals.push_back(&p);
    }
    Binder binder(site, std::move(formals), name, diag);
    if (!binder.run())
        return false;
    site.args = arena.alloc_span(binder.bound());
    site.order = binder.order();
    site.is_bound = true;
    return true;
}

bool bind_builtin_arguments(CallSite& site,
                            std::initializer_list<std::string_view> required,
                            std::initializer_list<std::string_view> optional,
                            std::string_view name, ast::BumpArena& arena,
                            diag::DiagnosticEngine& diag)
{
    const ast::Expr has_default{};
    std::vector<ast::Param> params;
    for (const std::string_view param : required)
        params.push_back({.name = param, .span = site.span});
    for (const std::string_view param : optional)
        params.push_back({.name = param,
                          .default_value = &has_default,
                          .span = site.span});
    return bind_arguments(site, params, false, name, arena, diag);
}

} // namespace slang::sema
