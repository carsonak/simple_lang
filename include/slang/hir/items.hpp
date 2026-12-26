/// @file
/// @brief Typed HIR module-level item declarations (structs, enums, interfaces, constants,
/// functions).

#ifndef SLANG_HIR_ITEMS_HPP
#define SLANG_HIR_ITEMS_HPP

#include "slang/hir/fwd.hpp"
#include "slang/hir/statements.hpp"
#include "slang/hir/types.hpp"
#include "slang/source/source_buffer.hpp"

#include <cstdint>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace slang::hir {

/// @brief Local variable or parameter descriptor inside a HirFunction.
struct HirLocal {
  LocalId id = 0;               ///< Zero-based local index.
  std::string name;             ///< Source identifier.
  TypeId type = kInvalidTypeId; ///< Resolved concrete type.
  bool is_const = false;        ///< `true` for immutable `const` bindings.
  bool is_param = false;        ///< `true` for formal parameters.
  bool needs_drop = false;      ///< `true` when this binding owns a value that must be destroyed.
  bool gives_parts = false;     ///< Hands its elements out and destroys none, as in `const (a, b) =
                                ///< f();` or `for x <- move a`.
  bool is_shared_part = false;  ///< Names a part of a value reached through a `*T` or `[]T`, and
                                ///< its type can hold a `*mut`, which then only allows reading.
  bool names_place = false;     ///< Stands for a part of the matched value itself, also when its
                                ///< type is copied, as in `match x.&mut { Some(n) => ... }`.
  source::SourceSpan span;      ///< Declaration span.
};

/// @brief Typed struct field descriptor.
struct HirStructField {
  std::string name;             ///< Field name.
  TypeId type = kInvalidTypeId; ///< Resolved field type.
  bool is_pub = false;          ///< Public visibility flag.
  source::SourceSpan span = {}; ///< Where it is declared.
};

/// @brief Which coroutines may reach a value of a struct.
enum class CoroutineUse : std::uint8_t {
  ByFields, ///< One if it has a `RawPtr`, whose use nothing checks; else as
            ///< its fields allow.
  Any,      ///< `@[coroutines(any)]`: as its other fields allow.
  One,      ///< `@[coroutines(one)]`.
};

/// @brief Typed struct (or monomorphized generic struct) declaration.
struct HirStruct {
  std::uint32_t id = 0;   ///< Index in `HirModule::structs`.
  std::string name = {};  ///< Canonical (or mangled monomorphic) name.
  bool is_pub = false;    ///< Public visibility flag.
  bool is_packed = false; ///< Bit-packed layout flag.
  /// Marked `@[layout(C)]`: its fields are stored in the declared order.
  bool keeps_order = false;
  /// Marked `@[cell]`: a `*T` is enough to change it.
  bool is_cell = false;
  /// Marked `@[derive(Ord)]`: ordered by its fields.
  bool derives_order = false;
  /// Marked `@[no_dup]`: does not automatically fit `std.core.Dup`.
  bool no_dup = false;
  /// Which coroutines may reach one value of it.
  CoroutineUse coroutines = CoroutineUse::ByFields;
  bool implements_drop = false;      ///< `true` when `fun drop(self: *mut Self)` is defined.
  std::string drop_fn_name = {};     ///< Canonical drop method name when `implements_drop == true`.
  std::string relocate_fn_name = {}; ///< Method that moves a container out of a region, or empty.
  std::vector<HirStructField> fields = {}; ///< Ordered fields.
  std::vector<std::string> methods = {};   ///< Canonical method names (`Struct.method`).
  std::vector<TypeId> type_args = {};      ///< Generic arguments of an instance.
};

/// @brief Typed enum variant descriptor.
struct HirEnumVariant {
  std::string name = {};            ///< Variant name.
  std::uint32_t tag = 0;            ///< Zero-based discriminant tag.
  std::vector<TypeId> payload = {}; ///< Resolved payload field types.
};

/// @brief Typed enum declaration.
struct HirEnum {
  std::uint32_t id = 0;  ///< Index in `HirModule::enums`.
  std::string name = {}; ///< Canonical enum name.
  bool is_pub = false;   ///< Public visibility flag.
  /// Marked `@[derive(Ord)]`: ordered by variant, then by payload.
  bool derives_order = false;
  /// Marked `@[no_dup]`: does not automatically fit `std.core.Dup`.
  bool no_dup = false;
  std::vector<HirEnumVariant> variants = {}; ///< Ordered variants.
  std::vector<TypeId> type_args = {};        ///< Generic arguments of an instance.
};

/// @brief Required method signature inside a HirInterface.
struct HirInterfaceMethod {
  std::string name = {};           ///< Method name.
  bool is_mut = false;             ///< Its receiver is a `*mut Self`.
  bool is_variadic = false;        ///< Its last parameter is variadic (`...items: T`).
  std::vector<TypeId> params = {}; ///< Parameter types (excluding receiver `self`).
  TypeId ret = kInvalidTypeId;     ///< Return type.
};

