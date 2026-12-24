/// @file
/// @brief Loops over types that hand out their elements themselves.

#include "loop_items.hpp"

#include "generics.hpp"
#include "place.hpp"
#include "syntax_queries.hpp"

#include "slang/ast/expressions.hpp"
#include "slang/ast/operators.hpp"
#include "slang/ast/statements.hpp"
#include "slang/ast/types.hpp"
#include "slang/hir/drop_info.hpp"
#include "slang/hir/expressions.hpp"
#include "slang/hir/statements.hpp"
#include "slang/support/format.hpp"

#include <algorithm>
#include <iterator>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace slang::sema {

using namespace slang::hir;

std::unique_ptr<HirExpr> LoopItems::take_array(std::unique_ptr<HirExpr> array, TypeId elem) {
  auto& types = sema_.mod_.types;
  const auto span = array->span;
  const TypeId items = Generics(sema_).instantiate_generic_struct(
      "std.core.Items", sema_.struct_decls_.at("std.core.Items"), std::vector{elem}, span);
  const auto* length = std::get_if<ArrayType>(&types.get(array->type).kind);
  auto count = std::make_unique<HirExpr>(
      HirExpr{.type = types.usize_ty(),
              .span = span,
              .kind = HirIntLit{.value = BigInt(static_cast<std::int64_t>(length->length))}});

  const auto source = hidden("loop source", array->type, span);
  sema_.cur_fn_->locals[std::get<HirLocalRef>(source->kind).local_id].gives_parts = true;
  before_.push_back(first_value(*source, std::move(array)));
  auto lent = operators_.lend(again(*source), false);
  std::vector<std::unique_ptr<HirExpr>> args;
  args.push_back(std::make_unique<HirExpr>(HirExpr{
      .type = types.raw_ptr_ty(), .span = span, .kind = HirCast{.operand = std::move(lent)}}));
  args.push_back(std::move(count));
  return operators_.call(operators_.find(items, "over").name, std::move(args), span);
}

bool LoopItems::find_iterator(std::unique_ptr<HirExpr>& value, bool is_given, bool has_index) {
  auto& types = sema_.mod_.types;
  if (is_given) {
    const auto* array = std::get_if<ArrayType>(&types.get(value->type).kind);
    if (array != nullptr && type_needs_drop(sema_.mod_, array->elem)) {
      value = take_array(std::move(value), array->elem);
      return true;
    }
    if (const auto iter = operators_.find(value->type, "op iter_move"); !iter.name.empty()) {
      const auto span = value->span;
      std::vector<std::unique_ptr<HirExpr>> args;
      args.push_back(std::move(value));
      value = operators_.call(iter.name, std::move(args), span);
      return operators_.item_of(value->type, true) != kInvalidTypeId;
    }
  }
  // At most a pointer to a guard: no value leads on for ever.
  for (int step = 0; step < 4; ++step) {
    const auto span = value->span;
    const auto& kind = types.get(value->type).kind;
    if (std::holds_alternative<PointerType>(kind)) {
      value = sema_.deref(std::move(value));
      continue;
    }
    if (value->type == types.str_ty() || value->type == types.string_ty()) {
      // A text gives its characters, and where each one starts.
      std::vector<std::unique_ptr<HirExpr>> args;
      args.push_back(sema_.lend_string(std::move(value)));
      value = operators_.call(has_index ? "std.core.CharPlaces.over" : "std.core.Chars.over",
                              std::move(args), span);
      return true;
    }
    if (const auto iter = operators_.find(value->type, "op iter"); !iter.name.empty()) {
      std::vector<std::unique_ptr<HirExpr>> args;
      args.push_back(operators_.lend(std::move(value), false));
      value = operators_.call(iter.name, std::move(args), span);
      return operators_.item_of(value->type, true) != kInvalidTypeId;
    }
    if (auto slice = operators_.lower_slice(value, ast::SliceExpr{}, span)) {
      value = std::move(slice);
      allow_changes_through(*value);
      return false;
    }
    if (operators_.item_of(value->type, false) != kInvalidTypeId)
      return true;
    auto inside = operators_.lower_deref(value, span);
    if (inside == nullptr)
      return false;
    value = std::move(inside);
  }
  return false;
}

