/// @file
/// @brief Implementation of the bounds for the work of functions.

#include "slang/hir/work_bounds.hpp"

#include "slang/hir/drop_info.hpp"
#include "slang/hir/expressions.hpp"
#include "slang/hir/module.hpp"
#include "slang/hir/packed.hpp"
#include "slang/hir/walk.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <string_view>
#include <unordered_map>
#include <variant>

namespace slang::hir {
namespace {

/// @brief Instructions of an expression without its parts.
constexpr std::uint64_t kPlainWork = 8;

/// @brief Stands for work that nothing bounds. Sums of it do not overflow.
constexpr std::uint64_t kUnbounded = std::uint64_t{1} << 32;

/// @brief The largest bound worth knowing. A loop asks at every turn that does more.
constexpr std::uint64_t kLargestBound = std::uint64_t{1} << 16;

/// @brief Operations of the compiler that run a few instructions.
constexpr std::array<std::string_view, 22> kShortOperations = {
    "__slang_active_region",  "__slang_align_of",      "__slang_assert",
    "__slang_check",          "__slang_count_ones",    "__slang_cpu_has",
    "__slang_forget",         "__slang_leading_zeros", "__slang_panic",
    "__slang_ptr_offset",     "__slang_ptr_read",      "__slang_ptr_write",
    "__slang_rotl",           "__slang_rotr",          "__slang_size_of",
    "__slang_slice_from_raw", "__slang_slice_len",     "__slang_slice_ptr",
    "__slang_str_as_bytes",   "__slang_string_view",   "__slang_trailing_zeros",
    "__slang_zero",
};

/// @brief Beginnings of the names of whole families of them.
constexpr std::array<std::string_view, 3> kShortFamilies = {
    "__slang_checked_",
    "__slang_simd_",
    "__slang_wrapping_",
};

/// @brief Tells whether an operation of the compiler runs only a few instructions.
/// @param name What the call names.
bool is_short_operation(std::string_view name) {
  return std::ranges::contains(kShortOperations, name) ||
         std::ranges::any_of(kShortFamilies,
                             [&](std::string_view family) { return name.starts_with(family); });
}

/// @brief Bounds the functions of one program.
class WorkBounds {
public:
  /// @brief Prepares the bounds.
  /// @param mod The program.
  explicit WorkBounds(const HirModule& mod) : mod_(mod) {
    for (const HirFunction& fn : mod.functions)
      functions_.emplace(fn.name, &fn);
  }

  /// @brief Bounds one call of a function.
  /// @param fn The function.
  /// @return Instructions, or at least `kUnbounded`.
  std::uint64_t of_function(const HirFunction& fn) {
    // A function that is being bounded calls itself in the end
    const auto [at, is_new] = known_.try_emplace(&fn, kUnbounded);
    if (!is_new)
      return at->second;

    const std::uint64_t work = of_body(fn);
    known_[&fn] = work;
    return work;
  }

private:
  std::uint64_t of_body(const HirFunction& fn) {
    if (!fn.intrinsic_name.empty())
      return kPlainWork;
    if (fn.is_extern)
      return of_unknown(fn.name);
    const bool may_take_long = fn.body == nullptr || fn.has_loop || fn.is_suspending;
    if (may_take_long || std::ranges::any_of(fn.locals, &HirLocal::needs_drop))
      return kUnbounded;

    std::uint64_t work = kPlainWork;
    for_each_expression(fn.body.get(), [&](const HirExpr& expr) {
      if (work < kUnbounded)
        work += of_expression(expr);
    });
    return std::min(work, kUnbounded);
  }

  /// @brief Bounds an expression without its parts.
  std::uint64_t of_expression(const HirExpr& expr) {
    if (type_needs_drop(mod_, expr.type))
      return kUnbounded;
    if (const auto* call = std::get_if<HirCall>(&expr.kind))
      return of_call(*call);
    if (const auto* binary = std::get_if<HirBinary>(&expr.kind))
      return of_operator(*binary);
    if (const auto* match = std::get_if<HirMatch>(&expr.kind))
      return of_match(*match);
    if (const auto* list = std::get_if<HirArrayLit>(&expr.kind))
      return kPlainWork + list->repeat;
    if (std::holds_alternative<HirFormatExpr>(expr.kind) ||
        std::holds_alternative<HirRegionExpr>(expr.kind) ||
        std::holds_alternative<HirSelect>(expr.kind))
      return kUnbounded;
    return kPlainWork;
  }

  std::uint64_t of_call(const HirCall& call) {
    if (call.is_coro_spawn)
      return kRuntimeCallWork;
    if (call.callee_expr != nullptr)
      return kUnbounded;
    if (const auto callee = functions_.find(call.callee_name); callee != functions_.end())
      return of_function(*callee->second);
    return is_short_operation(call.callee_name) ? kPlainWork : of_unknown(call.callee_name);
  }

  /// @brief Bounds a call of a function whose body is not in the program.
  static std::uint64_t of_unknown(std::string_view name) {
    return name.starts_with("slang_rt_") ? work_of_runtime_call(name) : kUnbounded;
  }

  std::uint64_t of_operator(const HirBinary& binary) const {
    if (binary.op == ast::BinaryOp::Pow)
      return kRuntimeCallWork;
    return of_comparison(binary.lhs->type);
  }

  std::uint64_t of_match(const HirMatch& match) const {
    const auto& kind = mod_.types.get(match.scrutinee->type).kind;
    const bool reads_a_tag =
        std::holds_alternative<EnumType>(kind) || std::holds_alternative<UnionType>(kind);
    return match.arms.size() * (reads_a_tag ? kPlainWork : of_comparison(match.scrutinee->type));
  }

  /// @brief Bounds the comparison, or the sum, of two values.
  std::uint64_t of_comparison(TypeId type) const {
    const auto& kind = mod_.types.get(type).kind;
    if (plain_bits(mod_, type).has_value() || std::holds_alternative<CharType>(kind) ||
        std::holds_alternative<PointerType>(kind) || std::holds_alternative<RawPtrType>(kind) ||
        std::holds_alternative<SimdType>(kind))
      return kPlainWork;
    return std::holds_alternative<StrType>(kind) ? kRuntimeCallWork : kUnbounded;
  }

  const HirModule& mod_;
  std::unordered_map<std::string_view, const HirFunction*> functions_;
  std::unordered_map<const HirFunction*, std::uint64_t> known_;
};

/// @brief Rounds a bound up to a power of four.
/// @param work Instructions.
/// @return The bound, or 0 when there is none.
std::uint32_t rounded(std::uint64_t work) {
  if (work > kLargestBound)
    return 0;
  std::uint32_t bound = 16;
  while (bound < work)
    bound *= 4;
  return bound;
}

} // namespace

void bound_work(HirModule& mod) {
  WorkBounds bounds(mod);
  for (HirFunction& fn : mod.functions)
    fn.work_bound = rounded(bounds.of_function(fn));
}

} // namespace slang::hir
