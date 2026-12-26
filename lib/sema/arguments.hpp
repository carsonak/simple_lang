/// @file
/// @brief Finds out which argument of a call is for which parameter.

#ifndef SLANG_LIB_SEMA_ARGUMENTS_HPP
#define SLANG_LIB_SEMA_ARGUMENTS_HPP

#include "analyzer_types.hpp"

#include "slang/ast/arena.hpp"
#include "slang/ast/fwd.hpp"
#include "slang/diag/diagnostic.hpp"

#include <initializer_list>
#include <span>
#include <string_view>

namespace slang::sema {

/// @brief Puts the arguments of a call in the order of the parameters.
///
/// Arguments without a name are for the parameters without a default. The others need their name.
/// @param site The call. Its arguments become one for each parameter, null where the default is
///        used, and behind them those for the `...` of a C function. Does nothing when that was
///        done before.
/// @param params Parameters of the function.
/// @param has_receiver Whether `self` is given before the dot.
/// @param name What is called, for messages.
/// @param arena Where new syntax is made.
/// @param diag Receives errors.
/// @param is_variadic Whether more arguments may follow, as for `printf`.
/// @return Whether the arguments fit; false after an error.
[[nodiscard]] bool bind_arguments(CallSite& site, std::span<const ast::Param> params,
                                  bool has_receiver, std::string_view name, ast::BumpArena& arena,
                                  diag::DiagnosticEngine& diag, bool is_variadic = false);

/// @brief Binds positional arguments for a call that does not accept parameter names (such as an
///        interface method call), packing trailing arguments for a variadic parameter.
/// @param site The call. Its arguments become one per parameter (excluding `self`).
/// @param param_count Total non-`self` parameter count of the interface method.
/// @param is_variadic Whether the last parameter is a `...items: T` parameter.
/// @param name Method name, for diagnostics.
/// @param arena Where synthetic array literals are allocated.
/// @param diag Receives errors.
/// @return Whether the arguments fit; false after an error.
[[nodiscard]] bool bind_positional_arguments(CallSite& site, std::size_t param_count,
                                             bool is_variadic, std::string_view name,
                                             ast::BumpArena& arena, diag::DiagnosticEngine& diag);

/// @brief Puts the arguments of something built in, which has no declaration, in order; as
///        bind_arguments().
/// @param site The call.
/// @param required Parameters without a default.
/// @param optional Parameters that are given by name, after the others.
/// @param name What is called, for messages.
/// @param arena Where new syntax is made.
/// @param diag Receives errors.
/// @return Whether the arguments fit; false after an error.
[[nodiscard]] bool bind_builtin_arguments(CallSite& site,
                                          std::initializer_list<std::string_view> required,
                                          std::initializer_list<std::string_view> optional,
                                          std::string_view name, ast::BumpArena& arena,
                                          diag::DiagnosticEngine& diag);

} // namespace slang::sema

#endif // SLANG_LIB_SEMA_ARGUMENTS_HPP
