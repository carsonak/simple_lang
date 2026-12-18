/// @file
/// @brief Span-preserving Abstract Syntax Tree (AST) node definitions for `simple_lang`.

#ifndef SLANG_AST_AST_HPP
#define SLANG_AST_AST_HPP

#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <variant>

#include "slang/bigint/bigint.hpp"
#include "slang/source/source_buffer.hpp"

namespace slang::ast {

struct TypeNode;
struct Expr;
struct Stmt;
struct BlockStmt;
struct Pattern;
struct FunDecl;
struct Item;

/// @brief Prefix unary operators supported in expressions.
enum class UnaryOp : std::uint8_t {
    Neg,      ///< `-x` arithmetic negation.
    Pos,      ///< `+x` unary plus.
    BitNot,   ///< `~x` bitwise complement.
    Not,      ///< `not x` logical negation.
    Cor,      ///< `cor call(...)` coroutine spawn.
    Wait,     ///< `wait task` coroutine await.
    Move,     ///< `move x` explicit ownership transfer.
    ChanRecv, ///< `<-ch` channel receive.
};

/// @brief Infix binary operators ordered by precedence.
enum class BinaryOp : std::uint8_t {
    Or,     ///< Logical `or`.
    And,    ///< Logical `and`.
    Eq,     ///< `==` equality.
    Ne,     ///< `!=` inequality.
    Lt,     ///< `<` less-than.
    Le,     ///< `<=` less-or-equal.
    Gt,     ///< `>` greater-than.
    Ge,     ///< `>=` greater-or-equal.
    Order,  ///< `<=>` three-way comparison, an `Ordering`.
    BitOr,  ///< `|` bitwise OR.
    BitXor, ///< `^` bitwise XOR.
    BitAnd, ///< `&` bitwise AND.
    Shl,    ///< `<<` left shift.
    Shr,    ///< `>>` right shift.
    Add,    ///< `+` addition.
    Sub,    ///< `-` subtraction.
    Mul,    ///< `*` multiplication.
    Div,    ///< `/` division.
    Mod,    ///< `%` remainder.
    Pow,    ///< `**` right-associative exponentiation.
};

/// @brief Assignment and compound-assignment operators.
enum class AssignOp : std::uint8_t {
    Assign,    ///< `=`
    AddAssign, ///< `+=`
    SubAssign, ///< `-=`
    MulAssign, ///< `*=`
    DivAssign, ///< `/=`
    ModAssign, ///< `%=`
    PowAssign, ///< `**=`
    AndAssign, ///< `&=`
    OrAssign,  ///< `|=`
    XorAssign, ///< `^=`
    ShlAssign, ///< `<<=`
    ShrAssign, ///< `>>=`
};

/// @brief Returns the operator that a compound assignment applies.
/// @param op Any operator except AssignOp::Assign.
/// @return `Add` for `+=`, and so on.
[[nodiscard]] constexpr BinaryOp compound_operator(AssignOp op) noexcept
{
    switch (op) {
    case AssignOp::Assign:
    case AssignOp::AddAssign: return BinaryOp::Add;
    case AssignOp::SubAssign: return BinaryOp::Sub;
    case AssignOp::MulAssign: return BinaryOp::Mul;
    case AssignOp::DivAssign: return BinaryOp::Div;
    case AssignOp::ModAssign: return BinaryOp::Mod;
    case AssignOp::PowAssign: return BinaryOp::Pow;
    case AssignOp::AndAssign: return BinaryOp::BitAnd;
    case AssignOp::OrAssign: return BinaryOp::BitOr;
    case AssignOp::XorAssign: return BinaryOp::BitXor;
    case AssignOp::ShlAssign: return BinaryOp::Shl;
    case AssignOp::ShrAssign: return BinaryOp::Shr;
    }
    return BinaryOp::Add;
}

/// @brief Converts a UnaryOp to its canonical operator spelling.
/// @param op Unary operator enum value.
/// @return Static string view naming @p op.
[[nodiscard]] std::string_view to_string(UnaryOp op) noexcept;

/// @brief Converts a BinaryOp to its canonical operator spelling.
/// @param op Binary operator enum value.
/// @return Static string view naming @p op.
[[nodiscard]] std::string_view to_string(BinaryOp op) noexcept;

/// @brief Converts an AssignOp to its canonical operator spelling.
/// @param op Assignment operator enum value.
/// @return Static string view naming @p op.
[[nodiscard]] std::string_view to_string(AssignOp op) noexcept;

/// @brief Parsed format specifier from an `f"{expr:spec}"` interpolation.
struct FormatSpec {
    std::string_view raw;                 ///< Raw unparsed specifier text after `:`.
    source::SourceSpan span;              ///< Where it stands.
    std::uint32_t fill = ' ';             ///< Padding fill character.
    char align = '\0';                    ///< Optional alignment (`'<'`, `'>'`, `'^'`).
    char sign = '\0';                     ///< Optional sign specifier (`'+'`, `'-'`, `' '`).
    bool alternate = false;               ///< `#` alternate prefix (`0x`, `0b`, `0o`, `0z`).
    bool zero_pad = false;                ///< `0` zero-padding flag.
    std::optional<std::uint32_t> width = std::nullopt;     ///< Minimum field width.
    std::optional<std::uint32_t> precision = std::nullopt; ///< Fractional precision (`.N`).
    char type = '\0';                     ///< Format conversion (`'d'`, `'x'`, `'X'`, `'b'`, `'o'`, `'z'`, `'f'`, `'e'`, `'s'`).
};

// ============================================================================
// Type Nodes
// ============================================================================

/// @brief Qualified named type reference with optional generic arguments (`mod.Map![str, i32]`).
struct NamedType {
    std::span<std::string_view> path;         ///< Qualified path segments.
    std::span<const TypeNode*> generic_args;  ///< Optional `![...]` type arguments.
};

/// @brief Pointer prefix type (`*T` or `*mut T`).
struct PointerType {
    bool is_mut = false;             ///< `true` for `*mut T`, `false` for `*T`.
    const TypeNode* pointee = nullptr; ///< Referenced pointee type.
};

/// @brief Dynamically sized slice type (`[]T` or `[]mut T`).
struct SliceType {
    const TypeNode* elem = nullptr; ///< Element type.
    bool is_mut = false; ///< `true` for `[]mut T`.
};

/// @brief Fixed-size array type (`[N]T`).
struct ArrayType {
    const Expr* length = nullptr;   ///< Compile-time length expression.
    const TypeNode* elem = nullptr; ///< Element type.
};

/// @brief First-class function type (`fun(A, B) -> R`).
struct FunType {
    std::span<const TypeNode*> params; ///< Parameter types.
    const TypeNode* ret = nullptr;     ///< Optional return type (`nullptr` means `void`).
};

/// @brief Tuple type (`(A, B)` or unit `()`).
struct TupleType {
    std::span<const TypeNode*> elems; ///< Element types (`0` elements for unit `()`).
};

/// @brief Error placeholder type used during syntax error recovery.
struct ErrorType {};

/// @brief A number among type arguments (`f![3]`), which is an array length.
struct LengthArg {
    const Expr* value = nullptr; ///< The literal.
};

/// @brief Variant wrapper for all AST type nodes anchored to a SourceSpan.
struct TypeNode {
    /// @brief Variant type enumerating all AST type node kinds.
    using Kind = std::variant<NamedType, PointerType, SliceType, ArrayType,
                              FunType, TupleType, LengthArg, ErrorType>;