void LoopItems::allow_changes_through(HirExpr& items) {
  const auto* slice = std::get_if<SliceType>(&sema_.mod_.types.get(items.type).kind);
  const auto* call = std::get_if<HirCall>(&items.kind);
  if (slice == nullptr || call == nullptr || !type_holds_mut(sema_.mod_, slice->elem))
    return;
  const auto* lent = std::get_if<HirAddrOf>(&call->args[0]->kind);
  if (lent == nullptr || !find_read_only(sema_.mod_.types, *sema_.cur_fn_, lent->target.get())
                              .writable())
    return;
  // Behind an operator, such as that of an `Rc`, there may be no way to change anything.
  const HirExpr* root = lent->target.get();
  while (root != nullptr && !std::holds_alternative<HirLocalRef>(root->kind)) {
    if (const auto* field = std::get_if<HirField>(&root->kind))
      root = field->target.get();
    else if (const auto* index = std::get_if<HirIndex>(&root->kind))
      root = index->target.get();
    else if (const auto* deref = std::get_if<HirDeref>(&root->kind))
      root = deref->target.get();
    else
      return;
  }
  operators_.make_writable(items);
}

std::unique_ptr<HirExpr> LoopItems::hidden(std::string_view name, TypeId type,
                                           source::SourceSpan span) {
  const LocalId id =
      sema_.declare_local(name, type, false, false, span, std::nullopt, std::nullopt, std::nullopt);
  return std::make_unique<HirExpr>(HirExpr{
      .type = type, .span = span, .kind = HirLocalRef{.local_id = id, .name = std::string(name)}});
}

std::unique_ptr<HirExpr> LoopItems::again(const HirExpr& variable) {
  return std::make_unique<HirExpr>(HirExpr{
      .type = variable.type, .span = variable.span, .kind = std::get<HirLocalRef>(variable.kind)});
}

std::unique_ptr<HirStmt> LoopItems::first_value(const HirExpr& variable,
                                                std::unique_ptr<HirExpr> value) {
  return std::make_unique<HirStmt>(
      HirStmt{.span = variable.span,
              .kind = HirLocalInit{.local_id = std::get<HirLocalRef>(variable.kind).local_id,
                                   .init = std::move(value)}});
}

std::unique_ptr<HirExpr> LoopItems::ask_found(std::string_view method, bool is_mut) {
  std::vector<std::unique_ptr<HirExpr>> args;
  args.push_back(operators_.lend(again(*found_), is_mut));
  return operators_.call(operators_.find(found_->type, method).name, std::move(args), found_->span);
}

void LoopItems::declare_item(std::string_view name, source::SourceSpan at,
                             std::unique_ptr<HirExpr> value) {
  const auto* pointer = std::get_if<PointerType>(&sema_.mod_.types.get(value->type).kind);
  const bool is_lent = pointer != nullptr && !pointer->is_mut;
  const LocalId id = sema_.declare_local(name, value->type, true, false, at, std::nullopt,
                                         std::nullopt, std::nullopt);
  sema_.local_states_[id].is_lent = is_lent;
  const auto span = value->span;
  first_.push_back(std::make_unique<HirStmt>(
      HirStmt{.span = span, .kind = HirLocalInit{.local_id = id, .init = std::move(value)}}));
}

