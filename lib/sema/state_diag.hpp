/// @file
/// @brief Diagnostics and logging state shared across semantic analysis parts.

#ifndef SLANG_LIB_SEMA_STATE_DIAG_HPP
#define SLANG_LIB_SEMA_STATE_DIAG_HPP

#include "slang/diag/diagnostic.hpp"
#include "slang/source/source_buffer.hpp"
#include "slang/support/logger.hpp"

#include <cstddef>
#include <cstdint>
#include <set>
#include <string>
#include <tuple>

namespace slang::sema {

/// @brief Diagnostic engine, logger, and deduplication tables for semantic analysis.
struct DiagState {
    /// @brief Initializes diagnostic state.
    /// @param diag Receives semantic errors and warnings.
    /// @param logger Receives trace messages; may be null.
    DiagState(diag::DiagnosticEngine& diag, support::Logger* logger)
        : diag_(diag), logger_(logger)
    {
    }

    /// Receives the errors.
    diag::DiagnosticEngine& diag_;
    /// Receives trace messages; may be null.
    support::Logger* logger_;
    /// Place and message of each error that `report_once` has reported.
    std::set<std::tuple<std::uint32_t, std::size_t, std::string>> reported_;
    /// Places where `require_unsafe` has reported an error.
    std::set<std::tuple<std::uint32_t, std::size_t, std::size_t>>
        unsafe_reported_;
};

} // namespace slang::sema

#endif // SLANG_LIB_SEMA_STATE_DIAG_HPP
