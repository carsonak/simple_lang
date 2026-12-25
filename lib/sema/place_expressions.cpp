/// @file
/// @brief Expressions that name a place in memory: indexing, slices, `*p` and `&x`.

#include "bounds.hpp"
#include "builtins.hpp"
#include "calls.hpp"
#include "constants.hpp"
#include "interface_values.hpp"
#include "literals.hpp"
#include "module_analyzer.hpp"
#include "operator_methods.hpp"
#include "patterns.hpp"
#include "place.hpp"

#include "slang/ast/expressions.hpp"
#include "slang/diag/codes.hpp"
#include "slang/hir/expressions.hpp"
#include "slang/support/format.hpp"

#include <memory>
#include <optional>
#include <utility>
#include <variant>
#include <vector>

namespace slang::sema {

using namespace slang::hir;

std::unique_ptr<HirExpr> ModuleAnalyzer::lower_index_expr(const ast::IndexExpr& e,
                                                          source::SourceSpan span) {
  OperatorMethods operators(*this);
  auto tgt = operators.lower_container(e.target, "op []");
  if (auto place = operators.lower_index(tgt, e.index, span))
    return place;
  // A text is indexed by its bytes.
  if (tgt->type == mod_.types.str_ty() || tgt->type == mod_.types.string_ty())
    tgt = Builtins(*this).view_string(std::move(tgt), true, e.target->span);
  auto idx = lower_expr(e.index, mod_.types.usize_ty());
  TypeId elem_ty = mod_.types.error_ty();
  const auto& tk = mod_.types.get(tgt->type).kind;
  if (const auto* sl = std::get_if<SliceType>(&tk))
    elem_ty = sl->elem;
  else if (const auto* ar = std::get_if<ArrayType>(&tk))
    elem_ty = ar->elem;
  else if (tgt->type != mod_.types.error_ty())
    report_once(
        Code::S0013,
        support::format("cannot index a value of type '{}'", mod_.types.to_string(tgt->type)),
        tgt->span);
  return std::make_unique<HirExpr>(HirExpr{
      .type = elem_ty,
      .span = span,
      .kind = HirIndex{.target = std::move(tgt), .index = std::move(idx)},
  });
}

std::unique_ptr<HirExpr> ModuleAnalyzer::lower_slice_expr(const ast::SliceExpr& e,
                                                          source::SourceSpan span) {
  OperatorMethods operators(*this);
  auto tgt = operators.lower_container(e.target, "op [..]");
  if (auto part = operators.lower_slice(tgt, e, span))
    return part;
  std::unique_ptr<HirExpr> start_hir;
  std::unique_ptr<HirExpr> end_hir;
  if (e.start != nullptr)
    start_hir = lower_expr(e.start, mod_.types.usize_ty());
  if (e.end != nullptr)
    end_hir = lower_expr(e.end, mod_.types.usize_ty());
  TypeId res_ty = mod_.types.error_ty();
  const auto& tk = mod_.types.get(tgt->type).kind;
  if (std::holds_alternative<StrType>(tk)) {
    res_ty = mod_.types.str_ty();
  } else if (const auto* slice = std::get_if<SliceType>(&tk)) {
    // Reached through a `*T`, a `[]mut` only allows reading.
    const bool is_shared = !find_read_only(mod_.types, *cur_fn_, tgt.get(), true).writable();
    res_ty = is_shared ? mod_.types.intern_slice(slice->elem, false) : tgt->type;
  } else if (const auto* ar = std::get_if<ArrayType>(&tk)) {
    res_ty = mod_.types.intern_slice(ar->elem,
                                     find_read_only(mod_.types, *cur_fn_, tgt.get()).writable());
  } else if (tgt->type != mod_.types.error_ty()) {
    // An error in the target was reported already.
    diag_.report(
        Code::S0013,
        support::format("cannot slice value of type '{}'", mod_.types.to_string(tgt->type)), span);
  }
  return std::make_unique<HirExpr>(HirExpr{
      .type = res_ty,
      .span = span,
      .kind = HirSlice{.target = std::move(tgt),
                       .start = std::move(start_hir),
                       .end = std::move(end_hir)},
  });
}

std::unique_ptr<HirExpr> ModuleAnalyzer::lower_deref_expr(const ast::DerefExpr& e,
                                                          source::SourceSpan span) {
  auto tgt = lower_expr(e.target, kInvalidTypeId);
  if (auto place = OperatorMethods(*this).lower_deref(tgt, span))
    return place;
  if (tgt->type != mod_.types.error_ty() &&
      !std::holds_alternative<PointerType>(mod_.types.get(tgt->type).kind)) {
    diag_.report(Code::S0013,
                 support::format("cannot dereference non-pointer type '{}'",
                                 mod_.types.to_string(tgt->type)),
                 span);
    return error_expr(span);
  }
  auto place = deref(std::move(tgt));
  place->span = span;
  return place;
}

std::unique_ptr<HirExpr> ModuleAnalyzer::deref(std::unique_ptr<HirExpr> tgt) {
  const auto span = tgt->span;
  TypeId elem_ty = mod_.types.error_ty();
  bool check_gen = false;
  if (const auto* pt = std::get_if<PointerType>(&mod_.types.get(tgt->type).kind)) {
    elem_ty = pt->pointee;
    if (pt->is_region_fat) {
      // Static dominance elision: elide check iff pointer originates from an active enclosing
      // region dominating this dereference.
      check_gen = true;
      if (const auto* lref = std::get_if<HirLocalRef>(&tgt->kind)) {
        const auto& loc = local_states_[lref->local_id];
        if (loc.origin_region_depth.has_value() && *loc.origin_region_depth <= cur_region_depth_) {
          check_gen = false;
        }
      }
    }
  }
  return std::make_unique<HirExpr>(HirExpr{
      .type = elem_ty,
      .span = span,
      .kind = HirDeref{.target = std::move(tgt), .check_gen_required = check_gen},
  });
}

std::unique_ptr<HirExpr> ModuleAnalyzer::lower_addr_of_expr(const ast::AddrOfExpr& e,
                                                            source::SourceSpan span) {
  const bool tracked = std::exchange(track_address_, false);
  auto tgt = lower_expr(e.target, kInvalidTypeId);
  if (InterfaceValues values(*this); values.is_interface(tgt->type)) {
    const TypeId pointer = mod_.types.intern_pointer(tgt->type, e.is_mut);
    return values.lend(std::move(tgt), pointer, e.is_mut);
  }
  if (e.is_mut)
    OperatorMethods(*this).make_writable(*tgt);
  require_address(*tgt);
  const TypeId pty = mod_.types.intern_pointer(tgt->type, e.is_mut, tracked);
  return std::make_unique<HirExpr>(HirExpr{
      .type = pty,
      .span = span,
      .kind = HirAddrOf{.target = std::move(tgt), .is_mut = e.is_mut},
  });
}

} // namespace slang::sema
