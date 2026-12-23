/// @file
/// @brief Static and instance methods of portable SIMD vectors `Simd![T, N]`.

#ifndef SLANG_LIB_SEMA_SIMD_METHODS_HPP
#define SLANG_LIB_SEMA_SIMD_METHODS_HPP

#include "module_analyzer.hpp"

#include "slang/support/spelling.hpp"

#include <memory>

namespace slang::sema {

/// @brief Lowers `Simd![T, N]` static constructors (`splat`, `load`, `from_array`) and instance
///        methods (`get`, `set`, `store`, `shuffle`, `wrapping_*`, `reduce_*`, `any`, `all`, `len`,
///        `to_array`).
class SimdMethods {
public:
  /// @brief Constructs a SIMD method lowering helper for @p analyzer.
  /// @param analyzer Owning semantic analyzer.
  explicit SimdMethods(ModuleAnalyzer& analyzer) : sema_(analyzer) {}

  /// @brief Lowers a static call on `Simd![T, N]` (or a type alias to one), such as `Simd![u32,
  ///        4].splat(1)` or `Simd![u32, 4].load(s, 0)`.
  /// @param fld Target type and method name as written.
  /// @param call Call expression as written.
  /// @param span Span of the call.
  /// @return Lowered HIR expression, or `nullptr` if @p fld does not target a `Simd` type.
  std::unique_ptr<HirExpr> lower_static(const ast::FieldExpr& fld, const ast::CallExpr& call,
                                        source::SourceSpan span);

  /// @brief Lowers an instance method call on a `Simd![T, N]` value.
  /// @param recv Lowered receiver expression; consumed when a SIMD receiver is matched.
  /// @param recv_ty Underlying receiver type (after auto-deref).
  /// @param fld Field expression naming the method.
  /// @param call Call expression as written.
  /// @param span Span of the call.
  /// @return Lowered HIR expression, or `nullptr` if @p recv_ty is not a `SimdType`.
  std::unique_ptr<HirExpr> lower_method(std::unique_ptr<HirExpr>& recv, TypeId recv_ty,
                                        const ast::FieldExpr& fld, const ast::CallExpr& call,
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
  std::unique_ptr<HirExpr> lower_shuffle(std::unique_ptr<HirExpr> recv, TypeId recv_ty,
                                         const SimdType& sv, const ast::CallExpr& call,
                                         source::SourceSpan span);

  /// @brief The vector that a method is called on.
  struct Receiver {
    std::unique_ptr<HirExpr>& value; ///< The vector, or a pointer to it.
    TypeId type;                     ///< Type of the vector.
    SimdType vector;                 ///< The same, unpacked.
  };

  /// @brief Takes the vector out of the receiver, reading it through a pointer.
  /// @param on The receiver; empty afterwards.
  /// @return The vector.
  static std::unique_ptr<HirExpr> take(Receiver& on);

  /// @brief Checks how many arguments a call has, or reports `S0016`.
  /// @param call Call expression as written.
  /// @param method Name of the method.
  /// @param count How many it takes.
  /// @param described The same in words, for the message.
  /// @param span Span of the call.
  /// @return `true` when the number is right.
  bool has_arguments(const ast::CallExpr& call, std::string_view method, std::size_t count,
                     std::string_view described, source::SourceSpan span);

  /// @brief Lowers an argument that must have one exact type.
  /// @param arg The argument as written.
  /// @param type What it has to be.
  /// @param shown What the message calls it.
  /// @return The argument, or null after reporting `S0010`.
  std::unique_ptr<HirExpr> lower_argument(const ast::Expr* arg, TypeId type,
                                          std::string_view shown);

  /// @brief Checks that the lanes are integers, or reports `S0013`.
  /// @param on The receiver.
  /// @param method Name of the method.
  /// @param span Span of the call.
  /// @return `true` when they are.
  bool is_for_integers(const Receiver& on, std::string_view method, source::SourceSpan span);

  /// @brief Lowers `len`, `get`, `set`, `store` and `to_array`.
  /// @param on The receiver.
  /// @param method Name of the method.
  /// @param call Call expression as written.
  /// @param span Span of the call.
  /// @return The call, or an error expression after reporting.
  std::unique_ptr<HirExpr> lower_lanes(Receiver& on, std::string_view method,
                                       const ast::CallExpr& call, source::SourceSpan span);

  /// @brief Lowers the methods that calculate without looking for overflow.
  /// @param on The receiver.
  /// @param method Name of the method.
  /// @param call Call expression as written.
  /// @param span Span of the call.
  /// @return The call, or an error expression after reporting.
  std::unique_ptr<HirExpr> lower_wrapping(Receiver& on, std::string_view method,
                                          const ast::CallExpr& call, source::SourceSpan span);

  /// @brief Lowers the methods that make one value of all lanes.
  /// @param on The receiver.
  /// @param method Name of the method.
  /// @param call Call expression as written.
  /// @param span Span of the call.
  /// @return The call, or an error expression after reporting.
  std::unique_ptr<HirExpr> lower_reduction(Receiver& on, std::string_view method,
                                           const ast::CallExpr& call, source::SourceSpan span);

  ModuleAnalyzer& sema_; ///< Owning semantic analyzer.
};

} // namespace slang::sema

#endif // SLANG_LIB_SEMA_SIMD_METHODS_HPP
