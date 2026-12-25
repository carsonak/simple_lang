/// @file
/// @brief The reference checks of one module, implemented in the files `borrow_*.cpp`.

#ifndef SLANG_LIB_SEMA_BORROW_PASS_HPP
#define SLANG_LIB_SEMA_BORROW_PASS_HPP

#include "borrow_state.hpp"

#include "slang/diag/diagnostic.hpp"
#include "slang/hir/expressions.hpp"
#include "slang/hir/module.hpp"

#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <unordered_map>
#include <vector>

namespace slang::sema {

using diag::Code;

using namespace slang::hir;

/// @brief Checks the functions of one module.
class BorrowPass {
public:
  /// @brief Prepares the check of one module.
  /// @param mod Module to check; must outlive the pass.
  /// @param diag Receives the errors.
  /// @param params_are_values See check_borrows().
  BorrowPass(HirModule& mod, diag::DiagnosticEngine& diag, bool params_are_values);
  /// @brief Checks every function of the module.
  void run();

private:
  template <typename T> Loans eval_kind(const HirExpr&, const T&);

  // borrow_check.cpp

  void visit_function(const HirFunction& fn);

  [[nodiscard]] bool holds_reference(TypeId type) const;

  [[nodiscard]] bool holds_ref_local(LocalId id) const;

  /// @brief Reports an error once, however often its code is revisited and whatever else is wrong
  ///        there.
  void report(Code code, std::string message, source::SourceSpan span, std::string hint = {});

  /// @brief Names what a loan points into, for messages.
  [[nodiscard]] std::string target_name(const Loan& l) const;

  [[nodiscard]] static std::string line_of(source::SourceSpan span);

  /// @brief Reports the first loan of @p loans that has ended, then forgets all that have, so that
  ///        one mistake gives one error.
  /// @param loans Loans of the value being used.
  /// @param what Name of the value, for the message.
  /// @param span Where it is used.
  /// @return Whether there was one.
  bool check_use(Loans& loans, std::string_view what, source::SourceSpan span);

  /// @brief Number of a temporary among what holds loans, after the locals.
  [[nodiscard]] LocalId temp_holder(std::uint32_t temp) const {
    return static_cast<LocalId>(flow_.loans.size()) + temp;
  }

  void report_ended(const Loan& l, std::string_view what, source::SourceSpan span);

  /// @brief Ends the loans that an access ends.
  /// @param access What is used, and how.
  void end_loans(const Access& access);

  /// @brief Returns whether a loan stays when what it leads to is changed by another way.
  ///
  /// `p` stays usable after a change through `q`, made with `const q = p.part.&mut`.
  /// @param l The loan.
  /// @param holder What holds it.
  /// @param access The change.
  [[nodiscard]] bool is_way_there(const Loan& l, std::size_t holder, const Access& access) const;

  /// @brief Returns whether destroying a value uses what it refers to: it holds a task, or a
  ///        destructor with references of its own, such as the guard of a `Mutex`.
  /// @param type Type of the value.
  /// @param loans Loans of the value, for closures and `Any`, whose types do not tell.
  [[nodiscard]] bool drop_uses_references(TypeId type, const Loans& loans);

  /// @brief Checks that what a variable refers to is still there when its value is destroyed.
  /// @param id The variable.
  /// @param span Where that is, for one that gets another value; its declaration is reported
  ///        when it ends with its block.
  void check_destroyed(LocalId id, std::optional<source::SourceSpan> span = std::nullopt);

  void report_task_conflict(const Loan& l, std::size_t task, source::SourceSpan span);

  /// @brief Records a read of local @p id.
  void read_local(LocalId id, source::SourceSpan span);

  /// @brief Records a change of local @p id.
  void write_local(LocalId id, source::SourceSpan span);

  [[nodiscard]] Loan new_loan(OriginKind kind, std::uint32_t id, bool is_mut);

  /// @brief Makes a temporary that something refers to.
  /// @param type Its type.
  /// @param held Loans of its value.
  /// @return Loan on it.
  [[nodiscard]] Loan new_temp(TypeId type, Loans held);

  /// @brief Returns what a value read through a pointer with @p ptr may refer to: what the
  ///        pointed-to variables refer to.
  [[nodiscard]] Loans through(const Loans& ptr) const;

