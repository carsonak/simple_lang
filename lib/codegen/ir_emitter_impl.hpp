/// @file
/// @brief Lowering of one module to LLVM IR, implemented by subject in several
///        files.

#ifndef SLANG_LIB_CODEGEN_IR_EMITTER_IMPL_HPP
#define SLANG_LIB_CODEGEN_IR_EMITTER_IMPL_HPP

#include "slang/codegen/ir_emitter.hpp"
#include "slang/diag/diagnostic.hpp"
#include "slang/hir/expressions.hpp"
#include "slang/hir/module.hpp"
#include "emitter_state.hpp"
#include "scope_exits.hpp"

#include <llvm/IR/BasicBlock.h>
#include <llvm/IR/Constants.h>
#include <llvm/IR/DIBuilder.h>
#include <llvm/IR/DebugInfoMetadata.h>
#include <llvm/IR/DerivedTypes.h>
#include <llvm/IR/Function.h>
#include <llvm/IR/IRBuilder.h>
#include <llvm/IR/LLVMContext.h>
#include <llvm/IR/Module.h>
#include <llvm/IR/GlobalVariable.h>
#include <llvm/IR/Instructions.h>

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
class IrEmitter : private EmitterState {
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

private:
    /// @brief Emits an internal helper function without disturbing the current one.
    /// @param name Symbol name.
    /// @param ret Return type.
    /// @param params Parameter types.
    /// @param body Emits the body into the new function's entry block; must
    ///        terminate it.
    /// @return The finished function.
    template <typename Body>
    llvm::Function* emit_helper_fn(const std::string& name, llvm::Type* ret,
                                   std::vector<llvm::Type*> params, Body body)
    {
        auto* fn = llvm::Function::Create(
            llvm::FunctionType::get(ret, params, false),
            llvm::Function::InternalLinkage, name, mod_);
        const auto saved_ip = builder_.saveIP();
        const auto saved_loc = builder_.getCurrentDebugLocation();
        llvm::Function* const saved_fn = cur_llvm_fn_;
        cur_llvm_fn_ = fn;
        builder_.SetInsertPoint(llvm::BasicBlock::Create(ctx_, "entry", fn));
        builder_.SetCurrentDebugLocation(llvm::DebugLoc());
        body(fn);
        cur_llvm_fn_ = saved_fn;
        builder_.restoreIP(saved_ip);
        builder_.SetCurrentDebugLocation(saved_loc);
        return fn;
    }

