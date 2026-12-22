/// @file
/// @brief `select`, and the methods of channels.

#ifndef SLANG_LIB_SEMA_CHANNELS_HPP
#define SLANG_LIB_SEMA_CHANNELS_HPP

#include "module_analyzer.hpp"

#include <memory>
#include <string_view>

namespace slang::sema {

/// @brief Checks and lowers what programs do with channels, apart from `ch <- v`,
///        `<-ch` and `for`.
class Channels {
public:
    /// @brief Prepares the use in one analysis.
    /// @param analyzer The analysis.
    explicit Channels(ModuleAnalyzer& analyzer) : a_(analyzer) {}

    /// @brief Lowers `select { ... }`.
    /// @param select The expression as written.
    /// @param expected Type that the context asks for, or an invalid one.
    /// @param span Its span.
    /// @return The lowered expression.
    std::unique_ptr<hir::HirExpr> lower_select(const ast::SelectExpr& select,
                                               hir::TypeId expected,
                                               source::SourceSpan span);

    /// @brief Lowers `close`, `is_closed`, `try_send` and `try_recv`.
    /// @param channel Lowered receiver, not a pointer; taken when @p method is known.
    /// @param method Name as written.
    /// @param call Call as written.
    /// @param span Its span.
    /// @return The lowered call, or an error expression.
    std::unique_ptr<hir::HirExpr> lower_method(std::unique_ptr<hir::HirExpr> channel,
                                               std::string_view method,
                                               const ast::CallExpr& call,
                                               source::SourceSpan span);

private:
    /// @brief Lowers the channel of an arm and notes what it carries.
    void lower_channel(const ast::Expr* channel, hir::HirSelectArm& arm);
    void lower_receive_arm(const ast::SelectArm& written, hir::HirSelectArm& arm,
                           YieldInfo& yields);
    /// @brief `if !ok { v = zero; }`, so that a name always has a value of its type.
    std::unique_ptr<hir::HirStmt> give_zero_when_closed(const hir::HirSelectArm& arm,
                                                        const ast::SelectArm& written);
    /// @brief `{ yield value; }`
    std::unique_ptr<hir::HirBlock> block_that_yields(bool value, source::SourceSpan span);

    ModuleAnalyzer& a_;
};

} // namespace slang::sema

#endif // SLANG_LIB_SEMA_CHANNELS_HPP
