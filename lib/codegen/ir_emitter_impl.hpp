/// @file
/// @brief Lowering of one module to LLVM IR, implemented by subject in several files.

#ifndef SLANG_LIB_CODEGEN_IR_EMITTER_IMPL_HPP
#define SLANG_LIB_CODEGEN_IR_EMITTER_IMPL_HPP

#include "emitter_state.hpp"
#include "runtime_functions.hpp"
#include "scope_exits.hpp"

#include "slang/codegen/ir_emitter.hpp"
#include "slang/diag/diagnostic.hpp"
#include "slang/hir/expressions.hpp"
#include "slang/hir/module.hpp"

#include <llvm/IR/BasicBlock.h>
#include <llvm/IR/Constants.h>
#include <llvm/IR/DIBuilder.h>
#include <llvm/IR/DebugInfoMetadata.h>
#include <llvm/IR/DerivedTypes.h>
#include <llvm/IR/Function.h>
#include <llvm/IR/GlobalVariable.h>
#include <llvm/IR/IRBuilder.h>
#include <llvm/IR/Instructions.h>
#include <llvm/IR/LLVMContext.h>
#include <llvm/IR/Module.h>

#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace slang::codegen {

using namespace slang::hir;

/// @brief Stateful HIR-to-LLVM IR lowering engine for one HirModule.
class IrEmitter : public EmitterState {
public:
  /// @brief Prepares the lowering of one module.
  /// @param ctx LLVM context that owns the types.
  /// @param mod Module that receives the IR.
  /// @param hir Checked module to lower.
  /// @param opts Emission options.
  IrEmitter(llvm::LLVMContext& ctx, llvm::Module& mod, const HirModule& hir,
            const EmitOptions& opts);
  /// @brief Emits every declaration and function of the module.
  /// @return Nothing, or a message when the IR is not valid.
  std::expected<void, std::string> emit();

  /// @brief Emits an internal helper function without disturbing the current one.
  /// @param name Symbol name.
  /// @param ret Return type.
  /// @param params Parameter types.
  /// @param body Emits the body into the new function's entry block; must terminate it.
  /// @return The finished function.
  template <typename Body>
  llvm::Function* emit_helper_fn(const std::string& name, llvm::Type* ret,
                                 const std::vector<llvm::Type*>& params, Body body) {
    auto* fn = llvm::Function::Create(llvm::FunctionType::get(ret, params, false),
                                      llvm::Function::InternalLinkage, name, mod_);
    const auto saved_ip = builder_.saveIP();
    const auto saved_loc = builder_.getCurrentDebugLocation();
    llvm::Function* const saved_fn = cur_llvm_fn_;
    const bool saved_in_coro = in_coro_;
    cur_llvm_fn_ = fn;
    in_coro_ = false;
    builder_.SetInsertPoint(llvm::BasicBlock::Create(ctx_, "entry", fn));
    builder_.SetCurrentDebugLocation(llvm::DebugLoc());
    body(fn);
    cur_llvm_fn_ = saved_fn;
    in_coro_ = saved_in_coro;
    builder_.restoreIP(saved_ip);
    builder_.SetCurrentDebugLocation(saved_loc);
    return fn;
  }

  /// @brief Switches on the tag at @p ptr and lets @p drop_one destroy the content of each of the
  ///        @p count variants.
  template <typename DropOne>
  /// @brief `emit_drop_variants`.
  /// @param ptr Input parameter.
  /// @param ty Input parameter.
  /// @param count Input parameter.
  /// @param drop_one Input parameter.
  void emit_drop_variants(llvm::Value* ptr, llvm::Type* ty, std::size_t count, DropOne drop_one) {
    llvm::Value* tag = builder_.CreateLoad(i32_ty_, builder_.CreateStructGEP(ty, ptr, 0));
    auto* done = llvm::BasicBlock::Create(ctx_, "var.end", cur_llvm_fn_);
    auto* sw = builder_.CreateSwitch(tag, done, static_cast<unsigned>(count));
    for (std::size_t v = 0; v < count; ++v) {
      auto* bb = llvm::BasicBlock::Create(ctx_, "var", cur_llvm_fn_);
      sw->addCase(llvm::ConstantInt::get(i32_ty_, v), bb);
      builder_.SetInsertPoint(bb);
      drop_one(v);
      builder_.CreateBr(done);
    }
    builder_.SetInsertPoint(done);
  }

  // module_emitter.cpp

  /// @brief Emits the coroutine copies that functions have only because of a loop.
  /// @param waiting Functions with such a copy that is not emitted; loses those that are.
  /// @return Whether any was emitted; its body can be the first to use a function.
  bool emit_started_copies(std::vector<const HirFunction*>& waiting);

