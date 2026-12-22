/// @file
/// @brief Interned semantic type system (`TypeId`, `TypeTable`) for `simple_lang`.

#ifndef SLANG_HIR_TYPES_HPP
#define SLANG_HIR_TYPES_HPP

#include <cstdint>
#include <deque>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include "slang/support/compiler.h"

namespace slang {
/// @brief Typed High-level Intermediate Representation (HIR) and type table.
namespace hir {

/// @brief Compact index identifying an interned type inside a TypeTable.
using TypeId = std::uint32_t;

/// @brief Sentinel invalid TypeId.
inline constexpr TypeId kInvalidTypeId = UINT32_MAX;

/// @brief Error recovery type.
struct ErrorType {};
/// @brief Unit `void` type.
struct VoidType {};
/// @brief Diverging bottom type (`return`, `break`, `continue`).
struct NeverType {};
/// @brief Boolean `bool` type (`i1` in LLVM).
struct BoolType {};
/// @brief Unicode scalar `char` type (`i32` in LLVM).
struct CharType {};
/// @brief Signed arbitrary bit-width integer `i1..i65535` (or pointer-sized `isize`).
struct SignedIntType {
    std::uint32_t bits = 64; ///< Bit width in `[1, 65535]`.
    bool is_size = false;    ///< `true` for pointer-sized `isize`.
};
/// @brief Unsigned arbitrary bit-width integer `u1..u65535` (or pointer-sized `usize`).
struct UnsignedIntType {
    std::uint32_t bits = 64; ///< Bit width in `[1, 65535]`.
    bool is_size = false;    ///< `true` for pointer-sized `usize`.
};
/// @brief IEEE-754 floating-point type (`f32` or `f64`).
struct FloatType {
    std::uint32_t bits = 64; ///< `32` or `64`.
};
/// @brief UTF-8 string slice `str` (`{ ptr, i64 }`).
struct StrType {};
/// @brief Arbitrary-precision integer `bigint`.
struct BigIntType {};
/// @brief Exact arbitrary-precision rational `bigrat`.
struct BigRatType {};
/// @brief Configurable-precision arbitrary floating-point `bigfloat`.
struct BigFloatType {};

/// @brief Untyped compile-time arbitrary-precision integer literal type.
struct UntypedIntType {};
/// @brief Untyped compile-time floating-point literal type.
struct UntypedFloatType {};

/// @brief Pointer type (`*T` or `*mut T`), optionally carrying a generational region descriptor.
struct PointerType {
    TypeId pointee = kInvalidTypeId; ///< Pointee type.
    bool is_mut = false;             ///< `true` for `*mut T`.
    bool is_region_fat = false;      ///< `true` for generational fat pointer into a `Region`.
};

/// @brief `RawPtr`: an address without an element type, like `void*` in C. It is
///        not a reference, so the borrow checker does not follow it, and only
///        `@[unsafe]` functions use one.
struct RawPtrType {};

/// @brief Slice type (`[]T` or `[]mut T`).
struct SliceType {
    TypeId elem = kInvalidTypeId; ///< Element type.
    bool is_mut = false; ///< Whether elements may be written through it.
};

/// @brief Fixed-size array type (`[N]T`).
struct ArrayType {
    TypeId elem = kInvalidTypeId; ///< Element type.
    std::uint64_t length = 0;     ///< Compile-time element count.
    /// The parameter that is the length, while the body of a generic function is
    /// checked as written; `length` is then 0. Otherwise invalid.
    TypeId length_param = kInvalidTypeId;
};

/// @brief Portable fixed-width SIMD vector type (`Simd![T, N]`), lowering to `<N x T>`.
struct SimdType {
    TypeId elem = kInvalidTypeId; ///< Lane element type (`i8..i64`, `u8..u64`, `f32`, `f64`).
    std::uint32_t lanes = 0;      ///< Power-of-two lane count in `[2, 64]`.
    /// Parameter standing for the lane count while checking a generic body; otherwise invalid.
    TypeId lanes_param = kInvalidTypeId;
};

/// @brief An array length as a type argument, such as the `3` of `f![3]`. No value
///        has this type.
struct LengthType {
    std::uint64_t value = 0; ///< The number.
};

/// @brief Tuple type (`(A, B)`).
struct TupleType {
    std::vector<TypeId> elems; ///< Ordered element types.
};

/// @brief Function or closure signature type.
struct FunctionType {
    std::vector<TypeId> params;      ///< Parameter types.
    TypeId ret = kInvalidTypeId;     ///< Return type.
    bool allocates = false;          ///< `true` when receiving an implicit active `Region*`.
    bool is_suspending = false;      ///< `true` when dual `$sync`/`$coro` lowering applies.
};

/// @brief Says which generic declaration a type is an instance of, for messages.
struct Origin {
    std::string base;         ///< Canonical name of the declaration; empty for others.
    std::vector<TypeId> args; ///< Its type arguments.
};

/// @brief Nominal struct type referencing an entry in `HirModule::structs`.
struct StructType {
    std::uint32_t struct_id = 0; ///< Index into `HirModule::structs`.
    std::string name;            ///< Canonical (possibly monomorphized) struct name.
    Origin origin = {};          ///< What it is an instance of.
};

/// @brief Nominal enum type referencing an entry in `HirModule::enums`.
struct EnumType {
    std::uint32_t enum_id = 0; ///< Index into `HirModule::enums`.
    std::string name;          ///< Canonical enum name.
    Origin origin = {};        ///< What it is an instance of.
};

/// @brief A value of any type that has the methods of an interface.
///
/// Nothing has this type itself, only what leads to such a value: a `*Shape`, which
/// is an address and a table of methods, or an `Owned![Shape]`.
struct InterfaceType {
    std::uint32_t iface_id = 0; ///< Index into `HirModule::interfaces`.
    std::string name;           ///< Canonical interface name.
    std::vector<TypeId> args = {}; ///< Generic arguments, as in `Sink![i64]`.
    /// What `Self` is in the interface itself: the type that has the methods.
    bool is_self = false;
};

/// @brief Uninstantiated generic type parameter placeholder.
struct TypeParamType {
    std::string name; ///< Generic parameter name (e.g. `"T"`).
};

/// @brief Exclusive block-arena `Region` handle type.
struct RegionType {};

/// @brief Concurrent coroutine handle `Task![T]`.
struct TaskType {
    TypeId result = kInvalidTypeId; ///< Awaited result type `T`.
};

/// @brief Typed MPMC channel handle `Chan![T]`.
struct ChanType {
    TypeId elem = kInvalidTypeId; ///< Transferred element type `T`.
};

/// @brief Dynamically typed value `Any` (`{ *SlangTypeDesc, *void }`).
struct AnyType {};

/// @brief Tagged union `Union![T1, T2, ...]` (`{ i32 tag, [max_size x i8] payload }`).
struct UnionType {
    std::vector<TypeId> members; ///< Ordered deduplicated member types.
};

/// @brief Tagged variant storing any semantic type in TypeTable.
struct Type {
    /// @brief Variant type enumerating all interned semantic type kinds.
    using Kind = std::variant<
        ErrorType, VoidType, NeverType, BoolType, CharType, SignedIntType,
        UnsignedIntType, FloatType, StrType, BigIntType, BigRatType,
        BigFloatType, UntypedIntType, UntypedFloatType, PointerType,
        RawPtrType, SliceType, ArrayType, SimdType, TupleType, FunctionType, StructType, EnumType, InterfaceType,
        TypeParamType, LengthType, RegionType,
        TaskType, ChanType, AnyType, UnionType>;

