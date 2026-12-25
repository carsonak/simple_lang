/// @file
/// @brief Lowering of compiler built-in functions, methods, and raw memory intrinsics.

#ifndef SLANG_LIB_SEMA_BUILTINS_HPP
#define SLANG_LIB_SEMA_BUILTINS_HPP

#include "slang/ast/fwd.hpp"
#include "slang/hir/fwd.hpp"
#include "slang/hir/types.hpp"
#include "slang/source/source_buffer.hpp"

#include <memory>
#include <string_view>

namespace slang::ast {
struct IdentExpr;
struct CallExpr;
} // namespace slang::ast

namespace slang::sema {

class ModuleAnalyzer;

/// @brief Lowers built-in functions, static type built-ins, and built-in methods.
class Builtins {
public:
  /// @brief Constructs the built-ins lowering helper.
  /// @param analyzer Owning module analyzer.
  explicit Builtins(ModuleAnalyzer& analyzer) : a_(analyzer) {}

  /// @brief Lowers `panic(message)`, `assert(condition)`, and `check(condition)`.
  /// @param name Which of them.
  /// @param call Call as written.
  /// @param span Span of the call.
  /// @return Lowered expression.
  std::unique_ptr<hir::HirExpr> lower_stop_call(std::string_view name, const ast::CallExpr& call,
                                                source::SourceSpan span);

  /// @brief Lowers the calls that the compiler provides to every module.
  /// @param id Callee identifier.
  /// @param call Call as written.
  /// @param span Span of the call.
  /// @return Null when @p id is not one of them.
  std::unique_ptr<hir::HirExpr>
  lower_builtin_call(const ast::IdentExpr& id, const ast::CallExpr& call, source::SourceSpan span);

  /// @brief Lowers the raw memory builtins, which only `@[unsafe]` code may use.
  /// @param id Callee identifier.
  /// @param call Call as written.
  /// @param span Span of the call.
  /// @return Null when @p id is not one of them.
  std::unique_ptr<hir::HirExpr> lower_raw_memory_call(const ast::IdentExpr& id,
                                                      const ast::CallExpr& call,
                                                      source::SourceSpan span);

  /// @brief Lowers `drop(move value)`, whose type must have a destructor.
  /// @param call Call as written.
  /// @param span Span of the call.
  /// @return Lowered expression.
  std::unique_ptr<hir::HirExpr> lower_drop_call(const ast::CallExpr& call, source::SourceSpan span);

  /// @brief Lowers the static functions of built-in types, such as `bigrat.from_i64(a, b)`.
  /// @param id Type identifier.
  /// @param method Method name.
  /// @param call Call as written.
  /// @param span Span of the call.
  /// @return Null when @p id and @p method name none.
  std::unique_ptr<hir::HirExpr> lower_static_builtin_call(const ast::IdentExpr& id,
                                                          std::string_view method,
                                                          const ast::CallExpr& call,
                                                          source::SourceSpan span);

  /// @brief Lowers `slice.split_at(n)`.
  /// @param slice The slice. One of a container that may change gives parts that may change.
  /// @param call Call as written.
  /// @param span Span of the call.
  /// @return The call that gives both parts as a tuple.
  std::unique_ptr<hir::HirExpr> lower_split(std::unique_ptr<hir::HirExpr> slice,
                                            const ast::CallExpr& call, source::SourceSpan span);

  /// @brief Lowers the methods of built-in types, such as `.len()` on a slice.
  /// @param recv Lowered receiver; taken only when a method is found.
  /// @param recv_ty Type of the receiver, behind a pointer if it is one.
  /// @param method Method name.
  /// @param call Call as written.
  /// @param span Span of the call.
  /// @return Null when the type has no built-in method of that name.
  std::unique_ptr<hir::HirExpr> lower_builtin_method(std::unique_ptr<hir::HirExpr>& recv,
                                                     hir::TypeId recv_ty, std::string_view method,
                                                     const ast::CallExpr& call,
                                                     source::SourceSpan span);

  /// @brief Lowers `Task.all(tasks)` and `Task.race(tasks)`, which are functions of
  ///        `std.collections`.
  /// @param method `all` or `race`.
  /// @param call Call with the arguments.
  /// @param span Where it is written.
  /// @return The call; an error expression after a report.
  std::unique_ptr<hir::HirExpr> lower_task_group_call(std::string_view method,
                                                      const ast::CallExpr& call,
                                                      source::SourceSpan span);

  /// @brief Lowers a method of a task: `is_done`, `cancel`, `detach` or `wait_timeout`.
  /// @param task Its handle.
  /// @param method Name of the method.
  /// @param call Call with the arguments.
  /// @param span Where it is written.
  /// @return The call; an error expression after a report.
  std::unique_ptr<hir::HirExpr> lower_task_method(std::unique_ptr<hir::HirExpr> task,
                                                  std::string_view method,
                                                  const ast::CallExpr& call,
                                                  source::SourceSpan span);

  /// @brief Lends a `String` as a `str`, or as its bytes.
  /// @param target The `String`, or a pointer to it.
  /// @param as_bytes Whether the bytes are wanted.
  /// @param span Call in the source.
  /// @return View that lasts as long as the `String`.
  std::unique_ptr<hir::HirExpr> view_string(std::unique_ptr<hir::HirExpr> target, bool as_bytes,
                                            source::SourceSpan span);

  /// @brief Lowers `r.alloc(value)`: moves @p value into the active region @p recv and returns a
  ///        `*T` valid until the region ends.
  /// @param recv Active region receiver.
  /// @param arg Value expression to allocate in the region.
  /// @param span Span of the call.
  /// @return Lowered allocation expression.
  std::unique_ptr<hir::HirExpr> lower_region_alloc(std::unique_ptr<hir::HirExpr> recv,
                                                   const ast::Expr* arg, source::SourceSpan span);

  /// @brief Lowers `derive_to_json(writer, value)`, the body of `JsonWriter.write`, for the type @p
  ///        call sees in this instance.
  /// @param call Call with the writer and the value as plain names.
  /// @param span Span of the call.
  /// @return Block that writes the value and leaves the function on errors.
  std::unique_ptr<hir::HirExpr> lower_derive_to_json(const ast::CallExpr& call,
                                                     source::SourceSpan span);

private:
  ModuleAnalyzer& a_;
};

} // namespace slang::sema

#endif // SLANG_LIB_SEMA_BUILTINS_HPP