  /// @brief Gives an LLVM function its lines, and makes it the scope of what follows.
  /// @param fn HIR function that it is made from.
  /// @param lfn Plain function or coroutine copy.
  void begin_debug_info(const HirFunction& fn, llvm::Function& lfn);

  /// @brief Tells whether calls of a function are recorded (`--instrument-functions`).
  /// @param fn HIR function, or null for a helper.
  /// @return `true` when its start and end are to be reported.
  [[nodiscard]] bool traces_function(const HirFunction* fn) const;

  /// @brief Emits the bodies of functions, and removes the ones left out.
  /// @param all Every function; otherwise only those that the code emitted so far leads to.
  void emit_function_bodies(bool all);

  /// @brief Describes a source file for DWARF.
  /// @param path Path as given to the compiler.
  /// @return Debug metadata node.
  llvm::DIFile* create_di_file(const std::filesystem::path& path);

  /// @brief Records the first internal lowering failure; emit() returns it.
  /// @param msg Input parameter.
  void report_internal_error(std::string msg);

  /// @brief Returns whether the current block already ends in a jump or return.
  /// @return Emitted value or status.
  bool is_terminated() const;

  // entry_point.cpp

  /// @brief Emits an `i64()` function that calls a function of the program and turns its result
  ///        into an exit status.
  /// @param symbol Name of the new function.
  /// @param target `main` or a test.
  /// @return Emitted value or status.
  llvm::Function* emit_status_function(const std::string& symbol, const std::string& target);

  /// @brief Emits an `i64(ptr)` function that makes an exit status out of the result of `main` or a
  ///        test at that address, and destroys the result.
  /// @param symbol Name of the new function.
  /// @param type Type of the result.
  /// @return The function.
  llvm::Function* emit_result_status(const std::string& symbol, TypeId type);

  /// @brief Emits kRunEntry.
  /// @return It, or `nullptr` when there is nothing to run.
  llvm::Function* emit_run_entry();

  /// @brief Ends a status function whose target returns a `Result`.
  /// @param res Result value, destroyed here.
  /// @param type Type of @p res.
  /// @param enum_id Enum of @p res.
  void emit_error_status(llvm::Value* res, TypeId type, std::uint32_t enum_id);

  // functions.cpp

  /// @brief Names the symbol of a function in object files.
  ///
  /// C names have no dot, so a function of the program called `pow` or `malloc` never replaces the
  /// one that the runtime or LLVM calls.
  /// @param fn Function; `extern` ones keep their name.
  /// @return For example `_.pow`, or `std.core.compare`.
  [[nodiscard]] static std::string symbol_name(const HirFunction& fn);

  /// @brief `declare_function`.
  /// @param fn Input parameter.
  void declare_function(const HirFunction& fn);

  /// @brief Tells whether a function has a coroutine copy beside the plain one.
  ///
  /// Every suspending function has one, also for calls. A function that only has a loop has one for
  /// `cor`, made where something starts it: only a coroutine can yield inside the loop or be
  /// cancelled there. Ordinary calls run the plain one.
  /// @param fn HIR function.
  /// @return `true` when `coro_fn_map_` holds or can declare the copy.
  [[nodiscard]] bool has_coro_copy(const HirFunction& fn) const;

  /// @brief Declares the coroutine copy (`$coro`) of a function.
  /// @param fn HIR function for which has_coro_copy() holds.
  void declare_coro_function(const HirFunction& fn);

  /// @brief Puts the CPU features that a function asks for on an LLVM function.
  /// @param lfn Plain function or coroutine copy.
  /// @param fn HIR function.
  void add_target_features(llvm::Function& lfn, const HirFunction& fn);

  /// @brief `emit_function_body`.
  /// @param fn Input parameter.
  void emit_function_body(const HirFunction& fn);

  // layout.cpp

  /// @brief Defines every nominal type stored by value inside @p id. Enum payload areas are sized
  /// with the DataLayout, which needs complete member types. Sema already rejected by-value cycles
  /// (`S0021`).
  /// @param id Input parameter.
  void ensure_sized(TypeId id);

  /// @brief Sets the LLVM body of struct @p idx after its by-value members, its fields sorted by
  ///        alignment unless its order is kept.
  /// @param idx Input parameter.
  void define_struct(std::size_t idx);
  /// @brief Where member @p index of a value of type @p type is in its LLVM type: a struct's fields
  ///        may be stored in another order.
  /// @param type Input parameter.
  /// @param index Input parameter.
  /// @return Emitted value or status.
  unsigned member_slot(TypeId type, std::uint32_t index);

  /// @brief Sets the LLVM body of enum @p idx: `{ i32 tag, [N x word] }`.
  ///
  /// The area covers the largest variant, see payload_area(). Each variant views that area as a
  /// struct of its payload types (see variant_type()).
  /// @param idx Input parameter.
  void define_enum(std::size_t idx);