/// @brief Typed structural interface declaration.
struct HirInterface {
  std::uint32_t id = 0;  ///< Index in `HirModule::interfaces`.
  std::string name = {}; ///< Canonical interface name.
  bool is_pub = false;   ///< Public visibility flag.
  /// Marked `@[coroutines(any)]`: its values may go to other coroutines.
  bool is_sendable = false;
  std::vector<HirInterfaceMethod> methods = {}; ///< Required method signatures.
};

/// @brief Compile-time folded module constant.
struct HirConst {
  std::string name;             ///< Constant identifier.
  bool is_pub = false;          ///< Public visibility flag.
  TypeId type = kInvalidTypeId; ///< Resolved concrete type.
  ConstValue value;             ///< Compile-time folded value.
  /// For an array, whose `value` is empty: one value per element, or a single value that every
  /// element has.
  std::vector<ConstValue> elements = {};
};

/// @brief Typed function, method, closure helper, or monomorphized generic specialization.
struct HirFunction {
  std::string name; ///< Canonical mangled/qualified name.
  /// Module whose source holds the body (`std.core`); empty for the program's own.
  std::string module;
  bool is_pub = false;            ///< Public visibility flag.
  bool is_extern = false;         ///< `true` when declared `extern "C" fun ...;`.
  bool is_variadic = false;       ///< `true` for a C function that takes more arguments (`...`).
  bool is_inline = false;         ///< `true` when marked `@[inline]`.
  bool is_noinline = false;       ///< `true` when marked `@[noinline]`.
  bool is_cached_foreign = false; ///< `true` when body was skipped via cached foreign summary.
  bool hides_region = false;      ///< `true` when return value may hide a region allocation.
  /// `true` when the return value may hide one that belongs to a coroutine, such as an `Rc`.
  bool hides_one_coroutine = false;
  /// Whether a function value or `Any` that it returns may hold something whose destructor uses
  /// references.
  bool hides_destructor = false;
  bool is_no_profile = false; ///< `true` when marked `@[no_profile]`.
  bool is_test = false;       ///< `true` when marked `@[test]`.
  std::string traps;          ///< Code in `@[traps("...")]` that the test must stop with, or empty.
  std::string intrinsic_name; ///< Non-empty when marked `@[intrinsic("...")]`.
  std::vector<std::string>
      target_features; ///< Canonical CPU features required via `@[target_feature("...")]`.
  bool is_monomorphized = false; ///< `true` if instantiated from a generic template.
  bool is_instance = false;   ///< `true` for a generic function's instance or a method of a generic
                              ///< type's instance: made where a program needs it.
  bool allocates = false;     ///< `true` when function receives implicit active `Region*`.
  bool is_suspending = false; ///< `true` when function may suspend (`$sync` + `$coro` dual entry).
  /// Waits on some path, in its own body or in a function that it names. `is_suspending` is also
  /// `true` for a function that calls an unknown one, such as a closure that it was given.
  bool waits = false;
  bool has_loop = false; ///< `true` when the body has a `for`: `cor` then starts a coroutine copy,
                         ///< which can stop inside it.
  /// In the body of a generic function as it is written: the type parameters that no bound makes
  /// `Copy`. A value of one may own something, so it is moved and never copied.
  std::set<TypeId> owned_params;
  std::uint32_t work_bound = 0; ///< Instructions that a call takes at most, or 0 when nothing
                                ///< bounds them; see bound_work().
  /// Bit `i` (for `i < 64`) is set when pointer parameter `i` is proven never to escape the call.
  std::uint64_t no_capture_params = 0;
  std::vector<LocalId> params;    ///< Formal parameter local IDs.
  bool is_closure_lifted = false; ///< `true` for lifted closures taking hidden `__env` arg 0.
  std::vector<LocalId> capture_unpack_locals; ///< LocalIds populated from `__env` at entry.
  TypeId ret_type = kInvalidTypeId;           ///< Resolved return type.
  std::vector<HirLocal> locals;               ///< All parameter and local variable slots.
  std::unique_ptr<HirBlock> body;             ///< Lowered typed function body.
  source::SourceSpan span;                    ///< Source span.
};

/// @brief Names a function as its source writes it, for messages.
/// @param fn Function, perhaps an instance of a generic one or a method.
/// @param types Type table that holds the types of @p fn.
/// @return `std.collections.Vec![i64].push` for a method of an instance, `same` for an instance of
///         the generic function `same`.
[[nodiscard]] std::string written_name(const HirFunction& fn, const TypeTable& types);

} // namespace slang::hir

#endif // SLANG_HIR_ITEMS_HPP
