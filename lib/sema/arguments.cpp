/// @file
/// @brief Implementation of bind_arguments().

#include "arguments.hpp"

#include "slang/ast/expressions.hpp"
#include "slang/diag/codes.hpp"
#include "slang/support/format.hpp"
#include "slang/support/spelling.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace slang::sema {
namespace {

using diag::Code;

/// @brief Computes a combined span covering a non-empty list of argument expressions.
/// @param args Expressions in source order.
/// @param fallback Span used when @p args is empty.
/// @return Span from the start of the first element to the end of the last.
source::SourceSpan pack_span(std::span<const ast::Expr* const> args, source::SourceSpan fallback) {
  if (args.empty())
    return fallback;
  const source::SourceSpan first = args.front()->span;
  const source::SourceSpan last = args.back()->span;
  if (first.start.file != last.start.file || last.start.offset + last.length < first.start.offset)
    return first;
  return source::SourceSpan{first.start, last.start.offset + last.length - first.start.offset};
}

/// @brief Binds the arguments of one call.
class Binder {
public:
  /// @brief Prepares the parameters.
  /// @param site The call.
  /// @param params Parameters that it can give.
  /// @param name What is called.
  /// @param diag Receives errors.
  /// @param is_c_variadic Whether trailing untyped C varargs (`...`) may follow.
  Binder(const CallSite& site, std::vector<const ast::Param*> params, std::string_view name,
         diag::DiagnosticEngine& diag, bool is_c_variadic)
      : site_(site), params_(std::move(params)), name_(name), diag_(diag),
        is_c_variadic_(is_c_variadic), rest_at_(params_.size()), bound_(params_.size(), nullptr) {
    for (std::size_t i = 0; i < params_.size(); ++i) {
      if (params_[i]->is_variadic)
        rest_at_ = i;
      else if (params_[i]->default_value == nullptr)
        required_.push_back(i);
    }
  }

  /// @brief Binds every argument.
  /// @param arena Where packed variadic slices are allocated.
  /// @return Whether all fit.
  bool run(ast::BumpArena& arena) {
    for (const ast::Expr* arg : site_.args) {
      if (const auto* named = std::get_if<ast::NamedArgExpr>(&arg->kind))
        bind_name(*named, arg->span);
      else if (std::holds_alternative<ast::SpreadExpr>(arg->kind))
        bind_spread(arg);
      else
        bind_place(arg);
      if (!is_right_)
        return false;
    }
    const auto missing =
        std::ranges::find_if(required_, [this](std::size_t i) { return bound_[i] == nullptr; });
    if (missing != required_.end()) {
      error(Code::S0016,
            support::format("'{}' needs an argument for '{}'", name_, params_[*missing]->name),
            site_.span);
      return false;
    }
    if (rest_at_ < params_.size() && !has_spread_) {
      bound_[rest_at_] = arena.make<ast::Expr>(ast::Expr{
          .span = pack_span(rest_, site_.span),
          .kind = ast::ArrayLitExpr{.elements = arena.alloc_span(rest_)},
      });
      if (rest_.empty())
        order_.push_back(static_cast<std::uint32_t>(rest_at_));
    }
    return true;
  }

  [[nodiscard]] const std::vector<const ast::Expr*>& bound() const {
    return bound_;
  }

  [[nodiscard]] const std::vector<std::uint32_t>& order() const {
    return order_;
  }

private:
  void error(Code code, std::string message, source::SourceSpan span, std::string hint = {}) {
    is_right_ = false;
    diag_.report(code, std::move(message), span, std::move(hint));
  }

  void give(std::size_t param, const ast::Expr* value) {
    bound_[param] = value;
    order_.push_back(static_cast<std::uint32_t>(param));
  }