  /// @brief The part of an enum or union that holds the value of one of its variants or members.
  /// @param payloads What it may hold.
  /// @return Array of words, large enough for each of @p payloads and as aligned as the one that
  ///         needs it most, at least as an `i64`.
  llvm::Type* payload_area(const std::vector<llvm::Type*>& payloads);

  /// @brief Finds a type to fill memory with, so that the memory is aligned.
  /// @param align Alignment, at least that of an `i64`.
  /// @return An integer or a vector of bytes.
  llvm::Type* word_aligned_to(llvm::Align align);

  /// @brief What whoever makes memory for a value has to know. Both follow from the target.
  struct SizeAndAlign {
    std::uint64_t size;  ///< Bytes that it takes in an array.
    std::uint64_t align; ///< Number that its address is a multiple of.
  };

  /// @brief Returns the size and alignment of a value.
  /// @param type Its type; `void` for a type without values, which takes nothing and fits anywhere.
  /// @return Both, in bytes.
  [[nodiscard]] SizeAndAlign size_and_align(llvm::Type* type) const;

  /// @brief Lowers a type for a place in memory or a parameter, where `void` cannot stand.
  ///
  /// `()` becomes an empty struct: it takes no bytes, as `size_of` says. Containers of `std` ask
  /// for as much memory as `size_of` gives, so writing even one byte for it would pass the end.
  /// @param id The type.
  /// @return The LLVM type; never `void`.
  llvm::Type* storage_type(TypeId id);

  /// @brief Loads a value from a place.
  /// @param id Its type.
  /// @param place Address of the place.
  /// @return The value; null for a `()`, as emit_expr() gives for one.
  llvm::Value* load_value(TypeId id, llvm::Value* place);

  /// @brief Returns the struct type describing the payload of variant @p v.
  /// @param v Input parameter.
  /// @return Emitted value or status.
  llvm::StructType* variant_type(const HirEnumVariant& v);

  /// @brief Returns a pointer to payload @p field inside an enum stored at @p slot.
  /// @param slot Input parameter.
  /// @param enum_id Input parameter.
  /// @param variant Input parameter.
  /// @param field Input parameter.
  /// @return Emitted value or status.
  llvm::Value* enum_payload_ptr(llvm::Value* slot, std::uint32_t enum_id, std::uint32_t variant,
                                std::uint32_t field);

  /// @brief Loads payload @p field from an enum stored at @p slot.
  /// @return Payload value, or `nullptr` for a unit payload.
  /// @param slot Input parameter.
  /// @param enum_id Input parameter.
  /// @param variant Input parameter.
  /// @param field Input parameter.
  llvm::Value* load_enum_payload(llvm::Value* slot, std::uint32_t enum_id, std::uint32_t variant,
                                 std::uint32_t field);

  /// @brief Stores @p val as payload @p field of an enum stored at @p slot.
  /// @param slot Input parameter.
  /// @param enum_id Input parameter.
  /// @param variant Input parameter.
  /// @param field Input parameter.
  /// @param val Input parameter.
  void store_enum_payload(llvm::Value* slot, std::uint32_t enum_id, std::uint32_t variant,
                          std::uint32_t field, llvm::Value* val);

  /// @brief `lower_type`.
  /// @param id Input parameter.
  /// @return Emitted value or status.
  llvm::Type* lower_type(TypeId id);
  /// @brief `is_unsigned_type`.
  /// @param id Input parameter.
  /// @return Emitted value or status.
  bool is_unsigned_type(TypeId id) const noexcept;
  /// @brief `is_float_type`.
  /// @param id Input parameter.
  /// @return Emitted value or status.
  bool is_float_type(TypeId id) const noexcept;
  /// @brief `is_bigint_type`.
  /// @param id Input parameter.
  /// @return Emitted value or status.
  bool is_bigint_type(TypeId id) const noexcept;
  /// @brief `is_bigrat_type`.
  /// @param id Input parameter.
  /// @return Emitted value or status.
  bool is_bigrat_type(TypeId id) const noexcept;
  /// @brief `is_bigfloat_type`.
  /// @param id Input parameter.
  /// @return Emitted value or status.
  bool is_bigfloat_type(TypeId id) const noexcept;

  /// @brief Returns whether @p id is an arbitrary-precision number.
  /// @param id Input parameter.
  /// @return Emitted value or status.
  bool is_big_type(TypeId id) const noexcept;

  // values.cpp

  /// @brief Spills an aggregate rvalue into a fresh entry-block slot.
  /// @param val Input parameter.
  /// @param name Input parameter.
  /// @return Emitted value or status.
  llvm::AllocaInst* spill(llvm::Value* val, const char* name);

