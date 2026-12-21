/// @file
/// @brief What the analysis of a module has found out so far, composed from
///        subject-specific state structs.

#ifndef SLANG_LIB_SEMA_ANALYZER_STATE_HPP
#define SLANG_LIB_SEMA_ANALYZER_STATE_HPP

#include "state_body.hpp"
#include "state_consts.hpp"
#include "state_decls.hpp"
#include "state_diag.hpp"
#include "state_sigs.hpp"
#include "state_types.hpp"

namespace slang::sema {

/// @brief Composite state shared by `ModuleAnalyzer` and its parts.
struct AnalyzerState : DiagState,
                       DeclState,
                       TypeState,
                       SigState,
                       ConstState,
                       BodyState {
    /// @brief Starts with nothing known.
    /// @param diag Receives the errors.
    /// @param logger Receives trace messages; may be null.
    AnalyzerState(diag::DiagnosticEngine& diag, support::Logger* logger)
        : DiagState(diag, logger)
    {
    }
};

} // namespace slang::sema

#endif // SLANG_LIB_SEMA_ANALYZER_STATE_HPP
