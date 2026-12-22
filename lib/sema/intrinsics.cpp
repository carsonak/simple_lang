/// @file
/// @brief Typed signature validation and gating metadata for `@[intrinsic("...")]`.

#include "intrinsics.hpp"

#include "slang/diag/codes.hpp"
#include "slang/hir/drop_info.hpp"
#include "slang/support/format.hpp"
#include "slang/support/spelling.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <variant>

namespace slang::sema {

using namespace slang::hir;
using diag::Code;

namespace {

/// @brief All supported `@[intrinsic("...")]` names.
constexpr auto kKnownIntrinsics = std::to_array<std::string_view>({
    // Existing runtime/std internal intrinsics
    "atomic_load",
    "atomic_store",
    "atomic_swap",
    "atomic_compare_exchange",
    "atomic_add",
    "atomic_sub",
    "memory_fence",
    "region_alloc_bytes",
    "key_hash",
    "key_same",
    "key_lend",
    // Bit operations
    "llvm.fshl",
    "llvm.fshr",
    "llvm.bswap",
    // Carry / overflow / widening arithmetic
    "llvm.uadd.with.overflow",
    "llvm.usub.with.overflow",
    "llvm.sadd.with.overflow",
    "llvm.ssub.with.overflow",
    "llvm.umul.with.overflow",
    "llvm.smul.with.overflow",
    "add_carry",
    "sub_borrow",
    "widening_mul",
    // x86-64 AES-NI & CLMUL
    "llvm.x86.aesni.aesenc",
    "llvm.x86.aesni.aesenclast",
    "llvm.x86.aesni.aesdec",
    "llvm.x86.aesni.aesdeclast",
    "llvm.x86.aesni.aesimc",
    "llvm.x86.aesni.aeskeygenassist",
    "llvm.x86.pclmulqdq",
    // AArch64 crypto
    "llvm.aarch64.crypto.aese",
    "llvm.aarch64.crypto.aesd",
    "llvm.aarch64.crypto.aesmc",
    "llvm.aarch64.crypto.aesimc",
    "llvm.aarch64.neon.pmull64",
    // Constant-time optimization barrier
    "ct_barrier",
    "black_box",
});

/// @brief Tests whether @p id is a 128-bit integer SIMD vector (e.g. `Simd![u64, 2]`, `Simd![u8, 16]`).
/// @param types TypeTable to query.
/// @param id Candidate TypeId.
/// @return `true` when @p id is an integer `SimdType` of total width 128 bits.
bool is_128bit_int_simd(const TypeTable& types, TypeId id) noexcept
{
    const auto* sv = std::get_if<SimdType>(&types.get(id).kind);
    if (sv == nullptr || sv->lanes_param != kInvalidTypeId)
        return false;
    const auto& ek = types.get(sv->elem).kind;
    std::uint32_t bits = 0;
    if (const auto* s = std::get_if<SignedIntType>(&ek))
        bits = s->bits;
    else if (const auto* u = std::get_if<UnsignedIntType>(&ek))
        bits = u->bits;
    else
        return false;
    return static_cast<std::uint64_t>(bits) * sv->lanes == 128U;
}

/// @brief Tests whether @p id is an 8-bit integer (`u8` or `i8`) for `ImmArg` immediate operands.
/// @param types TypeTable to query.
/// @param id Candidate TypeId.
/// @return `true` for `u8` or `i8`.
bool is_i8_or_u8(const TypeTable& types, TypeId id) noexcept
{
    const auto& k = types.get(id).kind;
    if (const auto* u = std::get_if<UnsignedIntType>(&k))
        return !u->is_size && u->bits == 8;
    if (const auto* s = std::get_if<SignedIntType>(&k))
        return !s->is_size && s->bits == 8;
    return false;
}

/// @brief Tests whether @p id is a 64-bit integer (`u64` or `i64`).
/// @param types TypeTable to query.
/// @param id Candidate TypeId.
/// @return `true` for `u64` or `i64`.
bool is_i64_or_u64(const TypeTable& types, TypeId id) noexcept
{
    const auto& k = types.get(id).kind;
    if (const auto* u = std::get_if<UnsignedIntType>(&k))
        return !u->is_size && u->bits == 64;
    if (const auto* s = std::get_if<SignedIntType>(&k))
        return !s->is_size && s->bits == 64;
    return false;
}

/// @brief Tests whether @p id is a fixed-width integer or integer `Simd![T, N]`.
/// @param types TypeTable to query.
/// @param id Candidate TypeId.
/// @return `true` for fixed-width integers or integer SIMD vectors.
bool is_fixed_int_or_int_simd(const TypeTable& types, TypeId id) noexcept
{
    if (types.is_fixed_int(id))
        return true;
    const auto* sv = std::get_if<SimdType>(&types.get(id).kind);
    return sv != nullptr && types.is_fixed_int(sv->elem);
}

/// @brief Returns the bit width of a fixed-width integer or integer SIMD lane type, or 0.
/// @param types TypeTable to query.
/// @param id Candidate TypeId.
/// @return Scalar bit width, or `0` if not an integer / integer SIMD type.
std::uint32_t int_lane_bits(const TypeTable& types, TypeId id) noexcept
{
    TypeId elem = id;
    if (const auto* sv = std::get_if<SimdType>(&types.get(id).kind))
        elem = sv->elem;
    const auto& k = types.get(elem).kind;
    if (const auto* s = std::get_if<SignedIntType>(&k))
        return s->bits;
    if (const auto* u = std::get_if<UnsignedIntType>(&k))
        return u->bits;
    return 0;
}

/// @brief Checks whether @p tuple_id is `(a, b)`.
/// @param types TypeTable to query.
/// @param tuple_id Candidate tuple TypeId.
/// @param a Expected first element type.
/// @param b Expected second element type.
/// @return `true` if @p tuple_id matches `(a, b)`.
bool is_pair(const TypeTable& types, TypeId tuple_id, TypeId a,
             TypeId b) noexcept
{
    const auto* tt = std::get_if<TupleType>(&types.get(tuple_id).kind);
    return tt != nullptr && tt->elems.size() == 2 && tt->elems[0] == a &&
           tt->elems[1] == b;
}

} // namespace

bool is_known_intrinsic(std::string_view name) noexcept
{
    return std::ranges::contains(kKnownIntrinsics, name);
}

bool intrinsic_requires_unsafe(std::string_view name,
                               std::string_view caller_module) noexcept
{
    if (name.starts_with("llvm.") || name == "add_carry" ||
        name == "sub_borrow" || name == "widening_mul" ||
        name == "ct_barrier" || name == "black_box")
        return true;
    // Internal std intrinsics (`atomic_*`, `key_*`, `memory_fence`, `region_alloc_bytes`)
    // are callable safely inside `std.*` modules, and require `@[unsafe]` elsewhere.
    return !caller_module.starts_with("std.");
}

std::optional<IntrinsicTargetReq>
intrinsic_target_req(std::string_view name) noexcept
{
    if (name.starts_with("llvm.x86.aesni."))
        return IntrinsicTargetReq{.arch = "x86_64", .feature = "aes", .alt_feat = {}};
    if (name == "llvm.x86.pclmulqdq")
        return IntrinsicTargetReq{.arch = "x86_64", .feature = "pclmul", .alt_feat = {}};
    if (name.starts_with("llvm.aarch64.crypto."))
        return IntrinsicTargetReq{.arch = "aarch64", .feature = "aes", .alt_feat = {}};
    if (name == "llvm.aarch64.neon.pmull64")
        return IntrinsicTargetReq{.arch = "aarch64", .feature = "pmull", .alt_feat = "aes"};
    return std::nullopt;
}

std::optional<std::size_t>
intrinsic_imm_arg_index(std::string_view name) noexcept
{
    if (name == "llvm.x86.aesni.aeskeygenassist")
        return 1U;
    if (name == "llvm.x86.pclmulqdq")
        return 2U;
    return std::nullopt;
}

void validate_intrinsic_signature(ModuleAnalyzer& sema, const FnSig& sig,
                                  std::string_view name,
                                  source::SourceSpan span)
{
    const TypeTable& types = sema.mod_.types;
    if (!is_known_intrinsic(name)) {
        support::Closest near(name);
        for (const std::string_view known : kKnownIntrinsics)
            near.offer(known);
        sema.report_once(
            Code::S0052,
            support::format("unknown intrinsic '{}'", name), span, near.hint());
        return;
    }

    // Legacy std internals keep their existing flexible signatures.
    if (name.starts_with("atomic_") || name == "memory_fence" ||
        name == "region_alloc_bytes" || name.starts_with("key_"))
        return;

    const auto& params = sig.param_types;
    const TypeId ret = sig.ret_type;
    // Skip further validation if an earlier type error already occurred.
    if (ret == types.error_ty() ||
        std::ranges::contains(params, types.error_ty()))
        return;

    const auto fail = [&](std::string_view expected) {
        sema.report_once(
            Code::S0052,
            support::format("invalid signature for intrinsic '{}'", name), span,
            support::format("expected {}", expected));
    };

    if (name == "llvm.fshl" || name == "llvm.fshr") {
        if (params.size() != 3 || !is_fixed_int_or_int_simd(types, params[0]) ||
            params[1] != params[0] || params[2] != params[0] ||
            ret != params[0])
            fail("fun(a: T, b: T, shift: T) -> T for a fixed-width integer or integer Simd type T");
        return;
    }

    if (name == "llvm.bswap") {
        const std::uint32_t bits =
            params.empty() ? 0U : int_lane_bits(types, params[0]);
        if (params.size() != 1 || !is_fixed_int_or_int_simd(types, params[0]) ||
            bits < 16U || (bits % 16U) != 0U || ret != params[0])
            fail("fun(x: T) -> T for a fixed-width integer or integer Simd type with an even byte width (>= 16 bits)");
        return;
    }

    if (name == "llvm.uadd.with.overflow" ||
        name == "llvm.usub.with.overflow" ||
        name == "llvm.umul.with.overflow") {
        const bool is_u =
            !params.empty() &&
            std::holds_alternative<UnsignedIntType>(types.get(params[0]).kind);
        if (params.size() != 2 || !is_u || params[1] != params[0] ||
            !is_pair(types, ret, params[0], types.bool_ty()))
            fail("fun(a: uN, b: uN) -> (uN, bool)");
        return;
    }

    if (name == "llvm.sadd.with.overflow" ||
        name == "llvm.ssub.with.overflow" ||
        name == "llvm.smul.with.overflow") {
        const bool is_s =
            !params.empty() &&
            std::holds_alternative<SignedIntType>(types.get(params[0]).kind);
        if (params.size() != 2 || !is_s || params[1] != params[0] ||
            !is_pair(types, ret, params[0], types.bool_ty()))
            fail("fun(a: iN, b: iN) -> (iN, bool)");
        return;
    }

    if (name == "add_carry" || name == "sub_borrow") {
        const bool is_u =
            !params.empty() &&
            std::holds_alternative<UnsignedIntType>(types.get(params[0]).kind);
        if (params.size() != 3 || !is_u || params[1] != params[0] ||
            params[2] != types.bool_ty() ||
            !is_pair(types, ret, params[0], types.bool_ty()))
            fail("fun(a: uN, b: uN, carry: bool) -> (uN, bool)");
        return;
    }

    if (name == "widening_mul") {
        const auto* u =
            params.empty()
                ? nullptr
                : std::get_if<UnsignedIntType>(&types.get(params[0]).kind);
        if (params.size() != 2 || u == nullptr || u->bits > 256U ||
            params[1] != params[0] || !is_pair(types, ret, params[0], params[0]))
            fail("fun(a: uN, b: uN) -> (uN, uN) for unsigned integers up to 256 bits");
        return;
    }

    if (name == "llvm.x86.aesni.aesenc" ||
        name == "llvm.x86.aesni.aesenclast" ||
        name == "llvm.x86.aesni.aesdec" ||
        name == "llvm.x86.aesni.aesdeclast" ||
        name == "llvm.aarch64.crypto.aese" ||
        name == "llvm.aarch64.crypto.aesd") {
        if (params.size() != 2 || !is_128bit_int_simd(types, params[0]) ||
            params[1] != params[0] || ret != params[0])
            fail("fun(state: V, key: V) -> V where V is a 128-bit integer Simd vector (e.g. Simd![u64, 2] or Simd![u8, 16])");
        return;
    }

    if (name == "llvm.x86.aesni.aesimc" ||
        name == "llvm.aarch64.crypto.aesmc" ||
        name == "llvm.aarch64.crypto.aesimc") {
        if (params.size() != 1 || !is_128bit_int_simd(types, params[0]) ||
            ret != params[0])
            fail("fun(state: V) -> V where V is a 128-bit integer Simd vector");
        return;
    }

    if (name == "llvm.x86.aesni.aeskeygenassist") {
        if (params.size() != 2 || !is_128bit_int_simd(types, params[0]) ||
            !is_i8_or_u8(types, params[1]) || ret != params[0])
            fail("fun(key: V, rcon: u8) -> V where V is a 128-bit integer Simd vector");
        return;
    }

    if (name == "llvm.x86.pclmulqdq") {
        if (params.size() != 3 || !is_128bit_int_simd(types, params[0]) ||
            params[1] != params[0] || !is_i8_or_u8(types, params[2]) ||
            ret != params[0])
            fail("fun(a: V, b: V, imm: u8) -> V where V is a 128-bit integer Simd vector");
        return;
    }

    if (name == "llvm.aarch64.neon.pmull64") {
        if (params.size() != 2 || !is_i64_or_u64(types, params[0]) ||
            params[1] != params[0] || !is_128bit_int_simd(types, ret))
            fail("fun(a: u64, b: u64) -> V where V is a 128-bit integer Simd vector");
        return;
    }

    if (name == "ct_barrier" || name == "black_box") {
        if (params.size() != 1 || ret != params[0] ||
            type_needs_drop(sema.mod_, params[0]) ||
            type_holds_mut(sema.mod_, params[0]))
            fail("fun(x: T) -> T for a Copy value type T");
        return;
    }
}

} // namespace slang::sema
