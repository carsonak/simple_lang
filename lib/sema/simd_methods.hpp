/// @file
/// @brief Static and instance methods of portable SIMD vectors `Simd![T, N]`.

#ifndef SLANG_LIB_SEMA_SIMD_METHODS_HPP
#define SLANG_LIB_SEMA_SIMD_METHODS_HPP

#include "module_analyzer.hpp"
#include "slang/support/spelling.hpp"

#include <memory>

namespace slang::sema {

/// @brief Lowers `Simd![T, N]` static constructors (`splat`, `load`, `from_array`)
///        and instance methods (`get`, `set`, `store`, `shuffle`, `wrapping_*`,
///        `reduce_*`, `any`, `all`, `len`, `to_array`).
class SimdMethods {
public:
    /// @brief Constructs a SIMD method lowering helper for @p analyzer.
    /// @param analyzer Owning semantic analyzer.
    explicit SimdMethods(ModuleAnalyzer& analyzer) : sema_(analyzer) {}

    /// @brief Lowers a static call on `Simd![T, N]` (or a type alias to one),
    ///        such as `Simd![u32, 4].splat(1)` or `Simd![u32, 4].load(s, 0)`.
    /// @param fld Target type and method name as written.
    /// @param call Call expression as written.
    /// @param span Span of the call.
    /// @return Lowered HIR expression, or `nullptr` if @p fld does not target a `Simd` type.
    std::unique_ptr<HirExpr> lower_static(const ast::FieldExpr& fld,
                                          const ast::CallExpr& call,
                                          source::SourceSpan span);

    /// @brief Lowers an instance method call on a `Simd![T, N]` value.
    /// @param recv Lowered receiver expression; consumed when a SIMD receiver is matched.
    /// @param recv_ty Underlying receiver type (after auto-deref).
    /// @param fld Field expression naming the method.
    /// @param call Call expression as written.
    /// @param span Span of the call.
    /// @return Lowered HIR expression, or `nullptr` if @p recv_ty is not a `SimdType`.
    std::unique_ptr<HirExpr> lower_method(std::unique_ptr<HirExpr>& recv,
                                          TypeId recv_ty,
                                          const ast::FieldExpr& fld,
                                          const ast::CallExpr& call,
                                          source::SourceSpan span);

    /// @brief Offers valid `Simd![T, N]` instance method names to @p near.
    /// @param near Spelling suggestion collector.
    static void offer_names(support::Closest& near);

private:
    /// @brief Resolves a static target expression naming `Simd![T, N]` or a type alias to one.
    /// @param target Receiver expression before `.method`.
    /// @return Interned `SimdType` TypeId, `error_ty()` if invalid `Simd`, or `std::nullopt`.
    std::optional<TypeId> resolve_simd_target(const ast::Expr* target);

    /// @brief Lowers `a.shuffle(b, mask)` with compile-time mask validation.
    /// @param recv Lowered first vector operand.
    /// @param recv_ty Concrete `SimdType` TypeId.
    /// @param sv Unpacked `SimdType` descriptor.
    /// @param call Call expression as written.
    /// @param span Span of the call.
    /// @return Lowered `__slang_simd_shuffle` call or error expression.
    std::unique_ptr<HirExpr> lower_shuffle(std::unique_ptr<HirExpr> recv,
                                           TypeId recv_ty, const SimdType& sv,
                                           const ast::CallExpr& call,
                                           source::SourceSpan span);

    ModuleAnalyzer& sema_; ///< Owning semantic analyzer.
};

} // namespace slang::sema

#endif // SLANG_LIB_SEMA_SIMD_METHODS_HPP