    source::SourceSpan span; ///< Source span covering this type annotation.
    Kind kind;               ///< Concrete type syntax variant.
};

// ============================================================================
// Patterns
// ============================================================================

/// @brief Wildcard pattern (`_`).
struct WildcardPattern {};

/// @brief Integer literal pattern (`42`, `0xFF`).
struct IntPattern {
    std::string_view raw; ///< Raw numeric literal text.
    BigInt value;         ///< Parsed arbitrary-precision value.
};

/// @brief Character literal pattern (`'a'`).
struct CharPattern {
    std::uint32_t codepoint = 0; ///< Unicode scalar code point.
    std::string_view utf8;       ///< UTF-8 encoded scalar bytes.
};

/// @brief String literal pattern (`"ok"`).
struct StringPattern {
    std::string_view value; ///< Decoded string payload.
};

/// @brief Boolean literal pattern (`true` / `false`).
struct BoolPattern {
    bool value = false; ///< Boolean value.
};

/// @brief Identifier binding or enum variant destructuring pattern (`Option.Some(x)`).
struct PathPattern {
    std::span<std::string_view> path;      ///< 1 or 2 path segments (`name` or `Enum.Variant`).
    std::span<const Pattern*> subpatterns; ///< Optional payload sub-patterns.
    bool has_parens = false;               ///< Distinguishes `Foo()` from bare `Foo`.
};

/// @brief Type-narrowing binding pattern (`x: Type` or `x: Enum.Variant`).
struct TypePattern {
    std::string_view binding;        ///< Bound variable identifier.
    const TypeNode* type = nullptr;  ///< Target type or `Enum.Variant` path.
};

/// @brief Variant wrapper for all `match` arm patterns.
struct Pattern {
    /// @brief Variant type enumerating all match pattern kinds.
    using Kind = std::variant<WildcardPattern, IntPattern, CharPattern,
                              StringPattern, BoolPattern, PathPattern,
                              TypePattern>;

