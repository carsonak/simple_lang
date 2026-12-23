/// @file
/// @brief Upper bounds for the work of functions, for callers that see only their declaration.

#ifndef SLANG_HIR_WORK_BOUNDS_HPP
#define SLANG_HIR_WORK_BOUNDS_HPP

#include "slang/hir/fwd.hpp"

#include <cstdint>

namespace slang::hir {

/// @brief What a call into the runtime counts for. Most allocate, compare or format; few take long.
inline constexpr std::uint32_t kRuntimeCallWork = 2048;

/// @brief Works out `HirFunction::work_bound` for every function of a program.
///
/// A loop in a coroutine has to ask now and then whether to stop. How often depends on how long a
/// turn can take, so it matters whether a function that the turn calls is short. Its unit is
/// compiled apart from the caller's, which cannot look inside.
///
/// The bounds count machine instructions, all paths together, and only have to be right within an
/// order of magnitude. They are rounded up to a power of four: a small change to a function then
/// rarely changes its bound, so its callers need not be compiled again. Whatever may take long is
/// not bounded: loops, recursion, waiting, destroying values, formatting, and calls of functions
/// that are unknown, such as those of C or behind a function value.
/// @param mod The checked program; its functions know already which of them may wait.
void bound_work(HirModule& mod);

} // namespace slang::hir

#endif // SLANG_HIR_WORK_BOUNDS_HPP
