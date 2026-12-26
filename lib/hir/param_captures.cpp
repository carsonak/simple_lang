/// @file
/// @brief Fixed-point non-capture analysis for HIR pointer parameters.

#include "slang/hir/param_captures.hpp"

#include "slang/hir/expressions.hpp"
#include "slang/hir/items.hpp"
#include "slang/hir/module.hpp"
#include "slang/hir/statements.hpp"
#include "slang/hir/types.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <type_traits>
#include <unordered_map>
#include <variant>

namespace slang::hir {

namespace {

/// @brief Maximum number of parameters tracked by `HirFunction::no_capture_params`.
constexpr std::size_t kTrackedParamLimit = 64;

/// @brief Returns the bit mask for parameter index @p index.
[[nodiscard]] constexpr std::uint64_t param_bit(std::size_t index) noexcept {
  return std::uint64_t{1} << index;
}

/// @brief Tells whether @p type is a thin `*T` or `*mut T` pointer eligible for `captures(none)`.
[[nodiscard]] bool is_thin_pointer(const TypeTable& types, TypeId type) {
  if (type == kInvalidTypeId)
    return false;
  const auto* ptr = std::get_if<PointerType>(&types.get(type).kind);
  return ptr != nullptr && !ptr->is_region_fat;
}

/// @brief Tells whether @p expr names a place rooted directly at parameter @p pid.
///
/// Traverses dereference, field projection, and indexing chains so that taking the address of a
/// sub-place (e.g. `self.arena.&` or `self.value.&`) is recognized as deriving from @p pid.
[[nodiscard]] bool is_place_rooted_at(const HirExpr& expr, LocalId pid) {
  if (const auto* ref = std::get_if<HirLocalRef>(&expr.kind))
    return ref->local_id == pid;
  if (const auto* field = std::get_if<HirField>(&expr.kind))
    return field->target != nullptr && is_place_rooted_at(*field->target, pid);
  if (const auto* deref = std::get_if<HirDeref>(&expr.kind))
    return deref->target != nullptr && is_place_rooted_at(*deref->target, pid);
  if (const auto* index = std::get_if<HirIndex>(&expr.kind))
    return index->target != nullptr && is_place_rooted_at(*index->target, pid);
  return false;
}

/// @brief Checks whether a function body may capture a specific pointer parameter.
class CaptureChecker {
public:
  /// @brief Prepares a checker using the current module-wide non-capture bitmasks.
  /// @param fn_by_name Map from canonical function name to function metadata.
  /// @param pid Local ID of the pointer parameter being tested.
  CaptureChecker(const TypeTable& types,
                 const std::unordered_map<std::string_view, const HirFunction*>& fn_by_name,
                 const HirFunction& fn, LocalId pid) noexcept
      : types_(types), fn_by_name_(fn_by_name), fn_(fn), pid_(pid) {}

  /// @brief Returns `true` if @p block may capture the parameter's address or provenance.
  [[nodiscard]] bool in_block(const HirBlock* block) const {
    if (block == nullptr)
      return false;
    for (const auto& stmt : block->stmts) {
      if (stmt != nullptr && in_stmt(*stmt))
        return true;
    }
    return false;
  }

private:
  /// @brief Checks whether a call argument @p arg at position @p arg_index is safe against capture.
  ///
  /// Passing `pid` directly or passing the address of a place rooted at `pid` (e.g.
  /// `self.arena.&`) to a known non-capturing parameter does not capture `pid`.
  [[nodiscard]] bool in_call_arg(const HirExpr& arg, const HirFunction* callee,
                                 std::size_t arg_index, bool allow_no_capture) const {
    if (allow_no_capture && callee != nullptr && arg_index < kTrackedParamLimit &&
        ((callee->no_capture_params & param_bit(arg_index)) != 0)) {
      // Unwrap safe pointer-constness coercions (`*mut T` -> `*T`), never `RawPtr` casts.
      const HirExpr* inner = &arg;
      while (const auto* cast = std::get_if<HirCast>(&inner->kind)) {
        if (cast->operand != nullptr && is_thin_pointer(types_, inner->type) &&
            is_thin_pointer(types_, cast->operand->type)) {
          inner = cast->operand.get();
        } else {
          break;
        }
      }
      if (const auto* ref = std::get_if<HirLocalRef>(&inner->kind);
          ref != nullptr && ref->local_id == pid_) {
        return false;
      }
      if (const auto* addr = std::get_if<HirAddrOf>(&inner->kind);
          addr != nullptr && addr->target != nullptr && is_place_rooted_at(*addr->target, pid_)) {
        return in_place(*addr->target);
      }
    }
    return in_value(&arg);
  }

  /// @brief Checks a place expression whose memory is read/written (not whose address is taken).
  ///
  /// Dereferencing `pid` (`*pid`, `pid.field`, `pid[i]`) does not capture `pid`, though index
  /// subexpressions are still checked as values.
  [[nodiscard]] bool in_place(const HirExpr& expr) const {
    if (std::holds_alternative<HirLocalRef>(expr.kind))
      return false;
    if (const auto* field = std::get_if<HirField>(&expr.kind))
      return field->target != nullptr && in_place(*field->target);
    if (const auto* deref = std::get_if<HirDeref>(&expr.kind))
      return deref->target != nullptr && in_place(*deref->target);
    if (const auto* index = std::get_if<HirIndex>(&expr.kind)) {
      const bool target_cap = index->target != nullptr && in_place(*index->target);
      return target_cap || in_value(index->index.get());
    }
    return in_value(&expr);
  }

