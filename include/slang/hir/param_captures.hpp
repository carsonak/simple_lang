/// @file
/// @brief Proves which pointer parameters of a function never escape the call.

#ifndef SLANG_HIR_PARAM_CAPTURES_HPP
#define SLANG_HIR_PARAM_CAPTURES_HPP

#include "slang/hir/fwd.hpp"

namespace slang::hir {

/// @brief Computes `HirFunction::no_capture_params` for every concrete function in @p mod.
///
/// Bit `i` (for `i < 64`) is set only when parameter `i` is a non-region-fat pointer (`*T` or
/// `*mut T`) whose address and provenance never escape the call: it is only dereferenced, read or
/// written through fields/indices, or forwarded to known non-capturing callees, and never returned,
/// stored into memory/aggregates, cast, compared, or passed to unknown/`extern`/suspending calls.
///
/// Cached foreign functions keep their pre-populated `no_capture_params` bitmask.
/// @param mod Verified module whose concrete bodies are inspected.
void analyze_param_captures(HirModule& mod);

} // namespace slang::hir

#endif // SLANG_HIR_PARAM_CAPTURES_HPP