void LoopItems::declare_names(TypeId item, const ast::ForRange& names, source::SourceSpan span) {
  auto& types = sema_.mod_.types;
  auto taken = ask_found("unwrap_next", true);
  if (names.index_var.empty()) {
    declare_item(names.item_var, names.item_span, std::move(taken));
    return;
  }
  const auto* pair = std::get_if<TupleType>(&types.get(item).kind);
  if (pair == nullptr || pair->elems.size() != 2) {
    const TypeId usize = types.usize_ty();
    const auto number = [&](int value) {
      return std::make_unique<HirExpr>(
          HirExpr{.type = usize, .span = span, .kind = HirIntLit{.value = BigInt(value)}});
    };
    const auto count = hidden("loop count", usize, span);
    before_.push_back(first_value(*count, number(0)));
    declare_item(names.index_var, names.index_span, again(*count));
    first_.push_back(std::make_unique<HirStmt>(
        HirStmt{.span = span,
                .kind = HirAssign{
                    .op = ast::AssignOp::AddAssign, .target = again(*count), .value = number(1)}}));
    declare_item(names.item_var, names.item_span, std::move(taken));
    return;
  }
  const std::vector<TypeId> parts = pair->elems;
  const auto both = hidden("__tuple parts", item, span);
  sema_.cur_fn_->locals[std::get<HirLocalRef>(both->kind).local_id].gives_parts = true;
  first_.push_back(first_value(*both, std::move(taken)));
  const auto part = [&](std::uint32_t index) {
    return std::make_unique<HirExpr>(HirExpr{.type = parts[index],
                                             .span = span,
                                             .kind = HirField{.target = again(*both),
                                                              .field_name = std::to_string(index),
                                                              .field_index = index,
                                                              .auto_deref = false}});
  };
  declare_item(names.index_var, names.index_span, part(0));
  declare_item(names.item_var, names.item_span, part(1));
}

bool LoopItems::open(std::unique_ptr<HirExpr>& iterable, const ast::ForRange& names, HirFor& loop,
                     source::SourceSpan span) {
  const auto* written = std::get_if<ast::UnaryExpr>(&names.iterable->kind);
  if (!find_iterator(iterable, written != nullptr && written->op == ast::UnaryOp::Move,
                     !names.index_var.empty()))
    return false;
  const TypeId owner = iterable->type;
  const TypeId item = operators_.item_of(owner, true);
  const std::string next = operators_.find(owner, "next").name;
  const TypeId found_type = sema_.fn_sigs_.at(next).ret_type;
  const auto where = iterable->span;

  found_ = hidden("loop item", found_type, where);
  before_.push_back(first_value(*found_, nullptr)); // Zero bytes are `None`.

  if (const auto* moved = std::get_if<HirLocalRef>(&iterable->kind);
      moved != nullptr && moved->is_move) {
    // The loop owns it, so the variable may have been a constant.
    auto owned = hidden("loop source", owner, where);
    before_.push_back(first_value(*owned, std::move(iterable)));
    iterable = std::move(owned);
  }
  auto lent = operators_.lend(std::move(iterable), true);
  const auto iterator = hidden("loop iterator", lent->type, where);
  loop.mode = HirFor::Mode::ThreeClause;
  loop.init = first_value(*iterator, std::move(lent));
  loop.init_lasts = true;

  std::vector<std::unique_ptr<HirExpr>> args;
  args.push_back(again(*iterator));
  auto step = std::make_unique<HirBlock>();
  step->span = where;
  step->stmts.push_back(std::make_unique<HirStmt>(
      HirStmt{.span = where,
              .kind = HirAssign{.op = ast::AssignOp::Assign,
                                .target = again(*found_),
                                .value = operators_.call(next, std::move(args), where)}}));
  step->stmts.push_back(std::make_unique<HirStmt>(
      HirStmt{.span = where, .kind = HirYield{.value = ask_found("is_some", false)}}));
  loop.condition = std::make_unique<HirExpr>(
      HirExpr{.type = sema_.mod_.types.bool_ty(),
              .span = where,
              .kind = HirBlockExpr{.label = {}, .body = std::move(step)}});
  declare_names(item, names, span);
  return true;
}

std::unique_ptr<HirStmt> LoopItems::close(HirFor loop, source::SourceSpan span) {
  auto& body = loop.body->stmts;
  body.insert(body.begin(), std::make_move_iterator(first_.begin()),
              std::make_move_iterator(first_.end()));
  HirBlock all;
  all.span = span;
  all.stmts = std::move(before_);
  all.stmts.push_back(std::make_unique<HirStmt>(HirStmt{.span = span, .kind = std::move(loop)}));
  return std::make_unique<HirStmt>(HirStmt{.span = span, .kind = std::move(all)});
}

} // namespace slang::sema
