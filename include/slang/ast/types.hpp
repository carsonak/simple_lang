/// @file
/// @brief AST type annotation node definitions.

#ifndef SLANG_AST_TYPES_HPP
#define SLANG_AST_TYPES_HPP

#include "slang/ast/fwd.hpp"
#include "slang/source/source_buffer.hpp"

#include <optional>
#include <span>
#include <string_view>
#include <variant>

namespace slang::ast {

/// @brief Qualified named type reference with optional generic arguments (`mod.Map![str, i32]`).
struct NamedType {
  std::span<std::string_view> path;        ///< Qualified path segments.
  std::span<const TypeNode*> generic_args; ///< Optional `![...]` type arguments.
};

/// @brief Pointer prefix type (`*T` or `*mut T`).
struct PointerType {
  bool is_mut = false;               ///< `true` for `*mut T`, `false` for `*T`.
  const TypeNode* pointee = nullptr; ///< Referenced pointee type.
};

/// @brief Dynamically sized slice type (`[]T` or `[]mut T`).
struct SliceType {
  const TypeNode* elem = nullptr; ///< Element type.
  bool is_mut = false;            ///< `true` for `[]mut T`.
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
  std::span<Attribute> attrs = {};   ///< Marks, as `@[coroutines(any)]`.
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
  using Kind = std::variant<NamedType, PointerType, SliceType, ArrayType, FunType, TupleType,
                            LengthArg, ErrorType>;

  source::SourceSpan span; ///< Source span covering this type annotation.
  Kind kind;               ///< Concrete type syntax variant.
};

} // namespace slang::ast

#endif // SLANG_AST_TYPES_HPP