    source::SourceSpan span; ///< Source span covering this pattern.
    Kind kind;               ///< Concrete pattern variant.
};

// ============================================================================
// Expressions
// ============================================================================

/// @brief Single interpolated or literal segment inside a FormatStringExpr.
struct FormatPart {
    bool is_expr = false;               ///< `true` for interpolated expression, `false` for literal text.
    std::string_view text;              ///< Literal segment bytes when `is_expr == false`.
    const Expr* expr = nullptr;         ///< Interpolated expression when `is_expr == true`.
    std::optional<FormatSpec> spec;     ///< Optional parsed `:spec` format specifier.
    source::SourceSpan span;            ///< Span of this segment.
};

/// @brief Named call-site option inside `@(region: r)` invocations.
struct CallOption {
    std::string_view name;   ///< Option key identifier.
    const Expr* value = nullptr; ///< Option value expression.
    source::SourceSpan span; ///< Source span.
};

/// @brief Named field initializer inside `Type.{ x: 1 }` or `.{ x: 1 }`.
struct FieldInit {
    std::string_view name;   ///< Target field name.
    const Expr* value = nullptr; ///< Field value expression.
    source::SourceSpan span; ///< Source span.
};

/// @brief Explicit closure capture item (`x`, `x.&`, `x.&mut`, or `move x`).
struct CaptureItem {
    const Expr* value = nullptr; ///< What the closure gets, as written.
    std::string_view name;   ///< Captured outer binding name.
    source::SourceSpan span; ///< Source span.
};

/// @brief Function or closure parameter declaration.
struct Param {
    bool is_self = false;    ///< `true` for `self: ...` receiver parameter.
    bool is_move = false;    ///< `true` when prefixed by `move`.
    bool is_mut_self = false; ///< `true` for `self: *mut Self`.
    bool is_ptr_self = false; ///< `true` for `self: *Self` or `self: *mut Self`.
    std::string_view name;   ///< Parameter identifier (`"self"` if `is_self`).
    source::SourceSpan name_span{}; ///< Where the name is written.
    const TypeNode* type = nullptr; ///< Its type; null for `self`.
    const Expr* default_value = nullptr; ///< Optional default parameter expression (`= expr`).
    std::span<std::string_view> default_names = {}; ///< Names in the default, outside of closure bodies.
    source::SourceSpan span; ///< Source span.
};

/// @brief Single `if` or `elif` branch inside an IfExpr.
struct IfBranch {
    bool is_pattern_branch = false;      ///< `true` for `if const/var pat = expr`.
    bool is_mut = false;                 ///< `true` for `if var`, `false` for `if const`.
    const Pattern* pattern = nullptr;    ///< Pattern for `if const/var` branches.
    const Expr* scrutinee = nullptr;     ///< Scrutinee expression for `if const/var` branches.
    const Expr* condition = nullptr;     ///< Branch boolean condition (when `!is_pattern_branch`).
    const BlockStmt* body = nullptr;     ///< Branch body block.
    source::SourceSpan span;             ///< Span of this branch.
};

/// @brief Single `pattern => body` arm inside a MatchExpr.
struct MatchArm {
    const Pattern* pattern = nullptr;  ///< Arm match pattern.
    const BlockStmt* block_body = nullptr; ///< Block arm body (mutually exclusive with `expr_body`).
    const Expr* expr_body = nullptr;   ///< Expression arm body (mutually exclusive with `block_body`).
    source::SourceSpan span;           ///< Span of this arm.
};

/// @brief Untyped arbitrary-precision integer literal expression.
struct IntLitExpr {
    std::string_view raw; ///< Raw source lexeme (e.g. `"0zZ9n"`, `"1_000"`).
    BigInt value;         ///< Exact parsed `BigInt` value.
};

/// @brief Floating-point literal expression.
struct FloatLitExpr {
    std::string_view raw; ///< Raw source lexeme.
    double value = 0.0;   ///< Parsed IEEE-754 double approximation.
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
    UnaryOp op = UnaryOp::Neg;   ///< Unary operator.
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
    const Expr* operand = nullptr;       ///< Source value expression.
    const TypeNode* target_type = nullptr; ///< Destination type.
    /// `x fits I` or `T fits I` rather than `x as T`: a `bool`.
    bool is_fits = false;
};

/// @brief Function or method call expression with optional `@(opts)` call options.
struct CallExpr {
    const Expr* callee = nullptr;        ///< Callable target expression.
    std::span<CallOption> options;       ///< Optional `@(region: r)` call options.
    std::span<const Expr*> args;         ///< Arguments as written.
};

/// @brief Argument that says which parameter it is for (`name: value`). Stands
///        only in CallExpr::args.
struct NamedArgExpr {
    std::string_view name;       ///< Parameter.
    const Expr* value = nullptr; ///< What it gets.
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
    std::span<CaptureItem> captures; ///< Captured outer variables.
    std::span<Param> params;         ///< Closure parameters.
    const TypeNode* ret_type = nullptr; ///< Optional return type.
    const BlockStmt* body = nullptr; ///< Closure body block.
};

/// @brief Conditional `if`/`elif`/`else` expression (may produce a value via `yield`).
struct IfExpr {
    std::string_view label;          ///< Optional leading `:label` (without `:`).
    std::span<IfBranch> branches;    ///< One `if` branch plus zero or more `elif` branches.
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
    Recv,    ///< `v <- ch` or `v, ok <- ch`.
    Send,    ///< `ch <- val`.
    Default, ///< `_` fallback arm.
};

/// @brief Single arm inside a Go-style `select { ... }` expression.
struct SelectArm {
    SelectArmKind kind = SelectArmKind::Default; ///< Arm kind.
    std::string_view recv_name = {}; ///< Bound value identifier for `Recv`.
    std::string_view ok_name = {};   ///< Optional bound ok-flag identifier for `Recv`.
    const Expr* chan = nullptr;       ///< Channel expression for `Recv`/`Send`.
    const Expr* send_val = nullptr;  ///< Value expression for `Send`.
    const BlockStmt* body = nullptr; ///< Arm body block.
    source::SourceSpan span;         ///< Span covering this arm.
};

/// @brief Go-style channel `select { ... }` expression without `=>`.
struct SelectExpr {
    std::span<SelectArm> arms; ///< Ordered `select` arms.
};

/// @brief Freestanding `{ ... }` block expression (may produce a value via `yield`).
struct BlockExpr {
    std::string_view label;          ///< Optional leading `:label`.
    const BlockStmt* block = nullptr; ///< Underlying block statement.
};

/// @brief Arena `region` block expression (`region r(cap: N) { ... }`,
///        `region r(from: pool.&mut) { ... }`).
struct RegionExpr {
    std::string_view label;          ///< Optional leading `:label`.
    std::string_view name;           ///< Optional bound region handle identifier.
    const Expr* cap = nullptr;  ///< Optional initial capacity expression.
    const Expr* from = nullptr;      ///< Optional `*mut Region` to activate.
    const BlockStmt* body = nullptr; ///< Scoped region body block.
};

/// @brief Placeholder expression emitted on syntax error recovery.
struct ErrorExpr {};

/// @brief Variant wrapper for all AST expressions anchored to a SourceSpan.
struct Expr {
    /// @brief Variant type enumerating all AST expression kinds.
    using Kind = std::variant<
        IntLitExpr, FloatLitExpr, CharLitExpr, StringLitExpr, FormatStringExpr,
        BoolLitExpr, IdentExpr, SelfExpr, UnaryExpr, BinaryExpr, CastExpr,
        CallExpr, IndexExpr, SliceExpr, FieldExpr, DerefExpr, AddrOfExpr,
        TryExpr, StructLitExpr, ArrayLitExpr, TupleLitExpr, ClosureExpr,
        IfExpr, MatchExpr, SelectExpr, BlockExpr, RegionExpr, NamedArgExpr,
        ErrorExpr>;

