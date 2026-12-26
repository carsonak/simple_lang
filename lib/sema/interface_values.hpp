/// @file
/// @brief Interfaces as values: `*Shape` and `Owned![Shape]`, and what their methods and those of
///        type parameters have in common.

#ifndef SLANG_LIB_SEMA_INTERFACE_VALUES_HPP
#define SLANG_LIB_SEMA_INTERFACE_VALUES_HPP

#include "module_analyzer.hpp"

#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace slang::sema {

/// @brief Checks and lowers what programs do with interfaces as values.
///
/// A `*Shape` is the address of a value and a table of the methods that its type has for `Shape`.
/// It is made with `as` and nothing else, so a program shows where a call starts to depend on the
/// value.
class InterfaceValues {
public:
  /// @brief Works on the module under analysis.
  /// @param analyzer The analysis; outlives this object.
  explicit InterfaceValues(ModuleAnalyzer& analyzer) : sema_(analyzer) {}

  /// @brief Resolves the name of an interface where a type is written.
  /// @param name Canonical name.
  /// @param args Type arguments.
  /// @param use What may stand there; reports `S0062` for `InterfaceUse::None` and `S0063` for an
  ///        interface that cannot be a value.
  /// @param span Where it is written.
  /// @return The type, or the error type.
  TypeId named(const std::string& name, std::vector<TypeId> args, InterfaceUse use,
               source::SourceSpan span);

  /// @brief Tells whether a type is an interface.
  /// @param type Any type.
  /// @return True for an interface itself, not for a pointer to one.
  [[nodiscard]] bool is_interface(TypeId type) const;

  /// @brief Returns the interface that a type leads to.
  /// @param type Such as `*Shape` or `Owned![Shape]`.
  /// @return The interface, or the invalid type.
  [[nodiscard]] TypeId behind(TypeId type) const;

  /// @brief Lowers `value as *Shape` and `value as Owned![Shape]`.
  /// @param value Lowered operand.
  /// @param to Type after `as`, for which behind() is an interface.
  /// @param span Where the conversion is.
  /// @return The value, or an error expression.
  std::unique_ptr<HirExpr> convert(std::unique_ptr<HirExpr> value, TypeId to,
                                   source::SourceSpan span);

  /// @brief Lowers a method call on an interface, or on a type parameter, which only a bound can
  ///        promise.
  /// @param self The interface or the type parameter.
  /// @param recv Lowered receiver: a pointer or a place.
  /// @param method Name of the method.
  /// @param site The call; inference may cache lowered arguments in `site.lowered`.
  /// @return The call; for a type parameter, one that never becomes code.
  std::unique_ptr<HirExpr> call(TypeId self, std::unique_ptr<HirExpr> recv, std::string_view method,
                                CallSite& site);

  /// @brief Builds the substitution map for calling an interface method on @p self through @p
  ///        bound, resolving or inferring the method's own type parameters and checking their
  ///        bounds.
  /// @param self The interface or type parameter being called on.
  /// @param bound The interface bound promising @p decl.
  /// @param decl The method declaration on the interface.
  /// @param site The call site; explicit `generic_args` are checked or inferred into
  /// `site.lowered`.
  /// @return Mapping from placeholder `TypeId` to concrete/caller `TypeId`, or nothing after a
  ///         diagnostic.
  std::optional<std::map<TypeId, TypeId>>
  bound_method_env(TypeId self, const Bound& bound, const ast::FunDecl& decl, CallSite& site);

  /// @brief Turns a receiver into the pointer that a method takes.
  /// @param recv A pointer to an interface, or the place behind one.
  /// @param pointer The type of `self`.
  /// @param is_mut Whether the method changes the value.
  /// @return The pointer itself.
  std::unique_ptr<HirExpr> lend(std::unique_ptr<HirExpr> recv, TypeId pointer, bool is_mut);