    Kind kind; ///< Concrete semantic type variant.
};

/// @brief Interned type table providing O(1) TypeId lookup and structural deduplication.
class TypeTable {
public:
    /// @brief Initializes built-in singleton primitive types (`error`, `void`, `i64`, `bigint`, etc.).
    TypeTable();

    /// @brief Returns the built-in Error TypeId.
    /// @return Interned Error TypeId.
    [[nodiscard]] TypeId error_ty() const noexcept { return error_id_; }
    /// @brief Returns the built-in `void` TypeId.
    /// @return Interned `void` TypeId.
    [[nodiscard]] TypeId void_ty() const noexcept { return void_id_; }
    /// @brief Returns the built-in `never` TypeId.
    /// @return Interned `never` TypeId.
    [[nodiscard]] TypeId never_ty() const noexcept { return never_id_; }
    /// @brief Returns the built-in `bool` TypeId.
    /// @return Interned `bool` TypeId.
    [[nodiscard]] TypeId bool_ty() const noexcept { return bool_id_; }
    /// @brief Returns the built-in `char` TypeId.
    /// @return Interned `char` TypeId.
    [[nodiscard]] TypeId char_ty() const noexcept { return char_id_; }
    /// @brief Returns the built-in `i64` TypeId.
    /// @return Interned `i64` TypeId.
    [[nodiscard]] TypeId i64_ty() const noexcept { return i64_id_; }
    /// @brief Returns the built-in `u64` TypeId.
    /// @return Interned `u64` TypeId.
    [[nodiscard]] TypeId u64_ty() const noexcept { return u64_id_; }
    /// @brief Returns the built-in `isize` TypeId.
    /// @return Interned `isize` TypeId.
    [[nodiscard]] TypeId isize_ty() const noexcept { return isize_id_; }
    /// @brief Returns the built-in `usize` TypeId.
    /// @return Interned `usize` TypeId.
    [[nodiscard]] TypeId usize_ty() const noexcept { return usize_id_; }
    /// @brief Returns the built-in `f32` TypeId.
    /// @return Interned `f32` TypeId.
    [[nodiscard]] TypeId f32_ty() const noexcept { return f32_id_; }
    /// @brief Returns the built-in `f64` TypeId.
    /// @return Interned `f64` TypeId.
    [[nodiscard]] TypeId f64_ty() const noexcept { return f64_id_; }
    /// @brief Returns the built-in `str` TypeId.
    /// @return Interned `str` TypeId.
    [[nodiscard]] TypeId str_ty() const noexcept { return str_id_; }
    /// @brief Returns the built-in `bigint` TypeId.
    /// @return Interned `bigint` TypeId.
    [[nodiscard]] TypeId bigint_ty() const noexcept { return bigint_id_; }
    /// @brief Returns the built-in `bigrat` TypeId.
    /// @return Interned `bigrat` TypeId.
    [[nodiscard]] TypeId bigrat_ty() const noexcept { return bigrat_id_; }
    /// @brief Returns the built-in `bigfloat` TypeId.
    /// @return Interned `bigfloat` TypeId.
    [[nodiscard]] TypeId bigfloat_ty() const noexcept { return bigfloat_id_; }
    /// @brief Returns the built-in owned `String` TypeId.
    /// @return Interned `String` TypeId.
    [[nodiscard]] TypeId string_ty() const noexcept { return string_id_; }
    /// @brief Returns the built-in `UntypedInt` TypeId.
    /// @return Interned `UntypedInt` TypeId.
    [[nodiscard]] TypeId untyped_int_ty() const noexcept { return untyped_int_id_; }
    /// @brief Returns the built-in `UntypedFloat` TypeId.
    /// @return Interned `UntypedFloat` TypeId.
    [[nodiscard]] TypeId untyped_float_ty() const noexcept { return untyped_float_id_; }
    /// @brief Returns the built-in `Region` TypeId.
    /// @return Interned `Region` TypeId.
    [[nodiscard]] TypeId region_ty() const noexcept { return region_id_; }
    /// @brief Returns the built-in `RawPtr` TypeId.
    /// @return Interned `RawPtr` TypeId.
    [[nodiscard]] TypeId raw_ptr_ty() const noexcept { return raw_ptr_id_; }
    /// @brief Returns the built-in `Any` TypeId.
    /// @return Interned `Any` TypeId.
    [[nodiscard]] TypeId any_ty() const noexcept { return any_id_; }

