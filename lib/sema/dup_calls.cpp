/// @file
/// @brief Calls of `dup`, and the functions that copy a value part by part.

#include "bounds.hpp"
#include "calls.hpp"
#include "module_analyzer.hpp"
#include "syntax_queries.hpp"

#include "slang/ast/expressions.hpp"
#include "slang/bigint/bigint.hpp"
#include "slang/diag/codes.hpp"
#include "slang/hir/drop_info.hpp"
#include "slang/hir/expressions.hpp"
#include "slang/hir/items.hpp"
#include "slang/hir/statements.hpp"
#include "slang/support/format.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace slang::sema {

using namespace slang::hir;
using diag::Code;

namespace {

/// @brief Writes the body of a `dup` that copies every part of its `self`.
///
/// While one exists, the function it writes is the current one of the analysis.
class DerivedDup {
public:
  /// @brief Starts the function.
  /// @param analyzer The analysis; outlives this object.
  /// @param fn Has its name, result and `self` already; receives the rest.
  /// @param span Where the copy was asked for.
  DerivedDup(ModuleAnalyzer& analyzer, HirFunction& fn, source::SourceSpan span)
      : a_(analyzer), fn_(fn), span_(span), outer_fn_(analyzer.cur_fn_) {
    a_.cur_fn_ = &fn_;
  }

  ~DerivedDup() {
    a_.cur_fn_ = outer_fn_;
  }

  DerivedDup(const DerivedDup&) = delete;
  DerivedDup& operator=(const DerivedDup&) = delete;

  /// @brief Writes the body for the type that the function returns.
  void write_body() {
    fn_.body = std::make_unique<HirBlock>();
    fn_.body->span = span_;
    const auto& kind = a_.mod_.types.get(fn_.ret_type).kind;
    if (const auto* of_struct = std::get_if<StructType>(&kind)) {
      fn_.body->stmts.push_back(return_value(copy_struct(*of_struct)));
    } else if (const auto* of_tuple = std::get_if<TupleType>(&kind)) {
      fn_.body->stmts.push_back(return_value(copy_tuple(*of_tuple)));
    } else if (const auto* of_array = std::get_if<ArrayType>(&kind)) {
      fn_.body->stmts.push_back(return_value(copy_array(*of_array)));
    } else if (const auto* of_enum = std::get_if<EnumType>(&kind)) {
      write_match(arms_of_enum(*of_enum));
    } else if (const auto* of_union = std::get_if<UnionType>(&kind)) {
      write_match(arms_of_union(*of_union));
    }
  }

private:
  /// @brief Makes an expression at the place where the copy was asked for.
  /// @param type Its type.
  /// @param kind What it does.
  /// @return The expression.
  template <typename Kind>
  [[nodiscard]] std::unique_ptr<HirExpr> make(TypeId type, Kind kind) const {
    return std::make_unique<HirExpr>(HirExpr{.type = type, .span = span_, .kind = std::move(kind)});
  }

  /// @brief Makes the statement that returns a value.
  /// @param value The value.
  /// @return The statement.
  [[nodiscard]] std::unique_ptr<HirStmt> return_value(std::unique_ptr<HirExpr> value) const {
    return std::make_unique<HirStmt>(HirStmt{
        .span = span_,
        .kind = HirReturn{.value = std::move(value)},
    });
  }

  /// @brief Reads what `self` points to.
  /// @return The value to copy, still in its place.
  [[nodiscard]] std::unique_ptr<HirExpr> original() const {
    return make(
        fn_.ret_type,
        HirDeref{.target = make(fn_.locals.front().type,
                                HirLocalRef{.local_id = 0, .name = "self", .is_move = false})});
  }

  /// @brief Copies one part of the original.
  /// @param place Where the part is.
  /// @param type Its type.
  /// @return The copy.
  std::unique_ptr<HirExpr> copy(std::unique_ptr<HirExpr> place, TypeId type) {
    if (!handle_clone_fn(a_.mod_.types, type).empty()) {
      HirCall clone;
      clone.callee_name = "__slang_clone";
      clone.args.push_back(std::move(place));
      return make(type, std::move(clone));
    }
    if (Bounds(a_).is_copy_type(type))
      return place;
    std::string callee = written_dup(type);
    if (callee.empty())
      callee = Calls(a_).ensure_derived_dup(type, span_);
    auto address = make(a_.mod_.types.intern_pointer(type, false),
                        HirAddrOf{.target = std::move(place), .is_mut = false});
    return Calls(a_).build_direct_call(callee, std::move(address), CallSite{.span = span_});
  }

  /// @brief Finds the `dup` that a struct or enum has in the source.
  /// @param type Any type.
  /// @return Canonical name of the method, or nothing.
  [[nodiscard]] std::string written_dup(TypeId type) const {
    const auto& kind = a_.mod_.types.get(type).kind;
    std::string name;
    if (const auto* of_struct = std::get_if<StructType>(&kind))
      name = a_.mod_.structs[of_struct->struct_id].name + ".dup";
    else if (const auto* of_enum = std::get_if<EnumType>(&kind))
      name = a_.mod_.enums[of_enum->enum_id].name + ".dup";
    return a_.fn_sigs_.contains(name) ? name : std::string();
  }

