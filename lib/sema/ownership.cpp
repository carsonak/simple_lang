/// @file
/// @brief Implementation of the ownership pass (`check_ownership`).

#include "ownership.hpp"

#include "place.hpp"

#include "slang/ast/operators.hpp"
#include "slang/diag/codes.hpp"
#include "slang/hir/drop_info.hpp"
#include "slang/hir/expressions.hpp"
#include "slang/hir/module.hpp"
#include "slang/support/format.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <set>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <variant>
#include <vector>

namespace slang::sema {

using diag::Code;

namespace {

/// @brief Suggests the bound that lets generic code copy a value.
/// @param types Table with the type in it.
/// @param type Type of the value.
/// @param before Text in front of the suggestion.
/// @return The suggestion, or empty when @p type is no type parameter.
std::string copy_hint(const hir::TypeTable& types, hir::TypeId type, std::string_view before = "") {
  if (!std::holds_alternative<hir::TypeParamType>(types.get(type).kind))
    return {};
  const std::string name = types.to_string(type);
  return support::format("{}write '{}: Copy' if only types that can be copied are meant", before,
                         name);
}

using namespace slang::hir;

/// @brief What the surrounding code does with an expression's value.
enum class Use {
  Borrow,  ///< Only looked at; a fresh value is destroyed afterwards.
  Consume, ///< Ownership is taken; locals need an explicit `move`.
  Exit,    ///< Ownership leaves the scope; locals move implicitly.
};

/// @brief Set of bindings that may have been moved at a program point.
struct Flow {
  std::vector<bool> moved; ///< Indexed by LocalId; empty when no path ever got here.
  bool reachable = false;  ///< `false` when no path gets here.

  /// @brief Notes whether a variable was moved. Without a path there is nothing to note.
  /// @param id The variable.
  /// @param is_moved `false` when it gets a value.
  void set_moved(LocalId id, bool is_moved) {
    if (id < moved.size())
      moved[id] = is_moved;
  }

  /// @brief Joins the state of another path into this one.
  /// @param other State at the end of the other path.
  void merge(const Flow& other) {
    if (!other.reachable)
      return;
    if (!reachable) {
      *this = other;
      return;
    }
    for (std::size_t i = 0; i < moved.size(); ++i)
      moved[i] = moved[i] || other.moved[i];
  }
};

/// @brief Enclosing construct that `yield`, `break`, or `continue` may target.
struct Frame {
  std::string label;
  bool is_loop = false;
  bool has_finally = false;
  Flow exits;     ///< Joined states of `yield`/`break` paths.
  Flow continues; ///< Joined states of `continue` paths.
  Flow aborts;    ///< Joined states of paths leaving through `finally`.
};

/// @brief Checks and annotates the functions of one module.
class OwnershipPass {
public:
  OwnershipPass(HirModule& mod, diag::DiagnosticEngine& diag);

  void run();

private:
  void visit_function(HirFunction& fn);

  /// @brief Reports a path that reaches the end of a block whose value is used.
  ///
  /// Called where control falls out of the block, before its `yield` paths are joined.
  /// @param expr Construct that should produce a value.
  void check_yields(const HirExpr& expr);

  /// @brief Records whether a binding owns the value it is initialized with.
  /// @param id Local being bound.
  /// @param owned `false` when the value stays owned by the place it came from.
  /// @note Clonable values are duplicated by codegen, so they are always owned.
  void bind_local(LocalId id, bool owned);

  [[nodiscard]] bool is_clonable(TypeId type) const;

  /// @brief Reports an error once, however often its code is revisited.
  ///
  /// Loops are walked twice, and generic bodies once per instantiation.
  void report(Code code, std::string message, source::SourceSpan span, std::string hint = {});

  // ------------------------------------------------------------------
  // Control flow
  // ------------------------------------------------------------------

  /// @brief Finds the construct targeted by a jump, like codegen does.
  /// @return Index into `frames_`, or `frames_.size()` when there is none.
  [[nodiscard]] std::size_t find_frame(std::string_view label, bool must_be_loop) const;

  /// @brief Records that the current path runs the `finally` blocks of all loops nested inside
  ///        frame @p target (exclusive).
  void leave_loops_above(std::size_t target);