  /// @brief Ends every loan on the locals declared since @p mark.
  void end_scope(std::size_t mark, source::SourceSpan span);

  /// @brief Ends every variable that is still open, on a path that leaves the function.
  /// @param span Where it leaves.
  void end_function(source::SourceSpan span);

  /// @brief Ends the temporaries without a destructor since @p mark, when a round of a loop is
  ///        over: the next one puts others in their places.
  void end_frames(std::uint32_t mark, source::SourceSpan span);

  /// @brief Ends the temporaries created since @p mark.
  ///
  /// Those in `Flow::kept_temps` stay until their variable ends.
  void end_temps(std::uint32_t mark, source::SourceSpan span);

  /// @brief Ends one temporary, whose destructor may use what it refers to.
  void end_temp(std::uint32_t id, source::SourceSpan span);

  void declare(LocalId id);

  [[nodiscard]] std::size_t find_frame(std::string_view label, bool must_be_loop) const;

  /// @brief What leave_loops_above() took away and return_inside() puts back.
  struct LeftConstructs {
    std::vector<Frame> frames;         ///< Innermost first.
    std::vector<LocalId> declared;     ///< All variables declared before.
    std::vector<LocalId> open_regions; ///< All region blocks open before.
  };

  /// @brief Follows a way out through the `finally` blocks of the loops it leaves, as the generated
  ///        code does: what is inside a loop ends, then its block runs.
  ///
  /// The caller keeps the state of the path in `pending_` or copies it, and calls return_inside()
  /// before it goes on with the code after the jump.
  /// @param target Number of constructs that are not left.
  /// @param span Where the jump is.
  /// @return What was left, for return_inside().
  [[nodiscard]] LeftConstructs leave_loops_above(std::size_t target, source::SourceSpan span);

  /// @brief Goes back to the constructs that a jump left, to check the code after it.
  void return_inside(LeftConstructs left);

  /// @brief Checks what leaves the function with @p value: the `finally` blocks run, then every
  ///        variable ends. The state afterwards is the one before.
  /// @param value Loans of what is returned.
  /// @param what Names it in messages.
  /// @param span Where it leaves.
  void leave_function(Loans value, std::string_view what, source::SourceSpan span);

  /// @brief Checks a value that goes to another coroutine through a channel.
  /// @param value The value; may be null.
  /// @param loans What it refers to.
  void check_sent(const HirExpr* value, const Loans& loans);

  /// @brief Evaluates a condition, whose temporaries end before anything else runs.
  void eval_condition(const HirExpr* condition);

  /// @brief Ends the current path with a jump out of @p label's construct.
  /// @param value Loans of the carried value, for `yield`.
  void jump(std::string_view label, bool must_be_loop, bool is_continue, Loans value,
            source::SourceSpan span);

  void push_frame(std::string_view label, bool is_loop = false);

  /// @brief Closes the innermost construct; returns its yielded loans.
  Loans pop_frame(source::SourceSpan span);

  /// @brief Returns whether a variable is a second handle on what another value shares, like a copy
  ///        of an `Rc`.
  ///
  /// Its type then has no reference that would explain the loan.
  /// @param id The variable.
  /// @param made_from A loan that it holds.
  [[nodiscard]] bool shares_with(LocalId id, const Loan& made_from) const;

  /// @brief Adds @p value's loans to what the place may refer to.
  void store_into(const Place& place, const Loans& value, source::SourceSpan span);

  /// @brief Adds @p value's loans to those of a variable.
  void store_in_local(LocalId id, const Loans& value, source::SourceSpan span);

  /// @brief Returns the type of parameter @p i of the called function.
  /// @param fallback Type of the argument, used when it is not known.
  [[nodiscard]] TypeId param_type(const HirCall& call, std::size_t i, TypeId fallback) const;

  /// @brief An argument of a call, or the function value that is called.
  struct PassedValue {
    const HirExpr* expr = nullptr; ///< The value; null for none.
    TypeId type = kInvalidTypeId;  ///< Type of the parameter.
    Loans loans = {};              ///< Loans it holds.
  };

  /// @brief Reports a variable lent `*mut` and also lent otherwise to one call.
  void check_call_conflicts(const std::vector<PassedValue>& values, source::SourceSpan span);

