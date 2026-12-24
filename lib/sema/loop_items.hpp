/// @file
/// @brief Loops over types that hand out their elements themselves.

#ifndef SLANG_LIB_SEMA_LOOP_ITEMS_HPP
#define SLANG_LIB_SEMA_LOOP_ITEMS_HPP

#include "operator_methods.hpp"

#include <memory>
#include <string_view>
#include <vector>

namespace slang::sema {

/// @brief Lowers `for x <- e` where the type of `e` has operators for it.
///
/// With `op [..]` the loop goes through the slice `e[..]`. With `op iter`, or when `e` has a method
/// `next` itself, it becomes
///
///     var found: Option![T];
///     for const it = e.iter().&mut; { found = it.next(); yield found.is_some(); } {
///         const x = found.unwrap_next();
///         ...
///     }
///
/// so every later pass sees ordinary calls.
class LoopItems {
public:
  /// @brief Works on the module under analysis.
  /// @param analyzer The analysis; outlives this object.
  explicit LoopItems(ModuleAnalyzer& analyzer) : sema_(analyzer), operators_(analyzer) {}

  /// @brief Finds out how to go through a value, and declares the variables.
  /// @param iterable The value. It stays, or becomes the slice, when the result is `false`.
  /// @param names Names of the variables.
  /// @param loop Gets its start and its condition when the result is `true`.
  /// @param span The loop.
  /// @return Whether the loop calls `next`.
  bool open(std::unique_ptr<HirExpr>& iterable, const ast::ForRange& names, HirFor& loop,
            source::SourceSpan span);

  /// @brief Finishes a loop for which open() returned `true`.
  /// @param loop The loop with its body.
  /// @param span The loop.
  /// @return The loop together with what it needs before it.
  std::unique_ptr<HirStmt> close(HirFor loop, source::SourceSpan span);

private:
  /// @brief Follows pointers and `op deref` to what can be gone through.
  /// @param value The value as written.
  /// @param is_given Written as `move v`: its elements go to the rounds.
  /// @return Whether @p value is now an iterator, as a place or a value.
  bool find_iterator(std::unique_ptr<HirExpr>& value, bool is_given, bool has_index);

  /// @brief Makes a loop over a collection of `*mut` lend the collection `*mut`, where it can.
  ///
  /// The rounds may then change what the elements lead to, and nothing else reaches it meanwhile.
  /// Through a `[]T`, an element would only allow reading.
  /// @param items The slice that the loop goes through, from `op [..]`.
  void allow_changes_through(hir::HirExpr& items);

  /// @brief Makes the iterator that hands out the elements of an array.
  /// @param array The array, moved.
  /// @param elem Type of its elements, which have destructors.
  /// @return A `core.Items![T]` over a hidden variable that holds the array.
  std::unique_ptr<HirExpr> take_array(std::unique_ptr<HirExpr> array, TypeId elem);

  /// @brief Declares the index and the item, or the two parts of the item.
  void declare_names(TypeId item, const ast::ForRange& names, source::SourceSpan span);

  /// @brief Declares one variable of the body and gives it its value.
  ///
  /// A name for a `*T` stands for the `T` in its place, as in a loop over a slice.
  /// @param name Name of the variable.
  /// @param at Where the name is written, for messages about it.
  /// @param value Its value.
  void declare_item(std::string_view name, source::SourceSpan at, std::unique_ptr<HirExpr> value);

  /// @brief Declares a variable that no program can name.
  std::unique_ptr<HirExpr> hidden(std::string_view name, TypeId type, source::SourceSpan span);

  /// @brief Makes the statement that gives a variable its first value.
  static std::unique_ptr<HirStmt> first_value(const HirExpr& variable,
                                              std::unique_ptr<HirExpr> value);

  /// @brief Returns another use of a variable.
  static std::unique_ptr<HirExpr> again(const HirExpr& variable);

  /// @brief Calls a method of `Option` on the variable with the next element.
  std::unique_ptr<HirExpr> ask_found(std::string_view method, bool is_mut);

  ModuleAnalyzer& sema_;                         ///< The analysis.
  OperatorMethods operators_;                    ///< Finds and calls methods.
  std::unique_ptr<HirExpr> found_;               ///< Holds what `next` returned.
  std::vector<std::unique_ptr<HirStmt>> before_; ///< Run before the loop.
  std::vector<std::unique_ptr<HirStmt>> first_;  ///< Run first in each round.
};

} // namespace slang::sema

#endif // SLANG_LIB_SEMA_LOOP_ITEMS_HPP