    /// @brief Interns a signed integer type `iN` (`1 <= bits <= 65535`).
    /// @param bits Bit width.
    /// @return Interned TypeId.
    [[nodiscard]] TypeId intern_signed(std::uint32_t bits);

    /// @brief Interns an unsigned integer type `uN` (`1 <= bits <= 65535`).
    /// @param bits Bit width.
    /// @return Interned TypeId.
    [[nodiscard]] TypeId intern_unsigned(std::uint32_t bits);

    /// @brief Parses a built-in primitive type name (`i24`, `u12`, `f64`, `char`, `bigint`, etc.).
    /// @param name Type identifier spelling.
    /// @return Interned TypeId if @p name is a built-in primitive, otherwise `std::nullopt`.
    [[nodiscard]] std::optional<TypeId> resolve_builtin(std::string_view name);

    /// @brief Interns a pointer type (`*T` or `*mut T`).
    /// @param pointee Pointee TypeId.
    /// @param is_mut Mutability flag.
    /// @param is_region_fat Generational region fat-pointer flag.
    /// @return Interned TypeId.
    [[nodiscard]] TypeId intern_pointer(TypeId pointee, bool is_mut,
                                        bool is_region_fat = false);

    /// @brief Interns a slice type `[]T` or `[]mut T`.
    /// @param elem Element TypeId.
    /// @param is_mut Whether elements may be written through it.
    /// @return Interned TypeId.
    [[nodiscard]] TypeId intern_slice(TypeId elem, bool is_mut = false);

