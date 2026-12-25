/// @file
/// @brief Methods written outside the body of their type (`fun Type.method(...)`).

#ifndef SLANG_LIB_SEMA_OUTSIDE_METHODS_HPP
#define SLANG_LIB_SEMA_OUTSIDE_METHODS_HPP

#include "slang/ast/fwd.hpp"
#include "slang/hir/types.hpp"
#include "slang/source/source_buffer.hpp"

#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace slang::sema {

class ModuleAnalyzer;

/// @brief Attaches and resolves methods declared outside their owning type body.
class OutsideMethods {
public:
  /// @brief Constructs the outside-methods helper.
  /// @param analyzer Owning module analyzer.
  explicit OutsideMethods(ModuleAnalyzer& analyzer) : a_(analyzer) {}

  /// @brief Gives the methods that @p prog writes as `fun Type.method(...)` to their types (`S0049`
  ///        when that cannot be).
  /// @param prog One file of the module.
  /// @param prefix Canonical name of the module.
  void attach(const ast::Program* prog, std::string_view prefix);

  /// @brief Lists the methods of a type, wherever they are written.
  /// @param type Canonical name of its declaration.
  /// @param inside Methods in its body.
  /// @return Combined list of inside and outside method declarations.
  [[nodiscard]] std::vector<const ast::FunDecl*>
  methods_of(const std::string& type, std::span<const ast::FunDecl* const> inside) const;

  /// @brief Tells whether a method asks more of the type arguments than its type does, as in `fun
  ///        Vec![T: Ord].sort(...)`.
  /// @param method Method declaration to inspect.
  /// @return `true` if any owner generic parameter carries bounds.
  [[nodiscard]] static bool has_owner_bounds(const ast::FunDecl& method);

  /// @brief Tells whether a method is only there for some arguments of its type: for those that
  ///        meet the bounds written with it, and that have the zero values its body needs.
  /// @param method Method declaration to inspect.
  /// @return `true` if meets_owner_bounds() can say no.
  [[nodiscard]] bool is_bounded(const ast::FunDecl& method) const;

  /// @brief Gives a method the type arguments under the names it uses.
  /// @param method Method written outside its type.
  /// @param declared Type parameters as the type names them.
  /// @param type_env Arguments under the type's names.
  /// @return Type environment keyed by the method's owner parameter names.
  [[nodiscard]] static std::map<std::string, hir::TypeId>
  rename_params(const ast::FunDecl& method, std::span<const ast::GenericParam> declared,
                const std::map<std::string, hir::TypeId>& type_env);

  /// @brief Checks the type arguments against the bounds of a method.
  /// @param method Canonical name of the method.
  /// @param span Where to report a failure (`S0008`, `S0020`), if at all.
  /// @return `true` if all owner bounds are satisfied.
  bool meets_owner_bounds(const std::string& method, std::optional<source::SourceSpan> span);

  /// @brief Resolves a method whose bounds are met and queues its body.
  /// @param method Canonical name of the method.
  /// @param span Call site span for monomorphization diagnostics.
  /// @return @p method.
  std::string make_bounded_method(const std::string& method, source::SourceSpan span);

  /// @brief Adds the bounds of a method to the type parameters they name, while the method is
  ///        checked as written.
  /// @param method Method declaration with owner bounds.
  /// @param env Active type-parameter environment.
  void add_owner_bounds(const ast::FunDecl& method, const std::map<std::string, hir::TypeId>& env);

private:
  ModuleAnalyzer& a_;
};

} // namespace slang::sema

#endif // SLANG_LIB_SEMA_OUTSIDE_METHODS_HPP