    source::SourceSpan span; ///< Source span covering this expression.
    Kind kind;               ///< Concrete expression variant.
};

// ============================================================================
// Statements
// ============================================================================

/// @brief Block of zero or more ordered statements (`{ ... }`).
struct BlockStmt {
    std::string_view label;       ///< Optional leading `:label`.
    std::span<const Stmt*> stmts; ///< Statements executed in order.
    source::SourceSpan span;      ///< Source span from `{` to `}`.
};

/// @brief Local immutable `const` or mutable `var` declaration.
struct VarDeclStmt {
    bool is_const = false;          ///< `true` for `const`, `false` for `var`.
    std::string_view name;          ///< Binding identifier (empty for tuple destructuring).
    std::span<std::string_view> tuple_names; ///< Non-empty for `const (a, b) = expr;`.
    const TypeNode* type = nullptr; ///< Optional explicit type annotation.
    const Expr* init = nullptr;     ///< Initializer expression (may be `nullptr` for zero-init).
};

/// @brief Assignment or compound-assignment statement (`lhs += rhs;`).
struct AssignStmt {
    AssignOp op = AssignOp::Assign; ///< Assignment operator.
    const Expr* target = nullptr;   ///< Assignable lvalue target.
    const Expr* value = nullptr;    ///< Right-hand value expression.
};

/// @brief Channel send statement (`ch <- expr;`).
struct ChannelSendStmt {
    const Expr* channel = nullptr; ///< Destination channel expression.
    const Expr* value = nullptr;   ///< Value sent into the channel.
};

/// @brief Infinite `for { ... }` header clause.
struct ForInfinite {};

/// @brief Condition-only `for cond { ... }` header clause.
struct ForCondition {
    const Expr* condition = nullptr; ///< Loop continuation condition.
};

/// @brief Range/iterator/channel `for item <- expr` or `for idx, item <- expr` clause.
struct ForRange {
    std::string_view index_var;      ///< Optional index binding (empty if single-variable form).
    std::string_view item_var;       ///< Element binding identifier.
    const Expr* iterable = nullptr;  ///< Iterable slice, array, or channel expression, or the start of a range.
    const Expr* end = nullptr;       ///< Exclusive end in `start..end`, else null.
    const Expr* step = nullptr;      ///< Step in `(start..end).by(step)`, else null.
    source::SourceSpan index_span{}; ///< Where `index_var` is written.
    source::SourceSpan item_span{};  ///< Where `item_var` is written.
};

/// @brief C-style 3-clause `for init; cond; post { ... }` header clause.
struct ForThreeClause {
    const Stmt* init = nullptr;      ///< Initializer (`VarDeclStmt`, `AssignStmt`, or `ExprStmt`).
    const Expr* condition = nullptr; ///< Optional loop condition.
    const Stmt* post = nullptr;      ///< Optional post-iteration step (`AssignStmt` or `ExprStmt`).
};

/// @brief Unified `for` loop statement supporting optional `:label`, `then`, and `finally`.
struct ForStmt {
    /// @brief Variant type enumerating the four unified `for` loop header clauses.
    using Clause =
        std::variant<ForInfinite, ForCondition, ForRange, ForThreeClause>;

