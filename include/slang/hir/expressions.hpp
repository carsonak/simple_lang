/// @file
/// @brief Typed HIR expression node definitions.

#ifndef SLANG_HIR_EXPRESSIONS_HPP
#define SLANG_HIR_EXPRESSIONS_HPP

#include "slang/ast/operators.hpp"
#include "slang/bigint/bigint.hpp"
#include "slang/hir/fwd.hpp"
#include "slang/hir/types.hpp"
#include "slang/source/source_buffer.hpp"

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace slang::hir {

/// @brief Typed interpolated segment inside HirFormatExpr.
struct HirFormatPart {
  bool is_expr = false;          ///< `true` for expression, `false` for literal text.
  std::string text = {};         ///< Literal bytes when `is_expr == false`.
  std::unique_ptr<HirExpr> expr; ///< Typed expression when `is_expr == true`.
  std::optional<ast::FormatSpec> spec =
      std::nullopt;          ///< Format specifier that fits the type, without its text.
  std::string spec_raw = {}; ///< Text of the specifier.
};

/// @brief Typed integer literal expression (coerced to fixed-width `iN`/`uN` or `bigint`).
struct HirIntLit {
  BigInt value; ///< Exact arbitrary-precision integer value.
};

/// @brief Typed floating-point literal expression.
struct HirFloatLit {
  double value = 0.0; ///< IEEE-754 floating-point value.
};

/// @brief Typed Unicode scalar `char` literal expression.
struct HirCharLit {
  std::uint32_t codepoint = 0; ///< Validated Unicode scalar value.
};

/// @brief Typed UTF-8 string literal expression.
struct HirStringLit {
  std::string value; ///< Decoded UTF-8 bytes.
};

/// @brief Typed boolean literal expression.
struct HirBoolLit {
  bool value = false; ///< Boolean value.
};

/// @brief Reference to a local variable or parameter slot.
struct HirLocalRef {
  LocalId local_id = 0; ///< Index into `HirFunction::locals`.
  std::string name;     ///< Source binding name.
  bool is_move = false; ///< `true` when ownership is moved out of this binding.
};

/// @brief Reference to a module-level function or constant symbol.
struct HirGlobalRef {
  std::string name;      ///< Canonical symbol name.
  bool is_const = false; ///< `true` for constant, `false` for function.
};

/// @brief Typed unary expression.
struct HirUnary {
  ast::UnaryOp op = ast::UnaryOp::Neg; ///< Unary operator.
  std::unique_ptr<HirExpr> operand;    ///< Typed operand.
};

/// @brief Typed binary expression.
struct HirBinary {
  ast::BinaryOp op = ast::BinaryOp::Add; ///< Binary operator.
  std::unique_ptr<HirExpr> lhs;          ///< Typed left operand.
  std::unique_ptr<HirExpr> rhs;          ///< Typed right operand.
};

/// @brief Typed cast expression (`operand as target_type`).
struct HirCast {
  std::unique_ptr<HirExpr> operand; ///< Source expression.
};

/// @brief Returns the order in which parts of an expression are evaluated.
/// @param order `HirCall::order` or `HirStructLit::order`; empty when the parts are evaluated as
///        they are listed.
/// @param count Number of parts.
/// @return The index of each part.
[[nodiscard]] inline std::vector<std::uint32_t> in_order(const std::vector<std::uint32_t>& order,
                                                         std::size_t count) {
  std::vector<std::uint32_t> all = order;
  for (std::size_t i = all.size(); i < count; ++i)
    all.push_back(static_cast<std::uint32_t>(i));
  return all;
}

/// @brief `HirCall::callee_name` of a call through an interface.
///
/// The first argument is a pointer to the interface, such as a `*Shape`.
inline constexpr std::string_view kInterfaceCall = "__slang_interface_call";

/// @brief Whether a call is a method of `bigfloat`, which has the name of its runtime function.
/// @param callee_name HirCall::callee_name.
/// @return `true` for `sqrt`, `exp`, and the logarithms.
[[nodiscard]] constexpr bool is_bigfloat_method(std::string_view callee_name) noexcept {
  constexpr std::string_view kPrefix = "slang_rt_bigfloat_";
  if (!callee_name.starts_with(kPrefix))
    return false;
  const std::string_view method = callee_name.substr(kPrefix.size());
  return method == "sqrt" || method == "exp" || method == "ln" || method == "log2" ||
         method == "log10" || method == "log";
}

/// @brief Typed function, method, or coroutine call expression.
struct HirCall {
  std::string callee_name; ///< Resolved canonical function/method name (empty for indirect calls).
  std::unique_ptr<HirExpr>
      callee_expr; ///< Indirect callee expression (closure/fn ptr) when `callee_name` is empty.
  std::vector<std::unique_ptr<HirExpr>> args; ///< Arguments, as the parameters are declared.
  /// Order in which they are evaluated, as they are written; see in_order().
  std::vector<std::uint32_t> order = {};
  /// Type that an operation such as `__slang_size_of` is about.
  TypeId type_arg = kInvalidTypeId;
  /// For `__slang_interface_call`: the method's place in its interface, whose type, with the
  /// pointer `self` first, is then `type_arg`.
  std::uint32_t interface_method = 0;
  std::unique_ptr<HirExpr> region_override; ///< Optional `@(region: r)` arena override expression.
  bool is_coro_spawn = false;               ///< `true` when launched via `cor f(...)`.
  bool callee_allocates = false;            ///< `true` when callee expects implicit `Region*`.
  bool callee_suspends = false;             ///< `true` when callee has dual `$sync`/`$coro` entry.
  bool returns_nothing =
      false; ///< `true` when the callee has no return type, so the call is only a statement.
  bool returns_held = false; ///< References in the result are some that the arguments held, none
                             ///< into the arguments.
};

/// @brief An argument of the call around the call that this is an argument of.
///
/// In `f(x, default(...))`, where `default` computes a parameter that the program left out, it
/// stands for the argument `x` that is already computed.
struct HirArgumentRef {
  std::uint32_t index = 0; ///< Place in `HirCall::args` of the outer call.
  bool is_lent = false;    ///< It is a pointer to the argument, not a copy.
};

/// @brief Typed subscript indexing expression (`target[index]`).
struct HirIndex {
  std::unique_ptr<HirExpr> target; ///< Array or slice operand.
  std::unique_ptr<HirExpr> index;  ///< Index operand.
};

/// @brief Typed struct field access (`target.field`).
struct HirField {
  std::unique_ptr<HirExpr> target; ///< Receiver struct or pointer-to-struct expression.
  std::string field_name;          ///< Field name.
  std::uint32_t field_index = 0;   ///< Zero-based field index in the target struct.
  bool auto_deref = false;         ///< `true` if `target` is `*T`/`*mut T`.
};

/// @brief Typed pointer dereference (`target.*`) annotated with static dominance elision metadata.
struct HirDeref {
  std::unique_ptr<HirExpr> target; ///< Pointer expression.
  bool check_gen_required =
      false; ///< `false` when static `Region` dominance proved check elision (`noalias`).
  bool is_parameter = false; ///< The program wrote the name of a parameter that a default is lent.
};

/// @brief Typed address-of expression (`target.&` / `target.&mut`).
struct HirAddrOf {
  std::unique_ptr<HirExpr> target; ///< Lvalue operand.
  bool is_mut = false;             ///< `true` for `.&mut`.
};

/// @brief Typed sub-slice range expression (`target[start..end]`).
struct HirSlice {
  std::unique_ptr<HirExpr> target; ///< Sliced array, slice, or `str` expression.
  std::unique_ptr<HirExpr> start;  ///< Optional inclusive start index (`nullptr` = `0`).
  std::unique_ptr<HirExpr> end;    ///< Optional exclusive end index (`nullptr` = `len`).
};

/// @brief Typed error-propagation expression (`target?`).
struct HirTry {
  std::unique_ptr<HirExpr> target; ///< Fallible expression.
  std::uint32_t ok_tag = 0;        ///< Variant tag for `Ok` / `Some`.
  std::uint32_t err_tag = 1;       ///< Variant tag for `Err` / `None`.
  bool is_option = false;          ///< `true` when unwrapping `Option`, `false` for `Result`.
};

/// @brief Typed struct literal initializer (`Type.{ f: v }`).
struct HirStructLit {
  std::uint32_t struct_id = 0;                  ///< Index in `HirModule::structs`.
  std::vector<std::unique_ptr<HirExpr>> fields; ///< Values, as the fields are declared.
  /// Order in which they are evaluated, as they are written; see in_order().
  std::vector<std::uint32_t> order = {};
};

/// @brief Typed enum variant constructor (`Enum.Variant(args...)`).
struct HirEnumLit {
  std::uint32_t enum_id = 0;                     ///< Index in `HirModule::enums`.
  std::uint32_t variant_index = 0;               ///< Zero-based discriminant tag.
  std::vector<std::unique_ptr<HirExpr>> payload; ///< Variant payload arguments.
};

/// @brief Typed fixed-size array literal (`[a, b, c]`).
struct HirArrayLit {
  std::vector<std::unique_ptr<HirExpr>> elements; ///< Element expressions.
  /// Non-zero for `[value; repeat]`: the single element fills every slot.
  std::uint64_t repeat = 0;
  /// The element is evaluated for each slot, not once for all of them.
  bool each_anew = false;
};

/// @brief Typed tuple literal (`(a, b)`).
struct HirTupleLit {
  std::vector<std::unique_ptr<HirExpr>> elements; ///< Element expressions.
};

/// @brief Typed interpolated format string (`f"..."`).
struct HirFormatExpr {
  std::vector<HirFormatPart> parts; ///< Ordered literal and typed expression parts.
};

/// @brief Typed closure expression: the values it captures and its lifted function.
struct HirClosure {
  std::string lifted_fn_name; ///< Synthesized top-level closure helper function name.
  std::vector<std::unique_ptr<HirExpr>> captures; ///< Values the environment owns.
};

/// @brief Single branch of a typed HirIf expression.
struct HirIfBranch {
  std::unique_ptr<HirExpr> condition; ///< Boolean condition.
  std::unique_ptr<HirBlock> body;     ///< Typed branch body.
};

/// @brief Typed `if`/`elif`/`else` expression (may yield a value).
struct HirIf {
  std::string label;                    ///< Optional `:label`.
  std::vector<HirIfBranch> branches;    ///< Ordered `if`/`elif` branches.
  std::unique_ptr<HirBlock> else_block; ///< Optional `else` block.
};

/// @brief Single arm of a typed HirMatch expression.
struct HirMatchArm {
  source::SourceSpan pattern_span;       ///< Source span of the arm pattern.
  bool is_wildcard = false;              ///< `true` for `_` or catch-all binding.
  bool is_type_match = false;            ///< `true` for `Any`/`Union` type-narrowing pattern.
  TypeId match_type = kInvalidTypeId;    ///< Target type for `is_type_match` arms.
  std::optional<std::int64_t> tag_value; ///< Matched integer/char/bool/enum/union tag discriminant.
  std::unique_ptr<HirExpr> literal =
      {}; ///< Compared value where no tag exists (`str`, `bigint`, floats, wide integers).
  std::vector<LocalId> bound_locals; ///< Locals bound by payload destructuring.
  std::vector<std::uint32_t>
      bound_payload_indices; ///< Payload position of each `bound_locals` entry (enum arms only).
  /// For `s: *I` on an `Any` or a `Union`: the interface `I`. The arm takes every value whose type
  /// fits, as a `*I`; for an `Any`, the types are `HirModule::any_fits`.
  TypeId by_interface = kInvalidTypeId;
  /// For such an arm on a `Union`: each member that fits, by tag and type.
  std::vector<std::pair<std::int64_t, TypeId>> fitting = {};
  std::unique_ptr<HirBlock> body; ///< Arm body block.
};

/// @brief Typed exhaustive `match` expression.
struct HirMatch {
  std::string label;                  ///< Optional `:label`.
  std::unique_ptr<HirExpr> scrutinee; ///< Scrutinee expression.
  std::vector<HirMatchArm> arms;      ///< Ordered match arms.
};

/// @brief Channel operation kind for a typed `select` arm.
enum class HirSelectArmKind {
  Recv,    ///< Non-blocking receive (`v <- ch` or `v, ok <- ch`).
  Send,    ///< Non-blocking send (`ch <- val`).
  Default, ///< Immediate fallback (`_`).
};

/// @brief Single typed arm inside a HirSelect expression.
struct HirSelectArm {
  HirSelectArmKind kind = HirSelectArmKind::Default; ///< Arm operation kind.
  LocalId recv_local = kInvalidLocalId;              ///< Bound received value local (for `Recv`).
  LocalId ok_local = kInvalidLocalId;                ///< Optional bound ok-flag local (for `Recv`).
  TypeId elem_type = kInvalidTypeId;                 ///< Channel element TypeId.
  std::unique_ptr<HirExpr> chan;                     ///< Channel expression (for `Recv`/`Send`).
  std::unique_ptr<HirExpr> send_val;                 ///< Value expression (for `Send`).
  std::unique_ptr<HirBlock> body;                    ///< Arm body block.
};

/// @brief Typed Go-style `select { ... }` expression.
struct HirSelect {
  std::vector<HirSelectArm> arms; ///< Ordered `select` arms.
};

/// @brief Implicit boxing conversion from concrete `T` into `Any`.
struct HirBoxAny {
  std::unique_ptr<HirExpr> value;      ///< Boxed value expression.
  TypeId source_type = kInvalidTypeId; ///< Concrete source TypeId.
};

/// @brief `x as *Shape` or `x as Owned![Shape]`: adds the table of methods.
struct HirInterfaceValue {
  std::unique_ptr<HirExpr> value;      ///< A `*T`, `*mut T`, or `Owned![T]`.
  TypeId source_type = kInvalidTypeId; ///< The `T`.
  TypeId interface = kInvalidTypeId;   ///< The interface, an `InterfaceType`.
};

/// @brief Implicit wrapping conversion from member `T` into `Union![...]`.
struct HirUnionWrap {
  std::unique_ptr<HirExpr> value;      ///< Member value expression.
  TypeId source_type = kInvalidTypeId; ///< Concrete member TypeId.
  std::uint32_t member_index = 0;      ///< Index of `source_type` in `UnionType::members`.
};

/// @brief Typed freestanding `{ ... }` block expression.
struct HirBlockExpr {
  std::string label;              ///< Optional `:label`.
  std::unique_ptr<HirBlock> body; ///< Underlying block.
};

/// @brief Typed `region` arena block expression.
struct HirRegionExpr {
  std::string label;                   ///< Optional `:label`.
  std::optional<LocalId> region_local; ///< Bound region handle local slot, if named.
  std::unique_ptr<HirExpr> cap;        ///< Optional initial capacity expression.
  std::unique_ptr<HirExpr> from; ///< `*mut Region` activated by the block, or null for a fresh one.
  std::unique_ptr<HirBlock> body; ///< Scoped region body.
};

/// @brief Typed HIR expression node anchored to TypeId and SourceSpan.
struct HirExpr {
  /// @brief Variant type enumerating all typed HIR expression kinds.
  using Kind =
      std::variant<HirIntLit, HirFloatLit, HirCharLit, HirStringLit, HirBoolLit, HirLocalRef,
                   HirGlobalRef, HirUnary, HirBinary, HirCast, HirCall, HirIndex, HirSlice,
                   HirField, HirDeref, HirAddrOf, HirTry, HirStructLit, HirEnumLit, HirArrayLit,
                   HirTupleLit, HirFormatExpr, HirClosure, HirIf, HirMatch, HirSelect, HirBoxAny,
                   HirInterfaceValue, HirUnionWrap, HirBlockExpr, HirRegionExpr, HirArgumentRef>;

  TypeId type = kInvalidTypeId; ///< Resolved concrete TypeId.
  source::SourceSpan span;      ///< Originating source span.
  Kind kind;                    ///< Concrete expression variant.
};

} // namespace slang::hir

#endif // SLANG_HIR_EXPRESSIONS_HPP