  /// @brief `create_entry_alloca`.
  /// @param ty Input parameter.
  /// @param name Input parameter.
  /// @return Emitted value or status.
  llvm::AllocaInst* create_entry_alloca(llvm::Type* ty, std::string_view name);
  /// @brief `make_global_cstr`.
  /// @param text Input parameter.
  /// @return Emitted value or status.
  llvm::Value* make_global_cstr(std::string_view text);
  /// @brief `make_slang_str`.
  /// @param text Input parameter.
  /// @return Emitted value or status.
  llvm::Value* make_slang_str(std::string_view text);
  /// @brief A function of the runtime, declared as its C header has it.
  /// @param name Its name; one that is not in runtime_functions.def does not compile.
  /// @return What to call.
  llvm::FunctionCallee rt_fn(RuntimeName name);
  /// @brief As rt_fn(), for a name that is put together while the compiler runs.
  /// @param name Its name. The compiler stops when there is none like it.
  /// @return What to call.
  llvm::FunctionCallee rt_fn_named(std::string_view name);
  /// @brief One of LLVM's own functions.
  /// @param name Its name, such as `llvm.coro.size.i64`.
  /// @param ret What it returns.
  /// @param params What it takes.
  /// @return What to call.
  llvm::FunctionCallee llvm_fn(std::string_view name, llvm::Type* ret,
                               const std::vector<llvm::Type*>& params);

  /// @brief Returns the last line of a trap's message: where the expression being emitted is, as
  ///        `file:line:column`.
  /// @return Empty when the file is not known.
  [[nodiscard]] std::string place_line() const;

  /// @brief Returns the text of @p span on one line.
  /// @return Empty when the file is not known.
  /// @param span Input parameter.
  [[nodiscard]] std::string source_text(source::SourceSpan span) const;

  /// @brief Stops the program, and continues in a block that never runs.
  /// @param buf Message being formatted; ends with the place of the current expression and is
  ///        freed.
  /// @param code Run-time error code.
  void emit_panic(llvm::Value* buf, diag::Code code);

  /// @brief Stops the program with @p code when @p bad is true.
  /// @param bad `i1` that is true for an invalid operation.
  /// @param code Run-time error code.
  /// @param why Message printed with the code.
  void emit_trap_if(llvm::Value* bad, diag::Code code, std::string_view why);

  /// @brief Widens an index or slice bound so that it compares unsigned against a length: negative
  ///        values become too large.
  /// @param value Integer of any width.
  /// @param type Its source type.
  /// @return `iN` with `N >= 64`.
  llvm::Value* widen_index(llvm::Value* value, TypeId type);

  /// @brief Returns whether the `i64` @p limit is below the widened index @p index, or equal to it
  ///        when @p inclusive is false.
  /// @param index Input parameter.
  /// @param limit Input parameter.
  /// @param inclusive Input parameter.
  /// @return Emitted value or status.
  llvm::Value* emit_past(llvm::Value* index, llvm::Value* limit, bool inclusive);

  /// @brief Puts a value of up to 64 bits into a word, as the runtime takes numbers.
  /// @param v Value, or null for one without a size.
  /// @param ty Its type, which tells how to widen it.
  /// @return An `i64`.
  llvm::Value* coerce_to_i64(llvm::Value* v, TypeId ty);
  /// @brief Makes a position or a number of bytes out of an integer.
  /// @param v An integer of any width.
  /// @param ty Its type, which tells how to widen it.
  /// @return A `usize`.
  llvm::Value* coerce_to_size(llvm::Value* v, TypeId ty);
  /// @brief Widens a length for a function of the runtime, which takes 64 bits on every target.
  /// @param length A `usize`.
  /// @return An `i64`.
  llvm::Value* for_runtime(llvm::Value* length);
  /// @brief `emit_checked_fat_ptr`.
  /// @param fat_ptr Input parameter.
  /// @param check_gen_required Input parameter.
  /// @return Emitted value or status.
  llvm::Value* emit_checked_fat_ptr(llvm::Value* fat_ptr, bool check_gen_required);

  // statements.cpp