  // borrow_escapes.cpp

  /// @brief Reports local loans in a value that leaves for a place that outlives this function.
  void check_escape(const Loans& loans, source::SourceSpan span, std::string_view where);

  /// @brief Reports references stored behind a parameter that the caller does not expect there,
  ///        going by the types of the parameters.
  /// @param place Loan on what the parameter points to.
  /// @param value Loans of the stored value.
  /// @param span Where it is stored.
  void check_kept(const Loan& place, const Loans& value, source::SourceSpan span);

  /// @brief Finds a cell or `Rc` reachable from a value of type @p id, through pointers too;
  ///        returns its name, or an empty string.
  [[nodiscard]] std::string single_coroutine_type(TypeId id, std::set<TypeId>& seen) const;

  /// @brief Rejects references in a value that another coroutine receives.
  void check_sendable(const Loans& loans, source::SourceSpan span, std::string_view what);

  // borrow_statements.cpp

  void visit_block(const HirBlock* blk);
  void visit_stmt(const HirStmt& stmt);
  [[nodiscard]] static source::SourceSpan stmt_span(const HirStmt& stmt);
  void visit_stmt_kind(const HirLocalInit& s);
  void visit_stmt_kind(const HirAssign& s);
  void visit_stmt_kind(const HirChanSend& s);

  /// @brief Rejects values that belong to one coroutine, such as cells and `Rc`, in or behind a
  ///        value another coroutine receives.
  /// @param type Type of the value.
  /// @param loans Its loans.
  /// @param span Where it is passed on.
  void check_one_coroutine(TypeId type, const Loans& loans, source::SourceSpan span);

  /// @brief Reports what keeps a function from being called by several coroutines (`S0043`), where
  ///        it becomes an `@[coroutines(any)] fun(...)`.
  /// @param function The function value without the mark.
  /// @param loans What it refers to.
  void check_captures(const HirExpr& function, const Loans& loans);

  /// @brief Tests whether a function type among @p refs does not tell what its values captured.
  /// @param refs Types that a value holds.
  /// @return `false` if each is marked `@[coroutines(any)]`.
  [[nodiscard]] bool hides_captures(const RefTypes& refs) const;

  /// @brief Rejects a task's argument through which the task could allocate in a region of this
  ///        coroutine: a pointer to the region, and a value that may hide a `*mut` to a container
  ///        there. A `*mut` that types show is fine: its target is moved out of the region.
  /// @param value The argument.
  void check_region_stays(const PassedValue& value);

  /// @brief Returns whether the type of a value hides something that it holds: what a closure
  ///        captured, what is in an `Any`, or the pointers in a container. Pointers are followed.
  /// @param type Type of the value.
  /// @return `false` when code generation can find everything by the type.
  [[nodiscard]] bool value_hides_parts(TypeId type) const;

  /// @brief Reports a region that is lent to a task.
  /// @param span Where it is lent.
  void report_lent_region(source::SourceSpan span);

  /// @brief Adds to a value's loans what its type will no longer tell, once it is in a closure or
  ///        `Any`: that it belongs to one coroutine, or may have memory of a region.
  /// @param type Type of the value.
  /// @param loans Its loans.
  void remember_hidden(TypeId type, Loans& loans);

  /// @brief Puts the innermost open region in place of an unknown one.
  /// @param hidden Loans from `remember_hidden` in another function.
  [[nodiscard]] Loans in_open_region(const Loans& hidden);

  void visit_stmt_kind(const HirReturn& s);
  void visit_stmt_kind(const HirBreak& s);
  void visit_stmt_kind(const HirContinue& s);
  void visit_stmt_kind(const HirYield& s);
  void visit_stmt_kind(const HirExprStmt& s);
  void visit_stmt_kind(const HirBlock& s);
  void visit_stmt_kind(const HirFor& f);
  [[nodiscard]] bool is_array(TypeId type) const;

  // borrow_expressions.cpp

  /// @brief Evaluates @p expr and returns the loans its value holds.
  Loans eval(const HirExpr* expr);

  Loans eval_kind(const HirExpr& expr, const HirUnary& u);
  Loans eval_kind(const HirExpr&, const HirBinary& b);
  Loans eval_kind(const HirExpr&, const HirCast& c);
  Loans eval_kind(const HirExpr& expr, const HirTry& e);