  /// @brief Copies a field of a struct or an element of a tuple.
  /// @param index Its number.
  /// @param name Its name.
  /// @param type Its type.
  /// @return The copy.
  std::unique_ptr<HirExpr> copy_field(std::uint32_t index, std::string name, TypeId type) {
    return copy(make(type, HirField{.target = original(),
                                    .field_name = std::move(name),
                                    .field_index = index,
                                    .auto_deref = false}),
                type);
  }

  /// @brief Copies a struct field by field.
  /// @param type The type of the original.
  /// @return The copy.
  std::unique_ptr<HirExpr> copy_struct(const StructType& type) {
    HirStructLit literal{.struct_id = type.struct_id, .fields = {}, .order = {}};
    // By index: copying a field may declare more structs
    const auto& structs = a_.mod_.structs;
    for (std::uint32_t i = 0; i < structs[type.struct_id].fields.size(); ++i) {
      const auto& field = structs[type.struct_id].fields[i];
      literal.fields.push_back(copy_field(i, field.name, field.type));
    }
    return make(fn_.ret_type, std::move(literal));
  }

  /// @brief Copies a tuple element by element.
  /// @param type The type of the original.
  /// @return The copy.
  std::unique_ptr<HirExpr> copy_tuple(const TupleType& type) {
    HirTupleLit literal;
    for (std::uint32_t i = 0; i < type.elems.size(); ++i)
      literal.elements.push_back(copy_field(i, std::to_string(i), type.elems[i]));
    return make(fn_.ret_type, std::move(literal));
  }

  /// @brief Copies an array element by element.
  /// @param type The type of the original.
  /// @return The copy.
  std::unique_ptr<HirExpr> copy_array(const ArrayType& type) {
    HirArrayLit literal;
    for (std::uint64_t i = 0; i < type.length; ++i) {
      auto index = make(a_.mod_.types.usize_ty(),
                        HirIntLit{.value = bigint::BigInt(static_cast<std::int64_t>(i))});
      auto element = make(type.elem, HirIndex{.target = original(), .index = std::move(index)});
      literal.elements.push_back(copy(std::move(element), type.elem));
    }
    return make(fn_.ret_type, std::move(literal));
  }

  /// @brief Declares a variable that an arm binds.
  /// @param arm The arm.
  /// @param name Name of the variable, which no program can write.
  /// @param type Its type.
  /// @return An expression that reads it.
  std::unique_ptr<HirExpr> bind(HirMatchArm& arm, const std::string& name, TypeId type) {
    const auto id = static_cast<LocalId>(fn_.locals.size());
    fn_.locals.push_back(
        HirLocal{.id = id, .name = name, .type = type, .is_const = true, .span = span_});
    arm.bound_locals.push_back(id);
    return make(type, HirLocalRef{.local_id = id, .name = name, .is_move = false});
  }

  /// @brief Ends an arm with the copy that it returns.
  /// @param arm The arm.
  /// @param value The copy.
  void finish_arm(HirMatchArm& arm, std::unique_ptr<HirExpr> value) const {
    arm.pattern_span = span_;
    arm.body = std::make_unique<HirBlock>();
    arm.body->span = span_;
    arm.body->stmts.push_back(return_value(std::move(value)));
  }

  /// @brief Makes one arm for each variant, which copies what it holds.
  /// @param type The type of the original.
  /// @return The arms.
  std::vector<HirMatchArm> arms_of_enum(const EnumType& type) {
    std::vector<HirMatchArm> arms;
    // By index: copying a payload may declare more enums
    const auto& enums = a_.mod_.enums;
    for (std::size_t v = 0; v < enums[type.enum_id].variants.size(); ++v) {
      const std::vector<TypeId> payload = enums[type.enum_id].variants[v].payload;
      HirMatchArm arm;
      arm.tag_value = static_cast<std::int64_t>(enums[type.enum_id].variants[v].tag);
      HirEnumLit literal{
          .enum_id = type.enum_id, .variant_index = static_cast<std::uint32_t>(v), .payload = {}};
      for (std::size_t p = 0; p < payload.size(); ++p) {
        auto part = bind(arm, support::format("$p{}", p), payload[p]);
        arm.bound_payload_indices.push_back(static_cast<std::uint32_t>(p));
        literal.payload.push_back(copy(std::move(part), payload[p]));
      }
      finish_arm(arm, make(fn_.ret_type, std::move(literal)));
      arms.push_back(std::move(arm));
    }
    return arms;
  }

