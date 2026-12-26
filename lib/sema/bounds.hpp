/// @file
/// @brief Generic bound resolution, interface satisfaction, and generic body checking.

#ifndef SLANG_LIB_SEMA_BOUNDS_HPP
#define SLANG_LIB_SEMA_BOUNDS_HPP

#include "analyzer_types.hpp"

#include "slang/ast/fwd.hpp"
#include "slang/hir/types.hpp"
#include "slang/source/source_buffer.hpp"

#include <cstdint>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace slang::sema {

using namespace slang::hir;

class ModuleAnalyzer;

/// @brief Tag in `ModuleAnalyzer::deciding_` for recursive `Dup` checks.
inline constexpr int kDupDecidingTag = 100;

/// @brief Resolves generic bounds, checks interface conformance, and checks generic bodies.
class Bounds {
public:
  /// @brief Constructs the bounds checker.
  /// @param analyzer Owning module analyzer.
  explicit Bounds(ModuleAnalyzer& analyzer) : a_(analyzer) {}

  /// @brief Resolves one bound of a type parameter.
  /// @param node Bound as written.
  /// @param env Type parameters the bound may mention.
  /// @return The bound, or nothing after a diagnostic.
  std::optional<Bound> resolve_bound(const ast::TypeNode* node,
                                     const std::map<std::string, TypeId>& env);

  /// @brief Returns whether @p type is or is built from a type parameter.
  /// @param type Input parameter.
  /// @return Computed result.
  [[nodiscard]] bool mentions_param(TypeId type) const;

  /// @brief Replaces the placeholders of an interface method signature.
  /// @param type Type as the interface writes it.
  /// @param self Type that stands for `Self`.
  /// @param iface Interface the signature belongs to.
  /// @param env Its type parameters and their arguments.
  /// @return Computed result.
  TypeId substitute(TypeId type, TypeId self, TypeId iface, const std::map<TypeId, TypeId>& env);

  /// @brief Maps the type parameters of the interface in @p bound to the arguments the bound gives.
  /// @param bound Input parameter.
  /// @return Computed result.
  [[nodiscard]] std::map<TypeId, TypeId> interface_env(const Bound& bound);

  /// @brief Spells a method signature for a diagnostic.
  /// @param params Types of the parameters.
  /// @param ret Type of the result.
  /// @param is_variadic Whether it ends in `...`, as a C function can.
  /// @return Such as `(i64, str) -> bool`.
  [[nodiscard]] std::string signature_text(std::span<const TypeId> params, TypeId ret,
                                           bool is_variadic = false) const;

  /// @brief Gives the type parameters of a method the names and bounds that an interface declares
  ///        for them, so that signatures compare. Replaces those bounds in `param_bounds_`.
  /// @param sig Method signature on the implementing type.
  /// @param concrete Implementing type that stands for `Self`.
  /// @param bound Interface bound being checked (carries the interface and its type arguments).
  /// @param method Name of the method on the interface.
  /// @param problem Set to why the parameters do not fit, if they do not.
  /// @return The signature in terms of the interface.
  FnSig as_interface_declares(FnSig sig, TypeId concrete, const Bound& bound,
                              const std::string& method, std::string& problem);

  /// @brief Lists what @p concrete lacks to satisfy the interface in @p bound; empty when nothing.
  /// @param concrete Input parameter.
  /// @param bound Input parameter.
  /// @return Computed result.
  std::vector<std::string> interface_problems(TypeId concrete, const Bound& bound);

  /// @brief Returns whether @p type satisfies the `Copy` bound.
  /// @param type Concrete type to check.
  /// @return `true` when @p type can be copied by bytes without a `RawPtr`, a `@[cell]`, a `*mut`,
  ///         or a destructor.
  [[nodiscard]] bool is_copy_type(TypeId type) const;

  /// @brief Returns whether @p iface is `std.core.Dup`.
  /// @param iface Interface type to check.
  /// @return `true` for `std.core.Dup`.
  [[nodiscard]] bool is_dup_interface(TypeId iface) const;

  /// @brief Lists what @p concrete lacks to satisfy `std.core.Dup`.
  /// @param concrete Concrete type to check.
  /// @param bound The `std.core.Dup` bound.
  /// @return Missing requirements, or empty when @p concrete fits `Dup`.
  std::vector<std::string> dup_problems(TypeId concrete, const Bound& bound);

  /// @brief Reports that @p type does not meet @p bound, if so (`S0008`).
  /// @param span Where to report it; nothing is reported without one.
  /// @param type Input parameter.
  /// @param bound Input parameter.
  /// @return Computed result.
  bool check_bound(TypeId type, const Bound& bound, std::optional<source::SourceSpan> span);

  /// @brief Checks type arguments against the bounds of their parameters.
  /// @return Whether they all fit; errors have been reported otherwise.
  /// @param gparams Input parameter.
  /// @param gargs Input parameter.
  /// @param module_prefix Input parameter.
  /// @param span Input parameter.
  /// @param outer_env Enclosing type parameters visible in bounds (e.g. `Self` and an interface's
  ///        own type parameters).
  bool check_generic_bounds(std::span<const ast::GenericParam> gparams,
                            const std::vector<TypeId>& gargs, const std::string& module_prefix,
                            std::optional<source::SourceSpan> span,
                            const std::map<std::string, TypeId>& outer_env = {});

  /// @brief Makes placeholders for @p generics, records their bounds, and adds them to @p env.
  /// @return The placeholders in declaration order.
  /// @param generics Input parameter.
  /// @param env Input parameter.
  std::vector<TypeId> declare_params(std::span<const ast::GenericParam> generics,
                                     std::map<std::string, TypeId>& env);

  /// @brief Lowers one body whose types may be placeholders.
  /// @param name Input parameter.
  /// @param decl Input parameter.
  /// @param owner Input parameter.
  /// @param env Input parameter.
  void check_body(const std::string& name, const ast::FunDecl* decl, const std::string& owner,
                  const std::map<std::string, TypeId>& env);

  /// @brief Checks the generic methods of @p owner, whose own type parameters are in @p outer.
  /// @param owner Input parameter.
  /// @param methods Input parameter.
  /// @param outer Input parameter.
  void check_generic_methods(const std::string& owner, std::span<const ast::FunDecl* const> methods,
                             const std::map<std::string, TypeId>& outer);

  /// @brief Instantiates each generic type with its own placeholders and checks its methods.
  void check_generic_types();

  /// @brief Checks generic functions and the generic methods of plain types.
  void check_generic_functions();

  /// @brief Checks the defaults of a function, also when no call uses them.
  /// @param name Canonical name in `fn_sigs_`.
  /// @param decl The function.
  /// @param owner Type it is a method of, or empty.
  /// @param env Types of its type parameters.
  void check_defaults(const std::string& name, const ast::FunDecl* decl, const std::string& owner,
                      const std::map<std::string, TypeId>& env);

  /// @brief Checks the defaults of all functions that check_body() has not seen.
  void check_concrete_defaults();

private:
  ModuleAnalyzer& a_;
};

} // namespace slang::sema

#endif // SLANG_LIB_SEMA_BOUNDS_HPP