  /// @brief Evaluates @p next while a value made before it waits to be used.
  /// @param first Loans of that value; those that @p next ends are reported.
  /// @param made Expression that made it, or null.
  /// @param next What is evaluated, or null.
  /// @return Loans of the value of @p next.
  Loans eval_beside(Loans& first, const HirExpr* made, const HirExpr* next);

  Loans eval_kind(const HirExpr&, const HirStructLit& e);
  Loans eval_kind(const HirExpr&, const HirEnumLit& e);
  Loans eval_kind(const HirExpr&, const HirArrayLit& e);
  Loans eval_kind(const HirExpr&, const HirTupleLit& e);
  Loans eval_kind(const HirExpr&, const HirFormatExpr& e);
  Loans eval_kind(const HirExpr& expr, const HirClosure& e);
  Loans eval_kind(const HirExpr& expr, const HirIf& e);
  Loans eval_kind(const HirExpr& expr, const HirMatch& e);
  Loans eval_kind(const HirExpr& expr, const HirSelect& e);
  Loans eval_kind(const HirExpr&, const HirBoxAny& e);
  Loans eval_kind(const HirExpr& expr, const HirInterfaceValue& e);
  Loans eval_kind(const HirExpr&, const HirUnionWrap& e);
  Loans eval_kind(const HirExpr& expr, const HirBlockExpr& e);
  Loans eval_kind(const HirExpr& expr, const HirRegionExpr& e);

  // borrow_places.cpp

  Loans eval_kind(const HirExpr& expr, const HirLocalRef& ref);
  Loans eval_kind(const HirExpr& expr, const HirIndex& e);
  Loans eval_kind(const HirExpr& expr, const HirField& e);
  Loans eval_kind(const HirExpr& expr, const HirDeref&);
  Loans eval_kind(const HirExpr& expr, const HirSlice& e);
  Loans eval_kind(const HirExpr&, const HirAddrOf& e);

  /// @brief Evaluates a place and returns where it lives.
  /// @param expr The place.
  /// @param write `true` when it is changed or lent `*mut`.
  Place eval_place(const HirExpr& expr, bool write);

  /// @brief Finds the place without using it yet, when it is in a variable of this function.
  /// @param expr The place.
  /// @param write As for eval_place().
  Place find_place(const HirExpr& expr, bool write);

  /// @brief Binds a name to a value found in a place, without moving it.
  ///
  /// A value with a destructor stays where it is, and the name leads there. Any other is copied
  /// into the variable.
  /// @param id Variable of the name.
  /// @param place Loans of a reference to the place; none when the value was moved, so that the
  ///        variable owns its part.
  /// @param value Loans of the values that are there.
  void bind_in_place(LocalId id, const std::optional<Loans>& place, const Loans& value);

  /// @brief Index in `Flow::loans` of the place that @p id names.
  [[nodiscard]] std::size_t place_slot(LocalId id) const {
    return fn_->locals.size() + id;
  }

  /// @brief Checks that a name still leads to what it was bound to.
  void check_named_place(LocalId id, source::SourceSpan span);

  /// @brief Returns the loans held by the value stored in @p place.
  [[nodiscard]] Loans place_value(const Place& place) const;

  /// @brief Evaluates a place and returns the loans held by the value there.
  /// @param expr The place.
  Loans read_place(const HirExpr& expr);

  /// @brief Reports a read of what a running task may be changing.
  /// @param loans Loans of a reference to what is read.
  /// @param span Where it is read.
  void check_tasks(const Loans& loans, source::SourceSpan span);

  /// @brief Ends the references to a place behind a pointer that is lent `*mut`.
  /// @param expr The place.
  /// @param loans Loans of a reference to it.
  void end_lent(const HirExpr& expr, const Loans& loans);

  /// @brief Returns the loans of a reference to @p place, without creating one when it is a
  ///        variable.
  [[nodiscard]] Loans place_as_loans(const Place& place);

  [[nodiscard]] static Place behind(Loans ptr);

  /// @brief Lends a place: returns the loans of a reference to it.
  Loans place_loans(const HirExpr& expr, bool is_mut);

  // borrow_calls.cpp