    std::string_view label;                ///< Optional leading `:label`.
    Clause clause;                         ///< Loop header variant.
    const BlockStmt* body = nullptr;       ///< Loop body block.
    const BlockStmt* then_block = nullptr; ///< Optional `then { ... }` block (runs on normal exit).
    const BlockStmt* finally_block = nullptr; ///< Optional `finally { ... }` block (always runs).
};

/// @brief `return expr?;` statement.
struct ReturnStmt {
    const Expr* value = nullptr; ///< Optional return value expression.
};

/// @brief `break :label? expr?;` statement.
struct BreakStmt {
    std::string_view label;      ///< Optional target `:label`.
    const Expr* value = nullptr; ///< Optional break value expression.
};

/// @brief `continue :label?;` statement.
struct ContinueStmt {
    std::string_view label; ///< Optional target `:label`.
};

/// @brief `yield :label? expr;` statement producing a block/expression value.
struct YieldStmt {
    std::string_view label;      ///< Optional target `:label`.
    const Expr* value = nullptr; ///< Yielded value expression.
};

/// @brief Expression statement (`expr;` or block-terminated expression).
struct ExprStmt {
    const Expr* expr = nullptr; ///< Underlying expression.
};

/// @brief Placeholder statement emitted on syntax error recovery.
struct ErrorStmt {};

/// @brief Variant wrapper for all AST statements anchored to a SourceSpan.
struct Stmt {
    /// @brief Variant type enumerating all AST statement kinds.
    using Kind = std::variant<VarDeclStmt, AssignStmt, ChannelSendStmt, ForStmt,
                              ReturnStmt, BreakStmt, ContinueStmt, YieldStmt,
                              ExprStmt, BlockStmt, ErrorStmt>;