    /// @brief Interns a fixed-size array type `[N]T`.
    /// @param elem Element TypeId.
    /// @param length Compile-time element count.
    /// @param length_param Parameter that stands for the length, if one does.
    /// @return Interned TypeId.
    [[nodiscard]] TypeId intern_array(TypeId elem, std::uint64_t length,
                                      TypeId length_param = kInvalidTypeId);

    /// @brief Interns a portable SIMD vector type `Simd![T, N]`.
    /// @param elem Lane element TypeId.
    /// @param lanes Power-of-two lane count in `[2, 64]` (or `0` when parameterized).
    /// @param lanes_param Parameter standing for the lane count, if one does.
    /// @return Interned TypeId.
    [[nodiscard]] TypeId intern_simd(TypeId elem, std::uint32_t lanes,
                                     TypeId lanes_param = kInvalidTypeId);

    /// @brief Tests whether @p id is a valid `Simd![T, N]` lane element type
    ///        (`i8`, `i16`, `i32`, `i64`, `u8`, `u16`, `u32`, `u64`, `f32`, `f64`).
    /// @param id TypeId to test.
    /// @return `true` if @p id can be a SIMD vector lane type.
    [[nodiscard]] bool is_valid_simd_elem(TypeId id) const noexcept;

    /// @brief Tests whether @p n is a valid `Simd![T, N]` lane count (power of two in `2..64`).
    /// @param n Candidate lane count.
    /// @return `true` for `2`, `4`, `8`, `16`, `32`, and `64`.
    [[nodiscard]] static constexpr bool is_valid_simd_lanes(std::uint64_t n) noexcept
    {
        return n >= 2 && n <= 64 && (n & (n - 1)) == 0;
    }

    /// @brief Interns an array length that is a type argument.
    /// @param value The number.
    /// @return Interned TypeId.
    [[nodiscard]] TypeId intern_length(std::uint64_t value);

    /// @brief Interns a tuple type `(T1, T2, ...)`.
    /// @param elems Ordered element TypeIds.
    /// @return Interned TypeId.
    [[nodiscard]] TypeId intern_tuple(std::vector<TypeId> elems);

    /// @brief Interns a function signature type.
    /// @param fn FunctionType descriptor.
    /// @return Interned TypeId.
    [[nodiscard]] TypeId intern_function(FunctionType fn);

    /// @brief Interns a nominal struct type.
    /// @param struct_id Index in `HirModule::structs`.
    /// @param name Canonical struct name.
    /// @param origin What it is an instance of.
    /// @return Interned TypeId.
    [[nodiscard]] TypeId intern_struct(std::uint32_t struct_id,
                                       std::string name, Origin origin = {});

    /// @brief Interns a nominal enum type.
    /// @param enum_id Index in `HirModule::enums`.
    /// @param name Canonical enum name.
    /// @param origin What it is an instance of.
    /// @return Interned TypeId.
    [[nodiscard]] TypeId intern_enum(std::uint32_t enum_id, std::string name,
                                     Origin origin = {});

    /// @brief Interns a structural interface type.
    /// @param iface_id Index in `HirModule::interfaces`.
    /// @param name Canonical interface name.
    /// @param args Generic arguments.
    /// @param is_self Whether it is `Self` in the interface.
    /// @return Interned TypeId.
    [[nodiscard]] TypeId intern_interface(std::uint32_t iface_id,
                                          std::string name,
                                          std::vector<TypeId> args = {},
                                          bool is_self = false);

    /// @brief Interns a generic type parameter placeholder.
    /// @param name Parameter identifier.
    /// @return Interned TypeId.
    [[nodiscard]] TypeId intern_type_param(std::string name);

