/// @file
/// @brief AST expression node definitions.

#ifndef SLANG_AST_EXPRESSIONS_HPP
#define SLANG_AST_EXPRESSIONS_HPP

#include "slang/ast/fwd.hpp"
#include "slang/ast/operators.hpp"
#include "slang/bigint/bigint.hpp"
#include "slang/source/source_buffer.hpp"

#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <variant>

namespace slang::ast {

/// @brief Single interpolated or literal segment inside a FormatStringExpr.
struct FormatPart {
  bool is_expr = false;           ///< `true` for interpolated expression, `false` for literal text.
  std::string_view text;          ///< Literal segment bytes when `is_expr == false`.
  const Expr* expr = nullptr;     ///< Interpolated expression when `is_expr == true`.
  std::optional<FormatSpec> spec; ///< Optional parsed `:spec` format specifier.
  source::SourceSpan span;        ///< Span of this segment.
};

/// @brief Named call-site option inside `@(region: r)` invocations.
struct CallOption {
  std::string_view name;       ///< Option key identifier.
  const Expr* value = nullptr; ///< Option value expression.
  source::SourceSpan span;     ///< Source span.
};

/// @brief Named field initializer inside `Type.{ x: 1 }` or `.{ x: 1 }`.
struct FieldInit {
  std::string_view name;       ///< Target field name.
  const Expr* value = nullptr; ///< Field value expression.
  source::SourceSpan span;     ///< Source span.
};

/// @brief Explicit closure capture item (`x`, `x.&`, `x.&mut`, or `move x`).
struct CaptureItem {
  const Expr* value = nullptr; ///< What the closure gets, as written.
  std::string_view name;       ///< Captured outer binding name.
  source::SourceSpan span;     ///< Source span.
};

/// @brief Function or closure parameter declaration.
struct Param {
  bool is_self = false;           ///< `true` for `self: ...` receiver parameter.
  bool is_move = false;           ///< `true` when prefixed by `move`.
  bool is_mut_self = false;       ///< `true` for `self: *mut Self`.
  bool is_ptr_self = false;       ///< `true` for `self: *Self` or `self: *mut Self`.
  bool is_variadic = false;       ///< `true` for a `...name: T` variadic parameter.
  std::string_view name;          ///< Parameter identifier (`"self"` if `is_self`).
  source::SourceSpan name_span{}; ///< Where the name is written.
  const TypeNode* type =
      nullptr; ///< Element type if `is_variadic`, else full type; null for `self`.
  const Expr* default_value = nullptr; ///< Optional default parameter expression (`= expr`).
  std::span<std::string_view> default_names =
      {};                  ///< Names in the default, outside of closure bodies.
  source::SourceSpan span; ///< Source span.
};

/// @brief Single `if` or `elif` branch inside an IfExpr.
struct IfBranch {
  bool is_pattern_branch = false;   ///< `true` for `if const/var pat = expr`.
  bool is_mut = false;              ///< `true` for `if var`, `false` for `if const`.
  const Pattern* pattern = nullptr; ///< Pattern for `if const/var` branches.
  const Expr* scrutinee = nullptr;  ///< Scrutinee expression for `if const/var` branches.
  const Expr* condition = nullptr;  ///< Branch boolean condition (when `!is_pattern_branch`).
  const BlockStmt* body = nullptr;  ///< Branch body block.
  source::SourceSpan span;          ///< Span of this branch.
};

/// @brief Single `pattern => body` arm inside a MatchExpr.
struct MatchArm {
  const Pattern* pattern = nullptr;      ///< Arm match pattern.
  const BlockStmt* block_body = nullptr; ///< Block arm body (mutually exclusive with `expr_body`).
  const Expr* expr_body = nullptr; ///< Expression arm body (mutually exclusive with `block_body`).
  source::SourceSpan span;         ///< Span of this arm.
};

/// @brief Untyped arbitrary-precision integer literal expression.
struct IntLitExpr {
  std::string_view raw; ///< Raw source lexeme (e.g. `"0zZ9n"`, `"1_000"`).
  BigInt value;         ///< Exact parsed `BigInt` value.
};

/// @brief Floating-point literal expression.
struct FloatLitExpr {
  std::string_view raw;   ///< Raw source lexeme.
  double value = 0.0;     ///< The nearest `f64`.
  float value_f32 = 0.0F; ///< The nearest `f32`, which rounding `value` again could miss by a step.
};

/// @brief Character literal expression (`'a'`, `'\u{1F600}'`).
struct CharLitExpr {
  std::uint32_t codepoint = 0; ///< Validated Unicode scalar value.
  std::string_view utf8;       ///< UTF-8 encoded scalar bytes.
};

/// @brief Decoded string or raw string literal expression.
struct StringLitExpr {
  std::string_view value; ///< Decoded UTF-8 bytes.
  bool is_bytes = false;  ///< `true` for `b"..."`, whose bytes are arbitrary.
};

/// @brief Interpolated format string expression (`f"..."`).
struct FormatStringExpr {
  std::span<FormatPart> parts; ///< Ordered literal and expression segments.
};

/// @brief Boolean literal expression (`true` / `false`).
struct BoolLitExpr {
  bool value = false; ///< Boolean value.
};

/// @brief Identifier expression with optional explicit generic arguments (`foo![i32]`).
struct IdentExpr {
  std::string_view name;                   ///< Identifier spelling.
  std::span<const TypeNode*> generic_args; ///< Optional `![...]` type arguments.
};

/// @brief Receiver `self` or enclosing `Self` expression.
struct SelfExpr {
  bool is_type = false; ///< `true` for `Self`, `false` for `self`.
};

/// @brief Prefix unary operation expression.
struct UnaryExpr {
  UnaryOp op = UnaryOp::Neg;     ///< Unary operator.
  const Expr* operand = nullptr; ///< Operand expression.
};

/// @brief Infix binary operation expression.
struct BinaryExpr {
  BinaryOp op = BinaryOp::Add; ///< Binary operator.
  const Expr* lhs = nullptr;   ///< Left-hand operand.
  const Expr* rhs = nullptr;   ///< Right-hand operand.
};

/// @brief Type cast expression (`expr as T`).
struct CastExpr {
  const Expr* operand = nullptr;         ///< Source value expression.
  const TypeNode* target_type = nullptr; ///< Destination type.
  /// `x fits I` or `T fits I` rather than `x as T`: a `bool`.
  bool is_fits = false;
};

/// @brief Function or method call expression with optional `@(opts)` call options.
struct CallExpr {
  const Expr* callee = nullptr;  ///< Callable target expression.
  std::span<CallOption> options; ///< Optional `@(region: r)` call options.
  std::span<const Expr*> args;   ///< Arguments as written.
};

/// @brief Argument that says which parameter it is for (`name: value`). Stands only in
///        CallExpr::args.
struct NamedArgExpr {
  std::string_view name;       ///< Parameter.
  const Expr* value = nullptr; ///< What it gets.
};

/// @brief Spread call argument (`...expr`) unpacking a slice, array, or tuple. Stands only in
///        CallExpr::args.
struct SpreadExpr {
  const Expr* value = nullptr; ///< Value being spread.
};

/// @brief Subscript indexing expression (`arr[i]`).
struct IndexExpr {
  const Expr* target = nullptr; ///< Indexed container expression.
  const Expr* index = nullptr;  ///< Index expression.
};

/// @brief Sub-slice range expression (`s[lo..hi]`, `s[..hi]`, `s[lo..]`, `s[..]`).
struct SliceExpr {
  const Expr* target = nullptr; ///< Sliced array, slice, or `str` expression.
  const Expr* start = nullptr;  ///< Optional inclusive start index (`nullptr` = `0`).
  const Expr* end = nullptr;    ///< Optional exclusive end index (`nullptr` = `len`).
};

/// @brief Field or method selection expression (`obj.field` / `obj.method![T]`).
struct FieldExpr {
  const Expr* target = nullptr;            ///< Receiver expression.
  std::string_view field;                  ///< Selected member name.
  std::span<const TypeNode*> generic_args; ///< Optional generic args on method call.
};

/// @brief Postfix pointer dereference expression (`p.*`).
struct DerefExpr {
  const Expr* target = nullptr; ///< Pointer expression being dereferenced.
};

/// @brief Postfix address-of expression (`v.&` or `v.&mut`).
struct AddrOfExpr {
  const Expr* target = nullptr; ///< Lvalue operand.
  bool is_mut = false;          ///< `true` for `.&mut`, `false` for `.&`.
};

/// @brief Postfix error-propagation expression (`expr?`).
struct TryExpr {
  const Expr* target = nullptr; ///< Fallible `Option`/`Result` expression.
};

/// @brief Named or anonymous struct literal (`Type.{ x: 1 }` or `.{ x: 1 }`).
struct StructLitExpr {
  const TypeNode* type = nullptr; ///< Explicit struct type (`nullptr` for `.{...}`).
  std::span<FieldInit> fields;    ///< Field initializers.
};

/// @brief Array/slice literal (`[a, b, c]`).
struct ArrayLitExpr {
  std::span<const Expr*> elements; ///< Element expressions.
  const Expr* repeat = nullptr;    ///< Length in `[value; length]`, else null.
};

/// @brief Tuple literal expression (`(a, b)` or unit `()`).
struct TupleLitExpr {
  std::span<const Expr*> elements; ///< Tuple element expressions.
};

/// @brief Closure expression with explicit capture list (`fun[x, move y](a: i32) -> i32 { ... }`).
struct ClosureExpr {
  std::span<CaptureItem> captures;    ///< Captured outer variables.
  std::span<Param> params;            ///< Closure parameters.
  const TypeNode* ret_type = nullptr; ///< Optional return type.
  const BlockStmt* body = nullptr;    ///< Closure body block.
};

/// @brief Conditional `if`/`elif`/`else` expression (may produce a value via `yield`).
struct IfExpr {
  std::string_view label;                ///< Optional leading `:label` (without `:`).
  std::span<IfBranch> branches;          ///< One `if` branch plus zero or more `elif` branches.
  const BlockStmt* else_block = nullptr; ///< Optional `else` block.
};

/// @brief Exhaustive `match` expression.
struct MatchExpr {
  std::string_view label;          ///< Optional leading `:label`.
  const Expr* scrutinee = nullptr; ///< Scrutinee expression being matched.
  std::span<MatchArm> arms;        ///< Ordered match arms.
};

/// @brief Channel operation kind for a `select` arm.
enum class SelectArmKind {
  Recv,    ///< `const v <- ch` or `const v, ok <- ch`.
  Send,    ///< `ch <- val`.
  Default, ///< `_` fallback arm.
};

/// @brief Single arm inside a Go-style `select { ... }` expression.
struct SelectArm {
  SelectArmKind kind = SelectArmKind::Default; ///< Arm kind.
  std::string_view recv_name = {};             ///< Name of the value for `Recv`; empty for `_`.
  std::string_view ok_name = {};               ///< Optional bound ok-flag identifier for `Recv`.
  const Expr* chan = nullptr;                  ///< Channel expression for `Recv`/`Send`.
  const Expr* send_val = nullptr;              ///< Value expression for `Send`.
  const BlockStmt* body = nullptr;             ///< Arm body block.
  source::SourceSpan span;                     ///< Span covering this arm.
};

/// @brief Go-style channel `select { ... }` expression without `=>`.
struct SelectExpr {
  std::span<SelectArm> arms; ///< Ordered `select` arms.
};

/// @brief Freestanding `{ ... }` block expression (may produce a value via `yield`).
struct BlockExpr {
  std::string_view label;           ///< Optional leading `:label`.
  const BlockStmt* block = nullptr; ///< Underlying block statement.
};

/// @brief Arena `region` block expression (`region r(cap: N) { ... }`, `region r(from: pool.&mut) {
///        ... }`).
struct RegionExpr {
  std::string_view label;          ///< Optional leading `:label`.
  std::string_view name;           ///< Optional bound region handle identifier.
  const Expr* cap = nullptr;       ///< Optional initial capacity expression.
  const Expr* from = nullptr;      ///< Optional `*mut Region` to activate.
  const BlockStmt* body = nullptr; ///< Scoped region body block.
};

/// @brief Placeholder expression emitted on syntax error recovery.
struct ErrorExpr {};

/// @brief Variant wrapper for all AST expressions anchored to a SourceSpan.
struct Expr {
  /// @brief Variant type enumerating all AST expression kinds.
  using Kind =
      std::variant<IntLitExpr, FloatLitExpr, CharLitExpr, StringLitExpr, FormatStringExpr,
                   BoolLitExpr, IdentExpr, SelfExpr, UnaryExpr, BinaryExpr, CastExpr, CallExpr,
                   IndexExpr, SliceExpr, FieldExpr, DerefExpr, AddrOfExpr, TryExpr, StructLitExpr,
                   ArrayLitExpr, TupleLitExpr, ClosureExpr, IfExpr, MatchExpr, SelectExpr,
                   BlockExpr, RegionExpr, NamedArgExpr, SpreadExpr, ErrorExpr>;

  source::SourceSpan span; ///< Source span covering this expression.
  Kind kind;               ///< Concrete expression variant.
};

} // namespace slang::ast

#endif // SLANG_AST_EXPRESSIONS_HPP
