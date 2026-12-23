/// @file
/// @brief What the borrow checker knows at a point of a function: loans, places, and temporaries.
#ifndef SLANG_LIB_SEMA_BORROW_STATE_HPP
#define SLANG_LIB_SEMA_BORROW_STATE_HPP

#include "slang/hir/expressions.hpp"
#include "slang/hir/module.hpp"
#include "slang/source/source_buffer.hpp"

#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

namespace slang::sema {

using namespace slang::hir;

/// @brief What a reference points into.
enum class OriginKind : std::uint8_t {
  Local,        ///< The storage of a variable of this function.
  Temp,         ///< A temporary, which ends with its statement.
  Outside,      ///< What a parameter refers to; outlives the function.
  Region,       ///< The memory of a region block, named by its LocalId.
  Frame,        ///< A temporary with nothing to destroy, by its number: its
                ///< stack slot lasts until the function returns.
  OneCoroutine, ///< No reference: the value holds one of the type `id`
                ///< where its own type does not tell, as in a closure.
};

/// @brief Why a loan ended.
enum class Ended : std::uint8_t {
  No,      ///< Still valid.
  Changed, ///< The target was assigned, moved, or lent `*mut`.
  Used,    ///< The target was used while lent `*mut`.
  Gone,    ///< The target went out of scope.
};

/// @brief One reference a value may hold.
struct Loan {
  OriginKind kind = OriginKind::Outside; ///< What the reference points into.
  std::uint32_t id = 0;                  ///< LocalId (of the parameter, for Outside) or
                                         ///< temporary number.
  bool is_mut = false;                   ///< Lent as `*mut`.
  /// For Outside: reached through a pointer stored in what the parameter points to, rather than in
  /// it directly.
  bool deep = false;
  std::uint32_t stamp = 0;       ///< Creation order, for the two-phase rule.
  Ended ended = Ended::No;       ///< Whether it may have ended, and why.
  source::SourceSpan ended_at{}; ///< Where it ended.

  /// @brief Returns whether both lend the same thing in the same way.
  /// @param o Loan to compare with.
  /// @return `true` when only the stamps and the ends may differ.
  [[nodiscard]] bool same_target(const Loan& o) const {
    return kind == o.kind && id == o.id && is_mut == o.is_mut && deep == o.deep;
  }

  /// @brief Returns whether the target belongs to this function.
  /// @return `false` for what a parameter refers to.
  [[nodiscard]] bool is_local() const {
    return kind != OriginKind::Outside && kind != OriginKind::OneCoroutine;
  }
};

/// @brief Set of loans, without two of the same target.
using Loans = std::vector<Loan>;

/// @brief Adds @p loan to @p set; a loan that may have ended stays ended.
/// @param set Set to extend.
/// @param loan Loan to add.
/// @return Whether the set says more than before.
inline bool add_loan(Loans& set, const Loan& loan) {
  for (Loan& l : set) {
    if (l.same_target(loan)) {
      const bool ends = l.ended == Ended::No && loan.ended != Ended::No;
      if (ends) {
        l.ended = loan.ended;
        l.ended_at = loan.ended_at;
      }
      return ends;
    }
  }
  set.push_back(loan);
  return true;
}

/// @brief Adds every loan of @p from to @p to.
/// @param to Set to extend.
/// @param from Loans to add.
/// @return Whether the set says more than before.
inline bool add_loans(Loans& to, const Loans& from) {
  bool more = false;
  for (const Loan& l : from)
    more = add_loan(to, l) || more;
  return more;
}

/// @brief What a temporary holds while something refers to it.
struct TempValue {
  Loans loans;       ///< Loans of the value.
  bool ends = false; ///< Destroyed with its statement.
  /// Type of the elements, for what a `for` loop goes through.
  TypeId elements = kInvalidTypeId;
};

/// @brief Loans of every variable at one program point.
struct Flow {
  /// Indexed by LocalId; after those, by `BorrowPass::place_slot`.
  std::vector<Loans> loans;
  std::map<std::uint32_t, TempValue> temps; ///< By temporary number.
  bool reachable = false;                   ///< `false` when no path gets here.

  /// @brief Joins the state of another path into this one.
  /// @param other State at the end of the other path.
  /// @return Whether this state says more than before.
  bool merge(const Flow& other) {
    if (!other.reachable)
      return false;
    if (!reachable) {
      *this = other;
      return true;
    }
    bool more = false;
    for (std::size_t i = 0; i < loans.size(); ++i)
      more = add_loans(loans[i], other.loans[i]) || more;
    for (const auto& [id, temp] : other.temps) {
      TempValue& own = temps[id];
      own.ends = temp.ends;
      more = add_loans(own.loans, temp.loans) || more;
    }
    return more;
  }
};

/// @brief Construct that `yield`, `break`, or `continue` may target.
struct Frame {
  std::string label;             ///< Label, or empty.
  bool is_loop = false;          ///< `break` and `continue` may target it.
  std::size_t declared_mark = 0; ///< Locals declared inside start here.
  Flow exits;                    ///< Joined states of `yield`/`break` paths.
  Flow continues;                ///< Joined states of `continue` paths.
  Loans result;                  ///< Loans of the yielded values.
};

/// @brief Where a place lives: in a variable of this function, or behind the given pointer loans.
struct Place {
  std::optional<LocalId> local; ///< Root variable, when not behind a pointer.
  Loans behind;                 ///< Pointer loans otherwise.
  bool is_temp = false;         ///< An rvalue held in a temporary.
  Loans temp;                   ///< Loan on that temporary.
};

/// @brief Reference types a value may contain.
struct RefTypes {
  std::set<TypeId> types; ///< Pointer, slice, and `str` types.
  bool any = false;       ///< Holds a value whose type is not known.
  /// Whether one of those is neither a function nor of a type parameter.
  bool is_open = false;
  bool has_param = false;     ///< One has the type of a type parameter.
  bool has_untyped = false;   ///< One is an `any` or an interface value.
  std::set<TypeId> tasks;     ///< Task types; a task uses its references all along.
  std::set<TypeId> functions; ///< Types of the function values.
  std::set<TypeId> owners;    ///< Structs that hold memory through a `RawPtr`.
  std::set<TypeId> seen;      ///< Aggregates already visited.
};

} // namespace slang::sema

#endif // SLANG_LIB_SEMA_BORROW_STATE_HPP