  /// @brief `emit_block`.
  /// @param blk Input parameter.
  void emit_block(const HirBlock& blk);
  /// @brief `emit_stmt`.
  /// @param stmt Input parameter.
  void emit_stmt(const HirStmt& stmt);
  /// @brief `emit_stmt_kind`.
  /// @param s Input parameter.
  void emit_stmt_kind(const HirLocalInit& s);
  /// @brief `emit_stmt_kind`.
  /// @param s Input parameter.
  void emit_stmt_kind(const HirAssign& s);
  /// @brief `emit_stmt_kind`.
  /// @param s Input parameter.
  void emit_stmt_kind(const HirChanSend& s);
  /// @brief `emit_stmt_kind`.
  /// @param s Input parameter.
  void emit_stmt_kind(const HirFor& s);
  /// @brief `emit_stmt_kind`.
  /// @param s Input parameter.
  void emit_stmt_kind(const HirReturn& s);
  /// @brief `emit_stmt_kind`.
  /// @param s Input parameter.
  void emit_stmt_kind(const HirBreak& s);
  /// @brief `emit_stmt_kind`.
  /// @param s Input parameter.
  void emit_stmt_kind(const HirContinue& s);
  /// @brief `emit_stmt_kind`.
  /// @param s Input parameter.
  void emit_stmt_kind(const HirYield& s);
  /// @brief `emit_stmt_kind`.
  /// @param s Input parameter.
  void emit_stmt_kind(const HirExprStmt& s);
  /// @brief `emit_stmt_kind`.
  /// @param s Input parameter.
  void emit_stmt_kind(const HirBlock& s);

  /// @brief Runs every pending cleanup and returns @p val (`nullptr` = zero).
  /// @param val Input parameter.
  void emit_return(llvm::Value* val);

  /// @brief Runs the cleanups owed on the way to @p bb and jumps there.
  /// @param bb Input parameter.
  /// @param cleanup_depth Input parameter.
  void emit_jump(llvm::BasicBlock* bb, std::size_t cleanup_depth);

  /// @brief `find_control_target`.
  /// @param label Input parameter.
  /// @param must_be_loop Input parameter.
  /// @return Emitted value or status.
  ControlTarget* find_control_target(std::string_view label, bool must_be_loop) noexcept;
  /// @brief Returns the address of a place.
  /// @param expr The place.
  /// @return Null when it has none: a value, or a field of a packed struct.
  llvm::Value* emit_lvalue_ptr(const HirExpr* expr);
  /// @brief Returns the address of the struct or tuple that has a field.
  /// @param field Access to the field.
  /// @return Null when it has none.
  llvm::Value* field_base(const HirField& field);
  /// @brief `emit_assign`.
  /// @param a Input parameter.
  void emit_assign(const HirAssign& a);

  /// @brief Stores @p val at @p ptr after destroying what @p target held.
  /// @param target Input parameter.
  /// @param ptr Input parameter.
  /// @param val Input parameter.
  void emit_replace(const HirExpr& target, llvm::Value* ptr, llvm::Value* val);

  /// @brief Stores the value of `[value; count]` into every element at @p slot.
  /// @param each_anew Evaluates @p value once for each element.
  /// @param slot Input parameter.
  /// @param value Input parameter.
  /// @param count Input parameter.
  void fill_array(llvm::Value* slot, const HirExpr& value, std::uint64_t count, bool each_anew);

  // control_flow.cpp

  /// @brief `emit_for`.
  /// @param f Input parameter.
  void emit_for(const HirFor& f);
  /// @brief `emit_if`.
  /// @param hi Input parameter.
  /// @param res_ty Input parameter.
  /// @return Emitted value or status.
  llvm::Value* emit_if(const HirIf& hi, TypeId res_ty);

  /// @brief Binds a match variable to the payload at @p ptr.
  /// @param owned `true` when the arm owns the payload and hands it over.
  /// @param id Input parameter.
  /// @param ptr Input parameter.
  void bind_matched(LocalId id, llvm::Value* ptr, bool owned);

  /// @brief Schedules the parts of an owned scrutinee that @p arm leaves unnamed for destruction at
  ///        the end of the arm.
  /// @param hm Input parameter.
  /// @param arm Input parameter.
  /// @param place Input parameter.
  void own_unbound_payload(const HirMatch& hm, const HirMatchArm& arm, llvm::Value* place);

  /// @brief `emit_match`.
  /// @param hm Input parameter.
  /// @param res_ty Input parameter.
  /// @return Emitted value or status.
  llvm::Value* emit_match(const HirMatch& hm, TypeId res_ty);
  /// @brief `emit_block_expr`.
  /// @param label Input parameter.
  /// @param blk Input parameter.
  /// @param res_ty Input parameter.
  /// @return Emitted value or status.
  llvm::Value* emit_block_expr(std::string_view label, const HirBlock* blk, TypeId res_ty);
  /// @brief `emit_region_expr`.
  /// @param re Input parameter.
  /// @param res_ty Input parameter.
  /// @return Emitted value or status.
  llvm::Value* emit_region_expr(const HirRegionExpr& re, TypeId res_ty);

  // expressions.cpp

  /// @brief `emit_expr`.
  /// @param expr Input parameter.
  /// @return Emitted value or status.
  llvm::Value* emit_expr(const HirExpr* expr);
  /// @brief Emits @p node, which is now the current expression.
  /// @param node Input parameter.
  /// @return Emitted value or status.
  llvm::Value* emit_expr_kind(const HirExpr& node);