    /// @brief Interns a `Task![T]` coroutine handle type.
    /// @param result Awaited result TypeId.
    /// @return Interned TypeId.
    [[nodiscard]] TypeId intern_task(TypeId result);

    /// @brief Interns a `Chan![T]` typed channel type.
    /// @param elem Transferred element TypeId.
    /// @return Interned TypeId.
    [[nodiscard]] TypeId intern_chan(TypeId elem);

    /// @brief Interns a `Union![T1, T2, ...]` tagged union type.
    /// @param members Ordered member TypeIds (deduplicated).
    /// @return Interned TypeId.
    [[nodiscard]] TypeId intern_union(std::vector<TypeId> members);

    /// @brief Retrieves the Type descriptor for @p id.
    /// @param id Interned TypeId.
    /// @return Const reference to Type (returns ErrorType if out of range).
    [[nodiscard]] const Type& get(TypeId id) const noexcept SLANG_LIFETIMEBOUND;

    /// @brief Tests whether @p id is a fixed-width integer (`iN`, `uN`, `isize`, `usize`).
    /// @param id TypeId to test.
    /// @return `true` for fixed-width signed or unsigned integer types.
    [[nodiscard]] bool is_fixed_int(TypeId id) const noexcept;

    /// @brief Tests whether @p id is any integer type (fixed-width, `bigint`, or `UntypedInt`).
    /// @param id TypeId to test.
    /// @return `true` for integer types.
    [[nodiscard]] bool is_integer(TypeId id) const noexcept;

    /// @brief Tests whether @p id is a floating-point type (`f32`, `f64`, `bigfloat`, `UntypedFloat`).
    /// @param id TypeId to test.
    /// @return `true` for floating-point types.
    [[nodiscard]] bool is_float(TypeId id) const noexcept;

    /// @brief Tests whether @p id is numeric (integer, float, `bigint`, `bigrat`, `bigfloat`).
    /// @param id TypeId to test.
    /// @return `true` for numeric types.
    [[nodiscard]] bool is_numeric(TypeId id) const noexcept;

    /// @brief Formats @p id as a human-readable `simple_lang` type spelling.
    /// @param id TypeId to format.
    /// @return Canonical type name (e.g., `"*mut i24"`, `"Task![bigint]"`).
    [[nodiscard]] std::string to_string(TypeId id) const;

    /// @brief Names an instance of a generic declaration.
    /// @param base Name of the declaration.
    /// @param args Its type arguments.
    /// @return `base__arg1__arg2`, where each argument keeps letters and
    ///         digits and writes any other character as `_` and two hex
    ///         digits; different arguments always give different names.
    [[nodiscard]] std::string mangle(std::string_view base,
                                     const std::vector<TypeId>& args) const;

    /// @brief Formats @p id as a program writes it that imports its modules, such as
    ///        `collections.Vec![i64]` for `std.collections.Vec![i64]`.
    /// @param id TypeId to format.
    /// @return Type name.
    [[nodiscard]] std::string to_code(TypeId id) const;

    /// @brief Formats the name of a struct or enum: an instance with its arguments.
    /// @param name Canonical name.
    /// @param origin What it is an instance of.
    /// @return `name`, or the spelling of the instance.
    [[nodiscard]] std::string nominal_name(const std::string& name,
                                           const Origin& origin) const;

private:
    TypeId push(Type::Kind kind);

    std::deque<Type> types_; ///< Callers keep references while it grows.
    TypeId error_id_ = 0;
    TypeId void_id_ = 0;
    TypeId never_id_ = 0;
    TypeId bool_id_ = 0;
    TypeId char_id_ = 0;
    TypeId i64_id_ = 0;
    TypeId u64_id_ = 0;
    TypeId isize_id_ = 0;
    TypeId usize_id_ = 0;
    TypeId f32_id_ = 0;
    TypeId f64_id_ = 0;
    TypeId str_id_ = 0;
    TypeId string_id_ = kInvalidTypeId;
    TypeId bigint_id_ = 0;
    TypeId bigrat_id_ = 0;
    TypeId bigfloat_id_ = 0;
    TypeId untyped_int_id_ = 0;
    TypeId untyped_float_id_ = 0;
    TypeId region_id_ = 0;
    TypeId any_id_ = 0;
    TypeId raw_ptr_id_ = 0;
};

} // namespace hir
} // namespace slang

#endif // SLANG_HIR_TYPES_HPP