    source::SourceSpan span; ///< Source span covering this statement.
    Kind kind;               ///< Concrete statement variant.
};

// ============================================================================
// Top-Level Declarations & Program
// ============================================================================

/// @brief Generic type parameter with optional structural interface bounds (`T: Numeric + Drop`).
struct GenericParam {
    std::string_view name;            ///< Type parameter identifier.
    std::span<const TypeNode*> bounds; ///< Interface bound list.
    source::SourceSpan span;          ///< Source span.
};

/// @brief Module import declaration (`import std.io as io;`).
struct ImportDecl {
    std::span<std::string_view> path; ///< Dot-separated module path segments.
    std::string_view alias;           ///< Optional `as alias` identifier.
    source::SourceSpan span;          ///< Source span.
};

/// @brief Compiler directive attribute (`@[inline]`, `@[intrinsic("name")]`, `@[repr(C)]`).
struct Attribute {
    std::string_view name;   ///< Attribute identifier (`inline`, `noinline`, `intrinsic`, `unsafe`, `no_profile`, `repr`).
    std::string_view arg;    ///< Optional argument string or identifier (`"name"`, `"C"`).
    source::SourceSpan span; ///< Source span covering `@[...]`.
};

/// @brief Function or struct method declaration.
struct FunDecl {
    bool is_pub = false;              ///< `true` when marked `pub`.
    bool is_extern = false;           ///< `true` when declared `extern "ABI" fun ...;`.
    std::string_view extern_abi;      ///< ABI string for `extern` declarations (e.g. `"C"`).
    std::span<Attribute> attrs;       ///< Attached `@[...]` compiler directives.
    std::string_view doc_comment;     ///< Attached leading doc comment, if any.
    /// Type of a method written outside its body (`fun Owner.name`), or empty.
    std::string_view owner;
    std::span<GenericParam> owner_generics; ///< Names and bounds for the owner's parameters.
    std::string_view name;            ///< Function identifier.
    source::SourceSpan name_span{};   ///< Where the name is written.
    std::span<GenericParam> generics; ///< Optional `![...]` generic parameters.
    std::span<Param> params;          ///< Formal parameter list.
    const TypeNode* ret_type = nullptr; ///< Optional return type (`nullptr` = `void`).
    const BlockStmt* body = nullptr;  ///< Function body (`nullptr` for interface/extern signatures).
    source::SourceSpan span;          ///< Source span.
};

/// @brief Field member inside a StructDecl.
struct StructField {
    bool is_pub = false;            ///< `true` when marked `pub`.
    std::string_view doc_comment;   ///< Attached doc comment, if any.
    std::string_view name;          ///< Field identifier.
    const TypeNode* type = nullptr; ///< Field type.
    source::SourceSpan span;        ///< Source span.
};

/// @brief Product-type `struct` (or `packed struct`) declaration.
struct StructDecl {
    bool is_pub = false;              ///< `true` when marked `pub`.
    bool is_packed = false;           ///< `true` when declared `packed struct`.
    std::span<Attribute> attrs;       ///< Attached `@[...]` compiler directives.
    std::string_view doc_comment;     ///< Attached doc comment, if any.
    std::string_view name;            ///< Struct identifier.
    source::SourceSpan name_span{};   ///< Where the name is written.
    std::span<GenericParam> generics; ///< Optional `![...]` generic parameters.
    std::span<StructField> fields;    ///< Ordered data fields.
    std::span<const FunDecl*> methods; ///< Explicit-`self` struct methods.
    source::SourceSpan span;          ///< Source span.
};

/// @brief Single variant inside an EnumDecl (`Some(T)` or `None`).
struct EnumVariant {
    std::string_view doc_comment;      ///< Attached doc comment, if any.
    std::string_view name;             ///< Variant identifier.
    std::span<const TypeNode*> fields; ///< Optional positional payload types.
    source::SourceSpan span;           ///< Source span.
};

/// @brief Algebraic sum-type `enum` declaration.
struct EnumDecl {
    bool is_pub = false;              ///< `true` when marked `pub`.
    std::span<Attribute> attrs;       ///< Marks such as `@[derive(Ord)]`.
    std::string_view doc_comment;     ///< Attached doc comment, if any.
    std::string_view name;            ///< Enum identifier.
    source::SourceSpan name_span{};   ///< Where the name is written.
    std::span<GenericParam> generics; ///< Optional `![...]` generic parameters.
    std::span<EnumVariant> variants;  ///< Ordered enum variants.
    std::span<const FunDecl*> methods; ///< Explicit-`self` enum methods.
    source::SourceSpan span;          ///< Source span.
};

/// @brief Structural `interface` declaration containing method signatures.
struct InterfaceDecl {
    bool is_pub = false;              ///< `true` when marked `pub`.
    std::string_view doc_comment;     ///< Attached doc comment, if any.
    std::string_view name;            ///< Interface identifier.
    source::SourceSpan name_span{};   ///< Where the name is written.
    std::span<GenericParam> generics; ///< Optional `![...]` generic parameters.
    std::span<const FunDecl*> methods; ///< Required method signatures (`body == nullptr`).
    std::span<Attribute> attrs = {};  ///< Marks, as `@[coroutines(any)]`.
    source::SourceSpan span;          ///< Source span.
};

/// @brief Type alias declaration (`type MyMap![V] = Map![str, V];`).
struct TypeAliasDecl {
    bool is_pub = false;              ///< `true` when marked `pub`.
    std::string_view doc_comment;     ///< Attached doc comment, if any.
    std::string_view name;            ///< Alias identifier.
    source::SourceSpan name_span{};   ///< Where the name is written.
    std::span<GenericParam> generics; ///< Optional `![...]` generic parameters.
    const TypeNode* target = nullptr; ///< Aliased target type.
    source::SourceSpan span;          ///< Source span.
};

/// @brief Module-level compile-time constant declaration (`const MAX: usize = 4096;`).
struct ConstDecl {
    bool is_pub = false;            ///< `true` when marked `pub`.
    std::string_view doc_comment;   ///< Attached doc comment, if any.
    std::string_view name;          ///< Constant identifier.
    source::SourceSpan name_span{};   ///< Where the name is written.
    const TypeNode* type = nullptr; ///< Optional explicit type annotation.
    const Expr* init = nullptr;     ///< Compile-time constant initializer expression.
    source::SourceSpan span;        ///< Source span.
};

/// @brief Variant wrapper for top-level module declarations.
struct Item {
    /// @brief Variant type enumerating all top-level declaration kinds.
    using Kind = std::variant<FunDecl, StructDecl, EnumDecl, InterfaceDecl,
                              TypeAliasDecl, ConstDecl>;

