/// @file
/// @brief Which generic functions need the zero value of a type parameter, found from their bodies.

#ifndef SLANG_LIB_SEMA_ZERO_NEEDS_HPP
#define SLANG_LIB_SEMA_ZERO_NEEDS_HPP

#include "slang/ast/fwd.hpp"
#include "slang/hir/types.hpp"
#include "slang/source/source_buffer.hpp"

#include <compare>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace slang::sema {

class ModuleAnalyzer;

/// @brief A piece of generic code that can ask for a zero value.
struct ZeroUser {
  const ast::FunDecl* function = nullptr; ///< Declaration, as parsed.
  /// Parameter whose default is meant; nothing for the body.
  std::optional<std::size_t> default_of = std::nullopt;

  /// @brief Orders users, so that they can be keys.
  /// @return Order by declaration, then by parameter.
  friend auto operator<=>(const ZeroUser&, const ZeroUser&) = default;
};

/// @brief What the bodies of all generic functions ask of their type parameters.
///
/// The check of the generic bodies fills it in, before any instance is made. From then on such a
/// need counts like a written bound `T: Zero`.
struct ZeroNeeds {
  /// For each user the type parameters, by name, and a place that needs their zero value.
  std::map<ZeroUser, std::map<std::string, source::SourceSpan>> params;
  /// Places, as file and offset, where generic code asks for a value that no instance could give.
  std::set<std::pair<std::uint32_t, std::size_t>> mistakes;
};

/// @brief One generic function that uses another.
struct ZeroUse {
  ZeroUser user;                           ///< Whose code it is in.
  std::map<std::string, hir::TypeId> own;  ///< Type parameters of the user.
  ZeroUser used;                           ///< What it calls or refers to.
  std::map<std::string, hir::TypeId> args; ///< Type arguments that it passes.
  std::set<hir::TypeId> promised;          ///< Parameters that are bounded by `Zero`.
  source::SourceSpan span;                 ///< Where.
};

/// @brief Type argument that lacks the zero value that a function needs.
struct MissingZero {
  hir::TypeId type = hir::kInvalidTypeId; ///< The argument.
  std::string why;                        ///< What is missing, for a message.
};

/// @brief State of the search while generic bodies are checked.
struct ZeroSearch {
  /// The code being checked; without one, nothing is noted.
  std::optional<ZeroUser> user = std::nullopt;
  /// Its type parameters.
  const std::map<std::string, hir::TypeId>* own = nullptr;
  /// Needs of each user for itself.
  std::map<ZeroUser, std::map<std::string, source::SourceSpan>> needs = {};
  /// All uses of other generic code.
  std::vector<ZeroUse> uses = {};
};

/// @brief Finds and checks the needs for zero values.
///
/// `T()` can mean only one thing, so nobody has to write `T: Zero` for it. The caller who passes a
/// type without a zero value still hears of it at the call, not from inside the function.
class ZeroNeedCheck {
public:
  /// @brief Constructs the helper.
  /// @param analyzer Owning module analyzer.
  explicit ZeroNeedCheck(ModuleAnalyzer& analyzer) : a_(analyzer) {}

  /// @brief Names the code whose needs are noted until the end of a scope.
  class Scope {
  public:
    /// @brief Starts to note the needs of @p user.
    /// @param analyzer Owning module analyzer.
    /// @param user Code that is about to be checked.
    /// @param own Its type parameters; must outlive the scope.
    Scope(ModuleAnalyzer& analyzer, ZeroUser user, const std::map<std::string, hir::TypeId>& own);
    /// @brief Goes back to the code outside.
    ~Scope();
    Scope(const Scope&) = delete;
    Scope& operator=(const Scope&) = delete;

  private:
    ModuleAnalyzer& a_;
    std::optional<ZeroUser> outer_user_;
    const std::map<std::string, hir::TypeId>* outer_own_;
  };

  /// @brief Tells whether generic code is being checked, so that needs are noted.
  /// @return `true` within a Scope.
  [[nodiscard]] bool is_noting() const;

  /// @brief Notes that the code being checked needs the zero value of a type.
  /// @param type Type that may be built from type parameters.
  /// @param span Where it is needed.
  void note_value(hir::TypeId type, source::SourceSpan span);

  /// @brief Notes that generic code asks for a value that no instance could give.
  /// @param span Where; nothing is noted unless generic code is being checked.
  void note_mistake(source::SourceSpan span);

  /// @brief Notes that the code being checked uses other generic code.
  /// @param used What it uses.
  /// @param args Type arguments that it passes.
  /// @param span Where.
  void note_use(ZeroUser used, const std::map<std::string, hir::TypeId>& args,
                source::SourceSpan span);

  /// @brief Fills in `zero_needs_` once all generic code has been checked: passes each need on to
  ///        all who use that code, and reports uses that no type parameter can satisfy, such as
  ///        `make![*T]()` (`S0020`).
  void spread();

  /// @brief Tells whether a method asks for the zero value of a type parameter of its type.
  /// @param method Declaration of a method without type parameters of its own.
  /// @return `true` if it is only there for some type arguments.
  [[nodiscard]] bool limits(const ast::FunDecl& method) const;

  /// @brief Checks type arguments against the needs of a function.
  /// @param user Function that is to be used.
  /// @param args Its type arguments, by the names in its declaration.
  /// @param span Where to report a failure (`S0020`), if at all.
  /// @return Whether every type that needs a zero value has one.
  bool are_met(ZeroUser user, const std::map<std::string, hir::TypeId>& args,
               std::optional<source::SourceSpan> span);

  /// @brief Finds a type argument that lacks a zero value that a function needs.
  /// @param user Function that is to be used.
  /// @param args Its type arguments.
  /// @param open Receives the type parameters that decide it, if given.
  /// @return The first one, or nothing.
  [[nodiscard]] std::optional<MissingZero> missing(ZeroUser user,
                                                   const std::map<std::string, hir::TypeId>& args,
                                                   std::set<hir::TypeId>* open = nullptr) const;

  /// @brief Finds the place to blame for a missing zero value.
  /// @param span Where the value is made.
  /// @return Where the program asked for the instance or the default that makes it, unless the
  ///         mistake is in the generic code itself.
  [[nodiscard]] source::SourceSpan place_to_blame(source::SourceSpan span) const;

private:
  ModuleAnalyzer& a_;
};

} // namespace slang::sema

#endif // SLANG_LIB_SEMA_ZERO_NEEDS_HPP