  void bind_name(const ast::NamedArgExpr& arg, source::SourceSpan span) {
    has_name_ = true;
    const auto found = std::ranges::find(params_, arg.name, &ast::Param::name);
    if (found == params_.end()) {
      support::Closest near(arg.name);
      for (const ast::Param* param : params_) {
        if (!param->is_variadic)
          near.offer(param->name);
      }
      return error(Code::S0056, support::format("'{}' has no parameter '{}'", name_, arg.name),
                   span, near.hint());
    }
    const auto at = static_cast<std::size_t>(found - params_.begin());
    if (params_[at]->is_variadic)
      return error(
          Code::S0056,
          support::format("'{}' is a '...' parameter and cannot be given by name", arg.name), span,
          "pass its values directly, or spread a slice with '...xs'");
    if (bound_[at] != nullptr)
      return error(Code::S0056, support::format("'{}' is given twice", arg.name), span);
    give(at, arg.value);
  }

  void bind_spread(const ast::Expr* arg) {
    if (has_name_)
      return error(Code::S0056,
                   "an argument without a name cannot follow one with a "
                   "name",
                   arg->span);
    if (next_ < required_.size())
      return error(Code::S0016,
                   support::format("'{}' needs an argument for '{}' before '...'", name_,
                                   params_[required_[next_]]->name),
                   arg->span);
    if (is_c_variadic_) {
      bound_.push_back(nullptr);
      return give(bound_.size() - 1, arg);
    }
    if (rest_at_ == params_.size())
      return error(Code::S0016,
                   support::format("'{}' has no '...' parameter to spread into", name_), arg->span,
                   "pass the arguments directly");
    if (has_spread_ || !rest_.empty())
      return error(Code::S0016, "cannot mix '...' with other variadic arguments", arg->span,
                   "build one Vec and pass '...items[..]' alone");
    has_spread_ = true;
    give(rest_at_, arg);
  }

  void bind_place(const ast::Expr* arg) {
    if (has_name_)
      return error(Code::S0056,
                   "an argument without a name cannot follow one with a "
                   "name",
                   arg->span);
    if (next_ < required_.size())
      return give(required_[next_++], arg);
    if (rest_at_ < params_.size()) {
      if (has_spread_)
        return error(Code::S0016, "cannot mix '...' with other variadic arguments", arg->span,
                     "build one Vec and pass '...items[..]' alone");
      if (rest_.empty())
        order_.push_back(static_cast<std::uint32_t>(rest_at_));
      rest_.push_back(arg);
      return;
    }
    if (is_c_variadic_) {
      bound_.push_back(nullptr);
      return give(bound_.size() - 1, arg);
    }
    const auto optional =
        std::ranges::find_if(params_, [](const auto* p) { return p->default_value != nullptr; });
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
          support::format("'{}' expects {} argument(s), got {}", name_, params_.size(),
                          site_.args.size()),
          site_.span);
  }

  const CallSite& site_;
  std::vector<const ast::Param*> params_;
  std::string_view name_;
  diag::DiagnosticEngine& diag_;
  bool is_c_variadic_;
  std::size_t rest_at_;

  std::vector<const ast::Expr*> bound_; ///< For each parameter, then C varargs.
  std::vector<const ast::Expr*> rest_;  ///< Trailing positional arguments for `...name: T`.
  std::vector<std::uint32_t> order_;    ///< Parameters, as written.
  std::vector<std::size_t> required_;   ///< Parameters without a default or `...`.
  std::size_t next_ = 0;                ///< In `required_`.
  bool has_name_ = false;
  bool has_spread_ = false;
  bool is_right_ = true;
};

} // namespace

bool bind_arguments(CallSite& site, std::span<const ast::Param> params, bool has_receiver,
                    std::string_view name, ast::BumpArena& arena, diag::DiagnosticEngine& diag,
                    bool is_variadic) {
  if (site.is_bound)
    return true;
  std::vector<const ast::Param*> formals;
  for (const ast::Param& p : params) {
    if (!p.is_self || !has_receiver)
      formals.push_back(&p);
  }
  Binder binder(site, std::move(formals), name, diag, is_variadic);
  if (!binder.run(arena))
    return false;
  site.args = arena.alloc_span(binder.bound());
  site.order = binder.order();
  site.is_bound = true;
  return true;
}