  /// @brief Emits `target[start..end]` with its bounds checks.
  /// @param e Input parameter.
  /// @return Emitted value or status.
  llvm::Value* emit_slice(const HirSlice& e);
  /// @brief Stops with `RT0020` when byte @p at of a text is inside a character.
  /// @param text Input parameter.
  /// @param length Input parameter.
  /// @param at Input parameter.
  void emit_text_cut(llvm::Value* text, llvm::Value* length, llvm::Value* at);

  /// @brief Emits `place.&`.
  /// @param e Input parameter.
  /// @param type Input parameter.
  /// @return Emitted value or status.
  llvm::Value* emit_addr_of(const HirAddrOf& e, TypeId type);

  /// @brief Emits `value?`, which returns early on an error.
  /// @param e Input parameter.
  /// @param type Input parameter.
  /// @return Emitted value or status.
  llvm::Value* emit_try(const HirTry& e, TypeId type);

  /// @brief Emits an enum value from its variant and payload.
  /// @param e Input parameter.
  /// @return Emitted value or status.
  llvm::Value* emit_enum_lit(const HirEnumLit& e);

  /// @brief Makes one constant of an array whose elements are all constants, which takes time in
  ///        proportion to its length; inserting them one by one takes the square of that.
  /// @param elements Value of each element.
  /// @param type Type of the array.
  /// @return The array, or null if an element is known only when the program runs.
  static llvm::Constant* constant_array(std::span<llvm::Value* const> elements, llvm::Type* type);

  /// @brief Writes `[a, b]` to memory without building the whole array as a value first.
  /// @param slot Memory for the array.
  /// @param e The literal; not of the form `[value; length]`.
  /// @param type Type of the array.
  void store_array_lit(llvm::Value* slot, const HirArrayLit& e, TypeId type);

  /// @brief Emits `[a, b]` and `[value; length]`.
  /// @param e Input parameter.
  /// @param type Input parameter.
  /// @return Emitted value or status.
  llvm::Value* emit_array_lit(const HirArrayLit& e, TypeId type);

  /// @brief Gives a fresh value an address for `.&` or slicing.
  ///
  /// The value lives until the end of the statement, or of the block when it directly initializes a
  /// variable.
  /// @param expr Input parameter.
  /// @return Emitted value or status.
  llvm::Value* emit_referent(const HirExpr* expr);

  /// @brief Evaluates @p expr only to look at its value.
  ///
  /// Unlike emit_expr(), which hands ownership of fresh values to the caller, this destroys them
  /// when the current statement ends.
  /// @param expr Input parameter.
  /// @return Emitted value or status.
  llvm::Value* emit_borrow(const HirExpr* expr);

  /// @brief Evaluates a loop or branch condition and drops its temporaries.
  /// @param expr Input parameter.
  /// @return Emitted value or status.
  llvm::Value* emit_condition(const HirExpr* expr);

  /// @brief Returns whether evaluating @p expr can neither jump nor panic.
  /// @param expr Input parameter.
  /// @return Emitted value or status.
  static bool is_trivial_operand(const HirExpr* expr);

  /// @brief Evaluates operands whose ownership the caller takes over together.
  ///
  /// An operand already evaluated is destroyed if a later one leaves the expression early, for
  /// example through `?`.
  /// @param exprs The operands.
  /// @param order Order to evaluate them in; see in_order().
  /// @return One value per operand (`nullptr` for missing or unit operands).
  std::vector<llvm::Value*> emit_operands(const std::vector<std::unique_ptr<HirExpr>>& exprs,
                                          const std::vector<std::uint32_t>& order = {});

  // constants.cpp

  /// @brief Emits an integer literal of any number type.
  /// @param e Input parameter.
  /// @param type Input parameter.
  /// @return Emitted value or status.
  llvm::Value* emit_int_lit(const HirIntLit& e, TypeId type);

  /// @brief Emits a constant, or a function used as a value.
  /// @param e Input parameter.
  /// @param expr Input parameter.
  /// @return Emitted value or status.
  llvm::Value* emit_global_ref(const HirGlobalRef& e, const HirExpr* expr);

  /// @brief Returns the constant array an expression names, if any.
  /// @param expr Input parameter.
  /// @return Emitted value or status.
  const HirConst* const_array(const HirExpr& expr) const;

  /// @brief Returns the read-only global that holds a constant array.
  /// @param c Input parameter.
  /// @return Emitted value or status.
  llvm::GlobalVariable* const_array_global(const HirConst& c);

  /// @brief `emit_const_value`.
  /// @param c Input parameter.
  /// @return Emitted value or status.
  llvm::Value* emit_const_value(const HirConst& c);

  // operators.cpp