    source::SourceSpan span; ///< Source span covering this item.
    Kind kind;               ///< Concrete top-level item variant.
};

/// @brief Tells whether a name of `std.core` is known without an import.
/// @param name Name of a type.
/// @return `true` for `Option`, `Result`, `Ordering`, and `FmtBuf`.
[[nodiscard]] constexpr bool is_prelude_name(std::string_view name)
{
    return name == "Option" || name == "Result" || name == "Ordering" ||
           name == "FmtBuf";
}

/// @brief A block that makes a type fit an interface:
///        `fits fmt.Display for Pair![A: fmt.Display] { fun fmt(...) {...} }`.
///        Its methods are also items of the program, as methods written
///        outside their type's body.
struct FitsDecl {
    const TypeNode* iface = nullptr;              ///< The interface.
    std::string_view owner;                       ///< The type, as written.
    std::span<GenericParam> owner_generics = {};  ///< Its parameters and bounds.
    std::span<const FunDecl*> methods = {};       ///< The methods of the block.
    source::SourceSpan span;                      ///< `fits ... for ...`.
};

/// @brief Root AST node representing a single parsed `.sl` source file.
struct Program {
    std::span<ImportDecl> imports;   ///< Top-of-file module imports.
    std::span<const Item*> items;    ///< Top-level declarations.
    std::span<const FitsDecl> fits = {}; ///< `fits` blocks.
    /// Every identifier written outside the imports, sorted, each once.
    std::span<std::string_view> names;
    std::span<std::uint32_t> name_counts; ///< How often each of `names` is written.
    source::SourceSpan span;         ///< Full file span.
    bool is_test_file = false;       ///< `true` for a file named `*_test.sl`.
};

} // namespace slang::ast

#endif // SLANG_AST_AST_HPP