  /// @brief Checks a statement for any expression that may capture `pid_`.
  [[nodiscard]] bool in_stmt(const HirStmt& stmt) const {
    return std::visit(
        [&](const auto& node) -> bool {
          using T = std::decay_t<decltype(node)>;
          if constexpr (std::is_same_v<T, HirLocalInit>) {
            return in_value(node.init.get());
          } else if constexpr (std::is_same_v<T, HirAssign>) {
            const bool target_cap = node.target != nullptr && in_place(*node.target);
            return target_cap || in_value(node.value.get());
          } else if constexpr (std::is_same_v<T, HirChanSend>) {
            return in_value(node.channel.get()) || in_value(node.value.get());
          } else if constexpr (std::is_same_v<T, HirFor>) {
            return (node.init != nullptr && in_stmt(*node.init)) ||
                   in_value(node.condition.get()) || (node.post != nullptr && in_stmt(*node.post)) ||
                   in_value(node.iterable.get()) || in_value(node.range_end.get()) ||
                   in_value(node.range_step.get()) || in_block(node.body.get()) ||
                   in_block(node.then_block.get()) || in_block(node.finally_block.get());
          } else if constexpr (std::is_same_v<T, HirReturn> || std::is_same_v<T, HirBreak> ||
                               std::is_same_v<T, HirYield>) {
            return in_value(node.value.get());
          } else if constexpr (std::is_same_v<T, HirContinue>) {
            return false;
          } else if constexpr (std::is_same_v<T, HirExprStmt>) {
            return in_value(node.expr.get());
          } else if constexpr (std::is_same_v<T, HirBlock>) {
            return in_block(&node);
          }
        },
        stmt.kind);
  }