  /// @brief Ends the current path with a jump out of @p label's construct.
  void jump(std::string_view label, bool must_be_loop, bool is_continue);

  /// @brief Opens a construct that nested `yield` statements may target.
  void push_frame(std::string_view label);

  /// @brief Closes the innermost construct, joining its `yield` paths.
  void pop_frame();

  // ------------------------------------------------------------------
  // Statements
  // ------------------------------------------------------------------

  void visit_block(HirBlock* blk);

  void visit_stmt(HirStmt& stmt);

  void visit_stmt_kind(HirLocalInit& s);

  void visit_stmt_kind(HirAssign& s);

  void visit_stmt_kind(HirChanSend& s);

  void visit_stmt_kind(HirReturn& s);

  void visit_stmt_kind(HirBreak& s) {
    jump(s.label, true, false);
  }

  void visit_stmt_kind(HirContinue& s) {
    jump(s.label, true, true);
  }

  void visit_stmt_kind(HirYield& s);

  void visit_stmt_kind(HirExprStmt& s);

  void visit_stmt_kind(HirBlock& s) {
    visit_block(&s);
  }

  void visit_stmt_kind(HirFor& f);

  // ------------------------------------------------------------------
  // Expressions
  // ------------------------------------------------------------------

  void visit(std::unique_ptr<HirExpr>& expr, Use use);

  void visit_all(std::vector<std::unique_ptr<HirExpr>>& exprs, Use use,
                 const std::vector<std::uint32_t>& order = {});

  /// @brief Use of a literal's operands: they leave the scope if it does.
  [[nodiscard]] static Use operand_use(Use use);

  /// @brief Replaces @p expr by a duplicate of the value it refers to.
  static void wrap_clone(std::unique_ptr<HirExpr>& expr);

  /// @brief Leaves: literals and global references never own anything.
  template <typename T> void visit_kind(std::unique_ptr<HirExpr>&, T&, Use);

  void visit_kind(std::unique_ptr<HirExpr>& expr, HirLocalRef& ref, Use use);

  void visit_kind(std::unique_ptr<HirExpr>& expr, HirUnary& u, Use use);

  void visit_kind(std::unique_ptr<HirExpr>&, HirBinary& b, Use);

  void visit_kind(std::unique_ptr<HirExpr>& expr, HirCast& c, Use);

  void visit_kind(std::unique_ptr<HirExpr>&, HirCall& call, Use);

  void visit_kind(std::unique_ptr<HirExpr>& expr, HirIndex& e, Use use);

  void visit_kind(std::unique_ptr<HirExpr>& expr, HirField& e, Use use);

  void visit_kind(std::unique_ptr<HirExpr>& expr, HirDeref& e, Use use);

  void visit_kind(std::unique_ptr<HirExpr>&, HirSlice& e, Use);

  void visit_kind(std::unique_ptr<HirExpr>&, HirAddrOf& e, Use);

  void visit_kind(std::unique_ptr<HirExpr>&, HirTry& e, Use);

  void visit_kind(std::unique_ptr<HirExpr>&, HirStructLit& e, Use use);

  void visit_kind(std::unique_ptr<HirExpr>&, HirEnumLit& e, Use use);

  void visit_kind(std::unique_ptr<HirExpr>&, HirArrayLit& e, Use use);

  void visit_kind(std::unique_ptr<HirExpr>&, HirTupleLit& e, Use use);

  void visit_kind(std::unique_ptr<HirExpr>&, HirFormatExpr& e, Use);

  void visit_kind(std::unique_ptr<HirExpr>&, HirClosure& e, Use);

  void visit_kind(std::unique_ptr<HirExpr>& expr, HirIf& e, Use);

  void visit_kind(std::unique_ptr<HirExpr>& expr, HirMatch& e, Use);

  void visit_kind(std::unique_ptr<HirExpr>& expr, HirSelect& e, Use);

  void visit_kind(std::unique_ptr<HirExpr>& expr, HirBoxAny& e, Use);

  void visit_kind(std::unique_ptr<HirExpr>&, HirInterfaceValue& e, Use);

  void visit_kind(std::unique_ptr<HirExpr>&, HirUnionWrap& e, Use use);