  /// @brief `emit_unary`.
  /// @param u Input parameter.
  /// @param res_ty Input parameter.
  /// @return Emitted value or status.
  llvm::Value* emit_unary(const HirUnary& u, TypeId res_ty);

  /// @brief `emit_binary`.
  /// @param b Input parameter.
  /// @param res_ty Input parameter.
  /// @return Emitted value or status.
  llvm::Value* emit_binary(const HirBinary& b, TypeId res_ty);

  /// @brief Turns a three-way comparison result into a boolean.
  /// @param op Comparison operator.
  /// @param cmp `i32` that is negative, zero, or positive.
  /// @return `i1` outcome of `cmp op 0`.
  llvm::Value* emit_ordering(ast::BinaryOp op, llvm::Value* cmp);

  /// @brief `emit_binary_values`.
  /// @param op Input parameter.
  /// @param operand_ty Input parameter.
  /// @param lhs Input parameter.
  /// @param rhs Input parameter.
  /// @return Emitted value or status.
  llvm::Value* emit_binary_values(ast::BinaryOp op, TypeId operand_ty, llvm::Value* lhs,
                                  llvm::Value* rhs);

  /// @brief A result, and whether it is the wrong one.
  struct Overflowing {
    llvm::Value* value;     ///< Low bits of the result.
    llvm::Value* overflows; ///< `i1`: the result did not fit.
  };

  /// @brief `+`, `-`, or `*` of integers, with whether the result fits.
  /// @param op Input parameter.
  /// @param is_unsigned Input parameter.
  /// @param lhs Input parameter.
  /// @param rhs Input parameter.
  /// @return Emitted value or status.
  Overflowing emit_overflowing(ast::BinaryOp op, bool is_unsigned, llvm::Value* lhs,
                               llvm::Value* rhs);

  /// @brief Stops the program when a result does not fit.
  /// @param overflows `i1` condition.
  /// @param type Integer type of the result.
  /// @param symbol Operator as written.
  void emit_overflow_trap(llvm::Value* overflows, TypeId type, std::string_view symbol);

  /// @brief `+`, `-`, or `*` of integers as the operator means it: checked with
  ///        EmitOptions::overflow_checks, otherwise it wraps.
  /// @param op Input parameter.
  /// @param type Input parameter.
  /// @param lhs Input parameter.
  /// @param rhs Input parameter.
  /// @param symbol Input parameter.
  /// @return Emitted value or status.
  llvm::Value* emit_arithmetic(ast::BinaryOp op, TypeId type, llvm::Value* lhs, llvm::Value* rhs,
                               std::string_view symbol);

  /// @brief Integer `/` or `%`. A zero divisor stops the program. The smallest value divided by -1
  ///        is an overflow, as for the other operators.
  /// @param lhs Input parameter.
  /// @param rhs Input parameter.
  /// @param operand_ty Input parameter.
  /// @param remainder Input parameter.
  /// @return Emitted value or status.
  llvm::Value* emit_int_divide(llvm::Value* lhs, llvm::Value* rhs, TypeId operand_ty,
                               bool remainder);

  /// @brief Tells whether a signed integer is the smallest of its type.
  /// @param value Input parameter.
  /// @return Emitted value or status.
  llvm::Value* emit_is_least(llvm::Value* value);

  /// @brief Integer `**`. A negative exponent stops the program, and so does a result that does not
  ///        fit, as for emit_arithmetic().
  /// @param base Value of any width.
  /// @param exp Exponent of the same type.
  /// @param operand_ty Type of both.
  /// @return Emitted value or status.
  llvm::Value* emit_int_power(llvm::Value* base, llvm::Value* exp, TypeId operand_ty);

  /// @brief Shift by any amount. Amounts of the width or more (negative ones count as huge) shift
  ///        everything out, leaving 0 or the sign.
  /// @param lhs Input parameter.
  /// @param rhs Input parameter.
  /// @param right Input parameter.
  /// @param is_unsigned Input parameter.
  /// @return Emitted value or status.
  llvm::Value* emit_shift(llvm::Value* lhs, llvm::Value* rhs, bool right, bool is_unsigned);

  // integer_builtins.cpp

  /// @brief Makes an `Option`.
  /// @param option Type `Option![T]`.
  /// @param value The `T`; not read when @p is_none.
  /// @param is_none `i1`: make a `None`.
  /// @return Emitted value or status.
  llvm::Value* emit_option(TypeId option, llvm::Value* value, llvm::Value* is_none);

  /// @brief Emits `checked_add`, `wrapping_add`, `checked_as` and so on.
  /// @return `std::nullopt` for a call of something else.
  /// @param call Input parameter.
  /// @param res_ty Input parameter.
  std::optional<llvm::Value*> emit_integer_builtin(const HirCall& call, TypeId res_ty);

  // conversions.cpp