bool bind_positional_arguments(CallSite& site, std::size_t param_count, bool is_variadic,
                               std::string_view name, ast::BumpArena& arena,
                               diag::DiagnosticEngine& diag) {
  if (site.is_bound)
    return true;
  for (const ast::Expr* arg : site.args) {
    if (const auto* named = std::get_if<ast::NamedArgExpr>(&arg->kind)) {
      diag.report(Code::S0056,
                  support::format("this call has no parameter '{}': it takes its arguments by "
                                  "their place",
                                  named->name),
                  arg->span, "leave the name out");
      return false;
    }
  }
  if (!is_variadic) {
    for (const ast::Expr* arg : site.args) {
      if (std::holds_alternative<ast::SpreadExpr>(arg->kind)) {
        diag.report(Code::S0016,
                    support::format("'{}' has no '...' parameter to spread into", name), arg->span,
                    "pass the arguments directly");
        return false;
      }
    }
    if (site.args.size() != param_count) {
      diag.report(Code::S0016,
                  support::format("'{}' expects {} argument(s), got {}", name, param_count,
                                  site.args.size()),
                  site.span);
      return false;
    }
    site.is_bound = true;
    return true;
  }

  const std::size_t fixed = param_count - 1;
  std::vector<const ast::Expr*> bound(param_count, nullptr);
  std::vector<const ast::Expr*> rest;
  bool has_spread = false;
  for (std::size_t i = 0; i < site.args.size(); ++i) {
    const ast::Expr* arg = site.args[i];
    if (i < fixed) {
      if (std::holds_alternative<ast::SpreadExpr>(arg->kind)) {
        diag.report(
            Code::S0016,
            support::format("'{}' expects at least {} argument(s) before '...'", name, fixed),
            arg->span);
        return false;
      }
      bound[i] = arg;
      continue;
    }
    if (std::holds_alternative<ast::SpreadExpr>(arg->kind)) {
      if (has_spread || !rest.empty()) {
        diag.report(Code::S0016, "cannot mix '...' with other variadic arguments", arg->span,
                    "build one Vec and pass '...items[..]' alone");
        return false;
      }
      has_spread = true;
      bound[fixed] = arg;
    } else {
      if (has_spread) {
        diag.report(Code::S0016, "cannot mix '...' with other variadic arguments", arg->span,
                    "build one Vec and pass '...items[..]' alone");
        return false;
      }
      rest.push_back(arg);
    }
  }
  if (site.args.size() < fixed) {
    diag.report(Code::S0016,
                support::format("'{}' expects at least {} argument(s), got {}", name, fixed,
                                site.args.size()),
                site.span);
    return false;
  }
  if (!has_spread) {
    bound[fixed] = arena.make<ast::Expr>(ast::Expr{
        .span = pack_span(rest, site.span),
        .kind = ast::ArrayLitExpr{.elements = arena.alloc_span(rest)},
    });
  }
  site.args = arena.alloc_span(bound);
  site.is_bound = true;
  return true;
}

bool bind_builtin_arguments(CallSite& site, std::initializer_list<std::string_view> required,
                            std::initializer_list<std::string_view> optional, std::string_view name,
                            ast::BumpArena& arena, diag::DiagnosticEngine& diag) {
  const ast::Expr has_default{};
  std::vector<ast::Param> params;
  for (const std::string_view param : required)
    params.push_back({.name = param, .span = site.span});
  for (const std::string_view param : optional)
    params.push_back({.name = param, .default_value = &has_default, .span = site.span});
  return bind_arguments(site, params, false, name, arena, diag);
}

} // namespace slang::sema
