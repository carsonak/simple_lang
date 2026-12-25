/// @file
/// @brief Reference checks over finished HIR; see `docs/compiler/borrow_check.md`.

#ifndef SLANG_SEMA_BORROW_CHECK_HPP
#define SLANG_SEMA_BORROW_CHECK_HPP

#include "slang/diag/diagnostic.hpp"
#include "slang/hir/fwd.hpp"

namespace slang::sema {

/// @brief Checks that no reference outlives, or is used across a change to, what it points to.
///
/// Each value whose type holds a reference carries the *loans* it was made from: the variable or
/// temporary it points into, or memory from outside the function. A loan ends when its target is
/// changed, moved, lent `*mut`, or goes out of scope; a `*mut` loan also ends when its target is
/// used any other way. The rules, checked within one function:
/// - Returning a reference to a local or temporary, or storing one in a place reached through a
///   pointer, is an error (`S0041`); so is using a value whose target no longer exists.
/// - Using a value after a loan it holds has ended is an error (`S0042`). The arguments of one call
///   are taken together, so `v.push(v.len())` is fine, but one call cannot get a `*mut` and another
///   reference to one variable.
/// - At a call only the signature counts: a returned reference may point into any
///   argument, and a `*mut` argument that can hold references may keep any reference passed
///   alongside it.
/// - A closure holds loans on the variables it captures without `move`.
/// - A task holds its arguments' loans until it is waited for, and ending one of them before is an
///   error at once (`S0043`). Values sent on a channel, and the arguments of a coroutine nobody
///   waits for, hold no references other than to constants.
/// @param mod Module after the ownership pass.
/// @param diag Sink for errors; each one is reported once.
/// @param params_are_values Whether a type parameter stands for a type without references. So
///   generic code is checked where it is written for all such types; an instance with a type that
///   has some is checked by itself.
void check_borrows(hir::HirModule& mod, diag::DiagnosticEngine& diag,
                   bool params_are_values = false);

} // namespace slang::sema

#endif // SLANG_SEMA_BORROW_CHECK_HPP