  /// @brief Checks every `fits I for T { ... }` block: it holds each method of the interface and no
  ///        other (`S0008`), and for a type without parameters, the methods have the interface's
  ///        signatures.
  /// @param programs The files of the program itself.
  /// @param imports The modules it imports, each with its files.
  void check_fits_blocks(std::span<const ast::Program* const> programs,
                         std::span<const ImportedModule> imports);

  /// @brief Makes `s: *I` an arm of a `match` on an `Any` or a `Union`.
  /// @param target The pattern's type, a pointer to an interface.
  /// @param scrutinee The type of the matched value.
  /// @param arm Receives what it matches.
  /// @param span The pattern.
  /// @return `false` after an error, when nothing is to be bound.
  bool match_arm(TypeId target, TypeId scrutinee, HirMatchArm& arm, source::SourceSpan span);

  /// @brief Decides, for each interface that a pattern names on an `Any`, which of the types put in
  ///        an `Any` fit it, and makes their methods.
  /// @return `true` when it found a new pair, whose methods may be still to lower.
  bool close_any_fits();

  /// @brief Lowers `x fits I`, as `match x { _: *I => true, _ => false }`, or `T fits I`, a `bool`
  ///        decided while compiling.
  /// @param e The expression.
  /// @param span Where it is.
  /// @return A `bool`.
  std::unique_ptr<HirExpr> fits(const ast::CastExpr& e, source::SourceSpan span);

  /// @brief Reads `T fits I` written about a type.
  /// @param e The test.
  /// @return The type and the bound, or nothing for a test of a value or after an error.
  std::optional<std::pair<TypeId, Bound>> type_test(const ast::CastExpr& e);

  /// @brief Tells whether an arm names a type that this instance of a generic function never meets.
  ///
  /// An instance for a `Union` matches while the program runs, but has no case for an arm whose
  /// type is no member.
  /// @param scrutinee What is matched.
  /// @param arm The arm.
  /// @param type Type of the matched value in this instance.
  /// @return `true` when the instance leaves the arm out.
  [[nodiscard]] bool is_for_other_instances(const ast::Expr* scrutinee, const ast::MatchArm& arm,
                                            TypeId type);

  /// @brief Lowers a `match` on a parameter whose type is a type parameter, such as `x: T` or `x:
  ///        *T`, when an arm has a type pattern.
  ///
  /// The type is known in each instance, so the instance keeps only the first arm that applies; the
  /// generic body checks every arm.
  /// @param me The match.
  /// @param expected Type the value must have, or the invalid type.
  /// @param span Where it is.
  /// @param discarded Whether its value is not used.
  /// @return The lowered match, or null when it is not such a match.
  std::unique_ptr<HirExpr> decided_match(const ast::MatchExpr& me, TypeId expected,
                                         source::SourceSpan span, bool discarded);

private:
  /// @brief A parameter written with a type parameter as its type.
  struct GenericParam {
    TypeId type;     ///< The parameter's type here.
    TypeId base;     ///< What the type parameter stands for here.
    bool is_pointer; ///< Written `*T` or `*mut T` rather than `T`.
  };

  /// @brief Tells whether @p expr names such a parameter.
  /// @param expr Any expression.
  /// @return The parameter, or nothing.
  std::optional<GenericParam> generic_param(const ast::Expr* expr);

  /// @brief Builds the type that an expression such as `json.Value` names.
  /// @param expr An expression that names_type() accepts.
  /// @return The type as written, or null.
  const ast::TypeNode* type_written(const ast::Expr* expr);

  /// @brief Checks one `fits` block.
  /// @param fits The block.
  /// @param prefix The module it is written in.
  void check_fits(const ast::FitsDecl& fits, const std::string& prefix);

  /// @brief Returns what keeps an interface from being a value.
  /// @param decl The interface.
  /// @return A sentence about one of its methods, or an empty string.
  [[nodiscard]] static std::string problem(const ast::InterfaceDecl& decl);

  ModuleAnalyzer& sema_; ///< The analysis.
};

} // namespace slang::sema

#endif // SLANG_LIB_SEMA_INTERFACE_VALUES_HPP