  /// @brief Ends the loans that an assignment through a pointer ends: those of references that can
  ///        point to the place.
  /// @param target Place that is assigned to.
  /// @param behind Loans of the pointer that leads there.
  /// @param value Loans of the assigned value; they end too, if they can point into what it
  ///        replaces.
  void end_replaced(const HirExpr& target, const Loans& behind, Loans& value);

  /// @brief Returns whether a call lends its arguments instead of taking them, like the ownership
  ///        pass decides.
  [[nodiscard]] bool lends_args(const HirCall& call) const;

  Loans eval_kind(const HirExpr& expr, const HirCall& call);

  /// @brief Evaluates values that are put in one literal.
  ///
  /// The same holds for them as for the arguments of a call: a later one may not change what an
  /// earlier one refers to.
  /// @param exprs The values.
  /// @param order Order of evaluation; see in_order().
  /// @return Loans of all of them.
  Loans eval_together(std::span<const std::unique_ptr<HirExpr>> exprs,
                      const std::vector<std::uint32_t>& order = {});

  /// @brief Takes back the end of `*mut` loans that only reading ended while the values beside them
  ///        were made, as in `v.push(v.len())`.
  /// @param values The values.
  /// @param start Loans from this stamp on were made for them.
  static void allow_earlier_reads(std::vector<PassedValue>& values, std::uint32_t start);

  /// @brief What a reference type leads to.
  struct Target {
    TypeId type = kInvalidTypeId; ///< Pointee or element; invalid for others.
    bool is_mut = false;          ///< `*mut` or `[]mut`.
    bool is_slice = false;        ///< A slice rather than a pointer.
  };

  /// @brief The references found after following a number of references.
  struct Level {
    RefTypes refs; ///< Their types.
    Loans loans;   ///< What they may point into.
  };

  /// @brief Whether tasks that a function returns were behind a reference that it got.
  ///
  /// The type of a task does not tell what the task uses. When there are tasks of that type behind
  /// an argument, as for `Vec.pop`, the result is taken to be one of them, and not one that uses
  /// the argument. check_returned_tasks() keeps functions to that.
  /// @param returned Types of the references in the result.
  /// @param behind Those in what the argument points to.
  /// @return False when the result has other references too.
  [[nodiscard]] static bool hands_out_tasks(const RefTypes& returned, const RefTypes& behind);

  /// @brief Reports a returned task that uses a parameter in a way that callers do not expect, see
  ///        hands_out_tasks().
  /// @param loans Loans of the returned value.
  /// @param type Type of the returned value.
  /// @param span Where it is returned.
  void check_returned_tasks(const Loans& loans, TypeId type, source::SourceSpan span);

  /// @brief Ends what a call ends by passing on something it can change with: other references to
  ///        the targets, as for `x.&mut`.
  /// @param values Arguments and called function value.
  void hand_on_mut(std::vector<PassedValue>& values);

  /// @brief Records what a callee may store in the targets it can change.
  ///
  /// It may keep whatever has the type of a reference that fits there.
  /// @param values Arguments and called function value.
  /// @param hidden What the callee may put into a closure or an `Any` that it makes.
  /// @param is_interface Whether it is called through an interface, whose methods keep nothing in
  ///        `self`; see check_kept_arguments().
  void store_passed(const std::vector<PassedValue>& values, const Loans& hidden, bool is_interface);

  /// @brief Rejects a value of an interface whose methods could keep an argument, since calls
  ///        through the interface do not show that.
  /// @param expr The conversion.
  /// @param made Its parts.
  /// @param iface The interface.
  void check_kept_arguments(const HirExpr& expr, const HirInterfaceValue& made,
                            const HirInterface& iface);

  /// @brief Finds what keeps its loans when something is changed through a pointer: what the
  ///        pointer was read from or made from.
  /// @param pointer Expression that gives the pointer, or what holds it.
  /// @param loans Its loans.
  /// @return Holders, as end_loans() takes them.
  [[nodiscard]] std::vector<LocalId> ways_to_change(const HirExpr& pointer,
                                                    const Loans& loans) const;

  /// @brief Returns the pointer or slice that leads to a place.
  /// @param place Target of an assignment.
  /// @return The expression; null for a place in a variable.
  [[nodiscard]] const HirExpr* pointer_to(const HirExpr& place) const;