  /// @brief Creates a `bigfloat` of default precision from an `f64`.
  /// @param value Input parameter.
  /// @return Emitted value or status.
  llvm::Value* emit_to_bigfloat(llvm::Value* value);

  /// @brief Creates a `bigrat` or `bigfloat` from a borrowed `bigint`.
  /// @param big Input parameter.
  /// @param dst_ty Input parameter.
  /// @return Emitted value or status.
  llvm::Value* emit_from_bigint(llvm::Value* big, TypeId dst_ty);

  /// @brief Like emit_from_bigint(), but also destroys @p big.
  /// @param big Input parameter.
  /// @param dst_ty Input parameter.
  /// @return Emitted value or status.
  llvm::Value* emit_from_bigint_temp(llvm::Value* big, TypeId dst_ty);

  /// @brief Converts between arbitrary-precision and other numbers.
  /// @param src Borrowed source value.
  /// @param src_ty Type of @p src.
  /// @param dst_ty Target type; sema allowed the combination.
  /// @return New value of type @p dst_ty.
  llvm::Value* emit_big_cast(llvm::Value* src, TypeId src_ty, TypeId dst_ty);

  /// @brief Converts an integer of more than 128 bits to the nearest `f32` or `f64`, or an
  /// infinity.
  /// @param src The integer.
  /// @param type The float type.
  /// @param is_unsigned Whether its highest bit is no sign.
  /// @return The float.
  llvm::Value* emit_wide_to_float(llvm::Value* src, llvm::Type* type, bool is_unsigned);

  /// @brief `emit_cast`.
  /// @param c Input parameter.
  /// @param dst_ty Input parameter.
  /// @return Emitted value or status.
  llvm::Value* emit_cast(const HirCast& c, TypeId dst_ty);

  // closures.cpp

  /// @brief Binds the captured variables of a closure from its environment.
  /// @param fn Input parameter.
  void emit_capture_unpack(const HirFunction& fn);

  /// @brief Allocates a shared box.
  /// @param type Type of its payload.
  /// @param destroy `void(ptr)` destructor, or `nullptr`.
  /// @return Payload address.
  llvm::Value* emit_shared_new(llvm::Type* type, llvm::Function* destroy);

  /// @brief Returns the `void(ptr)` destructor of a closure environment.
  /// @return `nullptr` when the environment owns nothing.
  /// @param e Input parameter.
  /// @param env_ty Input parameter.
  llvm::Function* capture_env_dtor(const HirClosure& e, llvm::StructType* env_ty);

  /// @brief Builds a closure value that owns a share of its environment.
  /// @param e Input parameter.
  /// @return Emitted value or status.
  llvm::Value* emit_closure(const HirClosure& e);

  // dynamic_values.cpp

  /// @brief `fnv1a64`.
  /// @param s Input parameter.
  /// @return Emitted value or status.
  static std::uint64_t fnv1a64(std::string_view s) noexcept;
  /// @brief `get_type_desc`.
  /// @param ty Input parameter.
  /// @return Emitted value or status.
  llvm::Value* get_type_desc(TypeId ty);

  /// @brief Returns whether an `Any` keeps a value of type @p id in a box.
  /// @param id Input parameter.
  /// @return Emitted value or status.
  bool is_boxed_in_any(TypeId id);

  /// @brief `emit_box_any`.
  /// @param box Input parameter.
  /// @return Emitted value or status.
  llvm::Value* emit_box_any(const HirBoxAny& box);
  /// @brief `emit_union_wrap`.
  /// @param uw Input parameter.
  /// @param union_ty Input parameter.
  /// @return Emitted value or status.
  llvm::Value* emit_union_wrap(const HirUnionWrap& uw, TypeId union_ty);

  /// @brief Returns the table of @p type's methods for @p iface.
  /// @param type Input parameter.
  /// @param iface Input parameter.
  /// @return Emitted value or status.
  llvm::Constant* interface_table(TypeId type, TypeId iface);
  /// @brief `emit_interface_value`.
  /// @param made Input parameter.
  /// @param type Input parameter.
  /// @return Emitted value or status.
  llvm::Value* emit_interface_value(const HirInterfaceValue& made, TypeId type);
  /// @brief Calls through the table in the first of @p args; the last is the region.
  /// @param call Input parameter.
  /// @param args Input parameter.
  /// @param starts_task Whether `cor` makes the call, see Coroutines::fn_descriptor().
  /// @return Emitted value or status.
  llvm::Value* emit_interface_call(const HirCall& call, std::vector<llvm::Value*> args,
                                   bool starts_task = false);

  struct Operands;
  std::vector<Operands*> operands_; ///< Those being computed, outermost first.
};

} // namespace slang::codegen

#endif // SLANG_LIB_CODEGEN_IR_EMITTER_IMPL_HPP