  void visit_kind(std::unique_ptr<HirExpr>& expr, HirBlockExpr& e, Use);

  void visit_kind(std::unique_ptr<HirExpr>& expr, HirRegionExpr& e, Use);

  // ------------------------------------------------------------------
  // Rules
  // ------------------------------------------------------------------

  [[nodiscard]] bool is_tuple_temp(LocalId id) const;

  void check_not_moved(LocalId id, std::string_view name, source::SourceSpan span);

  /// @brief Applies the by-value rules to a field, element, or pointee.
  void visit_place_use(std::unique_ptr<HirExpr>& expr, Use use);

  /// @brief Reports a value with a `*mut` in it that is copied or moved out of a place which was
  /// reached through a `*T` or `[]T` (`S0005`): the copy would allow the changes that these forbid.
  /// @param place The variable, field, element, or pointee.
  void check_mut_stays(const HirExpr& place);

  /// @brief Reports that a value cannot leave the place where it is.
  /// @param place The field, element, or pointee.
  void report_place_move(const HirExpr& place);

  void report_borrowed_move(LocalId id, std::string_view name, source::SourceSpan span);

  HirModule& mod_;
  diag::DiagnosticEngine& diag_;
  std::unordered_map<std::string_view, const HirFunction*> functions_;
  std::set<std::tuple<Code, std::uint32_t, std::size_t, std::size_t, std::string>> reported_;
  HirFunction* fn_ = nullptr;
  const HirExpr* discarded_ = nullptr; ///< Last expression statement.
  Flow flow_;
  std::vector<Frame> frames_;
};

OwnershipPass::OwnershipPass(HirModule& mod, diag::DiagnosticEngine& diag)
    : mod_(mod), diag_(diag) {
  for (const auto& fn : mod_.functions)
    functions_.emplace(fn.name, &fn);
}

void OwnershipPass::run() {
  for (auto& fn : mod_.functions)
    visit_function(fn);
  mod_.owned_params.clear();
}

void OwnershipPass::visit_function(HirFunction& fn) {
  fn_ = &fn;
  mod_.owned_params = fn.owned_params;
  frames_.clear();
  for (auto& loc : fn.locals)
    loc.needs_drop = type_needs_drop(mod_, loc.type);
  // Captured values belong to the closure environment, not to the call.
  for (const LocalId id : fn.capture_unpack_locals)
    bind_local(id, false);
  flow_ = Flow{.moved = std::vector<bool>(fn.locals.size(), false), .reachable = true};
  visit_block(fn.body.get());
  if (fn.body != nullptr && flow_.reachable && fn.ret_type != mod_.types.void_ty() &&
      fn.ret_type != mod_.types.error_ty()) {
    report(Code::S0032,
           support::format("'{}' can end without returning a '{}'", written_name(fn, mod_.types),
                           mod_.types.to_string(fn.ret_type)),
           fn.span, "every path must end in 'return'");
  }
}

void OwnershipPass::check_yields(const HirExpr& expr) {
  if (flow_.reachable && &expr != discarded_ && expr.type != mod_.types.void_ty() &&
      expr.type != mod_.types.error_ty()) {
    report(Code::S0032,
           support::format("this can end without yielding a '{}'", mod_.types.to_string(expr.type)),
           expr.span,
           "every path must end in 'yield'; inside a nested 'match', "
           "'if', or block, name the target: 'yield :label value'");
  }
}

void OwnershipPass::bind_local(LocalId id, bool owned) {
  if (id >= fn_->locals.size())
    return;
  auto& loc = fn_->locals[id];
  loc.needs_drop = type_needs_drop(mod_, loc.type) && (owned || is_clonable(loc.type));
  flow_.set_moved(id, false);
}

bool OwnershipPass::is_clonable(TypeId type) const {
  return !handle_clone_fn(mod_.types, type).empty();
}

void OwnershipPass::report(Code code, std::string message, source::SourceSpan span,
                           std::string hint) {
  // A value of the wrong type is one mistake, not also a missing 'move'.
  const bool has_wrong_type =
      std::ranges::any_of(diag_.diagnostics(), [&](const diag::Diagnostic& d) {
        return d.code == Code::S0010 && d.span.start.file == span.start.file &&
               d.span.start.offset == span.start.offset && d.span.length == span.length;
      });
  if (has_wrong_type && (code == Code::S0023 || code == Code::S0024))
    return;
  if (reported_.emplace(code, span.start.file, span.start.offset, span.length, message).second) {
    diag_.report(code, std::move(message), span, std::move(hint));
  }
}

std::size_t OwnershipPass::find_frame(std::string_view label, bool must_be_loop) const {
  for (std::size_t i = frames_.size(); i > 0; --i) {
    const Frame& f = frames_[i - 1];
    if (label.empty() ? f.is_loop == must_be_loop : f.label == label)
      return i - 1;
  }
  return frames_.size();
}

void OwnershipPass::leave_loops_above(std::size_t target) {
  for (std::size_t i = target; i < frames_.size(); ++i) {
    if (frames_[i].has_finally)
      frames_[i].aborts.merge(flow_);
  }
}

void OwnershipPass::jump(std::string_view label, bool must_be_loop, bool is_continue) {
  const std::size_t target = find_frame(label, must_be_loop);
  if (target < frames_.size()) {
    leave_loops_above(target + 1);
    (is_continue ? frames_[target].continues : frames_[target].exits).merge(flow_);
  }
  flow_.reachable = false;
}

void OwnershipPass::push_frame(std::string_view label) {
  frames_.push_back(Frame{.label = std::string(label), .exits = {}, .continues = {}, .aborts = {}});
}

void OwnershipPass::pop_frame() {
  flow_.merge(frames_.back().exits);
  frames_.pop_back();
}

void OwnershipPass::visit_block(HirBlock* blk) {
  if (blk == nullptr)
    return;
  for (auto& stmt : blk->stmts) {
    if (stmt != nullptr)
      visit_stmt(*stmt);
  }
}

void OwnershipPass::visit_stmt(HirStmt& stmt) {
  std::visit([this](auto& s) { visit_stmt_kind(s); }, stmt.kind);
}

void OwnershipPass::visit_stmt_kind(HirLocalInit& s) {
  visit(s.init, Use::Consume);
  // The destructuring temporary hands its elements to the new bindings.
  bind_local(s.local_id, true);
  if (is_tuple_temp(s.local_id))
    fn_->locals[s.local_id].needs_drop = false;
}

void OwnershipPass::visit_stmt_kind(HirAssign& s) {
  const auto* lref = s.target != nullptr ? std::get_if<HirLocalRef>(&s.target->kind) : nullptr;
  if (s.op != ast::AssignOp::Assign) {
    visit(s.value, Use::Borrow);
    visit(s.target, Use::Borrow);
  } else if (lref != nullptr) {
    visit(s.value, Use::Consume);
    if (lref->local_id < flow_.moved.size())
      flow_.set_moved(lref->local_id, false);
  } else {
    visit(s.value, Use::Consume);
    visit(s.target, Use::Borrow);
  }
}

void OwnershipPass::visit_stmt_kind(HirChanSend& s) {
  visit(s.channel, Use::Borrow);
  visit(s.value, Use::Consume);
}

void OwnershipPass::visit_stmt_kind(HirReturn& s) {
  visit(s.value, Use::Exit);
  leave_loops_above(0);
  flow_.reachable = false;
}

void OwnershipPass::visit_stmt_kind(HirYield& s) {
  visit(s.value, Use::Exit);
  jump(s.label, false, false);
}

void OwnershipPass::visit_stmt_kind(HirExprStmt& s) {
  discarded_ = s.expr.get();
  visit(s.expr, Use::Borrow);
}

void OwnershipPass::visit_stmt_kind(HirFor& f) {
  if (f.init != nullptr)
    visit_stmt(*f.init);
  visit(f.iterable, Use::Borrow);
  visit(f.range_end, Use::Borrow);
  visit(f.range_step, Use::Borrow);
  if (f.index_local.has_value())
    bind_local(*f.index_local, true);
  // Received values are owned; array and slice items stay in place.
  if (f.item_local.has_value())
    bind_local(*f.item_local, f.iterable_is_channel);

  frames_.push_back(Frame{.label = f.label,
                          .is_loop = true,
                          .has_finally = f.finally_block != nullptr,
                          .exits = {},
                          .continues = {},
                          .aborts = {}});
  const Flow entry = flow_;
  Flow back_edge;
  Flow normal_exit;
  // The second round sees what the first iteration moved.
  for (int round = 0; round < 2; ++round) {
    flow_ = entry;
    flow_.merge(back_edge);
    visit(f.condition, Use::Borrow);
    if (f.mode != HirFor::Mode::Infinite &&
        (f.condition != nullptr || f.mode == HirFor::Mode::Range))
      normal_exit.merge(flow_);
    if (f.item_local.has_value())
      flow_.set_moved(*f.item_local, false);
    visit_block(f.body.get());
    flow_.merge(frames_.back().continues);
    if (f.post != nullptr)
      visit_stmt(*f.post);
    back_edge = flow_;
  }

  const Frame frame = std::move(frames_.back());
  frames_.pop_back();
  // An owning item no longer exists once the loop is over.
  const auto retire_item = [&](Flow& state) {
    if (state.reachable && f.item_local.has_value() &&
        type_needs_drop(mod_, fn_->locals[*f.item_local].type))
      state.set_moved(*f.item_local, true);
  };

  flow_ = std::move(normal_exit);
  retire_item(flow_);
  visit_block(f.then_block.get());
  flow_.merge(frame.exits);
  retire_item(flow_);
  if (f.finally_block != nullptr) {
    // Paths that leave the function or an outer loop also run the block, but must not affect the
    // code after this loop.
    const Flow after = flow_;
    flow_.merge(frame.aborts);
    retire_item(flow_);
    visit_block(f.finally_block.get());
    flow_ = after;
    visit_block(f.finally_block.get());
  }
}

void OwnershipPass::visit(std::unique_ptr<HirExpr>& expr, Use use) {
  if (expr == nullptr)
    return;
  std::visit([&](auto& e) { visit_kind(expr, e, use); }, expr->kind);
}

void OwnershipPass::visit_all(std::vector<std::unique_ptr<HirExpr>>& exprs, Use use,
                              const std::vector<std::uint32_t>& order) {
  for (const std::uint32_t i : in_order(order, exprs.size()))
    visit(exprs[i], use);
}

Use OwnershipPass::operand_use(Use use) {
  return use == Use::Exit ? Use::Exit : Use::Consume;
}

void OwnershipPass::wrap_clone(std::unique_ptr<HirExpr>& expr) {
  const TypeId type = expr->type;
  const auto span = expr->span;
  HirCall call;
  call.callee_name = "$slang_clone";
  call.args.push_back(std::move(expr));
  expr = std::make_unique<HirExpr>(HirExpr{.type = type, .span = span, .kind = std::move(call)});
}

template <typename T> void OwnershipPass::visit_kind(std::unique_ptr<HirExpr>&, T&, Use) {
  static_assert(std::is_same_v<T, HirIntLit> || std::is_same_v<T, HirFloatLit> ||
                std::is_same_v<T, HirCharLit> || std::is_same_v<T, HirStringLit> ||
                std::is_same_v<T, HirBoolLit> || std::is_same_v<T, HirGlobalRef> ||
                std::is_same_v<T, HirArgumentRef>);
}

void OwnershipPass::visit_kind(std::unique_ptr<HirExpr>& expr, HirLocalRef& ref, Use use) {
  const LocalId id = ref.local_id;
  if (id >= fn_->locals.size())
    return;
  check_not_moved(id, ref.name, expr->span);

  const HirLocal& loc = fn_->locals[id];
  const bool owning = type_needs_drop(mod_, loc.type);
  if (ref.is_move) {
    if (owning && !loc.needs_drop) {
      report_borrowed_move(id, ref.name, expr->span);
      ref.is_move = false;
      return;
    }
    flow_.set_moved(id, true);
    return;
  }
  if (use == Use::Borrow)
    return;
  check_mut_stays(*expr);
  if (!owning)
    return;
  if (use == Use::Exit && loc.needs_drop) {
    ref.is_move = true;
    flow_.set_moved(id, true);
  } else if (is_clonable(loc.type)) {
    wrap_clone(expr);
  } else if (!loc.needs_drop) {
    report_borrowed_move(id, ref.name, expr->span);
  } else {
    report(Code::S0023,
           support::format("'{}' of type '{}' owns a resource and must be "
                           "moved explicitly here",
                           ref.name, mod_.types.to_string(loc.type)),
           expr->span,
           support::format("write 'move {0}' to hand it over, or '{0}.&' "
                           "to lend it",
                           ref.name));
  }
}

void OwnershipPass::visit_kind(std::unique_ptr<HirExpr>& expr, HirUnary& u, Use use) {
  switch (u.op) {
  case ast::UnaryOp::Move:
    if (u.operand != nullptr && is_borrowed_value(*u.operand) &&
        type_needs_drop(mod_, u.operand->type)) {
      visit(u.operand, Use::Borrow);
      report_place_move(*expr);
      return;
    }
    visit(u.operand, use);
    return;
  case ast::UnaryOp::Pos:
    // `+x` yields its operand unchanged.
    visit(u.operand, Use::Consume);
    return;
  case ast::UnaryOp::Wait:
    // `wait t` consumes the task handle.
    visit(u.operand, Use::Exit);
    return;
  default:
    visit(u.operand, Use::Borrow);
    return;
  }
}

void OwnershipPass::visit_kind(std::unique_ptr<HirExpr>&, HirBinary& b, Use) {
  visit(b.lhs, Use::Borrow);
  if (b.op != ast::BinaryOp::And && b.op != ast::BinaryOp::Or) {
    visit(b.rhs, Use::Borrow);
    return;
  }
  const Flow skipped = flow_;
  visit(b.rhs, Use::Borrow);
  flow_.merge(skipped);
}

void OwnershipPass::visit_kind(std::unique_ptr<HirExpr>& expr, HirCast& c, Use) {
  // A cast to the same type yields its operand unchanged, and so does one that only adds or removes
  // a function type's mark.
  const bool is_noop = c.operand != nullptr &&
                       (c.operand->type == expr->type ||
                        std::holds_alternative<FunctionType>(mod_.types.get(expr->type).kind));
  visit(c.operand, is_noop ? Use::Consume : Use::Borrow);
}

void OwnershipPass::visit_kind(std::unique_ptr<HirExpr>&, HirCall& call, Use) {
  // A function value in a variable is read after the arguments.
  const bool in_place = call.callee_expr != nullptr && is_borrowed_value(*call.callee_expr);
  if (!in_place)
    visit(call.callee_expr, Use::Borrow);
  visit(call.region_override, Use::Borrow);
  const std::string& name = call.callee_name;
  if (name == "$slang_ptr_write" && call.args.size() == 2) {
    visit(call.args[0], Use::Borrow);
    visit(call.args[1], Use::Consume);
    return;
  }
  const bool goes_on = name == "$slang_check";
  if (goes_on || name == "$slang_assert") {
    visit(call.args[0], Use::Borrow);
    // The message is made only when the condition does not hold.
    const Flow holds = flow_;
    for (std::size_t i = 1; i < call.args.size(); ++i)
      visit(call.args[i], Use::Borrow);
    if (goes_on)
      flow_.merge(holds);
    else
      flow_ = holds;
    return;
  }
  if ((name == "slang_rt_task_cancel" || name == "slang_rt_task_detach" ||
       name == "slang_rt_task_wait") &&
      !call.args.empty()) {
    visit(call.args[0], Use::Exit);
    return;
  }
  const auto it = functions_.find(name);
  const bool takes_ownership =
      name.empty() || name == kInterfaceCall || name == "$slang_drop" || name == "dbg" ||
      name == "$slang_region_alloc" ||
      (it != functions_.end() && !it->second->is_extern && it->second->intrinsic_name.empty());
  visit_all(call.args, takes_ownership ? Use::Consume : Use::Borrow, call.order);
  if (in_place)
    visit(call.callee_expr, Use::Borrow);
  if (name == "$slang_panic")
    flow_.reachable = false;
}

void OwnershipPass::visit_kind(std::unique_ptr<HirExpr>& expr, HirIndex& e, Use use) {
  visit(e.target, Use::Borrow);
  visit(e.index, Use::Borrow);
  visit_place_use(expr, use);
}

void OwnershipPass::visit_kind(std::unique_ptr<HirExpr>& expr, HirField& e, Use use) {
  const auto* lref = e.target != nullptr ? std::get_if<HirLocalRef>(&e.target->kind) : nullptr;
  const bool from_tuple_temp = lref != nullptr && is_tuple_temp(lref->local_id);
  visit(e.target, Use::Borrow);
  if (!from_tuple_temp)
    visit_place_use(expr, use);
}

void OwnershipPass::visit_kind(std::unique_ptr<HirExpr>& expr, HirDeref& e, Use use) {
  visit(e.target, Use::Borrow);
  visit_place_use(expr, use);
}

void OwnershipPass::visit_kind(std::unique_ptr<HirExpr>&, HirSlice& e, Use) {
  visit(e.target, Use::Borrow);
  visit(e.start, Use::Borrow);
  visit(e.end, Use::Borrow);
}

void OwnershipPass::visit_kind(std::unique_ptr<HirExpr>&, HirAddrOf& e, Use) {
  visit(e.target, Use::Borrow);
}

void OwnershipPass::visit_kind(std::unique_ptr<HirExpr>&, HirTry& e, Use) {
  visit(e.target, Use::Consume);
  leave_loops_above(0);
}

void OwnershipPass::visit_kind(std::unique_ptr<HirExpr>&, HirStructLit& e, Use use) {
  visit_all(e.fields, operand_use(use), e.order);
}

void OwnershipPass::visit_kind(std::unique_ptr<HirExpr>&, HirEnumLit& e, Use use) {
  visit_all(e.payload, operand_use(use));
}

void OwnershipPass::visit_kind(std::unique_ptr<HirExpr>&, HirArrayLit& e, Use use) {
  visit_all(e.elements, operand_use(use));
}

void OwnershipPass::visit_kind(std::unique_ptr<HirExpr>&, HirTupleLit& e, Use use) {
  visit_all(e.elements, operand_use(use));
}

void OwnershipPass::visit_kind(std::unique_ptr<HirExpr>&, HirFormatExpr& e, Use) {
  for (auto& part : e.parts)
    visit(part.expr, Use::Borrow);
}

void OwnershipPass::visit_kind(std::unique_ptr<HirExpr>&, HirClosure& e, Use) {
  // Also in `return fun[x]...`: the list says how each is captured.
  visit_all(e.captures, Use::Consume);
}

void OwnershipPass::visit_kind(std::unique_ptr<HirExpr>& expr, HirIf& e, Use) {
  push_frame(e.label);
  Flow done;
  for (auto& br : e.branches) {
    visit(br.condition, Use::Borrow);
    const Flow otherwise = flow_;
    visit_block(br.body.get());
    done.merge(flow_);
    flow_ = otherwise;
  }
  visit_block(e.else_block.get());
  flow_.merge(done);
  check_yields(*expr);
  pop_frame();
}

void OwnershipPass::visit_kind(std::unique_ptr<HirExpr>& expr, HirMatch& e, Use) {
  visit(e.scrutinee, Use::Borrow);
  const bool owns_payload = e.scrutinee != nullptr && !is_borrowed_value(*e.scrutinee);
  push_frame(e.label);
  const Flow entry = flow_;
  Flow done;
  for (auto& arm : e.arms) {
    flow_ = entry;
    for (const LocalId id : arm.bound_locals)
      bind_local(id, owns_payload);
    visit_block(arm.body.get());
    done.merge(flow_);
  }
  flow_ = std::move(done);
  check_yields(*expr);
  pop_frame();
}

void OwnershipPass::visit_kind(std::unique_ptr<HirExpr>& expr, HirSelect& e, Use) {
  // All operands are evaluated once, before waiting for an arm.
  for (auto& arm : e.arms) {
    visit(arm.chan, Use::Borrow);
    visit(arm.send_val, Use::Consume);
  }
  push_frame({});
  const Flow entry = flow_;
  Flow done;
  for (auto& arm : e.arms) {
    flow_ = entry;
    bind_local(arm.recv_local, true);
    bind_local(arm.ok_local, true);
    visit_block(arm.body.get());
    done.merge(flow_);
  }
  flow_ = std::move(done);
  check_yields(*expr);
  pop_frame();
}

void OwnershipPass::visit_kind(std::unique_ptr<HirExpr>& expr, HirBoxAny& e, Use) {
  if (type_needs_drop(mod_, e.source_type) && !is_clonable(e.source_type)) {
    visit(e.value, Use::Borrow);
    report(Code::S0025,
           support::format("cannot store '{}' in Any: copies of an Any "
                           "share its content",
                           mod_.types.to_string(e.source_type)),
           expr->span, "use a Union![...] or store a pointer");
    return;
  }
  visit(e.value, Use::Consume);
}

void OwnershipPass::visit_kind(std::unique_ptr<HirExpr>&, HirInterfaceValue& e, Use) {
  visit(e.value, Use::Consume);
}

void OwnershipPass::visit_kind(std::unique_ptr<HirExpr>&, HirUnionWrap& e, Use use) {
  visit(e.value, operand_use(use));
}

void OwnershipPass::visit_kind(std::unique_ptr<HirExpr>& expr, HirBlockExpr& e, Use) {
  push_frame(e.label);
  visit_block(e.body.get());
  check_yields(*expr);
  pop_frame();
}

void OwnershipPass::visit_kind(std::unique_ptr<HirExpr>& expr, HirRegionExpr& e, Use) {
  visit(e.cap, Use::Borrow);
  visit(e.from, Use::Borrow);
  if (e.region_local.has_value())
    bind_local(*e.region_local, false);
  push_frame(e.label);
  visit_block(e.body.get());
  check_yields(*expr);
  pop_frame();
}

bool OwnershipPass::is_tuple_temp(LocalId id) const {
  return id < fn_->locals.size() && fn_->locals[id].gives_parts;
}

void OwnershipPass::check_not_moved(LocalId id, std::string_view name, source::SourceSpan span) {
  if (flow_.reachable && flow_.moved[id])
    report(Code::S0012, support::format("use of moved value '{}'", name), span,
           copy_hint(mod_.types, fn_->locals[id].type));
}

void OwnershipPass::visit_place_use(std::unique_ptr<HirExpr>& expr, Use use) {
  if (use == Use::Borrow)
    return;
  check_mut_stays(*expr);
  if (!type_needs_drop(mod_, expr->type))
    return;
  if (is_clonable(expr->type))
    wrap_clone(expr);
  else
    report_place_move(*expr);
}

void OwnershipPass::check_mut_stays(const HirExpr& place) {
  if (!type_holds_mut(mod_, place.type) ||
      find_read_only(mod_.types, *fn_, &place, true).writable())
    return;
  report(Code::S0005,
         support::format("cannot take a '{}' out of a value that was reached through a '*T' or "
                         "'[]T': it would allow changes",
                         mod_.types.to_string(place.type)),
         place.span, "take a '*mut' pointer to that value, or lend this one with 'as *T'");
}

void OwnershipPass::report_place_move(const HirExpr& place) {
  const TypeId type = place.type;
  const auto span = place.span;
  if (const auto* deref = std::get_if<HirDeref>(&place.kind);
      deref != nullptr && deref->is_parameter) {
    report(Code::S0024,
           support::format("a default cannot take '{}' away from the "
                           "function",
                           std::get<HirLocalRef>(deref->target->kind).name),
           span, "make a copy, such as 'String(s as str)'");
    return;
  }
  report(Code::S0024,
         support::format("cannot move a value of type '{}' out of a field, "
                         "element, or pointer",
                         mod_.types.to_string(type)),
         span,
         "borrow it with '.&', or replace the whole value" + copy_hint(mod_.types, type, ", or "));
}

void OwnershipPass::report_borrowed_move(LocalId id, std::string_view name,
                                         source::SourceSpan span) {
  if (is_captured(*fn_, id)) {
    report(Code::S0024,
           support::format("cannot give away '{}': it belongs to the "
                           "closure, which can be called again",
                           name),
           span,
           "return or pass a copy, such as 'String(s as str)', or lend it with "
           "'.&'");
    return;
  }
  report(Code::S0024, support::format("cannot move '{}': it only borrows its value", name), span,
         "match on 'move value' to take ownership");
}

} // namespace

void check_ownership(hir::HirModule& mod, diag::DiagnosticEngine& diag) {
  OwnershipPass(mod, diag).run();
}

} // namespace slang::sema
