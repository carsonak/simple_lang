/// @file
/// @brief Function, method, constructor, and variant call lowering.

#ifndef SLANG_LIB_SEMA_CALLS_HPP
#define SLANG_LIB_SEMA_CALLS_HPP

#include "analyzer_types.hpp"
#include "slang/ast/fwd.hpp"
#include "slang/hir/fwd.hpp"
#include "slang/hir/types.hpp"
#include "slang/source/source_buffer.hpp"

#include <cstddef>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace slang::ast {
struct CallExpr;
struct IdentExpr;
struct FieldExpr;
} // namespace slang::ast

namespace slang::sema {

using namespace slang::hir;

class ModuleAnalyzer;

/// @brief Lowers direct calls, method calls, constructor calls, and variant calls.
class Calls {
public:
    /// @brief Constructs the call lowering helper.
    /// @param analyzer Owning module analyzer.
    explicit Calls(ModuleAnalyzer& analyzer) : a_(analyzer) {}

    /// @brief The active region, as the region argument of a constructor call.
    ///
    /// Only constructors receive a region without asking. The caller takes one of
    /// its own only if @p ctor turns out to allocate.
    /// @param ctor Constructor being called.
    /// @param span Source span of the call.
    /// @return Expression reading the active region.
    std::unique_ptr<HirExpr> region_of_construction(const std::string& ctor,
                                                    source::SourceSpan span);

    /// @brief Returns whether a result can only hold references that the arguments
    ///        held before, see `HirCall::returns_held`.
    /// @param sig Input parameter.
    /// @return Computed result.
    [[nodiscard]] bool returns_held(const FnSig& sig) const;

    /// @brief Lowers the default value of a parameter for a call that leaves it
    ///        out, with the names that its function sees, not its caller.
    /// @param callee Signature of the function.
    /// @param index The parameter.
    /// @return Computed result.
    std::unique_ptr<HirExpr> lower_default(const FnSig& callee,
                                           std::size_t index);

    /// @brief Declares the function that computes a default from the parameters
    ///        before it, once, and plans its body.
    /// @param function Canonical name of the function with the default.
    /// @param index The parameter.
    /// @return Name of the new function.
    std::string declare_default(const std::string& function, std::size_t index);

    /// @brief Reads a variable, or a parameter in the function of a default.
    /// @param local Input parameter.
    /// @param span Input parameter.
    /// @return Computed result.
    std::unique_ptr<HirExpr> read_local(const ScopeLocal& local,
                                        source::SourceSpan span);

    /// @brief Lowers a call to the known function, method, or constructor @p target.
    ///        Every direct call syntax ends here, so all behave the same.
    /// @param target Canonical callee name in `fn_sigs_`.
    /// @param recv Lowered `self` argument, or `nullptr`.
    /// @param site Call being lowered.
    /// @return Typed call expression.
    std::unique_ptr<HirExpr> build_direct_call(std::string target,
                                               std::unique_ptr<HirExpr> recv,
                                               CallSite site);

    /// @brief Adapts a method receiver: takes its address when `self` is a pointer.
    /// @param recv Input parameter.
    /// @param sig Input parameter.
    /// @return Computed result.
    std::unique_ptr<HirExpr> pass_receiver(std::unique_ptr<HirExpr> recv,
                                           const FnSig& sig);

    /// @brief Lowers `Type(args...)`: a call of `Type.new`, inferring type
    ///        arguments if omitted, or the zero value of a type without one.
    /// @param base Canonical struct name in `struct_decls_`.
    /// @param site Call being lowered; `generic_args` applies to the struct.
    /// @return Computed result.
    std::unique_ptr<HirExpr> lower_constructor_call(const std::string& base,
                                                    CallSite site);

    /// @brief Tells whether @p expr, such as `Vec` or `col.Vec![i64]`, names a type.
    /// @param expr Input parameter.
    /// @return Computed result.
    [[nodiscard]] bool names_type(const ast::Expr* expr);

    /// @brief Tells whether a name without a module in front names a type.
    /// @param written Name as written.
    /// @param qualified Name with the module it is declared in.
    /// @return Computed result.
    [[nodiscard]] bool names_type(std::string_view written,
                                  const std::string& qualified) const;

    /// @brief Lowers `Type(args...)` for a name that `names_type` accepts.
    /// @param path Name as written, after the module's if there is one.
    /// @param qualified Name with the module it is declared in.
    /// @param site Input parameter.
    /// @return Computed result.
    std::unique_ptr<HirExpr> lower_type_call(std::span<std::string_view> path,
                                             const std::string& qualified,
                                             CallSite site);

