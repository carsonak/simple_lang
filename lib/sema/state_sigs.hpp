/// @file
/// @brief Function signatures, monomorphization queue, and call-graph state.

#ifndef SLANG_LIB_SEMA_STATE_SIGS_HPP
#define SLANG_LIB_SEMA_STATE_SIGS_HPP

#include "analyzer_types.hpp"
#include "zero_needs.hpp"

#include "slang/sema/sema.hpp"
#include "slang/source/source_buffer.hpp"

#include <cstddef>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <tuple>
#include <unordered_map>
#include <vector>

namespace slang::sema {

/// @brief Function signatures, pending generic instantiations, and call/ctor edges.
struct SigState {
  /// Signatures of all functions and methods, by canonical name.
  std::map<std::string, FnSig> fn_sigs_;
  /// Further declarations of `extern` functions, which must agree with the one in `fn_sigs_`.
  std::vector<FnSig> repeated_externs_;
  /// Functions used as values, whose signature the receiving type fixes.
  std::set<std::string> fn_values_;
  /// Parameters that their function never reads: function, name, place.
  std::vector<std::tuple<std::string, std::string, source::SourceSpan>> unused_params_;
  /// Instances of generic functions whose bodies are still to be lowered.
  std::vector<PendingMonoFun> pending_mono_funs_;
  /// Where the program asked for the instance being lowered.
  std::optional<source::SourceSpan> requested_at_;
  /// Call that left out the argument whose default is being lowered.
  std::optional<source::SourceSpan> default_used_at_;
  /// Zero values that generic functions need, known before any instance is made.
  ZeroNeeds zero_needs_;
  /// Notes for `zero_needs_` while generic bodies are checked.
  ZeroSearch zero_search_;
  /// Who calls whom, by name, through which the need to suspend spreads.
  std::unordered_map<std::string, std::set<std::string>> call_edges_;
  /// Constructor calls, through which the need for a region spreads.
  std::unordered_map<std::string, std::set<std::string>> ctor_edges_;
  /// Closures made so far in each function, by its name. Counting within the function keeps a
  /// closure's name the same whichever module is compiled, and in whatever order.
  std::map<std::string, std::size_t, std::less<>> closure_counts_;
  /// Cached body-derived effects for unchanged foreign functions whose bodies are skipped.
  std::unordered_map<std::string, ForeignFnSummary> cached_foreign_summaries_;
};

} // namespace slang::sema

#endif // SLANG_LIB_SEMA_STATE_SIGS_HPP