  /// @brief Finds the variables that hold the loans of a value read there.
  /// @param expr Expression that gives the value.
  [[nodiscard]] std::vector<LocalId> holders(const HirExpr& expr) const;

  /// @brief What a value of some type can do to what it refers to.
  struct Power {
    bool may_change = false; ///< See may_change().
    bool has_task = false;   ///< It is a task, or owns some: they go on with what they were given.
  };

  /// @brief Returns what a value of a type can do.
  /// @param type Type of the value.
  /// @return Whether it can change something, and whether tasks are in it.
  [[nodiscard]] Power power_of(TypeId type) const;

  /// @brief Returns whether something can be changed with a value of a type, as far as that is
  ///        known: a function value may change anything.
  [[nodiscard]] bool may_change(TypeId type) const;

  [[nodiscard]] Target target_of(TypeId type) const;

  /// @brief Follows the references of a value, and those that they lead to.
  /// @param type Type of the value.
  /// @param loans Loans of the value.
  [[nodiscard]] std::vector<Level> levels_of(TypeId type, const Loans& loans) const;

  /// @brief Returns the loans that can be reached through others, at any distance, as far as the
  ///        type allows.
  /// @param type Type of a value.
  /// @param loans Its own loans, which are not part of the result.
  [[nodiscard]] Loans held_behind(TypeId type, const Loans& loans) const;

  /// @brief Returns the types of the references that can be stored in what @p refs lead to.
  [[nodiscard]] RefTypes storable_types(const RefTypes& refs) const;

  /// @brief How a function hands on a reference that it got.
  enum class Handing : std::uint8_t {
    Returned, ///< A `*mut T` may come back as a `*T`.
    Kept,     ///< Stored in an argument, always with its own type. So a
              ///< reader that fills a `[]mut u8` is known not to keep it,
              ///< even if it holds a `[]u8`.
  };

  /// @brief Returns whether a place for references of some types can get one of @p value.
  ///
  /// Only a value of type `T` goes where a `T` is wanted, whatever `T` is. And what a function has
  /// captured comes out of it only in its results.
  /// @param place What the place holds.
  /// @param value What the value holds.
  /// @param how Whether the place is a result or lies behind an argument.
  /// @return `false` for `[]mut T` and a `fun(*T) -> bool`.
  [[nodiscard]] bool fits(const RefTypes& place, const RefTypes& value, Handing how) const;

  /// @brief Returns the loans that a place could get from a value: those of the references that
  ///        fit, at any distance from the value.
  /// @param place Types of the references it holds.
  /// @param type Type of the value.
  /// @param loans Loans of the value.
  /// @param how Whether the place is a result or lies behind an argument.
  [[nodiscard]] Loans fitting_loans(const RefTypes& place, TypeId type, const Loans& loans,
                                    Handing how) const;

  /// @brief Returns whether a caller expects that @p value is stored in @p place, both of which
  ///        belong to parameters.
  [[nodiscard]] bool signature_shows(const Loan& place, const Loan& value) const;

  /// @brief What is in a place itself, not behind references there.
  struct Content {
    std::set<TypeId> types;    ///< Types of its parts; memory it owns counts.
    bool has_bytes = false;    ///< It has text, or `u8`.
    bool is_guard = false;     ///< It has a `*mut`, or a destructor that uses
                               ///< a reference.
    bool drop_uses = false;    ///< It has a task, or such a destructor.
    bool is_open = false;      ///< It may have anything.
    bool is_recursive = false; ///< It has others of its own type.
  };

  /// @brief Returns what a place of some type contains.
  /// @param type Type of the place.
  /// @return Its content.
  [[nodiscard]] Content content_of(TypeId type) const;

  /// @brief Returns whether a place can contain a value of some type.
  /// @param content What the place contains.
  /// @param target Type to look for; invalid for the bytes of a `str`.
  /// @return `true` if it may.
  [[nodiscard]] bool may_hold(const Content& content, TypeId target) const;

  /// @brief Returns whether a value can refer to a place, to a part of it, or to something that the
  ///        place is a part of.
  /// @param holder Type of the value.
  /// @param place Type of the place.
  /// @return `false` for a `str` and a place for an `i64`.
  [[nodiscard]] bool may_overlap(TypeId holder, TypeId place) const;