  /// @brief Makes one arm for each member, which copies it.
  /// @param type The type of the original.
  /// @return The arms.
  std::vector<HirMatchArm> arms_of_union(const UnionType& type) {
    std::vector<HirMatchArm> arms;
    for (std::size_t m = 0; m < type.members.size(); ++m) {
      const TypeId member = type.members[m];
      HirMatchArm arm;
      arm.is_type_match = true;
      arm.match_type = member;
      arm.tag_value = static_cast<std::int64_t>(m);
      auto copied = copy(bind(arm, "$u", member), member);
      finish_arm(arm, a_.wrap_implicit_conversion(std::move(copied), fn_.ret_type));
      arms.push_back(std::move(arm));
    }
    return arms;
  }

  /// @brief Writes a `match` over the original as the whole body.
  /// @param arms Its arms, each of which returns.
  void write_match(std::vector<HirMatchArm> arms) {
    HirMatch match;
    match.scrutinee = original();
    match.arms = std::move(arms);
    fn_.body->stmts.push_back(std::make_unique<HirStmt>(HirStmt{
        .span = span_,
        .kind = HirExprStmt{.expr = make(a_.mod_.types.void_ty(), std::move(match))},
    }));
  }

  ModuleAnalyzer& a_;
  HirFunction& fn_;
  source::SourceSpan span_;
  HirFunction* outer_fn_; ///< The current function before and after.
};

} // namespace

std::string Calls::ensure_derived_dup(TypeId type, source::SourceSpan span) {
  const TypeTable& types = a_.mod_.types;
  const auto& kind = types.get(type).kind;
  std::string owner;
  if (const auto* of_struct = std::get_if<StructType>(&kind))
    owner = a_.mod_.structs[of_struct->struct_id].name;
  else if (const auto* of_enum = std::get_if<EnumType>(&kind))
    owner = a_.mod_.enums[of_enum->enum_id].name;
  const std::string name = owner.empty() ? support::format("__slang_dup${}", types.to_string(type))
                                         : support::format("{}.dup$derived", owner);
  if (a_.fn_sigs_.contains(name))
    return name;

  const TypeId self_type = a_.mod_.types.intern_pointer(type, false);
  FnSig sig;
  sig.name = name;
  sig.owner_struct = owner;
  sig.module_prefix = owner.empty() ? a_.cur_module_prefix_ : module_prefix_of(owner);
  sig.param_types = {self_type};
  sig.lent_params = {false};
  sig.ret_type = type;

  HirFunction fn;
  fn.name = name;
  fn.module = sig.module_prefix;
  fn.is_instance = true;
  fn.ret_type = type;
  fn.span = span;
  fn.params = {0};
  fn.locals.push_back(HirLocal{
      .id = 0,
      .name = "self",
      .type = self_type,
      .is_const = true,
      .is_param = true,
      .span = span,
  });

  // Known before its body is written: a type may contain itself
  a_.fn_sigs_[name] = std::move(sig);
  DerivedDup(a_, fn, span).write_body();
  a_.mod_.functions.push_back(std::move(fn));
  return name;
}

std::unique_ptr<HirExpr> Calls::lower_dup_call(std::unique_ptr<HirExpr> recv, TypeId recv_ty,
                                               CallSite site) {
  if (!site.args.empty()) {
    a_.report_once(Code::S0016,
                   support::format("'dup' expects 0 argument(s), got {}", site.args.size()),
                   site.span);
    for (const ast::Expr* arg : site.args)
      a_.lower_expr(arg, kInvalidTypeId);
    return a_.error_expr(site.span);
  }
  if (!site.generic_args.empty()) {
    a_.report_once(Code::S0009, "'dup' takes no generic arguments", site.span);
    return a_.error_expr(site.span);
  }

  const TypeTable& types = a_.mod_.types;
  if (recv_ty == types.error_ty())
    return a_.error_expr(site.span);

  if (const auto it = a_.interface_name_to_type_.find("std.core.Dup");
      it != a_.interface_name_to_type_.end()) {
    const Bound dup_bound{.kind = Bound::Interface, .iface = it->second};
    const auto problems = Bounds(a_).dup_problems(recv_ty, dup_bound);
    if (!problems.empty()) {
      std::string detail;
      for (const std::string& p : problems)
        detail += (detail.empty() ? "" : "; ") + p;
      a_.report_once(Code::S0030,
                     support::format("'{}' has no method 'dup'", types.to_string(recv_ty)),
                     site.span, std::move(detail));
      return a_.error_expr(site.span);
    }
  }

  if (!handle_clone_fn(types, recv_ty).empty()) {
    if (std::holds_alternative<PointerType>(types.get(recv->type).kind))
      recv = a_.deref(std::move(recv));
    HirCall hc;
    hc.callee_name = "__slang_clone";
    hc.args.push_back(std::move(recv));
    return std::make_unique<HirExpr>(HirExpr{
        .type = recv_ty,
        .span = site.span,
        .kind = std::move(hc),
    });
  }

  if (Bounds(a_).is_copy_type(recv_ty)) {
    if (std::holds_alternative<PointerType>(types.get(recv->type).kind))
      return a_.deref(std::move(recv));
    return recv;
  }

  const std::string derived = ensure_derived_dup(recv_ty, site.span);
  return build_direct_call(derived, std::move(recv), std::move(site));
}

} // namespace slang::sema