    /// @brief Calls `new` of @p type, or gives the zero value if there is none.
    /// @param type Input parameter.
    /// @param site Input parameter.
    /// @return Computed result.
    std::unique_ptr<HirExpr> construct(TypeId type, CallSite site);

    /// @brief Says why @p callee cannot be called, or nothing if it can.
    /// @param callee Input parameter.
    /// @return Computed result.
    [[nodiscard]] std::string not_callable(const HirExpr& callee) const;

    /// @brief Lowers `Enum.Variant(args...)`.
    /// @return Enum literal, or `nullptr` when @p variant does not exist.
    /// @param ety Input parameter.
    /// @param variant Input parameter.
    /// @param args Input parameter.
    /// @param span Input parameter.
    std::unique_ptr<HirExpr> lower_variant_call(TypeId ety,
                                                std::string_view variant,
                                                std::span<const ast::Expr*> args,
                                                source::SourceSpan span);

    /// @brief `lower_call_expr`.
    /// @param call Input parameter.
    /// @param expected Input parameter.
    /// @param span Input parameter.
    /// @param is_coro_spawn Input parameter.
    /// @return Computed result.
    std::unique_ptr<HirExpr> lower_call_expr(const ast::CallExpr& call,
                                             TypeId expected,
                                             source::SourceSpan span,
                                             bool is_coro_spawn);

    /// @brief Lowers `Type(args...)`, `Type![T](args...)`, and `function(args...)`.
    /// @return Null when @p id names neither a type nor a function.
    /// @param id Input parameter.
    /// @param call Input parameter.
    /// @param span Input parameter.
    /// @param is_coro_spawn Input parameter.
    std::unique_ptr<HirExpr> lower_named_call(const ast::IdentExpr& id,
                                              const ast::CallExpr& call,
                                              source::SourceSpan span,
                                              bool is_coro_spawn);

    /// @brief Infers the type arguments of `Type` in `Type.method(args...)`.
    /// @return Canonical name of the type, or nothing after an error.
    /// @param owner Input parameter.
    /// @param method Input parameter.
    /// @param site Input parameter.
    std::optional<std::string> infer_owner(const std::string& owner,
                                           std::string_view method,
                                           CallSite& site);

    /// @brief Lowers `target.name(args...)`: a static method, an enum variant, a
    ///        function of a module, or a method of a value.
    /// @return Null when nothing of that name can be called.
    /// @param fld Input parameter.
    /// @param call Input parameter.
    /// @param expected Input parameter.
    /// @param span Input parameter.
    /// @param is_coro_spawn Input parameter.
    std::unique_ptr<HirExpr> lower_field_call(const ast::FieldExpr& fld,
                                              const ast::CallExpr& call,
                                              TypeId expected,
                                              source::SourceSpan span,
                                              bool is_coro_spawn);

    /// @brief Lowers a call of any other expression, such as a closure in a variable.
    /// @param call Input parameter.
    /// @param span Input parameter.
    /// @param is_coro_spawn Input parameter.
    /// @return Computed result.
    std::unique_ptr<HirExpr> lower_value_call(const ast::CallExpr& call,
                                              source::SourceSpan span,
                                              bool is_coro_spawn);

    /// @brief Synthesizes a `$` `.dup()` function for an auto-`Dup` struct,
    ///        enum, tuple, array, or union if one does not yet exist.
    /// @param type Concrete auto-`Dup` type.
    /// @param span Source span requesting the synthesis.
    /// @return Canonical name of the synthesized function in `fn_sigs_`.
    std::string ensure_derived_dup(TypeId type, source::SourceSpan span);

    /// @brief Lowers a `.dup()` call on a concrete type without a hand-written
    ///        `dup` method (`Copy`, `handle_clone_fn`, or auto-`Dup` compound).
    /// @param recv Lowered receiver expression.
    /// @param recv_ty Unwrapped pointee/value type of @p recv.
    /// @param site Call site details.
    /// @return Lowered expression, or an error expression after reporting `S0030`/`S0016`.
    std::unique_ptr<HirExpr> lower_dup_call(std::unique_ptr<HirExpr> recv,
                                            TypeId recv_ty, CallSite site);


private:
    ModuleAnalyzer& a_;
};

} // namespace slang::sema

#endif // SLANG_LIB_SEMA_CALLS_HPP