  /// @brief Checks an expression evaluated for its value.
  [[nodiscard]] bool in_value(const HirExpr* expr) const {
    if (expr == nullptr)
      return false;
    return std::visit(
        [&](const auto& node) -> bool {
          using T = std::decay_t<decltype(node)>;
          if constexpr (std::is_same_v<T, HirIntLit> || std::is_same_v<T, HirFloatLit> ||
                        std::is_same_v<T, HirCharLit> || std::is_same_v<T, HirStringLit> ||
                        std::is_same_v<T, HirBoolLit> || std::is_same_v<T, HirGlobalRef> ||
                        std::is_same_v<T, HirArgumentRef>) {
            return false;
          } else if constexpr (std::is_same_v<T, HirLocalRef>) {
            return node.local_id == pid_;
          } else if constexpr (std::is_same_v<T, HirUnary> || std::is_same_v<T, HirCast>) {
            return in_value(node.operand.get());
          } else if constexpr (std::is_same_v<T, HirBinary>) {
            return in_value(node.lhs.get()) || in_value(node.rhs.get());
          } else if constexpr (std::is_same_v<T, HirField>) {
            // Reading a field through `pid` loads the field value without capturing `pid` itself.
            return node.target != nullptr && in_place(*node.target);
          } else if constexpr (std::is_same_v<T, HirDeref>) {
            // Reading `*pid` loads the pointee value without capturing `pid` itself.
            return node.target != nullptr && in_place(*node.target);
          } else if constexpr (std::is_same_v<T, HirIndex>) {
            const bool target_cap = node.target != nullptr && in_place(*node.target);
            return target_cap || in_value(node.index.get());
          } else if constexpr (std::is_same_v<T, HirAddrOf>) {
            // Taking an address in value position captures `pid` if the place is rooted at `pid`.
            if (node.target != nullptr && is_place_rooted_at(*node.target, pid_))
              return true;
            return node.target != nullptr && in_place(*node.target);
          } else if constexpr (std::is_same_v<T, HirSlice>) {
            // Slicing an array inside `*pid` yields a pointer into `*pid`.
            if (node.target != nullptr && is_place_rooted_at(*node.target, pid_))
              return true;
            return in_value(node.target.get()) || in_value(node.start.get()) ||
                   in_value(node.end.get());
          } else if constexpr (std::is_same_v<T, HirCall>) {
            if (in_value(node.callee_expr.get()) || in_value(node.region_override.get()))
              return true;
            const HirFunction* callee = nullptr;
            const bool can_trust_callee = !node.is_coro_spawn && node.callee_expr == nullptr &&
                                          !node.callee_name.empty() &&
                                          node.callee_name != kInterfaceCall &&
                                          !node.callee_name.starts_with("$slang_");
            if (can_trust_callee) {
              if (const auto it = fn_by_name_.find(node.callee_name); it != fn_by_name_.end())
                callee = it->second;
            }
            for (std::size_t i = 0; i < node.args.size(); ++i) {
              if (node.args[i] != nullptr &&
                  in_call_arg(*node.args[i], callee, i, can_trust_callee))
                return true;
            }
            return false;
          } else if constexpr (std::is_same_v<T, HirTry>) {
            return in_value(node.target.get());
          } else if constexpr (std::is_same_v<T, HirStructLit>) {
            for (const auto& f : node.fields) {
              if (in_value(f.get()))
                return true;
            }
            return false;
          } else if constexpr (std::is_same_v<T, HirEnumLit>) {
            for (const auto& p : node.payload) {
              if (in_value(p.get()))
                return true;
            }
            return false;
          } else if constexpr (std::is_same_v<T, HirArrayLit> || std::is_same_v<T, HirTupleLit>) {
            for (const auto& el : node.elements) {
              if (in_value(el.get()))
                return true;
            }
            return false;
          } else if constexpr (std::is_same_v<T, HirFormatExpr>) {
            for (const auto& part : node.parts) {
              if (part.is_expr && in_value(part.expr.get()))
                return true;
            }
            return false;
          } else if constexpr (std::is_same_v<T, HirClosure>) {
            for (const auto& cap : node.captures) {
              if (in_value(cap.get()))
                return true;
            }
            return false;
          } else if constexpr (std::is_same_v<T, HirIf>) {
            for (const auto& br : node.branches) {
              if (in_value(br.condition.get()) || in_block(br.body.get()))
                return true;
            }
            return in_block(node.else_block.get());
          } else if constexpr (std::is_same_v<T, HirMatch>) {
            const bool binds_place = std::ranges::any_of(node.arms, [&](const HirMatchArm& arm) {
              if (arm.by_interface != kInvalidTypeId)
                return true;
              return std::ranges::any_of(arm.bound_locals, [&](LocalId lid) {
                return lid < fn_.locals.size() &&
                       (fn_.locals[lid].names_place || fn_.locals[lid].is_shared_part);
              });
            });
            if (binds_place && node.scrutinee != nullptr &&
                is_place_rooted_at(*node.scrutinee, pid_)) {
              return true;
            }
            if (in_value(node.scrutinee.get()))
              return true;
            for (const auto& arm : node.arms) {
              if (in_value(arm.literal.get()) || in_block(arm.body.get()))
                return true;
            }
            return false;
          } else if constexpr (std::is_same_v<T, HirSelect>) {
            for (const auto& arm : node.arms) {
              if (in_value(arm.chan.get()) || in_value(arm.send_val.get()) ||
                  in_block(arm.body.get()))
                return true;
            }
            return false;
          } else if constexpr (std::is_same_v<T, HirBoxAny> ||
                               std::is_same_v<T, HirInterfaceValue> ||
                               std::is_same_v<T, HirUnionWrap>) {
            return in_value(node.value.get());
          } else if constexpr (std::is_same_v<T, HirBlockExpr>) {
            return in_block(node.body.get());
          } else if constexpr (std::is_same_v<T, HirRegionExpr>) {
            return in_value(node.cap.get()) || in_value(node.from.get()) ||
                   in_block(node.body.get());
          }
        },
        expr->kind);
  }

  const TypeTable& types_;
  const std::unordered_map<std::string_view, const HirFunction*>& fn_by_name_;
  const HirFunction& fn_;
  LocalId pid_ = kInvalidLocalId;
};

} // namespace

void analyze_param_captures(HirModule& mod) {
  std::unordered_map<std::string_view, const HirFunction*> fn_by_name;
  fn_by_name.reserve(mod.functions.size());

  // Start optimistically for concrete non-extern, non-suspending functions; cached foreign
  // functions keep the mask loaded from their `.slmod` summary.
  for (HirFunction& fn : mod.functions) {
    fn_by_name.emplace(fn.name, &fn);
    if (fn.is_cached_foreign)
      continue;
    fn.no_capture_params = 0;
    if (fn.is_extern || fn.is_suspending || !fn.intrinsic_name.empty() || fn.body == nullptr)
      continue;
    const std::size_t limit = std::min(fn.params.size(), kTrackedParamLimit);
    for (std::size_t i = 0; i < limit; ++i) {
      if (fn.is_closure_lifted && i == 0)
        continue;
      if (is_thin_pointer(mod.types, fn.locals[fn.params[i]].type))
        fn.no_capture_params |= param_bit(i);
    }
  }

  // Greatest fixed point: clear any parameter bit whose body may capture that parameter.
  bool changed = true;
  while (changed) {
    changed = false;
    for (HirFunction& fn : mod.functions) {
      if (fn.is_cached_foreign || fn.no_capture_params == 0 || fn.body == nullptr)
        continue;
      const std::size_t limit = std::min(fn.params.size(), kTrackedParamLimit);
      for (std::size_t i = 0; i < limit; ++i) {
        const std::uint64_t bit = param_bit(i);
        if ((fn.no_capture_params & bit) == 0)
          continue;
        if (CaptureChecker(mod.types, fn_by_name, fn, fn.params[i]).in_block(fn.body.get())) {
          fn.no_capture_params &= ~bit;
          changed = true;
        }
      }
    }
  }
}

} // namespace slang::hir