    /// @brief Switches on the tag at @p ptr and lets @p drop_one destroy the
    ///        content of each of the @p count variants.
    template <typename DropOne>
    void emit_drop_variants(llvm::Value* ptr, llvm::Type* ty, std::size_t count,
                            DropOne drop_one)
    {
        llvm::Value* tag = builder_.CreateLoad(
            i32_ty_, builder_.CreateStructGEP(ty, ptr, 0));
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

    /// @brief Emits an `i64()` function that calls a function of the program and
    ///        turns its result into an exit status.
    /// @param symbol Name of the new function.
    /// @param target `main` or a test.
    llvm::Function* emit_status_function(const std::string& symbol,
                                         const std::string& target);

    /// @brief Emits kRunEntry.
    /// @return It, or `nullptr` when there is nothing to run.
    llvm::Function* emit_run_entry();

    /// @brief Ends a status function whose target returns a `Result`.
    /// @param res Result value, destroyed here.
    /// @param type Type of @p res.
    /// @param enum_id Enum of @p res.
    void emit_error_status(llvm::Value* res, TypeId type, std::uint32_t enum_id);

    /// @brief Names the symbol of a function in object files.
    ///
    /// C names have no dot, so a function of the program called `pow` or
    /// `malloc` never replaces the one that the runtime or LLVM calls.
    /// @param fn Function; `extern` ones keep their name.
    /// @return For example `_.pow`, or `std.core.compare`.
    [[nodiscard]] static std::string symbol_name(const HirFunction& fn);

    void declare_function(const HirFunction& fn);
    void emit_function_body(const HirFunction& fn);

    /// @brief Emits the bodies of functions, and removes the ones left out.
    /// @param all Every function; otherwise only those that the code emitted so far
    ///        leads to.
    void emit_function_bodies(bool all);

    /// @brief Describes a source file for DWARF.
    /// @param path Path as given to the compiler.
    /// @return Debug metadata node.
    llvm::DIFile* create_di_file(const std::filesystem::path& path);

    /// @brief Records the first internal lowering failure; emit() returns it.
    void report_internal_error(std::string msg);

    /// @brief Returns whether the current block already ends in a jump or return.
    bool is_terminated() const;

    // layout.cpp

    /// @brief Defines every nominal type stored by value inside @p id.
    /// Enum payload areas are sized with the DataLayout, which needs complete
    /// member types. Sema already rejected by-value cycles (`S0021`).
    void ensure_sized(TypeId id);

    /// @brief Sets the LLVM body of struct @p idx after its by-value members,
    ///        its fields sorted by alignment unless its order is kept.
    void define_struct(std::size_t idx);
    /// @brief Where member @p index of a value of type @p type is in its LLVM
    ///        type: a struct's fields may be stored in another order.
    unsigned member_slot(TypeId type, std::uint32_t index);

    /// @brief Sets the LLVM body of enum @p idx: `{ i32 tag, [N x i64] }`.
    ///
    /// N covers the largest variant. Each variant views that area as a struct
    /// of its payload types (see variant_type()).
    void define_enum(std::size_t idx);

    /// @brief Lowers a type for use as a member; unit becomes a placeholder byte.
    llvm::Type* storage_type(TypeId id);

    /// @brief Returns the struct type describing the payload of variant @p v.
    llvm::StructType* variant_type(const HirEnumVariant& v);

    /// @brief Returns a pointer to payload @p field inside an enum stored at @p slot.
    llvm::Value* enum_payload_ptr(llvm::Value* slot, std::uint32_t enum_id,
                                  std::uint32_t variant, std::uint32_t field);

    /// @brief Loads payload @p field from an enum stored at @p slot.
    /// @return Payload value, or `nullptr` for a unit payload.
    /// @note The payload area is only 8-byte aligned, so loads say so explicitly.
    llvm::Value* load_enum_payload(llvm::Value* slot, std::uint32_t enum_id,
                                   std::uint32_t variant, std::uint32_t field);

    /// @brief Stores @p val as payload @p field of an enum stored at @p slot.
    void store_enum_payload(llvm::Value* slot, std::uint32_t enum_id,
                            std::uint32_t variant, std::uint32_t field,
                            llvm::Value* val);

    /// @brief Alignment guaranteed for @p ty inside an 8-byte-aligned payload area.
    llvm::Align payload_align(llvm::Type* ty) const;

    llvm::Type* lower_type(TypeId id);
    bool is_unsigned_type(TypeId id) const noexcept;
    bool is_float_type(TypeId id) const noexcept;
    bool is_bigint_type(TypeId id) const noexcept;
    bool is_bigrat_type(TypeId id) const noexcept;
    bool is_bigfloat_type(TypeId id) const noexcept;

    /// @brief Returns whether @p id is an arbitrary-precision number.
    bool is_big_type(TypeId id) const noexcept;

    // values.cpp

    /// @brief Spills an aggregate rvalue into a fresh entry-block slot.
    llvm::AllocaInst* spill(llvm::Value* val, const char* name);

    llvm::AllocaInst* create_entry_alloca(llvm::Type* ty,
                                          std::string_view name);
    llvm::Value* make_global_cstr(std::string_view text);
    llvm::Value* make_slang_str(std::string_view text);
    llvm::FunctionCallee rt_fn(std::string_view name, llvm::Type* ret,
                               std::vector<llvm::Type*> params);

    /// @brief Returns whether @p id travels through a 64-bit word as a heap box.
    ///
    /// Besides large values this boxes every owning type that is not a plain
    /// handle, so that a zero word always means "no value" for owning types.
    bool is_boxed_word(TypeId id);

    /// @brief Packs any value into the 64-bit word used by channels and tasks.
    ///
    /// Values up to 8 bytes are stored inline; larger ones move to a heap box
    /// that decode_word() frees.
    llvm::Value* encode_word(llvm::Value* val, TypeId id);

    /// @brief Unpacks a word made by encode_word(), freeing its box if it has one.
    /// @note A null box (closed channel, cancelled task) yields a zero value.
    llvm::Value* decode_word(llvm::Value* word, TypeId id);

    /// @brief Returns the destructor for an unclaimed word of type @p id.
    /// @return `void(i64)` function, or `nullptr` when the word owns nothing.
    llvm::Function* word_dtor(TypeId id);

    /// @brief Panics when an owning value of type @p id is missing from @p word.
    ///
    /// Other types read as zero then, but a zeroed owner would later run its
    /// destructor on a resource it never had.
    void emit_require_word(llvm::Value* word, TypeId id, std::string_view why);

    /// @brief Returns the last line of a trap's message: where the expression
    ///        being emitted is, as `file:line:column`.
    /// @return Empty when the file is not known.
    [[nodiscard]] std::string place_line() const;

    /// @brief Returns the text of @p span on one line.
    /// @return Empty when the file is not known.
    [[nodiscard]] std::string source_text(source::SourceSpan span) const;

    /// @brief Stops the program, and continues in a block that never runs.
    /// @param buf Message being formatted; ends with the place of the current
    ///        expression and is freed.
    /// @param code Run-time error code.
    void emit_panic(llvm::Value* buf, diag::Code code);

    /// @brief Emits `panic(message)`.
    void emit_panic_call(const HirCall& call);

    /// @brief Emits `assert(condition)` or `check(condition)`.
    ///
    /// When it fails, the text of the condition is printed, and for a
    /// comparison also both values.
    void emit_assert_call(const HirCall& call);

    /// @brief Stops the program with @p code when @p bad is true.
    /// @param bad `i1` that is true for an invalid operation.
    /// @param code Run-time error code.
    /// @param why Message printed with the code.
    void emit_trap_if(llvm::Value* bad, diag::Code code,
                      std::string_view why);

    /// @brief Widens an index or slice bound so that it compares unsigned
    ///        against a length: negative values become too large.
    /// @param value Integer of any width.
    /// @param type Its source type.
    /// @return `iN` with `N >= 64`.
    llvm::Value* widen_index(llvm::Value* value, TypeId type);

    /// @brief Returns whether the `i64` @p limit is below the widened index
    ///        @p index, or equal to it when @p inclusive is false.
    llvm::Value* emit_past(llvm::Value* index, llvm::Value* limit,
                           bool inclusive);

    llvm::Value* coerce_to_i64(llvm::Value* v, TypeId ty);
    llvm::Value* coerce_from_i64(llvm::Value* word, TypeId ty);
    llvm::Value* emit_checked_fat_ptr(llvm::Value* fat_ptr,
                                      bool check_gen_required);

    // cleanup.cpp

    /// @brief Returns the address of the value bound to local @p id.
    llvm::Value* local_ptr(LocalId id);

    /// @brief Binds local @p id to a value that stays owned by the place @p ptr.
    void alias_local(LocalId id, llvm::Value* ptr);

    /// @brief Creates an ownership flag that is clear on function entry.
    llvm::AllocaInst* create_flag();

    void set_flag(llvm::AllocaInst* flag, bool value);

    /// @brief Registers the destruction of @p ptr with the current scope.
    void push_drop(TypeId type, llvm::Value* ptr, llvm::AllocaInst* flag,
                   bool is_temporary = false);

    /// @brief Takes ownership of the value just stored in local @p id, if the
    ///        binding owns its value at all.
    /// @param is_present Optional `i1` that tells whether there is a value.
    void own_local(LocalId id, llvm::Value* is_present = nullptr);

    /// @brief Binds local @p id to the value at @p ptr, which keeps owning it.
    ///
    /// Numbers and shared handles are duplicated, other owning types aliased,
    /// and plain data copied.
    void bind_borrowed(LocalId id, llvm::Value* ptr, llvm::Align align);

    /// @brief Calls a runtime function that retains or destroys a handle.
    /// @param fn Symbol from handle_clone_fn() or handle_drop_fn().
    /// @param val Handle; a function value or an `Any` is passed as its parts.
    /// @param type Type of @p val.
    void emit_handle_call(std::string_view fn, llvm::Value* val, TypeId type);

    /// @brief Duplicates a number or shared handle.
    llvm::Value* emit_clone(llvm::Value* val, TypeId type);

    /// @brief Destroys the value of type @p type stored at @p ptr.
    /// @param region Active region handed to destructors that allocate.
    void emit_drop_at(llvm::Value* ptr, TypeId type, llvm::Value* region);

    /// @brief Returns `void(ptr value)` destroying a value kept in a region.
    llvm::Function* region_dtor(TypeId type);

    /// @brief Returns `void(ptr value, ptr region)` destroying an aggregate.
    ///
    /// A struct's own `drop` runs first, then its members in declaration order.
    llvm::Function* drop_glue(TypeId type);

    /// @brief Emits the body of drop_glue() for @p type at @p ptr.
    void emit_drop_members(TypeId type, llvm::Value* ptr, llvm::Value* region);

    /// @brief Destroys every element of the array at @p ptr, first to last.
    void emit_drop_array(const ArrayType& at, llvm::Value* ptr,
                         llvm::Value* region);

    /// @brief Emits the work of one cleanup entry at the current position.
    void emit_cleanup(const Cleanup& c);

    /// @brief Emits all cleanups above @p depth for a jump, newest first.
    /// @note The stack is unchanged afterwards: other paths still owe the work.
    void emit_cleanups_for_jump(std::size_t depth);

    /// @brief Ends the scope that started at @p depth.
    void pop_cleanups(std::size_t depth);

    /// @brief Destroys the temporaries registered since @p depth, keeping
    ///        variables declared meanwhile.
    void end_statement(std::size_t depth);

    /// @brief Keeps a fresh value alive until its statement (or block) ends.
    /// @param val Owned value of type @p type.
    /// @param is_temporary `false` to keep it until the enclosing block ends.
    /// @return Slot holding the value, and its ownership flag.
    std::pair<llvm::AllocaInst*, llvm::AllocaInst*>
    hold_temporary(llvm::Value* val, TypeId type, bool is_temporary = true);

    // relocation.cpp

    /// @brief Returns how many region blocks of this function are open.
    [[nodiscard]] std::size_t open_region_count() const;

    /// @brief Copies what @p val owns out of the given regions into @p to.
    /// @param val Value being moved.
    /// @param type Its type.
    /// @param leaving Slots holding the regions it is moving out of.
    /// @param to Region that receives it, or null for the heap.
    /// @return The value, with its region memory replaced.
    llvm::Value* relocate_value(llvm::Value* val, TypeId type,
                                const std::vector<llvm::Value*>& leaving,
                                llvm::Value* to);

    /// @brief Prepares a value carried by a jump out of region blocks.
    /// @param val Value being carried.
    /// @param type Its type.
    /// @param depth Cleanup depth of the jump's target.
    /// @return The value, safe to use after the regions have ended.
    llvm::Value* relocate_for_exit(llvm::Value* val, TypeId type,
                                   std::size_t depth);

    /// @brief Prepares a value assigned to a place that may outlive the region
    ///        it was built in.
    ///
    /// A variable declared outside some region blocks gets the value in its own
    /// region. A place reached through a pointer or slice has an unknown
    /// lifetime, so the value goes to the heap, which outlives everything.
    /// @param val Value being stored.
    /// @param type Its type.
    /// @param target Place it is stored in.
    /// @return The value, safe to keep in @p target.
    llvm::Value* relocate_for_store(llvm::Value* val, TypeId type,
                                    const HirExpr& target);

    /// @brief Copies owned arguments out of this function's region blocks when
    ///        the callee may store them through a `*mut` argument.
    ///
    /// The callee's body is not looked at (rule 9): any value it takes may end
    /// up in any place it can change. A place lent with `x.&mut` keeps the
    /// region of `x`; one behind another pointer gets the heap.
    /// @param exprs Argument expressions.
    /// @param vals Their values, replaced where memory moves.
    void relocate_call_args(const std::vector<std::unique_ptr<HirExpr>>& exprs,
                            std::vector<llvm::Value*>& vals);

    /// @brief Returns the number of region blocks open where the place's
    ///        storage was declared, or nothing when it is behind a pointer.
    [[nodiscard]] std::optional<std::size_t>
    place_region_depth(const HirExpr& target) const;

    /// @brief Moves a value out of the region blocks opened after @p depth.
    /// @param val Value being moved.
    /// @param type Its type.
    /// @param depth Open blocks that outlive the destination; nothing means
    ///        the destination may outlive all of them, so it gets the heap.
    /// @return The value, with its memory in the destination's region.
    llvm::Value* relocate_out_of_open(llvm::Value* val, TypeId type,
                                      std::optional<std::size_t> depth);

    /// @brief Moves what the value at @p ptr owns out of the region @p from.
    void emit_relocate_at(llvm::Value* ptr, TypeId type, llvm::Value* from,
                          llvm::Value* to);

    /// @brief Returns `void(ptr value, ptr from, ptr to)` relocating an
    ///        aggregate or container.
    llvm::Function* relocate_glue(TypeId type);

    /// @brief Emits the body of relocate_glue() for @p type at @p ptr.
    void emit_relocate_members(TypeId type, llvm::Value* ptr,
                               llvm::Value* from, llvm::Value* to);

    /// @brief Emits `r.alloc(value)`: moves the value into the active region
    ///        and has the region destroy it when it ends.
    /// @param call Call of `__slang_region_alloc` with `r` and the value.
    /// @return Pointer to the value in the region.
    llvm::Value* emit_region_alloc(const HirCall& call);

    // statements.cpp

    void emit_block(const HirBlock& blk);
    void emit_stmt(const HirStmt& stmt);
    void emit_stmt_kind(const HirLocalInit& s);
    void emit_stmt_kind(const HirAssign& s);
    void emit_stmt_kind(const HirChanSend& s);
    void emit_stmt_kind(const HirFor& s);
    void emit_stmt_kind(const HirReturn& s);
    void emit_stmt_kind(const HirBreak& s);
    void emit_stmt_kind(const HirContinue& s);
    void emit_stmt_kind(const HirYield& s);
    void emit_stmt_kind(const HirExprStmt& s);
    void emit_stmt_kind(const HirBlock& s);

    /// @brief Runs every pending cleanup and returns @p val (`nullptr` = zero).
    void emit_return(llvm::Value* val);

    /// @brief Runs the cleanups owed on the way to @p bb and jumps there.
    void emit_jump(llvm::BasicBlock* bb, std::size_t cleanup_depth);

    ControlTarget* find_control_target(std::string_view label,
                                       bool must_be_loop) noexcept;
    /// @brief Returns the address of a place.
    /// @param expr The place.
    /// @return Null when it has none: a value, or a field of a packed struct.
    llvm::Value* emit_lvalue_ptr(const HirExpr* expr);
    /// @brief Returns the address of the struct or tuple that has a field.
    /// @param field Access to the field.
    /// @return Null when it has none.
    llvm::Value* field_base(const HirField& field);
    void emit_assign(const HirAssign& a);

    // packed.cpp

    /// @brief Returns the integer that covers the bytes of a packed struct.
    /// @param type LLVM type of the struct.
    llvm::IntegerType* packed_word_type(llvm::Type* type);
    /// @brief Returns the bits of a value that a packed struct can hold.
    /// @param value The value.
    /// @param type Its type.
    llvm::Value* value_to_bits(llvm::Value* value, TypeId type);
    /// @brief Undoes value_to_bits().
    /// @param bits Integer as wide as the type.
    /// @param type Type of the result.
    llvm::Value* bits_to_value(llvm::Value* bits, TypeId type);
    /// @brief Takes a field out of the bytes of a packed struct.
    /// @param word All of them, as one integer.
    /// @param offset Bits before the field.
    /// @param type Type of the field.
    llvm::Value* field_of_word(llvm::Value* word, std::uint32_t offset,
                               TypeId type);
    /// @brief Reads a field of a packed struct.
    /// @param field Access to the field.
    /// @param owner The struct.
    /// @param type Type of the field.
    llvm::Value* emit_packed_field(const HirField& field,
                                   const HirStruct& owner, TypeId type);
    /// @brief Builds a packed struct from its fields.
    /// @param e The literal.
    llvm::Value* emit_packed_literal(const HirStructLit& e);
    /// @brief Assigns to a field of a packed struct, leaving the others alone.
    /// @param a Assignment whose target is such a field.
    void emit_packed_assign(const HirAssign& a);

    /// @brief Stores @p val at @p ptr after destroying what @p target held.
    void emit_replace(const HirExpr& target, llvm::Value* ptr, llvm::Value* val);

    /// @brief Stores the value of `[value; count]` into every element at
    ///        @p slot.
    /// @param each_anew Evaluates @p value once for each element.
    void fill_array(llvm::Value* slot, const HirExpr& value,
                    std::uint64_t count, bool each_anew);

    // control_flow.cpp

    void emit_for(const HirFor& f);
    llvm::Value* emit_if(const HirIf& hi, TypeId res_ty);

    /// @brief Binds a match variable to the payload at @p ptr.
    /// @param owned `true` when the arm owns the payload and hands it over.
    void bind_matched(LocalId id, llvm::Value* ptr, bool owned);

    /// @brief Schedules the parts of an owned scrutinee that @p arm leaves
    ///        unnamed for destruction at the end of the arm.
    void own_unbound_payload(const HirMatch& hm, const HirMatchArm& arm,
                             llvm::Value* place);

    llvm::Value* emit_match(const HirMatch& hm, TypeId res_ty);
    llvm::Value* emit_block_expr(std::string_view label, const HirBlock* blk,
                                 TypeId res_ty);
    llvm::Value* emit_region_expr(const HirRegionExpr& re, TypeId res_ty);

    // expressions.cpp

    llvm::Value* emit_expr(const HirExpr* expr);
    /// @brief Emits @p node, which is now the current expression.
    llvm::Value* emit_expr_kind(const HirExpr& node);

    /// @brief Emits `target[start..end]` with its bounds checks.
    llvm::Value* emit_slice(const HirSlice& e);
    /// @brief Stops with `RT0020` when byte @p at of a text is inside a character.
    void emit_text_cut(llvm::Value* text, llvm::Value* length, llvm::Value* at);

    /// @brief Emits `place.&`.
    llvm::Value* emit_addr_of(const HirAddrOf& e, TypeId type);

    /// @brief Emits `value?`, which returns early on an error.
    llvm::Value* emit_try(const HirTry& e, TypeId type);

    /// @brief Emits an enum value from its variant and payload.
    llvm::Value* emit_enum_lit(const HirEnumLit& e);

    /// @brief Emits `[a, b]` and `[value; length]`.
    llvm::Value* emit_array_lit(const HirArrayLit& e, TypeId type);

    /// @brief Gives a fresh value an address for `.&` or slicing.
    ///
    /// The value lives until the end of the statement, or of the block when it
    /// directly initializes a variable.
    llvm::Value* emit_referent(const HirExpr* expr);

    /// @brief Evaluates @p expr only to look at its value.
    ///
    /// Unlike emit_expr(), which hands ownership of fresh values to the caller,
    /// this destroys them when the current statement ends.
    llvm::Value* emit_borrow(const HirExpr* expr);

    /// @brief Evaluates a loop or branch condition and drops its temporaries.
    llvm::Value* emit_condition(const HirExpr* expr);

    /// @brief Returns whether evaluating @p expr can neither jump nor panic.
    static bool is_trivial_operand(const HirExpr* expr);

    /// @brief Evaluates operands whose ownership the caller takes over together.
    ///
    /// An operand already evaluated is destroyed if a later one leaves the
    /// expression early, for example through `?`.
    /// @param exprs The operands.
    /// @param order Order to evaluate them in; see in_order().
    /// @return One value per operand (`nullptr` for missing or unit operands).
    std::vector<llvm::Value*>
    emit_operands(const std::vector<std::unique_ptr<HirExpr>>& exprs,
                  const std::vector<std::uint32_t>& order = {});

    // constants.cpp

    /// @brief Emits an integer literal of any number type.
    llvm::Value* emit_int_lit(const HirIntLit& e, TypeId type);

    /// @brief Emits a constant, or a function used as a value.
    llvm::Value* emit_global_ref(const HirGlobalRef& e, const HirExpr* expr);

    /// @brief Returns the constant array an expression names, if any.
    const HirConst* const_array(const HirExpr& expr) const;

    /// @brief Returns the read-only global that holds a constant array.
    llvm::GlobalVariable* const_array_global(const HirConst& c);

    llvm::Value* emit_const_value(const HirConst& c);

    // operators.cpp

    llvm::Value* emit_unary(const HirUnary& u, TypeId res_ty);
    llvm::Value* emit_binary(const HirBinary& b, TypeId res_ty);

    /// @brief Turns a three-way comparison result into a boolean.
    /// @param op Comparison operator.
    /// @param cmp `i32` that is negative, zero, or positive.
    /// @return `i1` outcome of `cmp op 0`.
    llvm::Value* emit_ordering(ast::BinaryOp op, llvm::Value* cmp);

    llvm::Value* emit_binary_values(ast::BinaryOp op, TypeId operand_ty,
                                    llvm::Value* lhs, llvm::Value* rhs);

    /// @brief A result, and whether it is the wrong one.
    struct Overflowing {
        llvm::Value* value;     ///< Low bits of the result.
        llvm::Value* overflows; ///< `i1`: the result did not fit.
    };

    /// @brief `+`, `-`, or `*` of integers, with whether the result fits.
    Overflowing emit_overflowing(ast::BinaryOp op, bool is_unsigned,
                                 llvm::Value* lhs, llvm::Value* rhs);

    /// @brief Stops the program when a result does not fit.
    /// @param overflows `i1` condition.
    /// @param type Integer type of the result.
    /// @param symbol Operator as written.
    void emit_overflow_trap(llvm::Value* overflows, TypeId type,
                            std::string_view symbol);

    /// @brief `+`, `-`, or `*` of integers as the operator means it: checked
    ///        with EmitOptions::overflow_checks, otherwise it wraps.
    llvm::Value* emit_arithmetic(ast::BinaryOp op, TypeId type,
                                 llvm::Value* lhs, llvm::Value* rhs,
                                 std::string_view symbol);

    /// @brief Integer `/` or `%`. A zero divisor stops the program. The smallest
    ///        value divided by -1 is an overflow, as for the other operators.
    llvm::Value* emit_int_divide(llvm::Value* lhs, llvm::Value* rhs,
                                 TypeId operand_ty, bool remainder);

    /// @brief Tells whether a signed integer is the smallest of its type.
    llvm::Value* emit_is_least(llvm::Value* value);

    /// @brief Integer `**`. A negative exponent stops the program, and so does a
    ///        result that does not fit, as for emit_arithmetic().
    /// @param base Value of any width.
    /// @param exp Exponent of the same type.
    /// @param operand_ty Type of both.
    llvm::Value* emit_int_power(llvm::Value* base, llvm::Value* exp,
                                TypeId operand_ty);

    /// @brief Makes an `Option`.
    /// @param option Type `Option![T]`.
    /// @param value The `T`; not read when @p is_none.
    /// @param is_none `i1`: make a `None`.
    llvm::Value* emit_option(TypeId option, llvm::Value* value,
                             llvm::Value* is_none);

    /// @brief Emits `checked_add`, `wrapping_add`, `checked_as` and so on.
    /// @return `std::nullopt` for a call of something else.
    std::optional<llvm::Value*> emit_integer_builtin(const HirCall& call,
                                                     TypeId res_ty);

    /// @brief Shift by any amount. Amounts of the width or more (negative ones
    ///        count as huge) shift everything out, leaving 0 or the sign.
    llvm::Value* emit_shift(llvm::Value* lhs, llvm::Value* rhs, bool right,
                            bool is_unsigned);

    /// @brief Creates a `bigfloat` of default precision from an `f64`.
    llvm::Value* emit_to_bigfloat(llvm::Value* value);

    /// @brief Creates a `bigrat` or `bigfloat` from a borrowed `bigint`.
    llvm::Value* emit_from_bigint(llvm::Value* big, TypeId dst_ty);

    /// @brief Like emit_from_bigint(), but also destroys @p big.
    llvm::Value* emit_from_bigint_temp(llvm::Value* big, TypeId dst_ty);

    /// @brief Converts between arbitrary-precision and other numbers.
    /// @param src Borrowed source value.
    /// @param src_ty Type of @p src.
    /// @param dst_ty Target type; sema allowed the combination.
    /// @return New value of type @p dst_ty.
    llvm::Value* emit_big_cast(llvm::Value* src, TypeId src_ty, TypeId dst_ty);

    llvm::Value* emit_cast(const HirCast& c, TypeId dst_ty);

    // calls.cpp

    llvm::Value* emit_call(const HirCall& call, TypeId res_ty);

    /// @brief Emits the builtins that make, move, or destroy owned values, and those
    ///        of regions, channels, and tasks.
    /// @return Nothing when @p call is none of them.
    std::optional<llvm::Value*> emit_ownership_builtin(const HirCall& call,
                                                       TypeId res_ty);

    /// @brief Emits the builtins that look into slices, strings, and raw memory.
    /// @return Nothing when @p call is none of them.
    std::optional<llvm::Value*> emit_memory_builtin(const HirCall& call,
                                                    TypeId res_ty);

    /// @brief Emits the static functions and methods of `bigrat` and `bigfloat`.
    /// @return Nothing when @p call is none of them.
    std::optional<llvm::Value*> emit_big_builtin(const HirCall& call);

    /// @brief Calls a function value.
    /// @param fn_val Function value `{ code, environment }`.
    /// @param args Arguments, ending with the active region.
    /// @param ret Return type.
    /// @return Result of the call.
    llvm::Value* emit_indirect_call(llvm::Value* fn_val,
                                    const std::vector<llvm::Value*>& args,
                                    TypeId ret);

    /// @brief Returns the region a call hands to its callee.
    /// @return The `@(region: r)` argument, or the current region for a
    ///         constructor, otherwise null: a callee never inherits a region,
    ///         and a coroutine may outlive the one its spawner is in.
    llvm::Value* emit_region_argument(const HirCall& call);

    /// @brief Emits an atomic operation on a value of 1 to 8 bytes.
    llvm::Value* emit_atomic(std::string_view name,
                             const std::vector<llvm::Value*>& args, TypeId res_ty);
    llvm::Value* emit_intrinsic_call(std::string_view iname,
                                     const std::vector<llvm::Value*>& args,
                                     TypeId res_ty);

    // comparison.cpp

    /// @brief Compares values part by part, or gives an `Ordering`.
    /// @param b The comparison.
    /// @param res_ty `bool` or `Ordering`.
    llvm::Value* emit_comparison(const HirBinary& b, TypeId res_ty);

    /// @brief Compares two values in memory.
    /// @param is_order Whether the result says which one is less.
    /// @param align How the values are aligned; by default as their type asks.
    /// @return `i32`: 0 when they are equal, and negative when the first is less.
    ///         Without @p is_order any other number stands for different.
    llvm::Value* emit_compare_at(TypeId type, llvm::Value* a, llvm::Value* b,
                                 bool is_order, llvm::MaybeAlign align = {});

    /// @brief Returns whether values of @p type are compared through their
    ///        addresses, part by part.
    [[nodiscard]] bool is_compared_by_parts(TypeId type) const;

    /// @brief Like emit_compare_at(), for loaded values without parts.
    llvm::Value* emit_compare_values(TypeId type, llvm::Value* a, llvm::Value* b,
                                     bool is_order);

    /// @brief Calls an operator that the language uses by itself.
    /// @param type Any type.
    /// @param name Such as `op ==`.
    /// @param args Arguments of the method.
    /// @return Its result, or nothing when @p type has no such method.
    std::optional<llvm::Value*> emit_operator(TypeId type, std::string_view name,
                                              std::vector<llvm::Value*> args);

    /// @brief Finds what stands for a value in comparisons and hashes.
    /// @param type Type of the values; becomes that of what `op borrow` returns.
    /// @param places Their addresses; likewise.
    void emit_borrowed_forms(TypeId& type, std::vector<llvm::Value*>& places);

    /// @brief Compares the parts of two values in turn, up to the first difference.
    void emit_compare_parts(TypeId type, llvm::Value* a, llvm::Value* b,
                            bool is_order);

    /// @brief Goes through the parts of one value, or of several values of one type.
    ///
    /// Emits into the current function, which `part` and `count` may leave.
    /// @param type Type that is_compared_by_parts().
    /// @param places Addresses of the values.
    /// @param visit What to do with the parts.
    void emit_each_part(TypeId type, const std::vector<llvm::Value*>& places,
                        const PartVisitor& visit);

    /// @brief Goes through the elements of sequences of equal length.
    /// @param elem Type of an element.
    /// @param data Address of the first one, for each sequence.
    /// @param count Number of elements, an `i64`.
    void emit_each_element(TypeId elem, const std::vector<llvm::Value*>& data,
                           llvm::Value* count, const PartVisitor& visit);

    /// @brief Returns from a comparison when @p order is not 0.
    void emit_return_difference(llvm::Value* order);

    // hashing.cpp

    /// @brief Adds the value at an address to a `std.core.Hasher`.
    void emit_hash_at(TypeId type, llvm::Value* place, llvm::Value* hasher,
                      llvm::MaybeAlign align = {});

    /// @brief Adds a number, which is zero-extended, to a `Hasher`.
    void emit_hash_word(llvm::Value* word, llvm::Value* hasher);

    /// @brief Emits one of the functions of `std.core` that look at a key as a
    ///        lookup does, see `core.Lent`.
    llvm::Value* emit_key_call(const HirCall& call, std::string_view name,
                               const std::vector<llvm::Value*>& args,
                               TypeId res_ty);

    // formatting.cpp

    /// @brief Calls a method of `std.core.FmtBuf`.
    /// @param method Its name.
    /// @param args The buffer and what is written.
    void emit_buf_call(std::string_view method,
                       std::initializer_list<llvm::Value*> args);

    /// @brief Appends a fixed text.
    void emit_append_cstr(llvm::Value* buf, std::string_view text);

    /// @brief Creates the constant that tells the runtime how to show a value.
    /// @param spec Specification, or null for none.
    /// @return Address of a SlangFmtSpec, or a null pointer.
    llvm::Constant* format_spec(const ast::FormatSpec* spec);

    /// @brief Appends a number.
    /// @param buf Format buffer.
    /// @param val Value.
    /// @param ty Its type.
    /// @param spec How to show it, or null.
    /// @return `false` when the type is not a number; nothing is written then.
    bool emit_number_fmt(llvm::Value* buf, llvm::Value* val, TypeId ty,
                         const ast::FormatSpec* spec);

    /// @brief Appends the value of `{value:spec}`.
    /// @param buf Format buffer.
    /// @param val Value.
    /// @param ty Its type, which understands @p spec.
    /// @param spec How to show it, or null.
    void emit_format_part(llvm::Value* buf, llvm::Value* val, TypeId ty,
                          const ast::FormatSpec* spec);

    /// @brief Appends a value in the way of its type.
    /// @param buf Format buffer.
    /// @param val Value.
    /// @param ty Its type.
    /// @param as_code Whether to write it as in a program.
    void emit_value_to_fmt_buf(llvm::Value* buf, llvm::Value* val, TypeId ty,
                               bool as_code);

    /// @brief Appends the parts of a format string.
    void emit_format_parts(llvm::Value* buf, const HirFormatExpr& f);

    /// @brief Whether a value in a format string is, or takes, a format buffer.
    /// @param f Format string.
    /// @return `true` when writing its parts one by one could mix two texts.
    [[nodiscard]] bool uses_buffer(const HirFormatExpr& f) const;

    /// @brief Makes the buffer of a call that prints, or of a message.
    /// @return Buffer, which is destroyed with the statement.
    llvm::AllocaInst* begin_print();

    /// @brief Writes a buffer out and empties it.
    /// @param buf Buffer from begin_print().
    /// @param newline Whether a line break follows.
    /// @param to_stderr Whether it goes to stderr instead of stdout.
    void end_print(llvm::Value* buf, bool newline, bool to_stderr);

    /// @brief Whether a type is formatted by a function of its own.
    /// @param ty Type of the value.
    [[nodiscard]] bool is_formatted_in_parts(TypeId ty) const;

    /// @brief Returns the function that formats values of a type made of parts.
    /// @param ty Type for which is_formatted_in_parts() holds.
    /// @return `void (ptr value, ptr buf, i32 repr)`. `repr` asks for the value
    ///         as it is written in a program.
    llvm::Function* formatter(TypeId ty);

    /// @brief Calls the type's own `fmt` or `repr`.
    /// @param place Address of the value.
    /// @param buf Format buffer.
    /// @param repr Whether `repr` is wanted, an `i32`.
    /// @param type_name Canonical name of the struct or enum.
    /// @return `false` when the caller has to write the parts itself.
    bool emit_custom_fmt(llvm::Value* place, llvm::Value* buf,
                         llvm::Value* repr, const std::string& type_name);

    /// @brief Formats a struct field by field.
    void emit_struct_fmt(llvm::Value* buf, llvm::Value* place,
                         const StructType& st, TypeId type_id);

    /// @brief Formats an enum by variant.
    void emit_enum_fmt(llvm::Value* buf, llvm::Value* place,
                       const EnumType& et, TypeId type_id);

    /// @brief Formats the elements of an array or slice in a loop.
    /// @param buf Format buffer.
    /// @param first Address of the first element.
    /// @param count Number of elements, an `i64`.
    /// @param elem Type of an element.
    void emit_elements_fmt(llvm::Value* buf, llvm::Value* first,
                           llvm::Value* count, TypeId elem);

    /// @brief Formats what a union holds.
    void emit_union_fmt(llvm::Value* buf, llvm::Value* place, TypeId ty,
                        const UnionType& type, llvm::Value* repr);

    /// @brief Formats the value at an address.
    /// @param buf Format buffer.
    /// @param place Address of the value.
    /// @param ty Type of the value.
    /// @param repr Whether to write it as in a program, an `i32`.
    void emit_place_fmt(llvm::Value* buf, llvm::Value* place, TypeId ty,
                        llvm::Value* repr);

    /// @brief Creates the function through which an `Any` formats a type.
    /// @param ty Type held by the `Any`.
    /// @return Function as from formatter().
    llvm::Function* any_formatter(TypeId ty);

    llvm::Value* emit_format_expr(const HirFormatExpr& f);

    /// @brief Emits `print`, `dbg`, and writing to a format buffer.
    /// @return Nothing when @p call is none of them.
    std::optional<llvm::Value*> emit_print_call(const HirCall& call);

    /// @brief Returns the `String` that a view, or a slice of one, looks into.
    static const HirExpr* viewed_string(const HirExpr& expr);

    /// @brief Lends the content of the `String` at @p place as a `str`.
    llvm::Value* emit_string_view(llvm::Value* place);

    /// @brief Evaluates a `String`, and lends its content as a `str`.
    llvm::Value* emit_string_lend(const HirExpr& string);

    // coroutines.cpp

    /// @brief Emits a stackless LLVM `llvm.coro.*` dual entry (`name$coro`) for suspending functions
    ///        so `CoroSplitPass` splits it into a resumable coroutine state machine.
    void emit_coro_dual_entry(const HirFunction& fn);

    /// @brief Starts a call as a coroutine.
    /// @param call Call of a named function or a function value.
    /// @param ret Type of its result.
    /// @return Task handle.
    llvm::Value* emit_coro_spawn(const HirCall& call, TypeId ret);

    /// @brief Returns the destructor for the arguments of a spawned call that
    ///        was cancelled before it started.
    llvm::Value* spawn_env_dtor(const HirCall& call, llvm::StructType* env_ty,
                                const std::string& thunk_name);

    /// @brief Awaits @p task and returns its result as type @p id.
    llvm::Value* emit_task_wait(llvm::Value* task, TypeId id);

    llvm::Value* emit_select(const HirSelect& hs, TypeId res_ty);

    // closures.cpp

    /// @brief Binds the captured variables of a closure from its environment.
    void emit_capture_unpack(const HirFunction& fn);

    /// @brief Allocates a shared box.
    /// @param type Type of its payload.
    /// @param destroy `void(ptr)` destructor, or `nullptr`.
    /// @return Payload address.
    llvm::Value* emit_shared_new(llvm::Type* type, llvm::Function* destroy);

    /// @brief Returns the `void(ptr)` destructor of a closure environment.
    /// @return `nullptr` when the environment owns nothing.
    llvm::Function* capture_env_dtor(const HirClosure& e,
                                     llvm::StructType* env_ty);

    /// @brief Builds a closure value that owns a share of its environment.
    llvm::Value* emit_closure(const HirClosure& e);

    // dynamic_values.cpp

    static std::uint64_t fnv1a64(std::string_view s) noexcept;
    llvm::Value* get_type_desc(TypeId ty);

    /// @brief Returns whether an `Any` keeps a value of type @p id in a box.
    bool is_boxed_in_any(TypeId id);

    llvm::Value* emit_box_any(const HirBoxAny& box);
    llvm::Value* emit_union_wrap(const HirUnionWrap& uw, TypeId union_ty);

    /// @brief Returns the table of @p type's methods for @p iface.
    llvm::Constant* interface_table(TypeId type, TypeId iface);
    llvm::Value* emit_interface_value(const HirInterfaceValue& made, TypeId type);
    /// @brief Calls through the table in the first of @p args; the last is the region.
    llvm::Value* emit_interface_call(const HirCall& call,
                                     std::vector<llvm::Value*> args);

    struct Operands;
    std::vector<Operands*> operands_; ///< Those being computed, outermost first.
};

} // namespace slang::codegen

#endif // SLANG_LIB_CODEGEN_IR_EMITTER_IMPL_HPP
