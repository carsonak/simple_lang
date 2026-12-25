/// @file
/// @brief Generic type and function instantiation and type-argument inference.

#ifndef SLANG_LIB_SEMA_GENERICS_HPP
#define SLANG_LIB_SEMA_GENERICS_HPP

#include "analyzer_types.hpp"

#include "slang/ast/fwd.hpp"
#include "slang/hir/fwd.hpp"
#include "slang/hir/types.hpp"
#include "slang/source/source_buffer.hpp"

#include <map>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace slang::sema {

using namespace slang::hir;

class ModuleAnalyzer;

/// @brief Instantiates generic structs, enums, and functions and infers type arguments.
class Generics {
public:
  /// @brief Constructs the generics helper.
  /// @param analyzer Owning module analyzer.
  explicit Generics(ModuleAnalyzer& analyzer) : a_(analyzer) {}

  /// @brief `instantiate_generic_struct`.
  /// @param base_name Input parameter.
  /// @param decl Input parameter.
  /// @param ast_args Input parameter.
  /// @param type_env Input parameter.
  /// @param self_struct Input parameter.
  /// @param span Input parameter.
  /// @return Computed result.
  TypeId instantiate_generic_struct(const std::string& base_name, const ast::StructDecl* decl,
                                    std::span<const ast::TypeNode*> ast_args,
                                    const std::map<std::string, TypeId>& type_env,
                                    const std::string& self_struct, source::SourceSpan span);

  /// @brief Instantiates generic struct @p base_name with resolved arguments.
  /// @param base_name Input parameter.
  /// @param decl Input parameter.
  /// @param args Input parameter.
  /// @param span Input parameter.
  /// @return Computed result.
  TypeId instantiate_generic_struct(const std::string& base_name, const ast::StructDecl* decl,
                                    const std::vector<TypeId>& args, source::SourceSpan span);

  /// @brief `instantiate_generic_enum`.
  /// @param base_name Input parameter.
  /// @param decl Input parameter.
  /// @param ast_args Input parameter.
  /// @param type_env Input parameter.
  /// @param self_struct Input parameter.
  /// @param span Input parameter.
  /// @return Computed result.
  TypeId instantiate_generic_enum(const std::string& base_name, const ast::EnumDecl* decl,
                                  std::span<const ast::TypeNode*> ast_args,
                                  const std::map<std::string, TypeId>& type_env,
                                  const std::string& self_struct, source::SourceSpan span);

  /// @brief Instantiates generic enum @p base_name with resolved arguments.
  /// @param base_name Input parameter.
  /// @param decl Input parameter.
  /// @param args Input parameter.
  /// @param span Input parameter.
  /// @return Computed result.
  TypeId instantiate_generic_enum(const std::string& base_name, const ast::EnumDecl* decl,
                                  const std::vector<TypeId>& args, source::SourceSpan span);

  /// @brief `instantiate_generic_fun`.
  /// @param base_name Input parameter.
  /// @param gargs Input parameter.
  /// @param span Input parameter.
  /// @return Computed result.
  std::string instantiate_generic_fun(const std::string& base_name,
                                      const std::vector<TypeId>& gargs, source::SourceSpan span);

  /// @brief Matches a parameter type pattern against an argument type, binding type parameters.
  /// @param pat Declared parameter type.
  /// @param actual Type of the argument.
  /// @param names Type parameters being inferred.
  /// @param out Bindings found so far; the first binding of a name wins.
  void unify_generic(const ast::TypeNode* pat, TypeId actual,
                     const std::set<std::string_view>& names,
                     std::map<std::string_view, TypeId>& out);

  /// @brief Infers type arguments for a generic callee from its call arguments.
  ///
  /// Arguments whose parameter type mentions a type parameter are lowered once here and kept in
  /// `site.lowered`. Bare literals are left for later so they can still adopt the inferred type;
  /// they only decide a parameter (through their default type) when nothing else does.
  /// @param generics Type parameters to infer.
  /// @param params Declared parameters of the callee.
  /// @param site Call being lowered.
  /// @param what Callee name for diagnostics.
  /// @return Type arguments in declaration order, or `std::nullopt` after a diagnostic.
  std::optional<std::vector<TypeId>> infer_generic_args(std::span<const ast::GenericParam> generics,
                                                        std::span<const ast::Param> params,
                                                        CallSite& site, std::string_view what);

private:
  /// Far deeper than anything a person writes, and soon reached by an instance that needs a larger
  /// one of itself.
  static constexpr std::uint32_t kMaxInstanceNesting = 100;

  /// @brief Tells how deep generic types are nested in the deepest of some types.
  [[nodiscard]] std::uint32_t nesting_of(std::span<const TypeId> types) const;

  /// @brief Reports a generic that uses itself with ever larger type arguments (`S0021`).
  /// @param name Canonical name of the generic declaration.
  /// @param args Type arguments of the next instance.
  /// @param span Where that is asked for.
  /// @return Whether it is one, so that the instance must not be made.
  bool is_endless(const std::string& name, std::span<const TypeId> args, source::SourceSpan span);

  ModuleAnalyzer& a_;
};

} // namespace slang::sema

#endif // SLANG_LIB_SEMA_GENERICS_HPP