  /// @brief Returns whether a returned reference can point into what some references lead to, which
  ///        has to have a place of its type.
  /// @param returned References that a call returns.
  /// @param given References in an argument, or in what one of those refers to.
  /// @return `false` for a `*i64` and a `str`, `true` for a `*i64` and a `*Vec![i64]`.
  [[nodiscard]] bool may_point_into(const RefTypes& returned, const RefTypes& given) const;

  void collect_ref_types(TypeId id, RefTypes& out) const;

  /// @brief Adds what the results of the tasks in there may hold, also of tasks in results.
  ///
  /// Through a task one only gets at its result.
  /// @param refs Result of collect_ref_types().
  void add_results_of_tasks(RefTypes& refs) const;

  /// @brief Collects the reference types in the cells of a value, which can be stored there through
  ///        a `*T`.
  void collect_cell_types(TypeId id, RefTypes& out) const;

  /// @brief Lists the cells that a value of a type contains, also behind its type arguments.
  /// @param id The type.
  /// @return Their types; kept for the next time.
  const std::vector<TypeId>& cells_in(TypeId id) const;

  /// @brief Loans for what a called function may put in a function value or `Any` that it returns,
  ///        which its signature does not show.
  [[nodiscard]] Loans hidden_values(const HirCall& call);

  /// @brief Fills `hidden_`: follows the calls from each function to the closures and `Any`s made
  ///        there.
  void find_hidden_values();

  HirModule& mod_;
  diag::DiagnosticEngine& diag_;
  bool params_are_values_; ///< See check_borrows().
  std::unordered_map<std::string_view, HirFunction*> functions_;
  /// One error of a kind for each place in the program.
  std::set<std::tuple<Code, std::uint32_t, std::size_t, std::size_t>> reported_;
  /// For each function, the values that it or what it calls puts where a type does not show them.
  std::unordered_map<std::string_view, Loans> hidden_;
  const HirFunction* fn_ = nullptr;
  std::vector<char> holds_ref_;                      ///< Per local: its type holds a reference.
  std::vector<char> has_task_;                       ///< Per local: it is a Task, or owns some.
  std::vector<char> is_region_;                      ///< Per local: it names an active region.
  mutable std::unordered_map<TypeId, Power> powers_; ///< For the types that were asked for.
  /// Per local: it names a place in the matched value or iterated array. What that place is in,
  /// `Flow::loans` has at `place_slot`.
  std::vector<char> is_alias_;
  Flow flow_;
  std::vector<Frame> frames_;
  std::vector<LocalId> open_regions_; ///< Region blocks around this point.
  /// Numbers of the region blocks without a name, after those of the locals and of their places.
  std::unordered_map<const HirRegionExpr*, LocalId> unnamed_regions_;
  /// Both parts of a `split_at`, on the way to their names in `const (a, b) = ...`.
  std::set<LocalId> split_slices_;
  /// Where the items of a loop come from, by the variable for an item.
  std::unordered_map<LocalId, std::vector<LocalId>> item_sources_;
  std::vector<LocalId> declared_; ///< Locals of the open scopes, in order.
  std::vector<Loans*> pending_;   ///< Loans not yet stored in a variable.
  std::uint32_t next_temp_ = 0;
  mutable std::map<TypeId, std::vector<TypeId>> cells_in_; ///< Answers of cells_in().
  /// The value that a variable is made to point at, before it is evaluated.
  const HirExpr* block_lived_ = nullptr;
  LocalId kept_for_ = 0; ///< The variable.
  std::uint32_t stamp_ = 0;
};

template <typename T> Loans BorrowPass::eval_kind(const HirExpr&, const T&) {
  static_assert(std::is_same_v<T, HirIntLit> || std::is_same_v<T, HirFloatLit> ||
                std::is_same_v<T, HirCharLit> || std::is_same_v<T, HirStringLit> ||
                std::is_same_v<T, HirBoolLit> || std::is_same_v<T, HirGlobalRef> ||
                // Only for a call whose result holds no references.
                std::is_same_v<T, HirArgumentRef>);
  return {};
}

} // namespace slang::sema

#endif // SLANG_LIB_SEMA_BORROW_PASS_HPP
