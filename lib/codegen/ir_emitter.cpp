/// @file
/// @brief Implementation of Typed HIR to LLVM 21 IR lowering (`emit_llvm_ir`).

#include "slang/codegen/ir_emitter.hpp"

#include "slang/hir/drop_info.hpp"

#include <llvm/ADT/APInt.h>
#include <llvm/BinaryFormat/Dwarf.h>
#include <llvm/IR/Attributes.h>
#include <llvm/IR/BasicBlock.h>
#include <llvm/IR/Constants.h>
#include <llvm/IR/DIBuilder.h>
#include <llvm/IR/DebugInfoMetadata.h>
#include <llvm/IR/DerivedTypes.h>
#include <llvm/IR/Function.h>
#include <llvm/IR/IRBuilder.h>
#include <llvm/IR/Instructions.h>
#include <llvm/IR/Intrinsics.h>
#include <llvm/IR/Module.h>
#include <llvm/IR/Type.h>

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <format>
#include <string>
#include <unordered_map>
#include <vector>

namespace slang::codegen {

namespace {

using namespace slang::hir;

/// @brief Stateful HIR-to-LLVM IR lowering engine for one HirModule.
class IrEmitter {
public:
    IrEmitter(llvm::LLVMContext& ctx, llvm::Module& mod, const HirModule& hir,
              const EmitOptions& opts)
        : ctx_(ctx), mod_(mod), hir_(hir), opts_(opts), builder_(ctx)
    {
        ptr_ty_ = llvm::PointerType::getUnqual(ctx_);
        i1_ty_ = llvm::Type::getInt1Ty(ctx_);
        i8_ty_ = llvm::Type::getInt8Ty(ctx_);
        i32_ty_ = llvm::Type::getInt32Ty(ctx_);
        i64_ty_ = llvm::Type::getInt64Ty(ctx_);
        f32_ty_ = llvm::Type::getFloatTy(ctx_);
        f64_ty_ = llvm::Type::getDoubleTy(ctx_);
        void_ty_ = llvm::Type::getVoidTy(ctx_);
        str_ty_ = llvm::StructType::create(ctx_, {ptr_ty_, i64_ty_}, "SlangStr");
        fat_ptr_ty_ = llvm::StructType::create(
            ctx_, {ptr_ty_, ptr_ty_, i64_ty_}, "SlangRegionPtr");
        closure_ty_ =
            llvm::StructType::create(ctx_, {ptr_ty_, ptr_ty_}, "SlangClosure");
        any_ty_ = llvm::StructType::create(ctx_, {ptr_ty_, ptr_ty_}, "SlangAny");
    }

    std::expected<void, std::string> emit()
    {
        if (opts_.emit_debug_info) {
            mod_.addModuleFlag(llvm::Module::Warning, "Dwarf Version", 5);
            mod_.addModuleFlag(llvm::Module::Warning, "Debug Info Version",
                               llvm::DEBUG_METADATA_VERSION);
            dib_ = std::make_unique<llvm::DIBuilder>(mod_);
            di_files_.push_back(create_di_file(opts_.source_filename.empty()
                                                   ? hir_.name
                                                   : opts_.source_filename));
            for (const auto& name : opts_.imported_filenames)
                di_files_.push_back(create_di_file(name));
            di_cu_ = dib_->createCompileUnit(llvm::dwarf::DW_LANG_C,
                                             di_files_.front(),
                                             "slangc", false, "", 0);
        }

        // Step 1: Pre-declare nominal struct and enum LLVM types.
        struct_types_.resize(hir_.structs.size(), nullptr);
        for (std::size_t i = 0; i < hir_.structs.size(); ++i) {
            struct_types_[i] =
                llvm::StructType::create(ctx_, hir_.structs[i].name);
        }

        enum_types_.resize(hir_.enums.size(), nullptr);
        for (std::size_t i = 0; i < hir_.enums.size(); ++i) {
            enum_types_[i] =
                llvm::StructType::create(ctx_, hir_.enums[i].name);
        }

        struct_defined_.assign(hir_.structs.size(), false);
        enum_defined_.assign(hir_.enums.size(), false);
        for (std::size_t i = 0; i < hir_.structs.size(); ++i)
            define_struct(i);
        for (std::size_t i = 0; i < hir_.enums.size(); ++i)
            define_enum(i);

        // Index module-level folded constants.
        for (const auto& c : hir_.consts)
            const_map_[c.name] = &c;

        // Step 2: Declare all functions (and `$coro` dual entries where suspending).
        for (const auto& fn : hir_.functions)
            declare_function(fn);

        // Step 3: Emit function bodies.
        for (const auto& fn : hir_.functions) {
            if (fn.is_extern || !fn.intrinsic_name.empty() ||
                fn.body == nullptr)
                continue;
            emit_function_body(fn);
            if (fn.is_suspending)
                emit_coro_dual_entry(fn);
        }

        // Step 4: Optional C-ABI `int main(int argc, char** argv)` entry shim for AOT binaries.
        llvm::Function* run_entry = nullptr;
        if ((opts_.emit_entry_shim || opts_.emit_run_entry) &&
            fn_map_.contains("main"))
            run_entry = emit_run_entry();
        if (opts_.emit_entry_shim && run_entry != nullptr) {
            llvm::Function* user_main = fn_map_.at("main");
            user_main->setName("__slang_main");
            user_main->setLinkage(llvm::Function::InternalLinkage);

            auto* entry_ft =
                llvm::FunctionType::get(i32_ty_, {i32_ty_, ptr_ty_}, false);
            auto* entry_fn = llvm::Function::Create(
                entry_ft, llvm::Function::ExternalLinkage, "main", mod_);
            if (opts_.frame_pointers || opts_.emit_debug_info)
                entry_fn->addFnAttr("frame-pointer", "all");
            auto* bb = llvm::BasicBlock::Create(ctx_, "entry", entry_fn);
            builder_.SetInsertPoint(bb);

            builder_.CreateCall(
                rt_fn("slang_rt_set_args", void_ty_, {i32_ty_, ptr_ty_}),
                {entry_fn->getArg(0), entry_fn->getArg(1)});

            const uint32_t pflags =
                (opts_.profile_alloc ? 1U : 0U) |
                (opts_.profile_region ? 2U : 0U) |
                (opts_.profile_coro ? 4U : 0U);
            if (pflags != 0U) {
                builder_.CreateCall(
                    rt_fn("slang_rt_profile_enable", void_ty_, {i32_ty_}),
                    {llvm::ConstantInt::get(i32_ty_, pflags)});
            }

            llvm::Value* status = builder_.CreateCall(run_entry, {});

            if (pflags != 0U) {
                builder_.CreateCall(
                    rt_fn("slang_rt_profile_flush", void_ty_, {}), {});
            }
            if (opts_.instrument_functions) {
                builder_.CreateCall(
                    rt_fn("slang_rt_trace_flush", void_ty_, {}), {});
            }

            builder_.CreateRet(builder_.CreateTrunc(status, i32_ty_));
        }
        if (dib_ != nullptr)
            dib_->finalize();
        if (!internal_error_.empty())
            return std::unexpected(internal_error_);
        return {};
    }

private:
    struct ControlTarget {
        std::string label;
        bool is_loop = false;
        llvm::BasicBlock* break_bb = nullptr;
        llvm::BasicBlock* continue_bb = nullptr;
        llvm::BasicBlock* yield_bb = nullptr;
        llvm::AllocaInst* result_slot = nullptr;
        llvm::Type* result_ty = nullptr;
        std::size_t cleanup_depth = 0; ///< Cleanups that outlive a jump here.
    };

    /// @brief Work owed when control leaves the scope that registered it.
    ///
    /// Cleanups form a stack. Falling out of a scope runs and removes its
    /// entries; `return`, `?`, `break`, `continue`, and `yield` emit copies of
    /// all entries above their target and leave the stack unchanged.
    struct Cleanup {
        /// @brief What the entry does.
        enum class Kind {
            Drop,          ///< Destroy the value at `ptr`.
            RestoreRegion, ///< Make the region in `ptr` the active one again.
            ResetRegion,   ///< Empty the region in `ptr`, keeping its memory.
            Finally,       ///< Run the `finally` block of `loop`.
        };
        Kind kind = Kind::Drop;
        bool is_temporary = false; ///< Ends with its statement, not its block.
        TypeId type = kInvalidTypeId; ///< Type destroyed by `Drop`.
        llvm::Value* ptr = nullptr;   ///< Slot that holds the value or region.
        llvm::Value* region = nullptr; ///< Slot of the region a `RestoreRegion` leaves.
        llvm::AllocaInst* flag = nullptr; ///< `i1` set while the value is owned; `nullptr` = always.
        const HirFor* loop = nullptr;     ///< Loop of a `Finally` entry.
        std::size_t control_depth = 0;    ///< Control targets outside `loop`.
    };

    /// @brief Emits kRunEntry.
    /// @return `i64()` function that turns the result of `main` into a status.
    llvm::Function* emit_run_entry()
    {
        const TypeId ret = fn_meta_.at("main")->ret_type;
        llvm::Function* entry = emit_helper_fn(
            kRunEntry, i64_ty_, {}, [&](llvm::Function*) {
                active_region_slot_ =
                    create_entry_alloca(ptr_ty_, "__active_region");
                llvm::Value* no_region =
                    llvm::ConstantPointerNull::get(ptr_ty_);
                builder_.CreateStore(no_region, active_region_slot_);
                llvm::Value* res = builder_.CreateCall(fn_map_.at("main"), {});

                const auto* result =
                    std::get_if<EnumType>(&hir_.types.get(ret).kind);
                if (result == nullptr) {
                    builder_.CreateRet(
                        res->getType()->isIntegerTy()
                            ? builder_.CreateSExtOrTrunc(res, i64_ty_)
                            : llvm::ConstantInt::get(i64_ty_, 0));
                    return;
                }
                emit_error_status(res, ret, result->enum_id);
            });
        entry->setLinkage(llvm::Function::ExternalLinkage);
        return entry;
    }

    /// @brief Ends kRunEntry for a `main` that returns a `Result`.
    /// @param res Result value, destroyed here.
    /// @param type Type of @p res.
    /// @param enum_id Enum of @p res.
    void emit_error_status(llvm::Value* res, TypeId type, std::uint32_t enum_id)
    {
        llvm::Value* place = spill(res, "main.res");
        const auto& variants = hir_.enums[enum_id].variants;
        const auto err = std::ranges::find(variants, "Err", &HirEnumVariant::name);
        llvm::Value* is_err =
            err == variants.end()
                ? static_cast<llvm::Value*>(builder_.getFalse())
                : builder_.CreateICmpEQ(
                      builder_.CreateExtractValue(res, 0),
                      llvm::ConstantInt::get(i32_ty_, err->tag));
        auto* err_bb = llvm::BasicBlock::Create(ctx_, "main.err", cur_llvm_fn_);
        auto* end_bb = llvm::BasicBlock::Create(ctx_, "main.end", cur_llvm_fn_);
        builder_.CreateCondBr(is_err, err_bb, end_bb);

        builder_.SetInsertPoint(err_bb);
        if (err != variants.end() && err->payload.size() == 1 &&
            !lower_type(err->payload[0])->isVoidTy()) {
            llvm::Value* buf = builder_.CreateCall(
                rt_fn("slang_rt_fmt_begin", ptr_ty_, {}), {});
            emit_append_cstr(buf, "error: ");
            llvm::Value* payload = builder_.CreateLoad(
                lower_type(err->payload[0]),
                enum_payload_ptr(place, enum_id, err->tag, 0));
            emit_value_to_fmt_buf(buf, payload, err->payload[0], "", false);
            builder_.CreateCall(rt_fn("slang_rt_fmt_print", void_ty_,
                                      {ptr_ty_, i32_ty_, i32_ty_}),
                                {buf, llvm::ConstantInt::get(i32_ty_, 1),
                                 llvm::ConstantInt::get(i32_ty_, 1)});
        }
        builder_.CreateBr(end_bb);

        builder_.SetInsertPoint(end_bb);
        emit_drop_at(place, type, llvm::ConstantPointerNull::get(ptr_ty_));
        builder_.CreateRet(builder_.CreateZExt(is_err, i64_ty_));
    }

    // ========================================================================
    // Type Lowering & Runtime Declarations
    // ========================================================================

    /// @brief Defines every nominal type stored by value inside @p id.
    ///
    /// Enum payload areas are sized with the DataLayout, which needs complete
    /// member types. Sema already rejected by-value cycles (`S0021`).
    void ensure_sized(TypeId id)
    {
        const auto& kind = hir_.types.get(id).kind;
        if (const auto* st = std::get_if<StructType>(&kind)) {
            define_struct(st->struct_id);
        } else if (const auto* et = std::get_if<EnumType>(&kind)) {
            define_enum(et->enum_id);
        } else if (const auto* ar = std::get_if<ArrayType>(&kind)) {
            ensure_sized(ar->elem);
        } else if (const auto* tt = std::get_if<TupleType>(&kind)) {
            for (const TypeId el : tt->elems)
                ensure_sized(el);
        } else if (const auto* ut = std::get_if<UnionType>(&kind)) {
            for (const TypeId m : ut->members)
                ensure_sized(m);
        }
    }

    /// @brief Sets the LLVM body of struct @p idx after its by-value members.
    void define_struct(std::size_t idx)
    {
        if (struct_defined_[idx])
            return;
        struct_defined_[idx] = true;
        std::vector<llvm::Type*> fields;
        fields.reserve(hir_.structs[idx].fields.size());
        for (const auto& f : hir_.structs[idx].fields) {
            ensure_sized(f.type);
            fields.push_back(storage_type(f.type));
        }
        if (fields.empty())
            fields.push_back(i8_ty_);
        struct_types_[idx]->setBody(fields, hir_.structs[idx].is_packed);
    }

    /// @brief Sets the LLVM body of enum @p idx: `{ i32 tag, [N x i64] }`.
    ///
    /// N covers the largest variant. Each variant views that area as a struct
    /// of its payload types (see variant_type()).
    void define_enum(std::size_t idx)
    {
        if (enum_defined_[idx])
            return;
        enum_defined_[idx] = true;
        std::uint64_t max_words = 1;
        for (const auto& v : hir_.enums[idx].variants) {
            for (const TypeId p : v.payload)
                ensure_sized(p);
            const std::uint64_t bytes =
                mod_.getDataLayout().getTypeAllocSize(variant_type(v));
            max_words = std::max(max_words, (bytes + 7) / 8);
        }
        enum_types_[idx]->setBody(
            {i32_ty_, llvm::ArrayType::get(i64_ty_, max_words)});
    }

    /// @brief Lowers a type for use as a member; unit becomes a placeholder byte.
    llvm::Type* storage_type(TypeId id)
    {
        llvm::Type* ty = lower_type(id);
        return ty->isVoidTy() ? i8_ty_ : ty;
    }

    /// @brief Returns the struct type describing the payload of variant @p v.
    llvm::StructType* variant_type(const HirEnumVariant& v)
    {
        std::vector<llvm::Type*> elems;
        elems.reserve(v.payload.size());
        for (const TypeId p : v.payload)
            elems.push_back(storage_type(p));
        return llvm::StructType::get(ctx_, elems);
    }

    /// @brief Returns a pointer to payload @p field inside an enum stored at @p slot.
    llvm::Value* enum_payload_ptr(llvm::Value* slot, std::uint32_t enum_id,
                                  std::uint32_t variant, std::uint32_t field)
    {
        llvm::Value* area =
            builder_.CreateStructGEP(enum_types_[enum_id], slot, 1);
        return builder_.CreateStructGEP(
            variant_type(hir_.enums[enum_id].variants[variant]), area, field);
    }

    /// @brief Loads payload @p field from an enum stored at @p slot.
    /// @return Payload value, or `nullptr` for a unit payload.
    /// @note The payload area is only 8-byte aligned, so loads say so explicitly.
    llvm::Value* load_enum_payload(llvm::Value* slot, std::uint32_t enum_id,
                                   std::uint32_t variant, std::uint32_t field)
    {
        llvm::Type* ty =
            lower_type(hir_.enums[enum_id].variants[variant].payload[field]);
        if (ty->isVoidTy())
            return nullptr;
        return builder_.CreateAlignedLoad(
            ty, enum_payload_ptr(slot, enum_id, variant, field),
            payload_align(ty));
    }

    /// @brief Stores @p val as payload @p field of an enum stored at @p slot.
    void store_enum_payload(llvm::Value* slot, std::uint32_t enum_id,
                            std::uint32_t variant, std::uint32_t field,
                            llvm::Value* val)
    {
        if (val == nullptr || val->getType()->isVoidTy())
            return;
        builder_.CreateAlignedStore(
            val, enum_payload_ptr(slot, enum_id, variant, field),
            payload_align(val->getType()));
    }

    /// @brief Alignment guaranteed for @p ty inside an 8-byte-aligned payload area.
    llvm::Align payload_align(llvm::Type* ty) const
    {
        return std::min(mod_.getDataLayout().getABITypeAlign(ty),
                        llvm::Align(8));
    }

    /// @brief Spills an aggregate rvalue into a fresh entry-block slot.
    llvm::AllocaInst* spill(llvm::Value* val, const char* name)
    {
        llvm::AllocaInst* slot = create_entry_alloca(val->getType(), name);
        builder_.CreateStore(val, slot);
        return slot;
    }

    /// @brief Returns whether @p id travels through a 64-bit word as a heap box.
    ///
    /// Besides large values this boxes every owning type that is not a plain
    /// handle, so that a zero word always means "no value" for owning types.
    bool is_boxed_word(TypeId id)
    {
        llvm::Type* ty = lower_type(id);
        if (ty->isVoidTy())
            return false;
        return mod_.getDataLayout().getTypeAllocSize(ty) > 8 ||
               (type_needs_drop(hir_, id) &&
                handle_drop_fn(hir_.types, id).empty());
    }

    /// @brief Packs any value into the 64-bit word used by channels and tasks.
    ///
    /// Values up to 8 bytes are stored inline; larger ones move to a heap box
    /// that decode_word() frees.
    llvm::Value* encode_word(llvm::Value* val, TypeId id)
    {
        if (val == nullptr || val->getType()->isVoidTy())
            return llvm::ConstantInt::get(i64_ty_, 0);
        llvm::Type* ty = val->getType();
        if (is_boxed_word(id)) {
            llvm::Value* box = builder_.CreateCall(
                rt_fn("malloc", ptr_ty_, {i64_ty_}),
                {llvm::ConstantInt::get(
                    i64_ty_, mod_.getDataLayout().getTypeAllocSize(ty))});
            builder_.CreateStore(val, box);
            return builder_.CreatePtrToInt(box, i64_ty_);
        }
        llvm::AllocaInst* tmp = create_entry_alloca(i64_ty_, "word.enc");
        builder_.CreateStore(llvm::ConstantInt::get(i64_ty_, 0), tmp);
        builder_.CreateStore(val, tmp);
        return builder_.CreateLoad(i64_ty_, tmp);
    }

    /// @brief Unpacks a word made by encode_word(), freeing its box if it has one.
    /// @note A null box (closed channel, cancelled task) yields a zero value.
    llvm::Value* decode_word(llvm::Value* word, TypeId id)
    {
        llvm::Type* ty = lower_type(id);
        if (ty->isVoidTy())
            return nullptr;
        if (!is_boxed_word(id)) {
            llvm::AllocaInst* tmp = create_entry_alloca(i64_ty_, "word.dec");
            builder_.CreateStore(word, tmp);
            return builder_.CreateLoad(ty, tmp);
        }
        llvm::AllocaInst* out = create_entry_alloca(ty, "unbox");
        builder_.CreateStore(llvm::Constant::getNullValue(ty), out);
        auto* some_bb =
            llvm::BasicBlock::Create(ctx_, "unbox.some", cur_llvm_fn_);
        auto* end_bb =
            llvm::BasicBlock::Create(ctx_, "unbox.end", cur_llvm_fn_);
        builder_.CreateCondBr(
            builder_.CreateICmpNE(word, llvm::ConstantInt::get(i64_ty_, 0)),
            some_bb, end_bb);
        builder_.SetInsertPoint(some_bb);
        llvm::Value* box = builder_.CreateIntToPtr(word, ptr_ty_);
        builder_.CreateStore(builder_.CreateLoad(ty, box), out);
        builder_.CreateCall(rt_fn("free", void_ty_, {ptr_ty_}), {box});
        builder_.CreateBr(end_bb);
        builder_.SetInsertPoint(end_bb);
        return builder_.CreateLoad(ty, out);
    }

    /// @brief Returns the destructor for an unclaimed word of type @p id.
    /// @return `void(i64)` function, or `nullptr` when the word owns nothing.
    llvm::Function* word_dtor(TypeId id)
    {
        const bool boxed = is_boxed_word(id);
        const bool owning = type_needs_drop(hir_, id);
        if (!boxed && !owning)
            return nullptr;
        const std::string name =
            owning ? std::format("__slang_word_drop_{}", id) : "__slang_word_free";
        if (llvm::Function* existing = mod_.getFunction(name))
            return existing;
        return emit_helper_fn(name, void_ty_, {i64_ty_}, [&](llvm::Function* fn) {
            llvm::Value* ptr = boxed
                                   ? builder_.CreateIntToPtr(fn->getArg(0), ptr_ty_)
                                   : spill(fn->getArg(0), "word");
            if (owning)
                emit_drop_at(ptr, id, llvm::ConstantPointerNull::get(ptr_ty_));
            if (boxed)
                builder_.CreateCall(rt_fn("free", void_ty_, {ptr_ty_}), {ptr});
            builder_.CreateRetVoid();
        });
    }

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

    /// @brief Awaits @p task and returns its result as type @p id.
    llvm::Value* emit_task_wait(llvm::Value* task, TypeId id)
    {
        // Results that own memory may be claimed once; plain words may be re-read.
        const char* fn = word_dtor(id) != nullptr ? "slang_rt_task_take"
                                                  : "slang_rt_task_wait";
        llvm::Value* word =
            builder_.CreateCall(rt_fn(fn, i64_ty_, {ptr_ty_}), {task});
        emit_require_word(word, id, "waited on a task that was cancelled");
        return decode_word(word, id);
    }

    /// @brief Panics when an owning value of type @p id is missing from @p word.
    ///
    /// Other types read as zero then, but a zeroed owner would later run its
    /// destructor on a resource it never had.
    void emit_require_word(llvm::Value* word, TypeId id, std::string_view why)
    {
        if (!type_needs_drop(hir_, id))
            return;
        auto* none_bb =
            llvm::BasicBlock::Create(ctx_, "word.none", cur_llvm_fn_);
        auto* some_bb =
            llvm::BasicBlock::Create(ctx_, "word.some", cur_llvm_fn_);
        builder_.CreateCondBr(
            builder_.CreateICmpEQ(word, llvm::ConstantInt::get(i64_ty_, 0)),
            none_bb, some_bb);
        builder_.SetInsertPoint(none_bb);
        builder_.CreateCall(
            rt_fn("slang_rt_panic", void_ty_, {ptr_ty_, ptr_ty_}),
            {make_global_cstr("RT0009"), make_global_cstr(why)});
        builder_.CreateUnreachable();
        builder_.SetInsertPoint(some_bb);
    }

    /// @brief Stops the program with @p code when @p bad is true.
    /// @param bad `i1` that is true for an invalid operation.
    /// @param code Run-time error code.
    /// @param why Message printed with the code.
    void emit_trap_if(llvm::Value* bad, std::string_view code,
                      std::string_view why)
    {
        auto* trap_bb =
            llvm::BasicBlock::Create(ctx_, "check.trap", cur_llvm_fn_);
        auto* ok_bb = llvm::BasicBlock::Create(ctx_, "check.ok", cur_llvm_fn_);
        builder_.CreateCondBr(bad, trap_bb, ok_bb);
        builder_.SetInsertPoint(trap_bb);
        builder_.CreateCall(
            rt_fn("slang_rt_panic", void_ty_, {ptr_ty_, ptr_ty_}),
            {make_global_cstr(code), make_global_cstr(why)});
        builder_.CreateUnreachable();
        builder_.SetInsertPoint(ok_bb);
    }

    /// @brief Widens an index or slice bound so that it compares unsigned
    ///        against a length: negative values become too large.
    /// @param value Integer of any width.
    /// @param type Its source type.
    /// @return `iN` with `N >= 64`.
    llvm::Value* widen_index(llvm::Value* value, TypeId type)
    {
        const unsigned bits = value->getType()->getIntegerBitWidth();
        return builder_.CreateIntCast(
            value, builder_.getIntNTy(std::max(bits, 64U)),
            !is_unsigned_type(type));
    }

    /// @brief Returns whether the `i64` @p limit is below the widened index
    ///        @p index, or equal to it when @p inclusive is false.
    llvm::Value* emit_past(llvm::Value* index, llvm::Value* limit,
                           bool inclusive)
    {
        llvm::Value* wide = builder_.CreateZExt(limit, index->getType());
        return inclusive ? builder_.CreateICmpUGT(index, wide)
                         : builder_.CreateICmpUGE(index, wide);
    }

    /// @brief Records the first internal lowering failure; emit() returns it.
    void report_internal_error(std::string msg)
    {
        if (internal_error_.empty())
            internal_error_ = std::move(msg);
    }

    llvm::Type* lower_type(TypeId id)
    {
        return std::visit(
            [this, id](const auto& t) -> llvm::Type* {
                using T = std::decay_t<decltype(t)>;
                if constexpr (std::is_same_v<T, VoidType> ||
                              std::is_same_v<T, NeverType>) {
                    return void_ty_;
                } else if constexpr (std::is_same_v<T, BoolType>) {
                    return i1_ty_;
                } else if constexpr (std::is_same_v<T, CharType>) {
                    return i32_ty_;
                } else if constexpr (std::is_same_v<T, SignedIntType>) {
                    return llvm::IntegerType::get(ctx_, t.bits);
                } else if constexpr (std::is_same_v<T, UnsignedIntType>) {
                    return llvm::IntegerType::get(ctx_, t.bits);
                } else if constexpr (std::is_same_v<T, FloatType>) {
                    return t.bits == 32 ? f32_ty_ : f64_ty_;
                } else if constexpr (std::is_same_v<T, StrType> ||
                                     std::is_same_v<T, SliceType>) {
                    return str_ty_;
                } else if constexpr (std::is_same_v<T, StringType>) {
                    return ptr_ty_;
                } else if constexpr (std::is_same_v<T, ArrayType>) {
                    return llvm::ArrayType::get(lower_type(t.elem), t.length);
                } else if constexpr (std::is_same_v<T, TupleType>) {
                    if (t.elems.empty())
                        return void_ty_;
                    std::vector<llvm::Type*> elems;
                    elems.reserve(t.elems.size());
                    for (TypeId el : t.elems)
                        elems.push_back(storage_type(el));
                    return llvm::StructType::get(ctx_, elems);
                } else if constexpr (std::is_same_v<T, PointerType>) {
                    return t.is_region_fat ? static_cast<llvm::Type*>(fat_ptr_ty_)
                                           : static_cast<llvm::Type*>(ptr_ty_);
                } else if constexpr (std::is_same_v<T, StructType>) {
                    return struct_types_[t.struct_id];
                } else if constexpr (std::is_same_v<T, EnumType>) {
                    return enum_types_[t.enum_id];
                } else if constexpr (std::is_same_v<T, FunctionType>) {
                    return closure_ty_;
                } else if constexpr (std::is_same_v<T, AnyType>) {
                    return any_ty_;
                } else if constexpr (std::is_same_v<T, UnionType>) {
                    if (auto it = union_types_.find(id); it != union_types_.end())
                        return it->second;
                    const auto& dl = mod_.getDataLayout();
                    std::uint64_t max_bytes = 8;
                    for (TypeId m : t.members) {
                        llvm::Type* mty = lower_type(m);
                        if (!mty->isVoidTy()) {
                            const std::uint64_t sz = dl.getTypeAllocSize(mty);
                            if (sz > max_bytes)
                                max_bytes = sz;
                        }
                    }
                    auto* sty = llvm::StructType::get(
                        ctx_, {i32_ty_, llvm::ArrayType::get(i8_ty_, max_bytes)});
                    union_types_[id] = sty;
                    return sty;
                } else {
                    // BigInt, BigRat, BigFloat, Region, Task, Chan
                    return ptr_ty_;
                }
            },
            hir_.types.get(id).kind);
    }

    bool is_unsigned_type(TypeId id) const noexcept
    {
        return std::holds_alternative<UnsignedIntType>(hir_.types.get(id).kind);
    }

    bool is_float_type(TypeId id) const noexcept
    {
        return std::holds_alternative<FloatType>(hir_.types.get(id).kind);
    }

    bool is_bigint_type(TypeId id) const noexcept
    {
        return std::holds_alternative<BigIntType>(hir_.types.get(id).kind);
    }

    bool is_bigrat_type(TypeId id) const noexcept
    {
        return std::holds_alternative<BigRatType>(hir_.types.get(id).kind);
    }

    bool is_bigfloat_type(TypeId id) const noexcept
    {
        return std::holds_alternative<BigFloatType>(hir_.types.get(id).kind);
    }

    llvm::FunctionCallee rt_fn(std::string_view name, llvm::Type* ret,
                               std::vector<llvm::Type*> params)
    {
        auto* ft = llvm::FunctionType::get(ret, params, false);
        return mod_.getOrInsertFunction(
            llvm::StringRef(name.data(), name.size()), ft);
    }

    llvm::AllocaInst* create_entry_alloca(llvm::Type* ty,
                                          std::string_view name)
    {
        llvm::IRBuilder<> tmp(&cur_llvm_fn_->getEntryBlock(),
                              cur_llvm_fn_->getEntryBlock().begin());
        return tmp.CreateAlloca(ty, nullptr,
                                llvm::StringRef(name.data(), name.size()));
    }

    llvm::Value* make_global_cstr(std::string_view text)
    {
        return builder_.CreateGlobalString(
            llvm::StringRef(text.data(), text.size()));
    }

    llvm::Value* make_slang_str(std::string_view text)
    {
        llvm::Value* ptr = make_global_cstr(text);
        llvm::Value* agg = llvm::UndefValue::get(str_ty_);
        agg = builder_.CreateInsertValue(agg, ptr, 0);
        agg = builder_.CreateInsertValue(
            agg, llvm::ConstantInt::get(i64_ty_, text.size()), 1);
        return agg;
    }

    // ========================================================================
    // Function Declaration & Body Lowering
    // ========================================================================

    /// @brief Describes a source file for DWARF.
    /// @param path Path as given to the compiler.
    /// @return Debug metadata node.
    llvm::DIFile* create_di_file(const std::filesystem::path& path)
    {
        return dib_->createFile(
            path.has_filename() ? path.filename().string() : "module.sl",
            path.has_parent_path() ? path.parent_path().string() : ".");
    }

    void declare_function(const HirFunction& fn)
    {
        fn_meta_[fn.name] = &fn;
        if (!fn.intrinsic_name.empty())
            return;
        std::vector<llvm::Type*> param_tys;
        for (LocalId pid : fn.params)
            param_tys.push_back(storage_type(fn.locals[pid].type));
        // Functions with `allocates = true` accept an implicit active `Region*`
        // unless this is the `main` entry point.
        const bool hidden_region =
            fn.allocates && fn.name != "main" && !fn.is_extern;
        if (hidden_region)
            param_tys.push_back(ptr_ty_);

        llvm::Type* ret_ty = lower_type(fn.ret_type);
        auto* ft = llvm::FunctionType::get(ret_ty, param_tys, false);
        auto* lfn = llvm::Function::Create(
            ft, llvm::Function::ExternalLinkage, fn.name, mod_);
        if (fn.is_inline)
            lfn->addFnAttr(llvm::Attribute::AlwaysInline);
        if (fn.is_noinline)
            lfn->addFnAttr(llvm::Attribute::NoInline);
        if (opts_.frame_pointers || opts_.emit_debug_info)
            lfn->addFnAttr("frame-pointer", "all");
        fn_map_[fn.name] = lfn;
        fn_meta_[fn.name] = &fn;
    }

    void emit_function_body(const HirFunction& fn)
    {
        llvm::Function* lfn = fn_map_.at(fn.name);
        cur_hir_fn_ = &fn;
        cur_llvm_fn_ = lfn;
        local_slots_.assign(fn.locals.size(), nullptr);
        local_types_.assign(fn.locals.size(), nullptr);
        alias_slots_.assign(fn.locals.size(), nullptr);
        local_flags_.assign(fn.locals.size(), nullptr);
        local_region_depth_.assign(fn.locals.size(), 0);
        control_stack_.clear();
        cleanups_.clear();

        auto* entry = llvm::BasicBlock::Create(ctx_, "entry", lfn);
        builder_.SetInsertPoint(entry);

        cur_di_sp_ = nullptr;
        if (dib_ != nullptr && !fn.is_extern) {
            auto* sub_ty =
                dib_->createSubroutineType(dib_->getOrCreateTypeArray({}));
            const unsigned line = fn.span.start.line > 0 ? fn.span.start.line : 1;
            const unsigned col =
                fn.span.start.column > 0 ? fn.span.start.column : 1;
            llvm::DIFile* file = di_files_.at(fn.span.start.file);
            cur_di_sp_ = dib_->createFunction(
                file, fn.name, fn.name, file, line, sub_ty, line,
                llvm::DINode::FlagPrototyped,
                llvm::DISubprogram::SPFlagDefinition);
            lfn->setSubprogram(cur_di_sp_);
            builder_.SetCurrentDebugLocation(
                llvm::DILocation::get(ctx_, line, col, cur_di_sp_));
        }

        // Allocate entry-block slots for all locals so LLVM `mem2reg` promotes them to SSA.
        for (const auto& loc : fn.locals) {
            llvm::Type* lty = lower_type(loc.type);
            if (lty->isVoidTy())
                lty = i8_ty_;
            local_types_[loc.id] = lty;
            local_slots_[loc.id] = create_entry_alloca(lty, loc.name);
        }

        // Active Region* register slot (initialized from hidden param or null).
        active_region_slot_ = create_entry_alloca(ptr_ty_, "__active_region");
        const bool hidden_region = fn.allocates && fn.name != "main";
        if (hidden_region) {
            builder_.CreateStore(
                lfn->getArg(static_cast<unsigned>(fn.params.size())),
                active_region_slot_);
        } else {
            builder_.CreateStore(llvm::ConstantPointerNull::get(ptr_ty_),
                                 active_region_slot_);
        }

        // Store incoming parameters; the callee owns by-value arguments.
        for (std::size_t i = 0; i < fn.params.size(); ++i) {
            const LocalId pid = fn.params[i];
            builder_.CreateStore(lfn->getArg(static_cast<unsigned>(i)),
                                 local_slots_[pid]);
            own_local(pid);
        }
        if (fn.is_closure_lifted && !fn.capture_unpack_locals.empty())
            emit_capture_unpack(fn);

        if (opts_.instrument_functions && !fn.is_no_profile && !fn.is_extern) {
            builder_.CreateCall(
                rt_fn("slang_rt_trace_enter", void_ty_, {ptr_ty_}),
                {make_global_cstr(fn.name)});
        }

        if (fn.body != nullptr)
            emit_block(*fn.body);

        // Ensure every function exits with a valid LLVM terminator.
        pop_cleanups(0);
        if (!is_terminated()) {
            if (lfn->getReturnType()->isVoidTy())
                builder_.CreateRetVoid();
            else
                builder_.CreateRet(llvm::Constant::getNullValue(lfn->getReturnType()));
        }

        if (opts_.instrument_functions && !fn.is_no_profile && !fn.is_extern) {
            llvm::Value* fn_cstr = make_global_cstr(fn.name);
            auto exit_fn = rt_fn("slang_rt_trace_exit", void_ty_, {ptr_ty_});
            for (auto& bb : *lfn) {
                if (auto* ret = llvm::dyn_cast<llvm::ReturnInst>(
                        bb.getTerminator())) {
                    auto* ci = llvm::CallInst::Create(
                        exit_fn, {fn_cstr}, "", ret->getIterator());
                    ci->setDebugLoc(ret->getDebugLoc());
                }
            }
        }
        cur_di_sp_ = nullptr;
        builder_.SetCurrentDebugLocation(llvm::DebugLoc());
    }

    /// @brief Emits a stackless LLVM `llvm.coro.*` dual entry (`name$coro`) for suspending functions
    ///        so `CoroSplitPass` splits it into a resumable coroutine state machine.
    void emit_coro_dual_entry(const HirFunction& fn)
    {
        auto* ft = llvm::FunctionType::get(ptr_ty_, {}, false);
        auto* coro_fn = llvm::Function::Create(
            ft, llvm::Function::ExternalLinkage, fn.name + "$coro", mod_);
        coro_fn->addFnAttr(llvm::Attribute::PresplitCoroutine);

        auto* entry = llvm::BasicBlock::Create(ctx_, "entry", coro_fn);
        auto* suspend_bb = llvm::BasicBlock::Create(ctx_, "suspend", coro_fn);
        auto* cleanup_bb = llvm::BasicBlock::Create(ctx_, "cleanup", coro_fn);
        auto* exit_bb = llvm::BasicBlock::Create(ctx_, "exit", coro_fn);

        builder_.SetInsertPoint(entry);
        auto* token_ty = llvm::Type::getTokenTy(ctx_);
        auto coro_id_fn = rt_fn("llvm.coro.id", token_ty,
                                {i32_ty_, ptr_ty_, ptr_ty_, ptr_ty_});
        auto coro_size_fn = rt_fn("llvm.coro.size.i64", i64_ty_, {});
        auto coro_begin_fn =
            rt_fn("llvm.coro.begin", ptr_ty_, {token_ty, ptr_ty_});
        auto coro_suspend_fn =
            rt_fn("llvm.coro.suspend", i8_ty_, {token_ty, i1_ty_});
        auto coro_free_fn =
            rt_fn("llvm.coro.free", ptr_ty_, {token_ty, ptr_ty_});
        auto coro_end_fn =
            rt_fn("llvm.coro.end", i1_ty_, {ptr_ty_, i1_ty_, token_ty});
        auto malloc_fn = rt_fn("malloc", ptr_ty_, {i64_ty_});
        auto free_fn = rt_fn("free", void_ty_, {ptr_ty_});

        auto* null_ptr = llvm::ConstantPointerNull::get(ptr_ty_);
        auto* id = builder_.CreateCall(
            coro_id_fn, {llvm::ConstantInt::get(i32_ty_, 0), null_ptr, null_ptr,
                         null_ptr});
        auto* sz = builder_.CreateCall(coro_size_fn, {});
        auto* frame_mem = builder_.CreateCall(malloc_fn, {sz});
        auto* hdl = builder_.CreateCall(coro_begin_fn, {id, frame_mem});

        auto* susp = builder_.CreateCall(
            coro_suspend_fn, {llvm::ConstantTokenNone::get(ctx_),
                              llvm::ConstantInt::getFalse(ctx_)});
        auto* sw = builder_.CreateSwitch(susp, suspend_bb, 2);
        sw->addCase(llvm::ConstantInt::get(i8_ty_, 0), cleanup_bb);
        sw->addCase(llvm::ConstantInt::get(i8_ty_, 1), cleanup_bb);

        builder_.SetInsertPoint(cleanup_bb);
        auto* mem_to_free = builder_.CreateCall(coro_free_fn, {id, hdl});
        builder_.CreateCall(free_fn, {mem_to_free});
        builder_.CreateBr(suspend_bb);

        builder_.SetInsertPoint(suspend_bb);
        builder_.CreateCall(coro_end_fn,
                            {hdl, llvm::ConstantInt::getFalse(ctx_),
                             llvm::ConstantTokenNone::get(ctx_)});
        builder_.CreateBr(exit_bb);

        builder_.SetInsertPoint(exit_bb);
        builder_.CreateRet(hdl);
    }

    // ========================================================================
    // Statements & Drop Elaboration
    // ========================================================================

    /// @brief Returns whether the current block already ends in a jump or return.
    bool is_terminated() const
    {
        return builder_.GetInsertBlock()->getTerminator() != nullptr;
    }

    /// @brief Returns the address of the value bound to local @p id.
    llvm::Value* local_ptr(LocalId id)
    {
        if (alias_slots_[id] != nullptr)
            return builder_.CreateLoad(ptr_ty_, alias_slots_[id]);
        return local_slots_[id];
    }

    /// @brief Binds local @p id to a value that stays owned by the place @p ptr.
    void alias_local(LocalId id, llvm::Value* ptr)
    {
        if (alias_slots_[id] == nullptr)
            alias_slots_[id] = create_entry_alloca(ptr_ty_, "alias");
        builder_.CreateStore(ptr, alias_slots_[id]);
    }

    /// @brief Creates an ownership flag that is clear on function entry.
    llvm::AllocaInst* create_flag()
    {
        llvm::IRBuilder<> tmp(&cur_llvm_fn_->getEntryBlock(),
                              cur_llvm_fn_->getEntryBlock().begin());
        auto* flag = tmp.CreateAlloca(i1_ty_, nullptr, "owned");
        tmp.CreateStore(llvm::ConstantInt::getFalse(ctx_), flag);
        return flag;
    }

    void set_flag(llvm::AllocaInst* flag, bool value)
    {
        if (flag != nullptr)
            builder_.CreateStore(value ? llvm::ConstantInt::getTrue(ctx_)
                                       : llvm::ConstantInt::getFalse(ctx_),
                                 flag);
    }

    /// @brief Registers the destruction of @p ptr with the current scope.
    void push_drop(TypeId type, llvm::Value* ptr, llvm::AllocaInst* flag,
                   bool is_temporary = false)
    {
        cleanups_.push_back(Cleanup{.kind = Cleanup::Kind::Drop,
                                    .is_temporary = is_temporary,
                                    .type = type,
                                    .ptr = ptr,
                                    .flag = flag});
    }

    /// @brief Takes ownership of the value just stored in local @p id, if the
    ///        binding owns its value at all.
    /// @param is_present Optional `i1` that tells whether there is a value.
    void own_local(LocalId id, llvm::Value* is_present = nullptr)
    {
        const HirLocal& loc = cur_hir_fn_->locals[id];
        if (!loc.needs_drop)
            return;
        if (local_flags_[id] == nullptr)
            local_flags_[id] = create_flag();
        if (is_present != nullptr)
            builder_.CreateStore(is_present, local_flags_[id]);
        else
            set_flag(local_flags_[id], true);
        push_drop(loc.type, local_slots_[id], local_flags_[id]);
    }

    /// @brief Binds local @p id to the value at @p ptr, which keeps owning it.
    ///
    /// Numbers and shared handles are duplicated, other owning types aliased,
    /// and plain data copied.
    void bind_borrowed(LocalId id, llvm::Value* ptr, llvm::Align align)
    {
        const HirLocal& loc = cur_hir_fn_->locals[id];
        llvm::Type* ty = lower_type(loc.type);
        if (ty->isVoidTy())
            return;
        if (!loc.needs_drop && type_needs_drop(hir_, loc.type)) {
            alias_local(id, ptr);
            return;
        }
        llvm::Value* val = builder_.CreateAlignedLoad(ty, ptr, align);
        if (loc.needs_drop)
            val = emit_clone(val, loc.type);
        builder_.CreateStore(val, local_slots_[id]);
        own_local(id);
    }

    /// @brief Calls a runtime function that retains or destroys a handle.
    /// @param fn Symbol from handle_clone_fn() or handle_drop_fn().
    /// @param val Handle; a function value or an `Any` is passed as its parts.
    /// @param type Type of @p val.
    void emit_handle_call(std::string_view fn, llvm::Value* val, TypeId type)
    {
        std::vector<llvm::Value*> args{val};
        const auto& kind = hir_.types.get(type).kind;
        if (std::holds_alternative<FunctionType>(kind))
            args = {builder_.CreateExtractValue(val, 1)};
        else if (std::holds_alternative<AnyType>(kind))
            args = {builder_.CreateExtractValue(val, 0),
                    builder_.CreateExtractValue(val, 1)};
        const std::vector<llvm::Type*> params(args.size(), ptr_ty_);
        builder_.CreateCall(rt_fn(fn, void_ty_, params), args);
    }

    /// @brief Duplicates a number or shared handle.
    llvm::Value* emit_clone(llvm::Value* val, TypeId type)
    {
        const std::string_view fn = handle_clone_fn(hir_.types, type);
        if (fn.ends_with("_retain")) {
            emit_handle_call(fn, val, type);
            return val;
        }
        return builder_.CreateCall(rt_fn(fn, ptr_ty_, {ptr_ty_}), {val});
    }

    /// @brief Destroys the value of type @p type stored at @p ptr.
    /// @param region Active region handed to destructors that allocate.
    void emit_drop_at(llvm::Value* ptr, TypeId type, llvm::Value* region)
    {
        if (!type_needs_drop(hir_, type))
            return;
        if (const auto fn = handle_drop_fn(hir_.types, type); !fn.empty()) {
            emit_handle_call(fn, builder_.CreateLoad(lower_type(type), ptr),
                             type);
            return;
        }
        builder_.CreateCall(drop_glue(type), {ptr, region});
    }

    /// @brief Emits `r.alloc(value)`: moves the value into the active region
    ///        and has the region destroy it when it ends.
    /// @param call Call of `__slang_region_alloc` with `r` and the value.
    /// @return Pointer to the value in the region.
    llvm::Value* emit_region_alloc(const HirCall& call)
    {
        const auto vals = emit_operands(call.args);
        // `r` points at the slot that holds the region's handle.
        llvm::Value* region = builder_.CreateLoad(ptr_ty_, vals[0]);
        const TypeId type = call.args[1]->type;
        llvm::Type* ty = lower_type(type);
        if (ty->isVoidTy())
            ty = i8_ty_;
        const auto& dl = mod_.getDataLayout();
        llvm::Value* mem = builder_.CreateCall(
            rt_fn("slang_rt_region_alloc", ptr_ty_, {ptr_ty_, i64_ty_, i64_ty_}),
            {region,
             llvm::ConstantInt::get(i64_ty_, dl.getTypeAllocSize(ty)),
             llvm::ConstantInt::get(i64_ty_, dl.getABITypeAlign(ty).value())});
        if (vals[1] != nullptr && !vals[1]->getType()->isVoidTy() &&
            vals[1]->getType() == ty)
            builder_.CreateStore(vals[1], mem);
        if (type_needs_drop(hir_, type)) {
            builder_.CreateCall(rt_fn("slang_rt_region_defer_drop", void_ty_,
                                      {ptr_ty_, ptr_ty_, ptr_ty_}),
                                {region, mem, region_dtor(type)});
        }
        return mem;
    }

    /// @brief Returns `void(ptr value)` destroying a value kept in a region.
    llvm::Function* region_dtor(TypeId type)
    {
        const std::string name = std::format("__slang_region_dtor_{}", type);
        if (llvm::Function* fn = mod_.getFunction(name))
            return fn;
        return emit_helper_fn(name, void_ty_, {ptr_ty_},
                              [&](llvm::Function* fn) {
                                  emit_drop_at(
                                      fn->getArg(0), type,
                                      llvm::ConstantPointerNull::get(ptr_ty_));
                                  builder_.CreateRetVoid();
                              });
    }

    /// @brief Returns `void(ptr value, ptr region)` destroying an aggregate.
    ///
    /// A struct's own `drop` runs first, then its members in declaration order.
    llvm::Function* drop_glue(TypeId type)
    {
        if (const auto it = drop_glue_.find(type); it != drop_glue_.end())
            return it->second;
        return emit_helper_fn(
            std::format("__slang_drop_glue_{}", type), void_ty_,
            {ptr_ty_, ptr_ty_}, [&](llvm::Function* fn) {
                // Registered first: a destructor may reach its own type again.
                drop_glue_[type] = fn;
                emit_drop_members(type, fn->getArg(0), fn->getArg(1));
                builder_.CreateRetVoid();
            });
    }

    /// @brief Emits the body of drop_glue() for @p type at @p ptr.
    void emit_drop_members(TypeId type, llvm::Value* ptr, llvm::Value* region)
    {
        const auto& kind = hir_.types.get(type).kind;
        if (const auto* st = std::get_if<StructType>(&kind)) {
            const auto& hs = hir_.structs[st->struct_id];
            if (hs.implements_drop) {
                const auto it = fn_map_.find(hs.drop_fn_name);
                if (it == fn_map_.end()) {
                    report_internal_error(
                        std::format("internal error: destructor '{}' was not lowered",
                                    hs.drop_fn_name));
                    return;
                }
                std::vector<llvm::Value*> args{ptr};
                if (fn_meta_.at(hs.drop_fn_name)->allocates)
                    args.push_back(region);
                builder_.CreateCall(it->second, args);
            }
            for (unsigned i = 0; i < hs.fields.size(); ++i) {
                if (type_needs_drop(hir_, hs.fields[i].type)) {
                    emit_drop_at(builder_.CreateStructGEP(
                                     struct_types_[st->struct_id], ptr, i),
                                 hs.fields[i].type, region);
                }
            }
        } else if (const auto* tt = std::get_if<TupleType>(&kind)) {
            for (unsigned i = 0; i < tt->elems.size(); ++i) {
                if (type_needs_drop(hir_, tt->elems[i])) {
                    emit_drop_at(
                        builder_.CreateStructGEP(lower_type(type), ptr, i),
                        tt->elems[i], region);
                }
            }
        } else if (const auto* at = std::get_if<ArrayType>(&kind)) {
            emit_drop_array(*at, ptr, region);
        } else if (const auto* et = std::get_if<EnumType>(&kind)) {
            const auto& variants = hir_.enums[et->enum_id].variants;
            emit_drop_variants(
                ptr, lower_type(type), variants.size(), [&](std::size_t v) {
                    const auto& payload = variants[v].payload;
                    for (std::uint32_t i = 0; i < payload.size(); ++i) {
                        if (type_needs_drop(hir_, payload[i])) {
                            emit_drop_at(
                                enum_payload_ptr(ptr, et->enum_id,
                                                 static_cast<std::uint32_t>(v),
                                                 i),
                                payload[i], region);
                        }
                    }
                });
        } else if (const auto* ut = std::get_if<UnionType>(&kind)) {
            emit_drop_variants(
                ptr, lower_type(type), ut->members.size(), [&](std::size_t m) {
                    emit_drop_at(
                        builder_.CreateStructGEP(lower_type(type), ptr, 1),
                        ut->members[m], region);
                });
        }
    }

    /// @brief Destroys every element of the array at @p ptr, first to last.
    void emit_drop_array(const ArrayType& at, llvm::Value* ptr,
                         llvm::Value* region)
    {
        llvm::AllocaInst* idx = create_entry_alloca(i64_ty_, "i");
        builder_.CreateStore(llvm::ConstantInt::get(i64_ty_, 0), idx);
        auto* head = llvm::BasicBlock::Create(ctx_, "arr.hdr", cur_llvm_fn_);
        auto* body = llvm::BasicBlock::Create(ctx_, "arr.body", cur_llvm_fn_);
        auto* done = llvm::BasicBlock::Create(ctx_, "arr.end", cur_llvm_fn_);
        builder_.CreateBr(head);
        builder_.SetInsertPoint(head);
        llvm::Value* i = builder_.CreateLoad(i64_ty_, idx);
        builder_.CreateCondBr(
            builder_.CreateICmpULT(i, llvm::ConstantInt::get(i64_ty_, at.length)),
            body, done);
        builder_.SetInsertPoint(body);
        emit_drop_at(builder_.CreateGEP(lower_type(at.elem), ptr, {i}), at.elem,
                     region);
        builder_.CreateStore(
            builder_.CreateAdd(i, llvm::ConstantInt::get(i64_ty_, 1)), idx);
        builder_.CreateBr(head);
        builder_.SetInsertPoint(done);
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

    /// @brief Returns how many region blocks of this function are open.
    [[nodiscard]] std::size_t open_region_count() const
    {
        return static_cast<std::size_t>(
            std::ranges::count(cleanups_, Cleanup::Kind::RestoreRegion,
                               &Cleanup::kind));
    }

    /// @brief Copies what @p val owns out of the given regions into @p to.
    /// @param val Value being moved.
    /// @param type Its type.
    /// @param leaving Slots holding the regions it is moving out of.
    /// @param to Region that receives it, or null for the heap.
    /// @return The value, with its region memory replaced.
    llvm::Value* relocate_value(llvm::Value* val, TypeId type,
                                const std::vector<llvm::Value*>& leaving,
                                llvm::Value* to)
    {
        llvm::AllocaInst* slot = spill(val, "reloc");
        for (llvm::Value* region : leaving) {
            emit_relocate_at(slot, type, builder_.CreateLoad(ptr_ty_, region),
                             to);
        }
        return builder_.CreateLoad(val->getType(), slot);
    }

    /// @brief Prepares a value carried by a jump out of region blocks.
    /// @param val Value being carried.
    /// @param type Its type.
    /// @param depth Cleanup depth of the jump's target.
    /// @return The value, safe to use after the regions have ended.
    llvm::Value* relocate_for_exit(llvm::Value* val, TypeId type,
                                   std::size_t depth)
    {
        if (!type_needs_relocate(hir_, type))
            return val;
        std::vector<llvm::Value*> leaving;
        llvm::Value* target = nullptr;
        for (std::size_t i = cleanups_.size(); i > depth; --i) {
            const Cleanup& c = cleanups_[i - 1];
            if (c.kind == Cleanup::Kind::RestoreRegion) {
                leaving.push_back(c.region);
                target = c.ptr;
            }
        }
        if (leaving.empty())
            return val;
        return relocate_value(val, type, leaving,
                              builder_.CreateLoad(ptr_ty_, target));
    }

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
                                    const HirExpr& target)
    {
        if (!type_needs_relocate(hir_, type))
            return val;
        const std::optional<std::size_t> depth = place_region_depth(target);

        // Region blocks, outermost first.
        std::vector<const Cleanup*> open;
        for (const Cleanup& c : cleanups_) {
            if (c.kind == Cleanup::Kind::RestoreRegion)
                open.push_back(&c);
        }
        std::vector<llvm::Value*> leaving;
        for (std::size_t i = open.size(); i > depth.value_or(0); --i)
            leaving.push_back(open[i - 1]->region);
        llvm::Value* to = nullptr;
        if (depth.has_value()) {
            if (leaving.empty())
                return val;
            to = builder_.CreateLoad(ptr_ty_, open[*depth]->ptr);
        } else {
            // The region the caller handed in may end before the place does.
            if (cur_hir_fn_->allocates && cur_hir_fn_->name != "main") {
                leaving.push_back(open.empty() ? active_region_slot_
                                               : open.front()->ptr);
            }
            if (leaving.empty())
                return val;
            to = llvm::ConstantPointerNull::get(ptr_ty_);
        }
        return relocate_value(val, type, leaving, to);
    }

    /// @brief Copies owned arguments out of this function's region blocks when
    ///        the callee may store them through a `*mut` argument.
    ///
    /// The callee's body is not looked at (rule 9): any value it takes may end
    /// up in any place it can change. A place lent with `x.&mut` keeps the
    /// region of `x`; one behind another pointer gets the heap.
    /// @param exprs Argument expressions.
    /// @param vals Their values, replaced where memory moves.
    void relocate_call_args(const std::vector<std::unique_ptr<HirExpr>>& exprs,
                            std::vector<llvm::Value*>& vals)
    {
        const std::size_t open = open_region_count();
        if (open == 0)
            return;
        // Outermost region depth among the places the callee may write to.
        std::optional<std::size_t> dest = open;
        bool any_place = false;
        for (const auto& e : exprs) {
            if (e == nullptr)
                continue;
            const auto* ptr = std::get_if<PointerType>(&hir_.types.get(e->type).kind);
            if (ptr == nullptr || !ptr->is_mut)
                continue;
            any_place = true;
            const auto* addr = std::get_if<HirAddrOf>(&e->kind);
            const std::optional<std::size_t> d =
                addr != nullptr && addr->target != nullptr
                    ? place_region_depth(*addr->target)
                    : std::nullopt;
            if (!d.has_value() || !dest.has_value())
                dest = std::nullopt;
            else
                dest = std::min(*dest, *d);
        }
        if (!any_place || dest == open)
            return;
        for (std::size_t i = 0; i < exprs.size() && i < vals.size(); ++i) {
            if (exprs[i] == nullptr || vals[i] == nullptr ||
                !type_needs_relocate(hir_, exprs[i]->type))
                continue;
            vals[i] = relocate_out_of_open(vals[i], exprs[i]->type, dest);
        }
    }

    /// @brief Returns the number of region blocks open where the place's
    ///        storage was declared, or nothing when it is behind a pointer.
    [[nodiscard]] std::optional<std::size_t>
    place_region_depth(const HirExpr& target) const
    {
        const HirExpr* place = &target;
        for (;;) {
            if (const auto* ref = std::get_if<HirLocalRef>(&place->kind))
                return local_region_depth_[ref->local_id];
            const HirExpr* base = nullptr;
            if (const auto* field = std::get_if<HirField>(&place->kind))
                base = field->target.get();
            else if (const auto* index = std::get_if<HirIndex>(&place->kind))
                base = index->target.get();
            if (base == nullptr)
                return std::nullopt;
            const auto& kind = hir_.types.get(base->type).kind;
            if (std::holds_alternative<PointerType>(kind) ||
                std::holds_alternative<SliceType>(kind))
                return std::nullopt;
            place = base;
        }
    }

    /// @brief Moves a value out of the region blocks opened after @p depth.
    /// @param val Value being moved.
    /// @param type Its type.
    /// @param depth Open blocks that outlive the destination; nothing means
    ///        the destination may outlive all of them, so it gets the heap.
    /// @return The value, with its memory in the destination's region.
    llvm::Value* relocate_out_of_open(llvm::Value* val, TypeId type,
                                      std::optional<std::size_t> depth)
    {
        std::vector<const Cleanup*> open;
        for (const Cleanup& c : cleanups_) {
            if (c.kind == Cleanup::Kind::RestoreRegion)
                open.push_back(&c);
        }
        std::vector<llvm::Value*> leaving;
        for (std::size_t i = open.size(); i > depth.value_or(0); --i)
            leaving.push_back(open[i - 1]->region);
        if (leaving.empty())
            return val;
        llvm::Value* to = llvm::ConstantPointerNull::get(ptr_ty_);
        if (depth.has_value())
            to = builder_.CreateLoad(ptr_ty_, open[*depth]->ptr);
        return relocate_value(val, type, leaving, to);
    }

    /// @brief Moves what the value at @p ptr owns out of the region @p from.
    void emit_relocate_at(llvm::Value* ptr, TypeId type, llvm::Value* from,
                          llvm::Value* to)
    {
        if (std::holds_alternative<StringType>(hir_.types.get(type).kind)) {
            builder_.CreateCall(rt_fn("slang_rt_string_relocate", void_ty_,
                                      {ptr_ty_, ptr_ty_, ptr_ty_}),
                                {ptr, from, to});
            return;
        }
        builder_.CreateCall(relocate_glue(type), {ptr, from, to});
    }

    /// @brief Returns `void(ptr value, ptr from, ptr to)` relocating an
    ///        aggregate or container.
    llvm::Function* relocate_glue(TypeId type)
    {
        if (const auto it = relocate_glue_.find(type);
            it != relocate_glue_.end())
            return it->second;
        return emit_helper_fn(
            std::format("__slang_relocate_glue_{}", type), void_ty_,
            {ptr_ty_, ptr_ty_, ptr_ty_}, [&](llvm::Function* fn) {
                relocate_glue_[type] = fn;
                emit_relocate_members(type, fn->getArg(0), fn->getArg(1),
                                      fn->getArg(2));
                builder_.CreateRetVoid();
            });
    }

    /// @brief Emits the body of relocate_glue() for @p type at @p ptr.
    void emit_relocate_members(TypeId type, llvm::Value* ptr,
                               llvm::Value* from, llvm::Value* to)
    {
        const auto member = [&](llvm::Value* at, TypeId t) {
            if (type_needs_relocate(hir_, t))
                emit_relocate_at(at, t, from, to);
        };
        const auto& kind = hir_.types.get(type).kind;
        if (const auto* st = std::get_if<StructType>(&kind)) {
            const auto& hs = hir_.structs[st->struct_id];
            if (!hs.relocate_fn_name.empty()) {
                const auto it = fn_map_.find(hs.relocate_fn_name);
                if (it == fn_map_.end()) {
                    report_internal_error(std::format(
                        "internal error: method '{}' was not lowered",
                        hs.relocate_fn_name));
                    return;
                }
                std::vector<llvm::Value*> args{ptr, from, to};
                if (fn_meta_.at(hs.relocate_fn_name)->allocates)
                    args.push_back(llvm::ConstantPointerNull::get(ptr_ty_));
                builder_.CreateCall(it->second, args);
                return;
            }
            for (unsigned i = 0; i < hs.fields.size(); ++i) {
                member(builder_.CreateStructGEP(struct_types_[st->struct_id],
                                                ptr, i),
                       hs.fields[i].type);
            }
        } else if (const auto* tt = std::get_if<TupleType>(&kind)) {
            for (unsigned i = 0; i < tt->elems.size(); ++i) {
                member(builder_.CreateStructGEP(lower_type(type), ptr, i),
                       tt->elems[i]);
            }
        } else if (const auto* at = std::get_if<ArrayType>(&kind)) {
            for (std::uint64_t i = 0; i < at->length; ++i) {
                member(builder_.CreateGEP(
                           lower_type(at->elem), ptr,
                           {llvm::ConstantInt::get(i64_ty_, i)}),
                       at->elem);
            }
        } else if (const auto* et = std::get_if<EnumType>(&kind)) {
            const auto& variants = hir_.enums[et->enum_id].variants;
            emit_drop_variants(
                ptr, lower_type(type), variants.size(), [&](std::size_t v) {
                    const auto& payload = variants[v].payload;
                    for (std::uint32_t i = 0; i < payload.size(); ++i) {
                        member(enum_payload_ptr(ptr, et->enum_id,
                                                static_cast<std::uint32_t>(v),
                                                i),
                               payload[i]);
                    }
                });
        } else if (const auto* ut = std::get_if<UnionType>(&kind)) {
            emit_drop_variants(
                ptr, lower_type(type), ut->members.size(), [&](std::size_t m) {
                    member(builder_.CreateStructGEP(lower_type(type), ptr, 1),
                           ut->members[m]);
                });
        }
    }

    /// @brief Emits the work of one cleanup entry at the current position.
    void emit_cleanup(const Cleanup& c)
    {
        switch (c.kind) {
        case Cleanup::Kind::RestoreRegion:
            builder_.CreateStore(builder_.CreateLoad(ptr_ty_, c.ptr),
                                 active_region_slot_);
            return;
        case Cleanup::Kind::ResetRegion:
            builder_.CreateCall(rt_fn("slang_rt_region_reset", void_ty_, {ptr_ty_}),
                                {builder_.CreateLoad(ptr_ty_, c.ptr)});
            return;
        case Cleanup::Kind::Finally: {
            // The block sees only the control targets outside its loop.
            const auto saved = control_stack_;
            control_stack_.erase(control_stack_.begin() +
                                     static_cast<std::ptrdiff_t>(c.control_depth),
                                 control_stack_.end());
            emit_block(*c.loop->finally_block);
            control_stack_ = saved;
            return;
        }
        case Cleanup::Kind::Drop: {
            llvm::BasicBlock* done = nullptr;
            if (c.flag != nullptr) {
                auto* drop_bb =
                    llvm::BasicBlock::Create(ctx_, "drop", cur_llvm_fn_);
                done = llvm::BasicBlock::Create(ctx_, "drop.end", cur_llvm_fn_);
                builder_.CreateCondBr(builder_.CreateLoad(i1_ty_, c.flag),
                                      drop_bb, done);
                builder_.SetInsertPoint(drop_bb);
                set_flag(c.flag, false);
            }
            emit_drop_at(c.ptr, c.type,
                         builder_.CreateLoad(ptr_ty_, active_region_slot_));
            if (done != nullptr) {
                builder_.CreateBr(done);
                builder_.SetInsertPoint(done);
            }
            return;
        }
        }
    }

    /// @brief Emits all cleanups above @p depth for a jump, newest first.
    /// @note The stack is unchanged afterwards: other paths still owe the work.
    void emit_cleanups_for_jump(std::size_t depth)
    {
        const auto saved = cleanups_;
        while (cleanups_.size() > depth && !is_terminated()) {
            const Cleanup c = cleanups_.back();
            cleanups_.pop_back();
            emit_cleanup(c);
        }
        cleanups_ = saved;
    }

    /// @brief Ends the scope that started at @p depth.
    void pop_cleanups(std::size_t depth)
    {
        emit_cleanups_for_jump(depth);
        cleanups_.resize(depth);
    }

    /// @brief Destroys the temporaries registered since @p depth, keeping
    ///        variables declared meanwhile.
    void end_statement(std::size_t depth)
    {
        for (std::size_t i = cleanups_.size(); i > depth; --i) {
            if (!cleanups_[i - 1].is_temporary)
                continue;
            if (!is_terminated())
                emit_cleanup(Cleanup(cleanups_[i - 1]));
            cleanups_.erase(cleanups_.begin() + static_cast<std::ptrdiff_t>(i - 1));
        }
    }

    /// @brief Keeps a fresh value alive until its statement (or block) ends.
    /// @param val Owned value of type @p type.
    /// @param is_temporary `false` to keep it until the enclosing block ends.
    /// @return Slot holding the value, and its ownership flag.
    std::pair<llvm::AllocaInst*, llvm::AllocaInst*>
    hold_temporary(llvm::Value* val, TypeId type, bool is_temporary = true)
    {
        llvm::AllocaInst* slot = spill(val, "tmp");
        llvm::AllocaInst* flag = create_flag();
        set_flag(flag, true);
        push_drop(type, slot, flag, is_temporary);
        return {slot, flag};
    }

    /// @brief Evaluates @p expr only to look at its value.
    ///
    /// Unlike emit_expr(), which hands ownership of fresh values to the caller,
    /// this destroys them when the current statement ends.
    llvm::Value* emit_borrow(const HirExpr* expr)
    {
        llvm::Value* val = emit_expr(expr);
        if (expr != nullptr && val != nullptr && !is_borrowed_value(*expr) &&
            type_needs_drop(hir_, expr->type)) {
            hold_temporary(val, expr->type);
        }
        return val;
    }

    /// @brief Evaluates a loop or branch condition and drops its temporaries.
    llvm::Value* emit_condition(const HirExpr* expr)
    {
        const std::size_t depth = cleanups_.size();
        llvm::Value* val = emit_expr(expr);
        end_statement(depth);
        return val;
    }

    /// @brief Returns whether evaluating @p expr can neither jump nor panic.
    static bool is_trivial_operand(const HirExpr* expr)
    {
        return expr == nullptr ||
               std::holds_alternative<HirLocalRef>(expr->kind) ||
               std::holds_alternative<HirGlobalRef>(expr->kind) ||
               std::holds_alternative<HirIntLit>(expr->kind) ||
               std::holds_alternative<HirFloatLit>(expr->kind) ||
               std::holds_alternative<HirCharLit>(expr->kind) ||
               std::holds_alternative<HirBoolLit>(expr->kind) ||
               std::holds_alternative<HirStringLit>(expr->kind);
    }

    /// @brief Evaluates operands whose ownership the caller takes over together.
    ///
    /// An operand already evaluated is destroyed if a later one leaves the
    /// expression early, for example through `?`.
    /// @return One value per operand (`nullptr` for missing or unit operands).
    std::vector<llvm::Value*>
    emit_operands(const std::vector<std::unique_ptr<HirExpr>>& exprs)
    {
        std::size_t last_complex = 0;
        for (std::size_t i = 0; i < exprs.size(); ++i) {
            if (!is_trivial_operand(exprs[i].get()))
                last_complex = i;
        }
        std::vector<llvm::Value*> vals;
        vals.reserve(exprs.size());
        std::vector<llvm::AllocaInst*> held;
        for (std::size_t i = 0; i < exprs.size(); ++i) {
            llvm::Value* val = emit_expr(exprs[i].get());
            // A unit value produces nothing but still takes a place.
            if ((val == nullptr || val->getType()->isVoidTy()) &&
                lower_type(exprs[i]->type)->isVoidTy())
                val = llvm::ConstantInt::get(i8_ty_, 0);
            if (i < last_complex && val != nullptr &&
                type_needs_drop(hir_, exprs[i]->type))
                held.push_back(hold_temporary(val, exprs[i]->type).second);
            vals.push_back(val);
        }
        for (llvm::AllocaInst* flag : held)
            set_flag(flag, false);
        return vals;
    }

    /// @brief Returns the LLVM layout of a closure environment.
    llvm::StructType* capture_env_type(const std::vector<TypeId>& types,
                                       const std::vector<bool>& is_move)
    {
        std::vector<llvm::Type*> fields;
        fields.reserve(types.size());
        for (std::size_t i = 0; i < types.size(); ++i) {
            fields.push_back(is_capture_by_ref(hir_, types[i], is_move[i])
                                 ? ptr_ty_
                                 : storage_type(types[i]));
        }
        return llvm::StructType::get(ctx_, fields);
    }

    /// @brief Binds the captured variables of a closure from its environment.
    void emit_capture_unpack(const HirFunction& fn)
    {
        auto* env_ty =
            capture_env_type(fn.capture_unpack_types, fn.capture_is_move);
        llvm::Value* env_ptr = cur_llvm_fn_->getArg(0);
        for (std::size_t i = 0; i < fn.capture_unpack_locals.size(); ++i) {
            llvm::Value* field = builder_.CreateStructGEP(
                env_ty, env_ptr, static_cast<unsigned>(i));
            const LocalId id = fn.capture_unpack_locals[i];
            if (is_capture_by_ref(hir_, fn.capture_unpack_types[i],
                                  fn.capture_is_move[i])) {
                alias_local(id, builder_.CreateLoad(ptr_ty_, field));
            } else {
                bind_borrowed(id, field,
                              mod_.getDataLayout().getABITypeAlign(
                                  env_ty->getElementType(
                                      static_cast<unsigned>(i))));
            }
        }
    }

    /// @brief Allocates a shared box.
    /// @param type Type of its payload.
    /// @param destroy `void(ptr)` destructor, or `nullptr`.
    /// @return Payload address.
    llvm::Value* emit_shared_new(llvm::Type* type, llvm::Function* destroy)
    {
        llvm::Value* dtor = destroy;
        if (dtor == nullptr)
            dtor = llvm::ConstantPointerNull::get(ptr_ty_);
        return builder_.CreateCall(
            rt_fn("slang_rt_shared_new", ptr_ty_, {i64_ty_, ptr_ty_}),
            {llvm::ConstantInt::get(
                 i64_ty_, mod_.getDataLayout().getTypeAllocSize(type)),
             dtor});
    }

    /// @brief Returns the `void(ptr)` destructor of a closure environment.
    /// @return `nullptr` when the environment owns nothing.
    llvm::Function* capture_env_dtor(const HirClosure& e,
                                     llvm::StructType* env_ty)
    {
        const auto is_owned = [&](std::size_t i) {
            return type_needs_drop(hir_, e.capture_types[i]) &&
                   !is_capture_by_ref(hir_, e.capture_types[i],
                                      e.capture_is_move[i]);
        };
        bool owns_any = false;
        for (std::size_t i = 0; i < e.capture_types.size(); ++i)
            owns_any = owns_any || is_owned(i);
        if (!owns_any)
            return nullptr;
        const std::string name = e.lifted_fn_name + ".env.drop";
        if (llvm::Function* existing = mod_.getFunction(name))
            return existing;
        return emit_helper_fn(name, void_ty_, {ptr_ty_}, [&](llvm::Function* fn) {
            for (std::size_t i = 0; i < e.capture_types.size(); ++i) {
                if (is_owned(i)) {
                    emit_drop_at(
                        builder_.CreateStructGEP(env_ty, fn->getArg(0),
                                                 static_cast<unsigned>(i)),
                        e.capture_types[i],
                        llvm::ConstantPointerNull::get(ptr_ty_));
                }
            }
            builder_.CreateRetVoid();
        });
    }

    /// @brief Builds a closure value that owns a share of its environment.
    llvm::Value* emit_closure(const HirClosure& e)
    {
        llvm::Value* env_ptr = llvm::ConstantPointerNull::get(ptr_ty_);
        if (!e.capture_locals.empty()) {
            auto* env_ty = capture_env_type(e.capture_types, e.capture_is_move);
            env_ptr = emit_shared_new(env_ty, capture_env_dtor(e, env_ty));
            for (std::size_t i = 0; i < e.capture_locals.size(); ++i) {
                const LocalId lid = e.capture_locals[i];
                const TypeId type = e.capture_types[i];
                llvm::Value* field = builder_.CreateStructGEP(
                    env_ty, env_ptr, static_cast<unsigned>(i));
                if (is_capture_by_ref(hir_, type, e.capture_is_move[i])) {
                    builder_.CreateStore(local_ptr(lid), field);
                    continue;
                }
                if (lower_type(type)->isVoidTy())
                    continue;
                llvm::Value* val =
                    builder_.CreateLoad(local_types_[lid], local_ptr(lid));
                if (type_needs_drop(hir_, type)) {
                    if (e.capture_is_move[i])
                        set_flag(local_flags_[lid], false);
                    else
                        val = emit_clone(val, type);
                }
                builder_.CreateStore(val, field);
            }
        }
        llvm::Value* agg = llvm::Constant::getNullValue(closure_ty_);
        agg = builder_.CreateInsertValue(agg, fn_map_.at(e.lifted_fn_name), 0);
        return builder_.CreateInsertValue(agg, env_ptr, 1);
    }

    void emit_block(const HirBlock& blk)
    {
        const std::size_t depth = cleanups_.size();
        for (const auto& s : blk.stmts) {
            if (is_terminated())
                break;
            if (s != nullptr)
                emit_stmt(*s);
        }
        if (blk.is_scope)
            pop_cleanups(depth);
    }

    void emit_stmt(const HirStmt& stmt)
    {
        if (cur_di_sp_ != nullptr) {
            const unsigned line =
                stmt.span.start.line > 0 ? stmt.span.start.line : 1;
            const unsigned col =
                stmt.span.start.column > 0 ? stmt.span.start.column : 1;
            builder_.SetCurrentDebugLocation(
                llvm::DILocation::get(ctx_, line, col, cur_di_sp_));
        }
        const std::size_t depth = cleanups_.size();
        std::visit([this](const auto& s) { emit_stmt_kind(s); }, stmt.kind);
        end_statement(depth);
    }

    void emit_stmt_kind(const HirLocalInit& s)
    {
        local_region_depth_[s.local_id] = open_region_count();
        if (s.init == nullptr) {
            if (!lower_type(cur_hir_fn_->locals[s.local_id].type)->isVoidTy()) {
                builder_.CreateStore(
                    llvm::Constant::getNullValue(local_types_[s.local_id]),
                    local_slots_[s.local_id]);
            }
            own_local(s.local_id);
            return;
        }
        // Filled in place; a large array is not built as a value first.
        if (const auto* lit = std::get_if<HirArrayLit>(&s.init->kind);
            lit != nullptr && lit->repeat != 0) {
            fill_array(local_slots_[s.local_id], *lit->elements.front(),
                       lit->repeat);
            own_local(s.local_id);
            return;
        }
        if (const HirConst* array = const_array(*s.init)) {
            llvm::GlobalVariable* source = const_array_global(*array);
            const llvm::DataLayout& layout = mod_.getDataLayout();
            builder_.CreateMemCpy(
                local_slots_[s.local_id], llvm::MaybeAlign(), source,
                llvm::MaybeAlign(),
                layout.getTypeAllocSize(source->getValueType()));
            own_local(s.local_id);
            return;
        }
        // `var p = make().&;` keeps the pointee alive as long as `p`.
        const HirExpr* const saved = block_lived_;
        if (const auto* ao = std::get_if<HirAddrOf>(&s.init->kind))
            block_lived_ = ao->target.get();
        else if (const auto* sl = std::get_if<HirSlice>(&s.init->kind))
            block_lived_ = sl->target.get();
        // `const s: str = make();` keeps the String as long as `s`.
        if (const HirExpr* owner = viewed_string(*s.init))
            block_lived_ = owner;
        llvm::Value* val = emit_expr(s.init.get());
        block_lived_ = saved;
        if (is_terminated())
            return;
        if (val != nullptr && !val->getType()->isVoidTy())
            builder_.CreateStore(val, local_slots_[s.local_id]);
        own_local(s.local_id);
    }

    void emit_stmt_kind(const HirAssign& s) { emit_assign(s); }

    void emit_stmt_kind(const HirChanSend& s)
    {
        llvm::Value* ch = emit_borrow(s.channel.get());
        llvm::Value* word =
            encode_word(emit_expr(s.value.get()), s.value->type);
        builder_.CreateCall(
            rt_fn("slang_rt_chan_send", void_ty_, {ptr_ty_, i64_ty_}),
            {ch, word});
    }

    void emit_stmt_kind(const HirFor& s) { emit_for(s); }

    void emit_stmt_kind(const HirReturn& s)
    {
        llvm::Value* val = s.value ? emit_expr(s.value.get()) : nullptr;
        if (s.value != nullptr && val != nullptr && !is_terminated())
            val = relocate_for_exit(val, s.value->type, 0);
        emit_return(val);
    }

    /// @brief Runs every pending cleanup and returns @p val (`nullptr` = zero).
    void emit_return(llvm::Value* val)
    {
        if (is_terminated())
            return;
        emit_cleanups_for_jump(0);
        if (is_terminated())
            return;
        llvm::Type* ret_ty = cur_llvm_fn_->getReturnType();
        if (ret_ty->isVoidTy())
            builder_.CreateRetVoid();
        else if (val != nullptr)
            builder_.CreateRet(val);
        else
            builder_.CreateRet(llvm::Constant::getNullValue(ret_ty));
    }

    /// @brief Runs the cleanups owed on the way to @p bb and jumps there.
    void emit_jump(llvm::BasicBlock* bb, std::size_t cleanup_depth)
    {
        if (is_terminated())
            return;
        emit_cleanups_for_jump(cleanup_depth);
        if (!is_terminated())
            builder_.CreateBr(bb);
    }

    void emit_stmt_kind(const HirBreak& s)
    {
        if (const auto* tgt = find_control_target(s.label, true))
            emit_jump(tgt->break_bb, tgt->cleanup_depth);
    }

    void emit_stmt_kind(const HirContinue& s)
    {
        if (const auto* tgt = find_control_target(s.label, true))
            emit_jump(tgt->continue_bb, tgt->cleanup_depth);
    }

    void emit_stmt_kind(const HirYield& s)
    {
        llvm::Value* val = emit_expr(s.value.get());
        const auto* tgt = find_control_target(s.label, false);
        if (tgt == nullptr || is_terminated())
            return;
        if (tgt->result_slot != nullptr && val != nullptr &&
            !val->getType()->isVoidTy()) {
            builder_.CreateStore(
                relocate_for_exit(val, s.value->type, tgt->cleanup_depth),
                tgt->result_slot);
        }
        emit_jump(tgt->yield_bb, tgt->cleanup_depth);
    }

    void emit_stmt_kind(const HirExprStmt& s)
    {
        const auto* call =
            s.expr != nullptr ? std::get_if<HirCall>(&s.expr->kind) : nullptr;
        llvm::Value* val = emit_borrow(s.expr.get());
        // A bare `cor f();` has no handle left to wait on, so it runs detached.
        if (call != nullptr && call->is_coro_spawn && val != nullptr)
            builder_.CreateCall(
                rt_fn("slang_rt_task_detach", void_ty_, {ptr_ty_}), {val});
    }

    void emit_stmt_kind(const HirBlock& s) { emit_block(s); }

    ControlTarget* find_control_target(std::string_view label,
                                       bool must_be_loop) noexcept
    {
        for (std::size_t i = control_stack_.size(); i > 0; --i) {
            auto& t = control_stack_[i - 1];
            if (!label.empty()) {
                if (t.label == label)
                    return &t;
            } else if (t.is_loop == must_be_loop) {
                return &t;
            }
        }
        return nullptr;
    }

    llvm::Value* emit_lvalue_ptr(const HirExpr* expr)
    {
        if (expr == nullptr)
            return nullptr;
        if (const auto* lr = std::get_if<HirLocalRef>(&expr->kind))
            return lr->is_move ? nullptr : local_ptr(lr->local_id);
        if (const auto* fld = std::get_if<HirField>(&expr->kind)) {
            llvm::Value* base = nullptr;
            TypeId struct_tid = fld->target->type;
            if (fld->auto_deref) {
                base = emit_borrow(fld->target.get());
                if (const auto* pt = std::get_if<PointerType>(
                        &hir_.types.get(struct_tid).kind)) {
                    if (pt->is_region_fat)
                        base = builder_.CreateExtractValue(base, 0);
                    struct_tid = pt->pointee;
                }
            } else {
                base = emit_lvalue_ptr(fld->target.get());
            }
            if (base != nullptr) {
                if (const auto* st = std::get_if<StructType>(
                        &hir_.types.get(struct_tid).kind)) {
                    return builder_.CreateStructGEP(
                        struct_types_[st->struct_id], base, fld->field_index);
                }
                if (std::holds_alternative<TupleType>(
                        hir_.types.get(struct_tid).kind)) {
                    return builder_.CreateStructGEP(
                        lower_type(struct_tid), base, fld->field_index);
                }
            }
        }
        // Indexed and sliced where it is, without a copy.
        if (const HirConst* array = const_array(*expr))
            return const_array_global(*array);
        if (const auto* idx = std::get_if<HirIndex>(&expr->kind)) {
            // Extended by its own type; GEP would read a `u8` as signed.
            llvm::Value* i_val =
                widen_index(emit_expr(idx->index.get()), idx->index->type);
            const auto checked = [&](llvm::Value* length) {
                emit_trap_if(emit_past(i_val, length, false), "RT0010",
                             "index out of bounds");
                return builder_.CreateTrunc(i_val, i64_ty_);
            };
            const auto& tk = hir_.types.get(idx->target->type).kind;
            if (const auto* ar = std::get_if<ArrayType>(&tk)) {
                llvm::Value* arr_ptr = emit_lvalue_ptr(idx->target.get());
                if (arr_ptr == nullptr)
                    arr_ptr = spill(emit_borrow(idx->target.get()), "idx.arr");
                llvm::Type* arr_ty = lower_type(idx->target->type);
                return builder_.CreateGEP(
                    arr_ty, arr_ptr,
                    {llvm::ConstantInt::get(i64_ty_, 0),
                     checked(llvm::ConstantInt::get(i64_ty_, ar->length))});
            }
            if (const auto* sl = std::get_if<SliceType>(&tk)) {
                llvm::Value* slice_val = emit_borrow(idx->target.get());
                llvm::Value* data_ptr = builder_.CreateExtractValue(slice_val, 0);
                llvm::Value* at =
                    checked(builder_.CreateExtractValue(slice_val, 1));
                return builder_.CreateGEP(lower_type(sl->elem), data_ptr, {at});
            }
        }
        if (const auto* dr = std::get_if<HirDeref>(&expr->kind)) {
            llvm::Value* pval = emit_borrow(dr->target.get());
            if (const auto* pt = std::get_if<PointerType>(
                    &hir_.types.get(dr->target->type).kind)) {
                if (pt->is_region_fat)
                    return emit_checked_fat_ptr(pval, dr->check_gen_required);
            }
            return pval;
        }
        return nullptr;
    }

    void emit_assign(const HirAssign& a)
    {
        llvm::Value* ptr = emit_lvalue_ptr(a.target.get());
        if (a.op == ast::AssignOp::Assign) {
            llvm::Value* val = emit_expr(a.value.get());
            if (ptr == nullptr || val == nullptr)
                return;
            val = relocate_for_store(val, a.value->type, *a.target);
            emit_replace(*a.target, ptr, val);
            return;
        }
        llvm::Value* rhs = emit_borrow(a.value.get());
        if (ptr == nullptr || rhs == nullptr)
            return;

        llvm::Type* elem_ty = lower_type(a.target->type);
        llvm::Value* lhs = builder_.CreateLoad(elem_ty, ptr);
        emit_replace(*a.target, ptr,
                     emit_binary_values(ast::compound_operator(a.op),
                                        a.target->type, lhs, rhs));
    }

    /// @brief Stores @p val at @p ptr after destroying what @p target held.
    void emit_replace(const HirExpr& target, llvm::Value* ptr, llvm::Value* val)
    {
        if (type_needs_drop(hir_, target.type)) {
            const auto* lref = std::get_if<HirLocalRef>(&target.kind);
            llvm::AllocaInst* flag =
                lref != nullptr ? local_flags_[lref->local_id] : nullptr;
            emit_cleanup(Cleanup{.kind = Cleanup::Kind::Drop,
                                 .type = target.type,
                                 .ptr = ptr,
                                 .flag = flag});
            set_flag(flag, true);
        }
        builder_.CreateStore(val, ptr);
    }

    void emit_for(const HirFor& f)
    {
        // Scope of the loop header: init variables and iterable temporaries.
        const std::size_t scope_depth = cleanups_.size();
        auto* header_bb = llvm::BasicBlock::Create(ctx_, "for.hdr", cur_llvm_fn_);
        auto* body_bb = llvm::BasicBlock::Create(ctx_, "for.body", cur_llvm_fn_);
        auto* step_bb = llvm::BasicBlock::Create(ctx_, "for.step", cur_llvm_fn_);
        auto* normal_exit_bb =
            llvm::BasicBlock::Create(ctx_, "for.then", cur_llvm_fn_);
        auto* finally_bb =
            llvm::BasicBlock::Create(ctx_, "for.finally", cur_llvm_fn_);
        auto* after_bb = llvm::BasicBlock::Create(ctx_, "for.end", cur_llvm_fn_);

        llvm::AllocaInst* range_idx = nullptr;
        llvm::Value* range_len = nullptr;
        llvm::Value* range_base_ptr = nullptr;
        llvm::Type* range_elem_ty = nullptr;
        llvm::Value* chan_hdl = nullptr;
        llvm::Value* chan_word = nullptr;

        // `start..end` counts in the item variable's own type.
        llvm::AllocaInst* counter = nullptr;
        llvm::Value* limit = nullptr;

        if (f.mode == HirFor::Mode::ThreeClause && f.init != nullptr) {
            emit_stmt(*f.init);
        } else if (f.range_end != nullptr) {
            llvm::Value* first = emit_expr(f.iterable.get());
            limit = emit_expr(f.range_end.get());
            counter = create_entry_alloca(first->getType(), "range.n");
            builder_.CreateStore(first, counter);
        } else if (f.mode == HirFor::Mode::Range && f.iterable != nullptr) {
            if (f.iterable_is_channel) {
                chan_hdl = emit_borrow(f.iterable.get());
            } else {
                range_idx = create_entry_alloca(i64_ty_, "range.i");
                builder_.CreateStore(llvm::ConstantInt::get(i64_ty_, 0),
                                     range_idx);
                const auto& ik = hir_.types.get(f.iterable->type).kind;
                if (const auto* ar = std::get_if<ArrayType>(&ik)) {
                    range_elem_ty = lower_type(ar->elem);
                    range_len = llvm::ConstantInt::get(i64_ty_, ar->length);
                    if (llvm::Value* lv = emit_lvalue_ptr(f.iterable.get())) {
                        range_base_ptr = lv;
                    } else {
                        range_base_ptr =
                            spill(emit_borrow(f.iterable.get()), "range.arr");
                    }
                } else if (const auto* sl = std::get_if<SliceType>(&ik)) {
                    range_elem_ty = lower_type(sl->elem);
                    llvm::Value* sval = emit_borrow(f.iterable.get());
                    range_base_ptr = builder_.CreateExtractValue(sval, 0);
                    range_len = builder_.CreateExtractValue(sval, 1);
                }
            }
        }

        if (f.finally_block != nullptr) {
            cleanups_.push_back(
                Cleanup{.kind = Cleanup::Kind::Finally,
                        .loop = &f,
                        .control_depth = control_stack_.size()});
        }
        const std::size_t loop_depth = cleanups_.size();

        builder_.CreateBr(header_bb);
        builder_.SetInsertPoint(header_bb);

        if (f.mode == HirFor::Mode::Infinite) {
            builder_.CreateBr(body_bb);
        } else if (f.mode == HirFor::Mode::Condition ||
                   f.mode == HirFor::Mode::ThreeClause) {
            if (f.condition != nullptr) {
                llvm::Value* cond = emit_condition(f.condition.get());
                builder_.CreateCondBr(cond, body_bb, normal_exit_bb);
            } else {
                builder_.CreateBr(body_bb);
            }
        } else if (counter != nullptr) {
            llvm::Value* at =
                builder_.CreateLoad(counter->getAllocatedType(), counter);
            llvm::Value* more = is_unsigned_type(f.iterable->type)
                                    ? builder_.CreateICmpULT(at, limit)
                                    : builder_.CreateICmpSLT(at, limit);
            builder_.CreateCondBr(more, body_bb, normal_exit_bb);
        } else if (f.mode == HirFor::Mode::Range) {
            if (f.iterable_is_channel && chan_hdl != nullptr) {
                auto* ok_slot = create_entry_alloca(i32_ty_, "chan.ok");
                chan_word = builder_.CreateCall(
                    rt_fn("slang_rt_chan_recv", i64_ty_, {ptr_ty_, ptr_ty_}),
                    {chan_hdl, ok_slot});
                llvm::Value* ok = builder_.CreateICmpNE(
                    builder_.CreateLoad(i32_ty_, ok_slot),
                    llvm::ConstantInt::get(i32_ty_, 0));
                builder_.CreateCondBr(ok, body_bb, normal_exit_bb);
            } else if (range_idx != nullptr && range_len != nullptr) {
                llvm::Value* i_val = builder_.CreateLoad(i64_ty_, range_idx);
                llvm::Value* cond = builder_.CreateICmpULT(i_val, range_len);
                builder_.CreateCondBr(cond, body_bb, normal_exit_bb);
            } else {
                builder_.CreateBr(normal_exit_bb);
            }
        }

        builder_.SetInsertPoint(body_bb);
        if (chan_word != nullptr && f.item_local.has_value()) {
            const TypeId ity = cur_hir_fn_->locals[*f.item_local].type;
            if (llvm::Value* item = decode_word(chan_word, ity))
                builder_.CreateStore(item, local_slots_[*f.item_local]);
            own_local(*f.item_local);
        }
        if (counter != nullptr && f.item_local.has_value()) {
            // A copy, so that the body cannot change the count.
            builder_.CreateStore(
                builder_.CreateLoad(counter->getAllocatedType(), counter),
                local_slots_[*f.item_local]);
        }
        if (f.mode == HirFor::Mode::Range && !f.iterable_is_channel &&
            range_idx != nullptr && range_base_ptr != nullptr) {
            llvm::Value* i_val = builder_.CreateLoad(i64_ty_, range_idx);
            if (f.index_local.has_value())
                builder_.CreateStore(i_val, local_slots_[*f.index_local]);
            if (f.item_local.has_value()) {
                llvm::Value* elem_ptr =
                    builder_.CreateGEP(range_elem_ty, range_base_ptr, {i_val});
                bind_borrowed(
                    *f.item_local, elem_ptr,
                    mod_.getDataLayout().getABITypeAlign(range_elem_ty));
            }
        }

        control_stack_.push_back(ControlTarget{
            .label = f.label,
            .is_loop = true,
            .break_bb = finally_bb,
            .continue_bb = step_bb,
            .yield_bb = nullptr,
            .result_slot = nullptr,
            .result_ty = nullptr,
            .cleanup_depth = loop_depth,
        });

        if (f.body != nullptr)
            emit_block(*f.body);
        control_stack_.pop_back();
        pop_cleanups(loop_depth);

        if (builder_.GetInsertBlock()->getTerminator() == nullptr)
            builder_.CreateBr(step_bb);

        builder_.SetInsertPoint(step_bb);
        if (counter != nullptr) {
            llvm::Value* at =
                builder_.CreateLoad(counter->getAllocatedType(), counter);
            builder_.CreateStore(
                builder_.CreateAdd(at, llvm::ConstantInt::get(at->getType(), 1)),
                counter);
        } else if (f.mode == HirFor::Mode::ThreeClause && f.post != nullptr) {
            emit_stmt(*f.post);
        } else if (f.mode == HirFor::Mode::Range && range_idx != nullptr) {
            llvm::Value* next_i = builder_.CreateAdd(
                builder_.CreateLoad(i64_ty_, range_idx),
                llvm::ConstantInt::get(i64_ty_, 1));
            builder_.CreateStore(next_i, range_idx);
        }
        if (builder_.GetInsertBlock()->getTerminator() == nullptr)
            builder_.CreateBr(header_bb);

        builder_.SetInsertPoint(normal_exit_bb);
        if (f.then_block != nullptr)
            emit_block(*f.then_block);
        if (builder_.GetInsertBlock()->getTerminator() == nullptr)
            builder_.CreateBr(finally_bb);

        builder_.SetInsertPoint(finally_bb);
        pop_cleanups(scope_depth);
        if (builder_.GetInsertBlock()->getTerminator() == nullptr)
            builder_.CreateBr(after_bb);

        builder_.SetInsertPoint(after_bb);
    }

    // ========================================================================
    // Expressions
    // ========================================================================

    llvm::Value* emit_checked_fat_ptr(llvm::Value* fat_ptr,
                                      bool check_gen_required)
    {
        llvm::Value* payload = builder_.CreateExtractValue(fat_ptr, 0, "payload");
        if (!check_gen_required)
            return payload;
        // 2-instruction runtime generation check: compare fat_ptr.gen vs desc->gen_flags >> 8.
        llvm::Value* desc = builder_.CreateExtractValue(fat_ptr, 1, "desc");
        llvm::Value* expected_gen =
            builder_.CreateExtractValue(fat_ptr, 2, "exp_gen");
        llvm::Value* hdr_word = builder_.CreateLoad(i64_ty_, desc, "hdr_gen");
        llvm::Value* actual_gen =
            builder_.CreateLShr(hdr_word, llvm::ConstantInt::get(i64_ty_, 8));
        llvm::Value* ok = builder_.CreateICmpEQ(actual_gen, expected_gen);

        auto* ok_bb = llvm::BasicBlock::Create(ctx_, "gen.ok", cur_llvm_fn_);
        auto* trap_bb = llvm::BasicBlock::Create(ctx_, "gen.trap", cur_llvm_fn_);
        builder_.CreateCondBr(ok, ok_bb, trap_bb);

        builder_.SetInsertPoint(trap_bb);
        builder_.CreateCall(
            rt_fn("slang_rt_trap_stale_ref", void_ty_, {i64_ty_, i64_ty_}),
            {expected_gen, actual_gen});
        builder_.CreateBr(ok_bb);

        builder_.SetInsertPoint(ok_bb);
        return payload;
    }

    llvm::Value* coerce_to_i64(llvm::Value* v, TypeId ty)
    {
        if (v == nullptr || v->getType()->isVoidTy())
            return llvm::ConstantInt::get(i64_ty_, 0);
        if (v->getType() == i64_ty_)
            return v;
        if (v->getType()->isIntegerTy()) {
            const unsigned bw = v->getType()->getIntegerBitWidth();
            if (bw < 64) {
                // `true` is 1, not -1.
                return is_unsigned_type(ty) || bw == 1
                           ? builder_.CreateZExt(v, i64_ty_)
                           : builder_.CreateSExt(v, i64_ty_);
            }
            return builder_.CreateTrunc(v, i64_ty_);
        }
        if (v->getType()->isPointerTy())
            return builder_.CreatePtrToInt(v, i64_ty_);
        if (v->getType()->isDoubleTy())
            return builder_.CreateBitCast(v, i64_ty_);
        report_internal_error(std::format(
            "internal error: value of type '{}' does not fit a 64-bit word",
            hir_.types.to_string(ty)));
        return llvm::ConstantInt::get(i64_ty_, 0);
    }

    llvm::Value* coerce_from_i64(llvm::Value* word, TypeId ty)
    {
        llvm::Type* dst = lower_type(ty);
        if (dst == i64_ty_)
            return word;
        if (dst->isIntegerTy()) {
            const unsigned bw = dst->getIntegerBitWidth();
            if (bw < 64)
                return builder_.CreateTrunc(word, dst);
            return is_unsigned_type(ty) ? builder_.CreateZExt(word, dst)
                                        : builder_.CreateSExt(word, dst);
        }
        if (dst->isPointerTy())
            return builder_.CreateIntToPtr(word, dst);
        if (dst->isDoubleTy())
            return builder_.CreateBitCast(word, dst);
        report_internal_error(std::format(
            "internal error: cannot rebuild type '{}' from a 64-bit word",
            hir_.types.to_string(ty)));
        return llvm::Constant::getNullValue(dst);
    }

    /// @brief Stores the value of `[value; count]` into every element at
    ///        @p slot.
    void fill_array(llvm::Value* slot, const HirExpr& value,
                    std::uint64_t count)
    {
        llvm::Value* item = emit_expr(&value);
        llvm::BasicBlock* entry = builder_.GetInsertBlock();
        auto* loop = llvm::BasicBlock::Create(ctx_, "fill", cur_llvm_fn_);
        auto* done = llvm::BasicBlock::Create(ctx_, "fill.end", cur_llvm_fn_);
        builder_.CreateBr(loop);
        builder_.SetInsertPoint(loop);
        llvm::PHINode* at = builder_.CreatePHI(i64_ty_, 2);
        at->addIncoming(llvm::ConstantInt::get(i64_ty_, 0), entry);
        builder_.CreateStore(item,
                             builder_.CreateGEP(item->getType(), slot, {at}));
        llvm::Value* next =
            builder_.CreateAdd(at, llvm::ConstantInt::get(i64_ty_, 1));
        at->addIncoming(next, loop);
        builder_.CreateCondBr(
            builder_.CreateICmpULT(next,
                                   llvm::ConstantInt::get(i64_ty_, count)),
            loop, done);
        builder_.SetInsertPoint(done);
    }

    llvm::Value* emit_expr(const HirExpr* expr)
    {
        if (expr == nullptr)
            return nullptr;

        return std::visit(
            [this, expr](const auto& e) -> llvm::Value* {
                using T = std::decay_t<decltype(e)>;
                if constexpr (std::is_same_v<T, HirIntLit>) {
                    if (is_bigint_type(expr->type)) {
                        return builder_.CreateCall(
                            rt_fn("slang_rt_bigint_from_str", ptr_ty_, {ptr_ty_}),
                            {make_global_cstr(e.value.to_string())});
                    }
                    if (is_float_type(expr->type)) {
                        return llvm::ConstantFP::get(lower_type(expr->type),
                                                     e.value.to_double());
                    }
                    if (is_bigrat_type(expr->type) ||
                        is_bigfloat_type(expr->type)) {
                        return emit_from_bigint_temp(
                            builder_.CreateCall(
                                rt_fn("slang_rt_bigint_from_str", ptr_ty_,
                                      {ptr_ty_}),
                                {make_global_cstr(e.value.to_string())}),
                            expr->type);
                    }
                    auto* ity = llvm::cast<llvm::IntegerType>(lower_type(expr->type));
                    const std::string dec = e.value.to_string();
                    const bool neg = !dec.empty() && dec[0] == '-';
                    llvm::APInt ap(ity->getBitWidth(),
                                   neg ? dec.substr(1) : dec, 10);
                    if (neg)
                        ap.negate();
                    return llvm::ConstantInt::get(ity, ap);
                } else if constexpr (std::is_same_v<T, HirFloatLit>) {
                    if (is_bigfloat_type(expr->type)) {
                        return emit_to_bigfloat(
                            llvm::ConstantFP::get(f64_ty_, e.value));
                    }
                    return llvm::ConstantFP::get(lower_type(expr->type), e.value);
                } else if constexpr (std::is_same_v<T, HirCharLit>) {
                    return llvm::ConstantInt::get(i32_ty_, e.codepoint);
                } else if constexpr (std::is_same_v<T, HirStringLit>) {
                    return make_slang_str(e.value);
                } else if constexpr (std::is_same_v<T, HirBoolLit>) {
                    return llvm::ConstantInt::get(i1_ty_, e.value ? 1 : 0);
                } else if constexpr (std::is_same_v<T, HirLocalRef>) {
                    llvm::Value* val = builder_.CreateLoad(
                        local_types_[e.local_id], local_ptr(e.local_id), e.name);
                    if (e.is_move)
                        set_flag(local_flags_[e.local_id], false);
                    return val;
                } else if constexpr (std::is_same_v<T, HirGlobalRef>) {
                    if (const HirConst* array = const_array(*expr)) {
                        return builder_.CreateLoad(lower_type(array->type),
                                                   const_array_global(*array));
                    }
                    if (e.is_const && const_map_.contains(e.name))
                        return emit_const_value(*const_map_.at(e.name));
                    if (fn_map_.contains(e.name)) {
                        llvm::Function* target_fn = fn_map_.at(e.name);
                        if (std::holds_alternative<FunctionType>(
                                hir_.types.get(expr->type).kind)) {
                            const std::string tramp_name =
                                std::format("__tramp_{}", e.name);
                            llvm::Function* tramp = mod_.getFunction(tramp_name);
                            if (tramp == nullptr) {
                                const auto& ft = std::get<FunctionType>(
                                    hir_.types.get(expr->type).kind);
                                std::vector<llvm::Type*> tparams{ptr_ty_};
                                for (TypeId pt : ft.params)
                                    tparams.push_back(storage_type(pt));
                                tparams.push_back(ptr_ty_); // Active region.
                                auto* tft = llvm::FunctionType::get(
                                    lower_type(ft.ret), tparams, false);
                                tramp = llvm::Function::Create(
                                    tft, llvm::Function::InternalLinkage,
                                    tramp_name, mod_);
                                auto saved_ip = builder_.saveIP();
                                auto* tb = llvm::BasicBlock::Create(
                                    ctx_, "entry", tramp);
                                builder_.SetInsertPoint(tb);
                                std::vector<llvm::Value*> fwd;
                                const unsigned region = tramp->arg_size() - 1;
                                for (unsigned i = 1; i < region; ++i)
                                    fwd.push_back(tramp->getArg(i));
                                if (const auto* meta = fn_meta_.contains(e.name)
                                                           ? fn_meta_.at(e.name)
                                                           : nullptr;
                                    meta != nullptr && meta->allocates &&
                                    meta->name != "main" && !meta->is_extern) {
                                    fwd.push_back(tramp->getArg(region));
                                }
                                llvm::Value* r =
                                    builder_.CreateCall(target_fn, fwd);
                                if (tft->getReturnType()->isVoidTy())
                                    builder_.CreateRetVoid();
                                else
                                    builder_.CreateRet(r);
                                builder_.restoreIP(saved_ip);
                            }
                            llvm::Value* agg =
                                llvm::Constant::getNullValue(closure_ty_);
                            agg = builder_.CreateInsertValue(agg, tramp, 0);
                            agg = builder_.CreateInsertValue(
                                agg, llvm::ConstantPointerNull::get(ptr_ty_), 1);
                            return agg;
                        }
                        return target_fn;
                    }
                    return llvm::ConstantPointerNull::get(ptr_ty_);
                } else if constexpr (std::is_same_v<T, HirUnary>) {
                    return emit_unary(e, expr->type);
                } else if constexpr (std::is_same_v<T, HirBinary>) {
                    return emit_binary(e);
                } else if constexpr (std::is_same_v<T, HirCast>) {
                    return emit_cast(e, expr->type);
                } else if constexpr (std::is_same_v<T, HirCall>) {
                    return emit_call(e, expr->type);
                } else if constexpr (std::is_same_v<T, HirIndex>) {
                    llvm::Value* ptr = emit_lvalue_ptr(expr);
                    return builder_.CreateLoad(lower_type(expr->type), ptr);
                } else if constexpr (std::is_same_v<T, HirSlice>) {
                    const auto& tk = hir_.types.get(e.target->type).kind;
                    llvm::Value* base_ptr = nullptr;
                    llvm::Value* total_len = nullptr;
                    llvm::Type* elem_llvm_ty = i8_ty_;
                    if (const auto* ar = std::get_if<ArrayType>(&tk)) {
                        elem_llvm_ty = lower_type(ar->elem);
                        total_len = llvm::ConstantInt::get(i64_ty_, ar->length);
                        llvm::Value* arr_ptr = emit_lvalue_ptr(e.target.get());
                        if (arr_ptr == nullptr) {
                            arr_ptr = emit_referent(e.target.get());
                        }
                        base_ptr = builder_.CreateGEP(
                            lower_type(e.target->type), arr_ptr,
                            {llvm::ConstantInt::get(i64_ty_, 0),
                             llvm::ConstantInt::get(i64_ty_, 0)});
                    } else {
                        if (const auto* sl = std::get_if<SliceType>(&tk))
                            elem_llvm_ty = lower_type(sl->elem);
                        llvm::Value* sv = emit_borrow(e.target.get());
                        base_ptr = builder_.CreateExtractValue(sv, 0);
                        total_len = builder_.CreateExtractValue(sv, 1);
                    }
                    // Both bounds must lie in `0..=len`, in order.
                    const auto bound = [&](const HirExpr* at,
                                           llvm::Value* limit) {
                        llvm::Value* value =
                            widen_index(emit_expr(at), at->type);
                        emit_trap_if(emit_past(value, limit, true), "RT0011",
                                     "slice bounds out of range");
                        return builder_.CreateTrunc(value, i64_ty_);
                    };
                    llvm::Value* hi = e.end != nullptr
                                          ? bound(e.end.get(), total_len)
                                          : total_len;
                    llvm::Value* lo =
                        e.start != nullptr
                            ? bound(e.start.get(), hi)
                            : llvm::ConstantInt::get(i64_ty_, 0);
                    llvm::Value* new_ptr =
                        builder_.CreateGEP(elem_llvm_ty, base_ptr, {lo});
                    llvm::Value* new_len = builder_.CreateSub(hi, lo);
                    llvm::Value* res = llvm::Constant::getNullValue(str_ty_);
                    res = builder_.CreateInsertValue(res, new_ptr, 0);
                    res = builder_.CreateInsertValue(res, new_len, 1);
                    return res;
                } else if constexpr (std::is_same_v<T, HirField>) {
                    if (e.auto_deref) {
                        llvm::Value* ptr = emit_lvalue_ptr(expr);
                        return builder_.CreateLoad(lower_type(expr->type), ptr);
                    }
                    llvm::Value* agg = emit_borrow(e.target.get());
                    return builder_.CreateExtractValue(agg, e.field_index);
                } else if constexpr (std::is_same_v<T, HirDeref>) {
                    llvm::Value* pval = emit_borrow(e.target.get());
                    if (const auto* pt = std::get_if<PointerType>(
                            &hir_.types.get(e.target->type).kind)) {
                        if (pt->is_region_fat)
                            pval = emit_checked_fat_ptr(pval, e.check_gen_required);
                    }
                    return builder_.CreateLoad(lower_type(expr->type), pval);
                } else if constexpr (std::is_same_v<T, HirAddrOf>) {
                    llvm::Value* raw_ptr = emit_lvalue_ptr(e.target.get());
                    if (raw_ptr == nullptr)
                        raw_ptr = emit_referent(e.target.get());
                    if (const auto* pt = std::get_if<PointerType>(
                            &hir_.types.get(expr->type).kind)) {
                        if (pt->is_region_fat) {
                            llvm::Value* reg =
                                builder_.CreateLoad(ptr_ty_, active_region_slot_);
                            llvm::Value* gen = builder_.CreateCall(
                                rt_fn("slang_rt_region_gen", i64_ty_, {ptr_ty_}),
                                {reg});
                            llvm::Value* fat = llvm::UndefValue::get(fat_ptr_ty_);
                            fat = builder_.CreateInsertValue(fat, raw_ptr, 0);
                            fat = builder_.CreateInsertValue(fat, reg, 1);
                            fat = builder_.CreateInsertValue(fat, gen, 2);
                            return fat;
                        }
                    }
                    return raw_ptr;
                } else if constexpr (std::is_same_v<T, HirTry>) {
                    const auto* et = std::get_if<EnumType>(
                        &hir_.types.get(e.target->type).kind);
                    const auto* ret_et = std::get_if<EnumType>(
                        &hir_.types.get(cur_hir_fn_->ret_type).kind);
                    if (et == nullptr || ret_et == nullptr) {
                        report_internal_error(
                            "internal error: '?' lowered outside an Option/Result function");
                        return nullptr;
                    }
                    llvm::Value* val = emit_expr(e.target.get());
                    llvm::AllocaInst* val_slot = spill(val, "try.val");
                    llvm::Value* tag = builder_.CreateExtractValue(val, 0);
                    llvm::Value* is_ok = builder_.CreateICmpEQ(
                        tag, llvm::ConstantInt::get(i32_ty_, e.ok_tag));
                    auto* ok_bb = llvm::BasicBlock::Create(ctx_, "try.ok",
                                                           cur_llvm_fn_);
                    auto* err_bb = llvm::BasicBlock::Create(ctx_, "try.err",
                                                            cur_llvm_fn_);
                    builder_.CreateCondBr(is_ok, ok_bb, err_bb);

                    builder_.SetInsertPoint(err_bb);
                    llvm::Type* fn_ret_ty =
                        lower_type(cur_hir_fn_->ret_type);
                    // The callee's and caller's enums may differ in layout
                    // (Result![A, E] vs Result![B, E]), so rebuild the error.
                    llvm::AllocaInst* err_slot = spill(
                        llvm::Constant::getNullValue(fn_ret_ty), "try.ret");
                    builder_.CreateStore(
                        llvm::ConstantInt::get(i32_ty_, e.err_tag),
                        builder_.CreateStructGEP(fn_ret_ty, err_slot, 0));
                    if (!e.is_option) {
                        store_enum_payload(
                            err_slot, ret_et->enum_id, e.err_tag, 0,
                            load_enum_payload(val_slot, et->enum_id, e.err_tag,
                                              0));
                    }
                    // The error leaves every region block of this function.
                    emit_return(relocate_for_exit(
                        builder_.CreateLoad(fn_ret_ty, err_slot),
                        cur_hir_fn_->ret_type, 0));

                    builder_.SetInsertPoint(ok_bb);
                    if (expr->type == hir_.types.void_ty())
                        return nullptr;
                    return load_enum_payload(val_slot, et->enum_id, e.ok_tag, 0);
                } else if constexpr (std::is_same_v<T, HirStructLit>) {
                    llvm::Type* sty = struct_types_[e.struct_id];
                    llvm::Value* agg = llvm::Constant::getNullValue(sty);
                    const auto vals = emit_operands(e.fields);
                    for (std::uint32_t i = 0; i < vals.size(); ++i) {
                        if (vals[i] != nullptr)
                            agg = builder_.CreateInsertValue(agg, vals[i], i);
                    }
                    return agg;
                } else if constexpr (std::is_same_v<T, HirEnumLit>) {
                    llvm::Type* ety = enum_types_[e.enum_id];
                    const auto payload = emit_operands(e.payload);
                    llvm::AllocaInst* slot =
                        spill(llvm::Constant::getNullValue(ety), "enum.lit");
                    builder_.CreateStore(
                        llvm::ConstantInt::get(i32_ty_, e.variant_index),
                        builder_.CreateStructGEP(ety, slot, 0));
                    for (std::uint32_t i = 0; i < payload.size(); ++i) {
                        store_enum_payload(slot, e.enum_id, e.variant_index, i,
                                           payload[i]);
                    }
                    return builder_.CreateLoad(ety, slot);
                } else if constexpr (std::is_same_v<T, HirArrayLit>) {
                    if (e.repeat != 0) {
                        llvm::Type* array_ty = lower_type(expr->type);
                        llvm::AllocaInst* slot =
                            create_entry_alloca(array_ty, "repeat");
                        fill_array(slot, *e.elements.front(), e.repeat);
                        return builder_.CreateLoad(array_ty, slot);
                    }
                    llvm::Type* aty = lower_type(expr->type);
                    llvm::Value* agg = llvm::Constant::getNullValue(aty);
                    const auto vals = emit_operands(e.elements);
                    for (std::uint32_t i = 0; i < vals.size(); ++i)
                        agg = builder_.CreateInsertValue(agg, vals[i], i);
                    return agg;
                } else if constexpr (std::is_same_v<T, HirTupleLit>) {
                    if (e.elements.empty())
                        return nullptr;
                    llvm::Type* tty = lower_type(expr->type);
                    llvm::Value* agg = llvm::Constant::getNullValue(tty);
                    const auto vals = emit_operands(e.elements);
                    for (std::uint32_t i = 0; i < vals.size(); ++i)
                        agg = builder_.CreateInsertValue(agg, vals[i], i);
                    return agg;
                } else if constexpr (std::is_same_v<T, HirFormatExpr>) {
                    return emit_format_expr(e);
                } else if constexpr (std::is_same_v<T, HirClosure>) {
                    return emit_closure(e);
                } else if constexpr (std::is_same_v<T, HirIf>) {
                    return emit_if(e, expr->type);
                } else if constexpr (std::is_same_v<T, HirMatch>) {
                    return emit_match(e, expr->type);
                } else if constexpr (std::is_same_v<T, HirSelect>) {
                    return emit_select(e, expr->type);
                } else if constexpr (std::is_same_v<T, HirBoxAny>) {
                    return emit_box_any(e);
                } else if constexpr (std::is_same_v<T, HirUnionWrap>) {
                    return emit_union_wrap(e, expr->type);
                } else if constexpr (std::is_same_v<T, HirBlockExpr>) {
                    return emit_block_expr(e.label, e.body.get(), expr->type);
                } else if constexpr (std::is_same_v<T, HirRegionExpr>) {
                    return emit_region_expr(e, expr->type);
                } else {
                    return nullptr;
                }
            },
            expr->kind);
    }

    /// @brief Gives a fresh value an address for `.&` or slicing.
    ///
    /// The value lives until the end of the statement, or of the block when it
    /// directly initializes a variable.
    llvm::Value* emit_referent(const HirExpr* expr)
    {
        const bool lives_in_block = expr == block_lived_;
        llvm::Value* val = emit_expr(expr);
        if (is_borrowed_value(*expr) || !type_needs_drop(hir_, expr->type))
            return spill(val, "addr.tmp");
        return hold_temporary(val, expr->type, !lives_in_block).first;
    }

    /// @brief Returns the constant array an expression names, if any.
    const HirConst* const_array(const HirExpr& expr) const
    {
        const auto* ref = std::get_if<HirGlobalRef>(&expr.kind);
        if (ref == nullptr || !ref->is_const)
            return nullptr;
        const auto it = const_map_.find(ref->name);
        if (it == const_map_.end() ||
            !std::holds_alternative<ArrayType>(
                hir_.types.get(it->second->type).kind))
            return nullptr;
        return it->second;
    }

    /// @brief Returns the read-only global that holds a constant array.
    llvm::GlobalVariable* const_array_global(const HirConst& c)
    {
        llvm::GlobalVariable*& global = const_arrays_[c.name];
        if (global != nullptr)
            return global;
        const auto& array = std::get<ArrayType>(hir_.types.get(c.type).kind);
        auto* type = llvm::cast<llvm::ArrayType>(lower_type(c.type));
        std::vector<llvm::Constant*> values;
        for (const ConstValue& value : c.elements) {
            // Folded by the builder, so no instruction is emitted.
            values.push_back(llvm::cast<llvm::Constant>(emit_const_value(
                HirConst{.name = {}, .type = array.elem, .value = value})));
        }
        llvm::Constant* init = nullptr;
        if (values.size() == 1 && values.front()->isNullValue())
            init = llvm::ConstantAggregateZero::get(type);
        else if (values.size() == 1)
            init = llvm::ConstantArray::get(
                type, std::vector<llvm::Constant*>(array.length,
                                                   values.front()));
        else
            init = llvm::ConstantArray::get(type, values);
        global = new llvm::GlobalVariable(
            mod_, type, true, llvm::GlobalValue::PrivateLinkage, init, c.name);
        return global;
    }

    llvm::Value* emit_const_value(const HirConst& c)
    {
        return std::visit(
            [this, &c](const auto& v) -> llvm::Value* {
                using T = std::decay_t<decltype(v)>;
                if constexpr (std::is_same_v<T, BigInt>) {
                    if (is_bigint_type(c.type)) {
                        return builder_.CreateCall(
                            rt_fn("slang_rt_bigint_from_str", ptr_ty_, {ptr_ty_}),
                            {make_global_cstr(v.to_string())});
                    }
                    if (is_float_type(c.type)) {
                        return llvm::ConstantFP::get(lower_type(c.type),
                                                     v.to_double());
                    }
                    if (is_bigrat_type(c.type) || is_bigfloat_type(c.type)) {
                        return emit_from_bigint_temp(
                            builder_.CreateCall(
                                rt_fn("slang_rt_bigint_from_str", ptr_ty_,
                                      {ptr_ty_}),
                                {make_global_cstr(v.to_string())}),
                            c.type);
                    }
                    auto* ity = llvm::cast<llvm::IntegerType>(lower_type(c.type));
                    const std::string dec = v.to_string();
                    const bool neg = !dec.empty() && dec[0] == '-';
                    llvm::APInt ap(ity->getBitWidth(),
                                   neg ? dec.substr(1) : dec, 10);
                    if (neg) ap.negate();
                    return llvm::ConstantInt::get(ity, ap);
                } else if constexpr (std::is_same_v<T, double>) {
                    if (is_bigfloat_type(c.type)) {
                        return emit_to_bigfloat(
                            llvm::ConstantFP::get(f64_ty_, v));
                    }
                    return llvm::ConstantFP::get(lower_type(c.type), v);
                } else if constexpr (std::is_same_v<T, bool>) {
                    return llvm::ConstantInt::get(i1_ty_, v ? 1 : 0);
                } else if constexpr (std::is_same_v<T, std::uint32_t>) {
                    return llvm::ConstantInt::get(i32_ty_, v);
                } else if constexpr (std::is_same_v<T, std::string>) {
                    return make_slang_str(v);
                } else {
                    return llvm::Constant::getNullValue(lower_type(c.type));
                }
            },
            c.value);
    }

    llvm::Value* emit_unary(const HirUnary& u, TypeId res_ty)
    {
        if (u.op == ast::UnaryOp::Wait) {
            llvm::Value* task = emit_borrow(u.operand.get());
            return emit_task_wait(task, res_ty);
        }
        if (u.op == ast::UnaryOp::ChanRecv) {
            llvm::Value* ch = emit_borrow(u.operand.get());
            auto* ok_slot = create_entry_alloca(i32_ty_, "recv.ok");
            llvm::Value* word = builder_.CreateCall(
                rt_fn("slang_rt_chan_recv", i64_ty_, {ptr_ty_, ptr_ty_}),
                {ch, ok_slot});
            emit_require_word(word, res_ty, "received from a closed channel");
            return decode_word(word, res_ty);
        }

        if (u.op == ast::UnaryOp::Pos || u.op == ast::UnaryOp::Move)
            return emit_expr(u.operand.get());
        llvm::Value* val = emit_borrow(u.operand.get());
        if (u.op == ast::UnaryOp::Neg) {
            if (is_bigint_type(u.operand->type)) {
                return builder_.CreateCall(
                    rt_fn("slang_rt_bigint_neg", ptr_ty_, {ptr_ty_}), {val});
            }
            if (is_bigrat_type(u.operand->type)) {
                return builder_.CreateCall(
                    rt_fn("slang_rt_bigrat_neg", ptr_ty_, {ptr_ty_}), {val});
            }
            if (is_bigfloat_type(u.operand->type)) {
                return builder_.CreateCall(
                    rt_fn("slang_rt_bigfloat_neg", ptr_ty_, {ptr_ty_}), {val});
            }
            if (is_float_type(u.operand->type))
                return builder_.CreateFNeg(val);
            return builder_.CreateNeg(val);
        }
        if (u.op == ast::UnaryOp::BitNot && is_bigint_type(res_ty))
            return builder_.CreateCall(
                rt_fn("slang_rt_bigint_not", ptr_ty_, {ptr_ty_}), {val});
        if (u.op == ast::UnaryOp::BitNot || u.op == ast::UnaryOp::Not)
            return builder_.CreateNot(val);
        return val;
    }

    llvm::Value* emit_binary(const HirBinary& b)
    {
        // Short-circuiting `and` / `or` via basic blocks + PHI.
        if (b.op == ast::BinaryOp::And || b.op == ast::BinaryOp::Or) {
            llvm::Value* lhs = emit_expr(b.lhs.get());
            auto* lhs_bb = builder_.GetInsertBlock();
            auto* rhs_bb =
                llvm::BasicBlock::Create(ctx_, "logic.rhs", cur_llvm_fn_);
            auto* merge_bb =
                llvm::BasicBlock::Create(ctx_, "logic.merge", cur_llvm_fn_);
            if (b.op == ast::BinaryOp::And)
                builder_.CreateCondBr(lhs, rhs_bb, merge_bb);
            else
                builder_.CreateCondBr(lhs, merge_bb, rhs_bb);

            builder_.SetInsertPoint(rhs_bb);
            llvm::Value* rhs = emit_expr(b.rhs.get());
            auto* rhs_end = builder_.GetInsertBlock();
            builder_.CreateBr(merge_bb);

            builder_.SetInsertPoint(merge_bb);
            auto* phi = builder_.CreatePHI(i1_ty_, 2);
            phi->addIncoming(
                b.op == ast::BinaryOp::And ? llvm::ConstantInt::getFalse(ctx_)
                                           : llvm::ConstantInt::getTrue(ctx_),
                lhs_bb);
            phi->addIncoming(rhs, rhs_end);
            return phi;
        }

        llvm::Value* lhs = emit_borrow(b.lhs.get());
        llvm::Value* rhs = emit_borrow(b.rhs.get());
        return emit_binary_values(b.op, b.lhs->type, lhs, rhs);
    }

    /// @brief Turns a three-way comparison result into a boolean.
    /// @param op Comparison operator.
    /// @param cmp `i32` that is negative, zero, or positive.
    /// @return `i1` outcome of `cmp op 0`.
    llvm::Value* emit_ordering(ast::BinaryOp op, llvm::Value* cmp)
    {
        llvm::Value* zero = llvm::ConstantInt::get(i32_ty_, 0);
        switch (op) {
        case ast::BinaryOp::Eq: return builder_.CreateICmpEQ(cmp, zero);
        case ast::BinaryOp::Ne: return builder_.CreateICmpNE(cmp, zero);
        case ast::BinaryOp::Lt: return builder_.CreateICmpSLT(cmp, zero);
        case ast::BinaryOp::Le: return builder_.CreateICmpSLE(cmp, zero);
        case ast::BinaryOp::Gt: return builder_.CreateICmpSGT(cmp, zero);
        case ast::BinaryOp::Ge: return builder_.CreateICmpSGE(cmp, zero);
        default: return zero;
        }
    }

    llvm::Value* emit_binary_values(ast::BinaryOp op, TypeId operand_ty,
                                    llvm::Value* lhs, llvm::Value* rhs)
    {
        if (is_bigint_type(operand_ty)) {
            auto bin_call = [&](std::string_view name) {
                return builder_.CreateCall(
                    rt_fn(name, ptr_ty_, {ptr_ty_, ptr_ty_}), {lhs, rhs});
            };
            switch (op) {
            case ast::BinaryOp::Add: return bin_call("slang_rt_bigint_add");
            case ast::BinaryOp::Sub: return bin_call("slang_rt_bigint_sub");
            case ast::BinaryOp::Mul: return bin_call("slang_rt_bigint_mul");
            case ast::BinaryOp::Div: return bin_call("slang_rt_bigint_div");
            case ast::BinaryOp::Mod: return bin_call("slang_rt_bigint_mod");
            case ast::BinaryOp::BitAnd: return bin_call("slang_rt_bigint_and");
            case ast::BinaryOp::BitOr: return bin_call("slang_rt_bigint_or");
            case ast::BinaryOp::BitXor: return bin_call("slang_rt_bigint_xor");
            case ast::BinaryOp::Shl: return bin_call("slang_rt_bigint_shl");
            case ast::BinaryOp::Shr: return bin_call("slang_rt_bigint_shr");
            case ast::BinaryOp::Pow: {
                llvm::Value* exp =
                    rhs->getType()->isPointerTy()
                        ? builder_.CreateCall(
                              rt_fn("slang_rt_bigint_to_i64", i64_ty_, {ptr_ty_}),
                              {rhs})
                        : coerce_to_i64(rhs, hir_.types.i64_ty());
                return builder_.CreateCall(
                    rt_fn("slang_rt_bigint_pow", ptr_ty_, {ptr_ty_, i64_ty_}),
                    {lhs, exp});
            }
            default: {
                llvm::Value* cmp = builder_.CreateCall(
                    rt_fn("slang_rt_bigint_cmp", i32_ty_, {ptr_ty_, ptr_ty_}),
                    {lhs, rhs});
                return emit_ordering(op, cmp);
            }
            }
        }

        if (is_bigrat_type(operand_ty) || is_bigfloat_type(operand_ty)) {
            const std::string pfx = is_bigrat_type(operand_ty)
                                        ? "slang_rt_bigrat_"
                                        : "slang_rt_bigfloat_";
            auto bin_call = [&](std::string_view suffix) {
                return builder_.CreateCall(
                    rt_fn(pfx + std::string(suffix), ptr_ty_,
                          {ptr_ty_, ptr_ty_}),
                    {lhs, rhs});
            };
            switch (op) {
            case ast::BinaryOp::Add: return bin_call("add");
            case ast::BinaryOp::Sub: return bin_call("sub");
            case ast::BinaryOp::Mul: return bin_call("mul");
            case ast::BinaryOp::Div: return bin_call("div");
            default: {
                llvm::Value* cmp = builder_.CreateCall(
                    rt_fn(pfx + "cmp", i32_ty_, {ptr_ty_, ptr_ty_}),
                    {lhs, rhs});
                return emit_ordering(op, cmp);
            }
            }
        }

        if (operand_ty == hir_.types.str_ty()) {
            llvm::Value* cmp = builder_.CreateCall(
                rt_fn("slang_rt_str_cmp", i32_ty_,
                      {ptr_ty_, i64_ty_, ptr_ty_, i64_ty_}),
                {builder_.CreateExtractValue(lhs, 0),
                 builder_.CreateExtractValue(lhs, 1),
                 builder_.CreateExtractValue(rhs, 0),
                 builder_.CreateExtractValue(rhs, 1)});
            return emit_ordering(op, cmp);
        }

        if (is_float_type(operand_ty)) {
            switch (op) {
            case ast::BinaryOp::Add: return builder_.CreateFAdd(lhs, rhs);
            case ast::BinaryOp::Sub: return builder_.CreateFSub(lhs, rhs);
            case ast::BinaryOp::Mul: return builder_.CreateFMul(lhs, rhs);
            case ast::BinaryOp::Div: return builder_.CreateFDiv(lhs, rhs);
            case ast::BinaryOp::Mod: return builder_.CreateFRem(lhs, rhs);
            case ast::BinaryOp::Pow: {
                auto* pow_fn = llvm::Intrinsic::getOrInsertDeclaration(
                    &mod_, llvm::Intrinsic::pow, {lhs->getType()});
                return builder_.CreateCall(pow_fn, {lhs, rhs});
            }
            case ast::BinaryOp::Eq: return builder_.CreateFCmpOEQ(lhs, rhs);
            case ast::BinaryOp::Ne: return builder_.CreateFCmpUNE(lhs, rhs);
            case ast::BinaryOp::Lt: return builder_.CreateFCmpOLT(lhs, rhs);
            case ast::BinaryOp::Le: return builder_.CreateFCmpOLE(lhs, rhs);
            case ast::BinaryOp::Gt: return builder_.CreateFCmpOGT(lhs, rhs);
            case ast::BinaryOp::Ge: return builder_.CreateFCmpOGE(lhs, rhs);
            default: return lhs;
            }
        }

        const bool is_u = is_unsigned_type(operand_ty);
        if (lhs->getType()->isIntegerTy() && rhs->getType()->isIntegerTy() &&
            lhs->getType() != rhs->getType()) {
            const unsigned lw = lhs->getType()->getIntegerBitWidth();
            const unsigned rw = rhs->getType()->getIntegerBitWidth();
            if (lw < rw) {
                lhs = is_u ? builder_.CreateZExt(lhs, rhs->getType())
                           : builder_.CreateSExt(lhs, rhs->getType());
            } else {
                rhs = is_u ? builder_.CreateZExt(rhs, lhs->getType())
                           : builder_.CreateSExt(rhs, lhs->getType());
            }
        }
        switch (op) {
        case ast::BinaryOp::Add: return builder_.CreateAdd(lhs, rhs);
        case ast::BinaryOp::Sub: return builder_.CreateSub(lhs, rhs);
        case ast::BinaryOp::Mul: return builder_.CreateMul(lhs, rhs);
        case ast::BinaryOp::Div: return emit_int_divide(lhs, rhs, is_u, false);
        case ast::BinaryOp::Mod: return emit_int_divide(lhs, rhs, is_u, true);
        case ast::BinaryOp::Pow: {
            llvm::Value* b64 = coerce_to_i64(lhs, operand_ty);
            llvm::Value* e64 = coerce_to_i64(rhs, operand_ty);
            llvm::Value* res = builder_.CreateCall(
                rt_fn("slang_rt_i64_pow", i64_ty_, {i64_ty_, i64_ty_}),
                {b64, e64});
            return coerce_from_i64(res, operand_ty);
        }
        case ast::BinaryOp::BitAnd: return builder_.CreateAnd(lhs, rhs);
        case ast::BinaryOp::BitOr: return builder_.CreateOr(lhs, rhs);
        case ast::BinaryOp::BitXor: return builder_.CreateXor(lhs, rhs);
        case ast::BinaryOp::Shl: return emit_shift(lhs, rhs, false, is_u);
        case ast::BinaryOp::Shr: return emit_shift(lhs, rhs, true, is_u);
        case ast::BinaryOp::Eq: return builder_.CreateICmpEQ(lhs, rhs);
        case ast::BinaryOp::Ne: return builder_.CreateICmpNE(lhs, rhs);
        case ast::BinaryOp::Lt:
            return is_u ? builder_.CreateICmpULT(lhs, rhs)
                        : builder_.CreateICmpSLT(lhs, rhs);
        case ast::BinaryOp::Le:
            return is_u ? builder_.CreateICmpULE(lhs, rhs)
                        : builder_.CreateICmpSLE(lhs, rhs);
        case ast::BinaryOp::Gt:
            return is_u ? builder_.CreateICmpUGT(lhs, rhs)
                        : builder_.CreateICmpSGT(lhs, rhs);
        case ast::BinaryOp::Ge:
            return is_u ? builder_.CreateICmpUGE(lhs, rhs)
                        : builder_.CreateICmpSGE(lhs, rhs);
        default: return lhs;
        }
    }

    /// @brief Integer `/` or `%`. A zero divisor stops the program. The smallest
    ///        value divided by -1 wraps, like the other operators.
    llvm::Value* emit_int_divide(llvm::Value* lhs, llvm::Value* rhs,
                                 bool is_unsigned, bool remainder)
    {
        llvm::Type* type = rhs->getType();
        llvm::Value* zero = llvm::ConstantInt::get(type, 0);
        emit_trap_if(builder_.CreateICmpEQ(rhs, zero), "RT0001",
                     "integer division by zero");
        if (is_unsigned) {
            return remainder ? builder_.CreateURem(lhs, rhs)
                             : builder_.CreateUDiv(lhs, rhs);
        }
        // LLVM leaves `MIN / -1` undefined, so -1 never reaches it.
        llvm::Value* negates = builder_.CreateICmpEQ(
            rhs, llvm::Constant::getAllOnesValue(type));
        llvm::Value* safe = builder_.CreateSelect(
            negates, llvm::ConstantInt::get(type, 1), rhs);
        if (remainder) {
            return builder_.CreateSelect(negates, zero,
                                         builder_.CreateSRem(lhs, safe));
        }
        return builder_.CreateSelect(negates, builder_.CreateNeg(lhs),
                                     builder_.CreateSDiv(lhs, safe));
    }

    /// @brief Shift by any amount. Amounts of the width or more (negative ones
    ///        count as huge) shift everything out, leaving 0 or the sign.
    llvm::Value* emit_shift(llvm::Value* lhs, llvm::Value* rhs, bool right,
                            bool is_unsigned)
    {
        llvm::Type* type = lhs->getType();
        const unsigned bits = type->getIntegerBitWidth();
        llvm::Value* out = builder_.CreateICmpUGE(
            rhs, llvm::ConstantInt::get(type, bits));
        llvm::Value* zero = llvm::ConstantInt::get(type, 0);
        if (right && !is_unsigned) {
            llvm::Value* amount = builder_.CreateSelect(
                out, llvm::ConstantInt::get(type, bits - 1), rhs);
            return builder_.CreateAShr(lhs, amount);
        }
        llvm::Value* amount = builder_.CreateSelect(out, zero, rhs);
        llvm::Value* shifted = right ? builder_.CreateLShr(lhs, amount)
                                     : builder_.CreateShl(lhs, amount);
        return builder_.CreateSelect(out, zero, shifted);
    }

    /// @brief Returns whether @p id is an arbitrary-precision number.
    bool is_big_type(TypeId id) const noexcept
    {
        return is_bigint_type(id) || is_bigrat_type(id) || is_bigfloat_type(id);
    }

    /// @brief Creates a `bigfloat` of default precision from an `f64`.
    llvm::Value* emit_to_bigfloat(llvm::Value* value)
    {
        return builder_.CreateCall(
            rt_fn("slang_rt_bigfloat_from_f64", ptr_ty_, {f64_ty_, i64_ty_}),
            {value, llvm::ConstantInt::get(i64_ty_, 0)});
    }

    /// @brief Creates a `bigrat` or `bigfloat` from a borrowed `bigint`.
    llvm::Value* emit_from_bigint(llvm::Value* big, TypeId dst_ty)
    {
        if (is_bigrat_type(dst_ty))
            return builder_.CreateCall(
                rt_fn("slang_rt_bigrat_from_bigint", ptr_ty_, {ptr_ty_}), {big});
        return builder_.CreateCall(
            rt_fn("slang_rt_bigfloat_from_bigint", ptr_ty_, {ptr_ty_, i64_ty_}),
            {big, llvm::ConstantInt::get(i64_ty_, 0)});
    }

    /// @brief Like emit_from_bigint(), but also destroys @p big.
    llvm::Value* emit_from_bigint_temp(llvm::Value* big, TypeId dst_ty)
    {
        llvm::Value* res = emit_from_bigint(big, dst_ty);
        builder_.CreateCall(rt_fn("slang_rt_bigint_drop", void_ty_, {ptr_ty_}),
                            {big});
        return res;
    }

    /// @brief Converts between arbitrary-precision and other numbers.
    /// @param src Borrowed source value.
    /// @param src_ty Type of @p src.
    /// @param dst_ty Target type; sema allowed the combination.
    /// @return New value of type @p dst_ty.
    llvm::Value* emit_big_cast(llvm::Value* src, TypeId src_ty, TypeId dst_ty)
    {
        llvm::Type* const dst = lower_type(dst_ty);
        if (is_big_type(src_ty)) {
            if (is_big_type(dst_ty))
                return emit_from_bigint(src, dst_ty);
            if (dst->isFloatingPointTy()) {
                const std::string_view fn =
                    is_bigint_type(src_ty)   ? "slang_rt_bigint_to_f64"
                    : is_bigrat_type(src_ty) ? "slang_rt_bigrat_to_f64"
                                             : "slang_rt_bigfloat_to_f64";
                return builder_.CreateFPCast(
                    builder_.CreateCall(rt_fn(fn, f64_ty_, {ptr_ty_}), {src}),
                    dst);
            }
            const unsigned words = (dst->getIntegerBitWidth() + 63) / 64;
            llvm::Type* wide = builder_.getIntNTy(words * 64);
            llvm::AllocaInst* buf = create_entry_alloca(wide, "big.words");
            builder_.CreateCall(rt_fn("slang_rt_bigint_to_words", void_ty_,
                                      {ptr_ty_, ptr_ty_, i64_ty_}),
                                {src, buf, llvm::ConstantInt::get(i64_ty_, words)});
            return builder_.CreateTrunc(builder_.CreateLoad(wide, buf), dst);
        }

        if (src->getType()->isFloatingPointTy()) {
            llvm::Value* value = builder_.CreateFPCast(src, f64_ty_);
            if (is_bigfloat_type(dst_ty))
                return emit_to_bigfloat(value);
            return builder_.CreateCall(
                rt_fn("slang_rt_bigint_from_f64", ptr_ty_, {f64_ty_}), {value});
        }
        const bool is_signed = !is_unsigned_type(src_ty);
        const unsigned words = (src->getType()->getIntegerBitWidth() + 63) / 64;
        llvm::Type* wide = builder_.getIntNTy(words * 64);
        llvm::Value* buf =
            spill(builder_.CreateIntCast(src, wide, is_signed), "big.words");
        llvm::Value* big = builder_.CreateCall(
            rt_fn("slang_rt_bigint_from_words", ptr_ty_,
                  {ptr_ty_, i64_ty_, i32_ty_}),
            {buf, llvm::ConstantInt::get(i64_ty_, words),
             llvm::ConstantInt::get(i32_ty_, is_signed ? 1 : 0)});
        return is_bigint_type(dst_ty) ? big : emit_from_bigint_temp(big, dst_ty);
    }

    llvm::Value* emit_cast(const HirCast& c, TypeId dst_ty)
    {
        const TypeId src_ty = c.operand->type;
        if (src_ty == dst_ty)
            return emit_expr(c.operand.get());
        llvm::Value* src = emit_borrow(c.operand.get());

        if (is_big_type(src_ty) || is_big_type(dst_ty))
            return emit_big_cast(src, src_ty, dst_ty);

        if (src->getType() == fat_ptr_ty_ && lower_type(dst_ty) != fat_ptr_ty_)
            src = emit_checked_fat_ptr(src, true);

        llvm::Type* ldst = lower_type(dst_ty);
        llvm::Type* lsrc = src->getType();
        if (lsrc->isIntegerTy() && ldst->isIntegerTy()) {
            const unsigned sb = lsrc->getIntegerBitWidth();
            const unsigned db = ldst->getIntegerBitWidth();
            if (db == sb) return src;
            if (db == 1)
                return builder_.CreateICmpNE(
                    src, llvm::ConstantInt::get(lsrc, 0));
            if (db < sb) return builder_.CreateTrunc(src, ldst);
            return is_unsigned_type(src_ty) || sb == 1 ? builder_.CreateZExt(src, ldst)
                                            : builder_.CreateSExt(src, ldst);
        }
        if (lsrc->isIntegerTy() && ldst->isFloatingPointTy()) {
            return is_unsigned_type(src_ty) ? builder_.CreateUIToFP(src, ldst)
                                            : builder_.CreateSIToFP(src, ldst);
        }
        if (lsrc->isFloatingPointTy() && ldst->isIntegerTy()) {
            // Out-of-range values become the closest integer and NaN zero.
            return builder_.CreateIntrinsic(
                is_unsigned_type(dst_ty) ? llvm::Intrinsic::fptoui_sat
                                         : llvm::Intrinsic::fptosi_sat,
                {ldst, lsrc}, {src});
        }
        if (lsrc->isFloatingPointTy() && ldst->isFloatingPointTy()) {
            return ldst->isDoubleTy() ? builder_.CreateFPExt(src, ldst)
                                      : builder_.CreateFPTrunc(src, ldst);
        }
        if (lsrc->isPointerTy() && ldst->isIntegerTy())
            return builder_.CreatePtrToInt(src, ldst);
        if (lsrc->isIntegerTy() && ldst->isPointerTy())
            return builder_.CreateIntToPtr(src, ldst);
        return src;
    }

    void emit_append_cstr(llvm::Value* buf, std::string_view text)
    {
        if (text.empty())
            return;
        builder_.CreateCall(
            rt_fn("slang_rt_fmt_str", void_ty_,
                  {ptr_ty_, ptr_ty_, i64_ty_, ptr_ty_}),
            {buf, make_global_cstr(text),
             llvm::ConstantInt::get(i64_ty_, text.size()),
             make_global_cstr("")});
    }

    void emit_value_to_fmt_buf(llvm::Value* buf, llvm::Value* val, TypeId ty,
                               std::string_view spec, bool force_repr)
    {
        if (spec == "r") {
            force_repr = true;
            spec = "";
        }
        llvm::Value* spec_cstr = make_global_cstr(spec);
        if (std::holds_alternative<StringType>(hir_.types.get(ty).kind)) {
            val = emit_string_view(val);
            ty = hir_.types.str_ty();
        }
        const auto& kind = hir_.types.get(ty).kind;

        if (std::holds_alternative<StrType>(kind)) {
            llvm::Value* p = builder_.CreateExtractValue(val, 0);
            llvm::Value* l = builder_.CreateExtractValue(val, 1);
            if (force_repr) {
                builder_.CreateCall(
                    rt_fn("slang_rt_fmt_str_repr", void_ty_,
                          {ptr_ty_, ptr_ty_, i64_ty_}),
                    {buf, p, l});
            } else {
                builder_.CreateCall(
                    rt_fn("slang_rt_fmt_str", void_ty_,
                          {ptr_ty_, ptr_ty_, i64_ty_, ptr_ty_}),
                    {buf, p, l, spec_cstr});
            }
            return;
        }
        if (std::holds_alternative<BoolType>(kind)) {
            builder_.CreateCall(
                rt_fn("slang_rt_fmt_bool", void_ty_,
                      {ptr_ty_, i32_ty_, ptr_ty_}),
                {buf, builder_.CreateZExt(val, i32_ty_), spec_cstr});
            return;
        }
        if (std::holds_alternative<CharType>(kind)) {
            if (force_repr) {
                builder_.CreateCall(
                    rt_fn("slang_rt_fmt_char_repr", void_ty_,
                          {ptr_ty_, i32_ty_}),
                    {buf, val});
            } else {
                builder_.CreateCall(
                    rt_fn("slang_rt_fmt_char", void_ty_,
                          {ptr_ty_, i32_ty_, ptr_ty_}),
                    {buf, val, spec_cstr});
            }
            return;
        }
        if (std::holds_alternative<FloatType>(kind)) {
            llvm::Value* dv = val->getType()->isFloatTy()
                                  ? builder_.CreateFPExt(val, f64_ty_)
                                  : val;
            builder_.CreateCall(
                rt_fn("slang_rt_fmt_f64", void_ty_,
                      {ptr_ty_, f64_ty_, ptr_ty_}),
                {buf, dv, spec_cstr});
            return;
        }
        if (std::holds_alternative<BigIntType>(kind)) {
            builder_.CreateCall(
                rt_fn("slang_rt_fmt_bigint", void_ty_,
                      {ptr_ty_, ptr_ty_, ptr_ty_}),
                {buf, val, spec_cstr});
            return;
        }
        if (std::holds_alternative<BigRatType>(kind)) {
            builder_.CreateCall(
                rt_fn("slang_rt_fmt_bigrat", void_ty_,
                      {ptr_ty_, ptr_ty_, ptr_ty_}),
                {buf, val, spec_cstr});
            return;
        }
        if (std::holds_alternative<BigFloatType>(kind)) {
            builder_.CreateCall(
                rt_fn("slang_rt_fmt_bigfloat", void_ty_,
                      {ptr_ty_, ptr_ty_, ptr_ty_}),
                {buf, val, spec_cstr});
            return;
        }
        if (std::holds_alternative<UnsignedIntType>(kind)) {
            builder_.CreateCall(
                rt_fn("slang_rt_fmt_u64", void_ty_,
                      {ptr_ty_, i64_ty_, ptr_ty_}),
                {buf, coerce_to_i64(val, ty), spec_cstr});
            return;
        }
        if (std::holds_alternative<SignedIntType>(kind) ||
            std::holds_alternative<UntypedIntType>(kind)) {
            builder_.CreateCall(
                rt_fn("slang_rt_fmt_i64", void_ty_,
                      {ptr_ty_, i64_ty_, ptr_ty_}),
                {buf, coerce_to_i64(val, ty), spec_cstr});
            return;
        }
        if (const auto* st = std::get_if<StructType>(&kind)) {
            const std::string fmt_name = std::format("{}.fmt", st->name);
            const std::string repr_name = std::format("{}.repr", st->name);
            if (!force_repr && fn_map_.contains(fmt_name)) {
                llvm::AllocaInst* tmp =
                    create_entry_alloca(lower_type(ty), "fmt_tmp");
                builder_.CreateStore(val, tmp);
                std::vector<llvm::Value*> call_args{tmp, buf};
                if (fn_meta_.contains(fmt_name) &&
                    fn_meta_.at(fmt_name)->allocates) {
                    call_args.push_back(builder_.CreateLoad(
                        ptr_ty_, active_region_slot_, "fmt_reg_arg"));
                }
                builder_.CreateCall(fn_map_.at(fmt_name), call_args);
                return;
            }
            if (fn_map_.contains(repr_name)) {
                llvm::AllocaInst* tmp =
                    create_entry_alloca(lower_type(ty), "repr_tmp");
                builder_.CreateStore(val, tmp);
                std::vector<llvm::Value*> call_args{tmp, buf};
                if (fn_meta_.contains(repr_name) &&
                    fn_meta_.at(repr_name)->allocates) {
                    call_args.push_back(builder_.CreateLoad(
                        ptr_ty_, active_region_slot_, "repr_reg_arg"));
                }
                builder_.CreateCall(fn_map_.at(repr_name), call_args);
                return;
            }
            const auto& hs = hir_.structs[st->struct_id];
            emit_append_cstr(buf, std::format("{}.{{ ", hs.name));
            for (std::size_t i = 0; i < hs.fields.size(); ++i) {
                if (i > 0)
                    emit_append_cstr(buf, ", ");
                emit_append_cstr(buf, std::format("{}: ", hs.fields[i].name));
                llvm::Value* fv =
                    builder_.CreateExtractValue(val, static_cast<unsigned>(i));
                emit_value_to_fmt_buf(buf, fv, hs.fields[i].type, "", true);
            }
            emit_append_cstr(buf, " }");
            return;
        }
        if (const auto* et = std::get_if<EnumType>(&kind)) {
            const std::string fmt_name = std::format("{}.fmt", et->name);
            const std::string repr_name = std::format("{}.repr", et->name);
            if (!force_repr && fn_map_.contains(fmt_name)) {
                llvm::AllocaInst* tmp =
                    create_entry_alloca(lower_type(ty), "fmt_tmp");
                builder_.CreateStore(val, tmp);
                std::vector<llvm::Value*> call_args{tmp, buf};
                if (fn_meta_.contains(fmt_name) &&
                    fn_meta_.at(fmt_name)->allocates) {
                    call_args.push_back(builder_.CreateLoad(
                        ptr_ty_, active_region_slot_, "fmt_reg_arg"));
                }
                builder_.CreateCall(fn_map_.at(fmt_name), call_args);
                return;
            }
            if (fn_map_.contains(repr_name)) {
                llvm::AllocaInst* tmp =
                    create_entry_alloca(lower_type(ty), "repr_tmp");
                builder_.CreateStore(val, tmp);
                std::vector<llvm::Value*> call_args{tmp, buf};
                if (fn_meta_.contains(repr_name) &&
                    fn_meta_.at(repr_name)->allocates) {
                    call_args.push_back(builder_.CreateLoad(
                        ptr_ty_, active_region_slot_, "repr_reg_arg"));
                }
                builder_.CreateCall(fn_map_.at(repr_name), call_args);
                return;
            }
            const auto& he = hir_.enums[et->enum_id];
            llvm::AllocaInst* val_slot = spill(val, "enum.repr");
            llvm::Value* tag = builder_.CreateExtractValue(val, 0);
            auto* merge_bb =
                llvm::BasicBlock::Create(ctx_, "enum_repr_end", cur_llvm_fn_);
            auto* def_bb =
                llvm::BasicBlock::Create(ctx_, "enum_repr_def", cur_llvm_fn_);
            auto* sw = builder_.CreateSwitch(tag, def_bb,
                                             static_cast<unsigned>(he.variants.size()));
            for (const auto& v : he.variants) {
                auto* vbb = llvm::BasicBlock::Create(
                    ctx_, std::format("enum_repr_{}", v.name), cur_llvm_fn_);
                sw->addCase(llvm::ConstantInt::get(i32_ty_, v.tag), vbb);
                builder_.SetInsertPoint(vbb);
                emit_append_cstr(buf, std::format("{}.{}", he.name, v.name));
                if (!v.payload.empty()) {
                    emit_append_cstr(buf, "(");
                    for (std::size_t pi = 0; pi < v.payload.size(); ++pi) {
                        if (pi > 0)
                            emit_append_cstr(buf, ", ");
                        llvm::Value* pv = load_enum_payload(
                            val_slot, et->enum_id, v.tag,
                            static_cast<std::uint32_t>(pi));
                        emit_value_to_fmt_buf(buf, pv, v.payload[pi], "", true);
                    }
                    emit_append_cstr(buf, ")");
                }
                builder_.CreateBr(merge_bb);
            }
            builder_.SetInsertPoint(def_bb);
            builder_.CreateBr(merge_bb);
            builder_.SetInsertPoint(merge_bb);
            return;
        }
        if (const auto* at = std::get_if<ArrayType>(&kind)) {
            emit_append_cstr(buf, "[");
            for (std::uint64_t i = 0; i < at->length; ++i) {
                if (i > 0)
                    emit_append_cstr(buf, ", ");
                llvm::Value* ev =
                    builder_.CreateExtractValue(val, static_cast<unsigned>(i));
                emit_value_to_fmt_buf(buf, ev, at->elem, "", true);
            }
            emit_append_cstr(buf, "]");
            return;
        }
        if (const auto* tt = std::get_if<TupleType>(&kind)) {
            emit_append_cstr(buf, "(");
            for (std::size_t i = 0; i < tt->elems.size(); ++i) {
                if (i > 0)
                    emit_append_cstr(buf, ", ");
                llvm::Value* ev =
                    builder_.CreateExtractValue(val, static_cast<unsigned>(i));
                emit_value_to_fmt_buf(buf, ev, tt->elems[i], "", true);
            }
            emit_append_cstr(buf, ")");
            return;
        }
        if (std::holds_alternative<PointerType>(kind)) {
            llvm::Value* raw_ptr =
                val->getType()->isStructTy()
                    ? builder_.CreateExtractValue(val, 0)
                    : val;
            builder_.CreateCall(
                rt_fn("slang_rt_fmt_ptr", void_ty_, {ptr_ty_, ptr_ty_}),
                {buf, raw_ptr});
            return;
        }
        if (std::holds_alternative<VoidType>(kind)) {
            emit_append_cstr(buf, "()");
            return;
        }
        builder_.CreateCall(
            rt_fn("slang_rt_fmt_i64", void_ty_, {ptr_ty_, i64_ty_, ptr_ty_}),
            {buf, coerce_to_i64(val, ty), spec_cstr});
    }

    /// @brief Returns the `String` that a view, or a slice of one, looks into.
    static const HirExpr* viewed_string(const HirExpr& expr)
    {
        if (const auto* slice = std::get_if<HirSlice>(&expr.kind))
            return viewed_string(*slice->target);
        const auto* call = std::get_if<HirCall>(&expr.kind);
        if (call == nullptr || call->args.size() != 1)
            return nullptr;
        if (call->callee_name == "__slang_string_view")
            return call->args.front().get();
        if (call->callee_name == "__slang_str_as_bytes")
            return viewed_string(*call->args.front());
        return nullptr;
    }

    /// @brief Lends the content of a `String` handle as a `str`.
    llvm::Value* emit_string_view(llvm::Value* handle)
    {
        return builder_.CreateCall(
            rt_fn("slang_rt_string_view", str_ty_, {ptr_ty_}), {handle});
    }

    /// @brief Lowers the builtin operations of `String`.
    llvm::Value* emit_string_call(const HirCall& call)
    {
        std::vector<llvm::Value*> args;
        for (const auto& arg : call.args) {
            if (arg.get() != block_lived_) {
                args.push_back(emit_borrow(arg.get()));
                continue;
            }
            // Viewed by a local, so destroyed with its block.
            llvm::Value* value = emit_expr(arg.get());
            if (!is_borrowed_value(*arg))
                hold_temporary(value, arg->type, false);
            args.push_back(value);
        }
        const std::string_view op = std::string_view(call.callee_name)
                                        .substr(std::string_view("__slang_string_").size());
        if (op == "view")
            return emit_string_view(args[0]);
        if (op == "new") {
            llvm::Value* region =
                builder_.CreateLoad(ptr_ty_, active_region_slot_);
            llvm::Value* ptr = llvm::ConstantPointerNull::get(ptr_ty_);
            llvm::Value* len = llvm::ConstantInt::get(i64_ty_, 0);
            if (!args.empty()) {
                ptr = builder_.CreateExtractValue(args[0], 0);
                len = builder_.CreateExtractValue(args[0], 1);
            }
            return builder_.CreateCall(
                rt_fn("slang_rt_string_new", ptr_ty_,
                      {ptr_ty_, i64_ty_, ptr_ty_}),
                {ptr, len, region});
        }
        if (op == "push") {
            return builder_.CreateCall(
                rt_fn("slang_rt_string_push", void_ty_,
                      {ptr_ty_, ptr_ty_, i64_ty_}),
                {args[0], builder_.CreateExtractValue(args[1], 0),
                 builder_.CreateExtractValue(args[1], 1)});
        }
        if (op == "push_char") {
            return builder_.CreateCall(
                rt_fn("slang_rt_string_push_char", void_ty_,
                      {ptr_ty_, i32_ty_}),
                {args[0], args[1]});
        }
        return builder_.CreateCall(
            rt_fn("slang_rt_string_clear", void_ty_, {ptr_ty_}), {args[0]});
    }

    llvm::Value* emit_format_expr(const HirFormatExpr& f)
    {
        llvm::Value* buf =
            builder_.CreateCall(rt_fn("slang_rt_fmt_begin", ptr_ty_, {}), {});

        for (const auto& part : f.parts) {
            if (!part.is_expr) {
                emit_append_cstr(buf, part.text);
                continue;
            }
            llvm::Value* val = emit_borrow(part.expr.get());
            emit_value_to_fmt_buf(buf, val, part.expr->type, part.spec_raw,
                                  false);
        }

        llvm::Value* active_reg =
            builder_.CreateLoad(ptr_ty_, active_region_slot_, "fmt_reg");
        return builder_.CreateCall(
            rt_fn("slang_rt_fmt_finish_string", ptr_ty_, {ptr_ty_, ptr_ty_}),
            {buf, active_reg});
    }

    llvm::Value* emit_call(const HirCall& call, TypeId res_ty)
    {
        if (call.callee_name == "__slang_fmt_write_str" &&
            call.args.size() == 2) {
            llvm::Value* buf = emit_borrow(call.args[0].get());
            if (const auto* fexpr =
                    std::get_if<HirFormatExpr>(&call.args[1]->kind)) {
                for (const auto& part : fexpr->parts) {
                    if (!part.is_expr) {
                        emit_append_cstr(buf, part.text);
                    } else {
                        llvm::Value* pv = emit_borrow(part.expr.get());
                        emit_value_to_fmt_buf(buf, pv, part.expr->type,
                                              part.spec_raw, false);
                    }
                }
                return nullptr;
            }
            llvm::Value* s = emit_borrow(call.args[1].get());
            builder_.CreateCall(
                rt_fn("slang_rt_fmt_str", void_ty_,
                      {ptr_ty_, ptr_ty_, i64_ty_, ptr_ty_}),
                {buf, builder_.CreateExtractValue(s, 0),
                 builder_.CreateExtractValue(s, 1), make_global_cstr("")});
            return nullptr;
        }

        // Built-in print / println / eprint / eprintln helpers.
        if (call.callee_name == "println" || call.callee_name == "print" ||
            call.callee_name == "eprintln" || call.callee_name == "eprint") {
            const bool is_ln = (call.callee_name == "println" ||
                                call.callee_name == "eprintln");
            const bool is_err = (call.callee_name == "eprintln" ||
                                 call.callee_name == "eprint");
            llvm::Value* buf = builder_.CreateCall(
                rt_fn("slang_rt_fmt_begin", ptr_ty_, {}), {});
            for (std::size_t i = 0; i < call.args.size(); ++i) {
                if (i > 0)
                    emit_append_cstr(buf, " ");
                const auto& arg = call.args[i];
                if (const auto* fexpr =
                        std::get_if<HirFormatExpr>(&arg->kind)) {
                    for (const auto& part : fexpr->parts) {
                        if (!part.is_expr) {
                            emit_append_cstr(buf, part.text);
                        } else {
                            llvm::Value* pv = emit_borrow(part.expr.get());
                            emit_value_to_fmt_buf(buf, pv, part.expr->type,
                                                  part.spec_raw, false);
                        }
                    }
                } else {
                    llvm::Value* v = emit_borrow(arg.get());
                    emit_value_to_fmt_buf(buf, v, arg->type, "", false);
                }
            }
            builder_.CreateCall(
                rt_fn("slang_rt_fmt_print", void_ty_,
                      {ptr_ty_, i32_ty_, i32_ty_}),
                {buf, llvm::ConstantInt::get(i32_ty_, is_ln ? 1 : 0),
                 llvm::ConstantInt::get(i32_ty_, is_err ? 1 : 0)});
            return nullptr;
        }

        if (call.callee_name == "dbg" && call.args.size() == 1) {
            llvm::Value* v = emit_expr(call.args[0].get());
            llvm::Value* buf = builder_.CreateCall(
                rt_fn("slang_rt_fmt_begin", ptr_ty_, {}), {});
            emit_append_cstr(buf, "[dbg] ");
            emit_value_to_fmt_buf(buf, v, call.args[0]->type, "", true);
            builder_.CreateCall(
                rt_fn("slang_rt_fmt_print", void_ty_,
                      {ptr_ty_, i32_ty_, i32_ty_}),
                {buf, llvm::ConstantInt::get(i32_ty_, 1),
                 llvm::ConstantInt::get(i32_ty_, 1)});
            return v;
        }

        if (call.callee_name == "__slang_clone" && call.args.size() == 1)
            return emit_clone(emit_borrow(call.args[0].get()), res_ty);
        if (call.callee_name == "__slang_drop" && call.args.size() == 1) {
            const TypeId type = call.args[0]->type;
            if (llvm::Value* v = emit_expr(call.args[0].get())) {
                emit_drop_at(spill(v, "drop.arg"), type,
                             builder_.CreateLoad(ptr_ty_, active_region_slot_));
            }
            return nullptr;
        }
        if (call.callee_name == "__slang_relocate_in_place" &&
            call.args.size() == 4) {
            llvm::Value* ptr = emit_borrow(call.args[0].get());
            llvm::Value* from = emit_borrow(call.args[1].get());
            llvm::Value* to = emit_borrow(call.args[2].get());
            const TypeId type = call.args[3]->type;
            if (type_needs_relocate(hir_, type))
                emit_relocate_at(ptr, type, from, to);
            return nullptr;
        }
        if (call.callee_name == "__slang_drop_in_place" &&
            call.args.size() == 2) {
            emit_drop_at(emit_borrow(call.args[0].get()), call.args[1]->type,
                         builder_.CreateLoad(ptr_ty_, active_region_slot_));
            return nullptr;
        }

        if (call.callee_name == "__slang_region_alloc" &&
            call.args.size() == 2)
            return emit_region_alloc(call);

        // Runtime Region / Task helpers
        if (call.callee_name == "slang_rt_region_new") {
            return builder_.CreateCall(
                rt_fn("slang_rt_region_new", ptr_ty_, {}), {});
        }
        if (call.callee_name == "slang_rt_region_with_capacity" &&
            !call.args.empty()) {
            return builder_.CreateCall(
                rt_fn("slang_rt_region_with_capacity", ptr_ty_, {i64_ty_}),
                {coerce_to_i64(emit_borrow(call.args[0].get()),
                               call.args[0]->type)});
        }
        if (call.callee_name == "slang_rt_chan_new") {
            llvm::Value* cap =
                call.args.empty()
                    ? llvm::ConstantInt::get(i64_ty_, 0)
                    : coerce_to_i64(emit_borrow(call.args[0].get()),
                                    call.args[0]->type);
            llvm::Value* ch = builder_.CreateCall(
                rt_fn("slang_rt_chan_new", ptr_ty_, {i64_ty_}), {cap});
            if (const auto* ct =
                    std::get_if<ChanType>(&hir_.types.get(res_ty).kind)) {
                if (llvm::Function* dtor = word_dtor(ct->elem)) {
                    builder_.CreateCall(
                        rt_fn("slang_rt_chan_set_elem_dtor", void_ty_,
                              {ptr_ty_, ptr_ty_}),
                        {ch, dtor});
                }
            }
            return ch;
        }
        if (call.callee_name == "slang_rt_task_wait" && !call.args.empty()) {
            return emit_task_wait(emit_borrow(call.args[0].get()), res_ty);
        }
        if (call.callee_name == "slang_rt_task_is_done" && !call.args.empty()) {
            llvm::Value* r = builder_.CreateCall(
                rt_fn("slang_rt_task_is_done", i32_ty_, {ptr_ty_}),
                {emit_borrow(call.args[0].get())});
            return builder_.CreateICmpNE(r, llvm::ConstantInt::get(i32_ty_, 0));
        }
        if ((call.callee_name == "slang_rt_task_cancel" ||
             call.callee_name == "slang_rt_task_detach") &&
            !call.args.empty()) {
            builder_.CreateCall(
                rt_fn(call.callee_name, void_ty_, {ptr_ty_}),
                {emit_borrow(call.args[0].get())});
            return nullptr;
        }
        if (call.callee_name == "__slang_slice_len" && call.args.size() == 1) {
            const auto& tk = hir_.types.get(call.args[0]->type).kind;
            if (const auto* ar = std::get_if<ArrayType>(&tk))
                return llvm::ConstantInt::get(i64_ty_, ar->length);
            llvm::Value* sv = emit_borrow(call.args[0].get());
            return builder_.CreateExtractValue(sv, 1);
        }
        if (call.callee_name == "__slang_str_as_bytes" &&
            call.args.size() == 1) {
            return emit_borrow(call.args[0].get());
        }
        if (call.callee_name == "__slang_active_region")
            return builder_.CreateLoad(ptr_ty_, active_region_slot_);
        if (call.callee_name == "__slang_hash_value" && call.args.size() == 1)
            return emit_hash(emit_borrow(call.args[0].get()),
                             call.args[0]->type);
        if (call.callee_name == "__slang_size_of" && call.args.size() == 1) {
            llvm::Type* ty = lower_type(call.args[0]->type);
            const std::uint64_t sz =
                ty->isVoidTy() ? 0 : mod_.getDataLayout().getTypeAllocSize(ty);
            return llvm::ConstantInt::get(i64_ty_, sz);
        }
        if (call.callee_name == "__slang_ptr_offset" &&
            call.args.size() == 2) {
            llvm::Value* base = emit_borrow(call.args[0].get());
            llvm::Value* off =
                coerce_to_i64(emit_borrow(call.args[1].get()), call.args[1]->type);
            return builder_.CreateGEP(i8_ty_, base, off);
        }
        if (call.callee_name == "__slang_ptr_read" && call.args.size() == 1) {
            llvm::Value* p = emit_borrow(call.args[0].get());
            if (lower_type(res_ty)->isVoidTy())
                return nullptr;
            return builder_.CreateLoad(lower_type(res_ty), p);
        }
        if (call.callee_name == "__slang_ptr_write" && call.args.size() == 2) {
            llvm::Value* p = emit_borrow(call.args[0].get());
            llvm::Value* v = emit_expr(call.args[1].get());
            if (v != nullptr)
                builder_.CreateStore(v, p);
            return nullptr;
        }
        if (call.callee_name == "__slang_slice_from_raw" &&
            call.args.size() == 2) {
            llvm::Value* p = emit_borrow(call.args[0].get());
            llvm::Value* len =
                coerce_to_i64(emit_borrow(call.args[1].get()), call.args[1]->type);
            llvm::Value* agg = llvm::UndefValue::get(str_ty_);
            agg = builder_.CreateInsertValue(agg, p, 0);
            agg = builder_.CreateInsertValue(agg, len, 1);
            return agg;
        }
        if (call.callee_name.starts_with("__slang_string_"))
            return emit_string_call(call);
        if (call.callee_name == "__slang_slice_ptr" && call.args.size() == 1) {
            llvm::Value* s = emit_borrow(call.args[0].get());
            return builder_.CreateExtractValue(s, 0);
        }
        if (call.callee_name == "slang_rt_bigrat_from_i64" &&
            call.args.size() == 2) {
            return builder_.CreateCall(
                rt_fn("slang_rt_bigrat_from_i64", ptr_ty_, {i64_ty_, i64_ty_}),
                {coerce_to_i64(emit_borrow(call.args[0].get()),
                               call.args[0]->type),
                 coerce_to_i64(emit_borrow(call.args[1].get()),
                               call.args[1]->type)});
        }
        if (call.callee_name == "slang_rt_bigfloat_from_i64" &&
            call.args.size() == 2) {
            return builder_.CreateCall(
                rt_fn("slang_rt_bigfloat_from_i64", ptr_ty_, {i64_ty_, i64_ty_}),
                {coerce_to_i64(emit_borrow(call.args[0].get()),
                               call.args[0]->type),
                 coerce_to_i64(emit_borrow(call.args[1].get()),
                               call.args[1]->type)});
        }
        if (call.callee_name == "slang_rt_bigfloat_from_f64" &&
            call.args.size() == 2) {
            return builder_.CreateCall(
                rt_fn("slang_rt_bigfloat_from_f64", ptr_ty_, {f64_ty_, i64_ty_}),
                {emit_borrow(call.args[0].get()),
                 coerce_to_i64(emit_borrow(call.args[1].get()),
                               call.args[1]->type)});
        }
        if (call.callee_name == "slang_rt_bigfloat_from_bigint" &&
            call.args.size() == 2) {
            return builder_.CreateCall(
                rt_fn("slang_rt_bigfloat_from_bigint", ptr_ty_,
                      {ptr_ty_, i64_ty_}),
                {emit_borrow(call.args[0].get()),
                 coerce_to_i64(emit_borrow(call.args[1].get()),
                               call.args[1]->type)});
        }
        if (call.callee_name == "slang_rt_bigfloat_sqrt" &&
            call.args.size() == 1) {
            return builder_.CreateCall(
                rt_fn("slang_rt_bigfloat_sqrt", ptr_ty_, {ptr_ty_}),
                {emit_borrow(call.args[0].get())});
        }

        // `cor foo(args...)`: synthesize a thunk unpacking heap-allocated env and spawn onto M:N scheduler.
        if (call.is_coro_spawn && (call.callee_expr != nullptr ||
                                   fn_map_.contains(call.callee_name))) {
            const auto& task = std::get<TaskType>(hir_.types.get(res_ty).kind);
            return emit_coro_spawn(call, task.result);
        }

        const HirFunction* target = fn_meta_.contains(call.callee_name)
                                        ? fn_meta_.at(call.callee_name)
                                        : nullptr;
        // Foreign and intrinsic functions only look at their arguments.
        const bool lends_args =
            target != nullptr &&
            (target->is_extern || !target->intrinsic_name.empty());
        // A closure's temporaries must outlive the evaluation of its arguments.
        llvm::Value* clo = call.callee_expr != nullptr
                               ? emit_borrow(call.callee_expr.get())
                               : nullptr;
        std::vector<llvm::Value*> args;
        if (lends_args) {
            for (const auto& a : call.args)
                args.push_back(emit_borrow(a.get()));
        } else {
            args = emit_operands(call.args);
            relocate_call_args(call.args, args);
        }

        if (!call.callee_name.empty() && fn_meta_.contains(call.callee_name)) {
            const auto* meta = fn_meta_.at(call.callee_name);
            if (!meta->intrinsic_name.empty())
                return emit_intrinsic_call(meta->intrinsic_name, args, res_ty);
        }

        if (!call.callee_name.empty() && fn_map_.contains(call.callee_name)) {
            llvm::Function* callee = fn_map_.at(call.callee_name);
            const auto* meta = fn_meta_.at(call.callee_name);
            if (meta->allocates && meta->name != "main" && !meta->is_extern) {
                args.push_back(emit_region_argument(call));
            }
            return builder_.CreateCall(callee, args);
        }

        if (call.callee_expr != nullptr) {
            args.push_back(emit_region_argument(call));
            return emit_indirect_call(clo, args, res_ty);
        }

        return nullptr;
    }

    /// @brief Calls a function value.
    /// @param fn_val Function value `{ code, environment }`.
    /// @param args Arguments, ending with the active region.
    /// @param ret Return type.
    /// @return Result of the call.
    llvm::Value* emit_indirect_call(llvm::Value* fn_val,
                                    const std::vector<llvm::Value*>& args,
                                    TypeId ret)
    {
        std::vector<llvm::Value*> full_args{
            builder_.CreateExtractValue(fn_val, 1)};
        full_args.insert(full_args.end(), args.begin(), args.end());
        std::vector<llvm::Type*> params;
        for (llvm::Value* a : full_args)
            params.push_back(a->getType());
        return builder_.CreateCall(
            llvm::FunctionType::get(lower_type(ret), params, false),
            builder_.CreateExtractValue(fn_val, 0), full_args);
    }

    /// @brief Emits a 64-bit hash whose low bits depend on the whole value.
    /// @param v String, boolean, or integer value.
    /// @param type Type of @p v.
    /// @return `i64` hash.
    llvm::Value* emit_hash(llvm::Value* v, TypeId type)
    {
        if (type == hir_.types.str_ty()) {
            return builder_.CreateCall(
                rt_fn("slang_rt_hash_bytes", i64_ty_, {ptr_ty_, i64_ty_}),
                {builder_.CreateExtractValue(v, 0),
                 builder_.CreateExtractValue(v, 1)});
        }
        if (!v->getType()->isIntegerTy(64))
            v = is_unsigned_type(type) || v->getType()->isIntegerTy(1)
                    ? builder_.CreateZExtOrTrunc(v, i64_ty_)
                    : builder_.CreateSExtOrTrunc(v, i64_ty_);
        // Multiplying only carries entropy upwards; fold the high half back down
        // so that keys sharing their low bits do not share a slot.
        llvm::Value* h = builder_.CreateMul(
            v, llvm::ConstantInt::get(i64_ty_, 0x9E3779B97F4A7C15ULL));
        return builder_.CreateXor(h, builder_.CreateLShr(h, 32));
    }

    /// @brief Returns the region a call hands to its callee.
    /// @return The `@(region: r)` argument, or the current region for a
    ///         constructor, otherwise null: a callee never inherits a region,
    ///         and a coroutine may outlive the one its spawner is in.
    llvm::Value* emit_region_argument(const HirCall& call)
    {
        return call.region_override != nullptr
                   ? emit_borrow(call.region_override.get())
                   : llvm::ConstantPointerNull::get(ptr_ty_);
    }

    /// @brief Starts a call as a coroutine.
    /// @param call Call of a named function or a function value.
    /// @param ret Type of its result.
    /// @return Task handle.
    llvm::Value* emit_coro_spawn(const HirCall& call, TypeId ret)
    {
        const bool is_indirect = call.callee_expr != nullptr;
        const bool takes_region =
            is_indirect || (fn_meta_.at(call.callee_name)->allocates &&
                            call.callee_name != "main");

        // Environment: arguments, region, and the called function value.
        std::vector<llvm::Value*> arg_vals;
        std::vector<llvm::Type*> env_fields;
        llvm::Value* callee = nullptr;
        if (is_indirect)
            callee = emit_clone(emit_borrow(call.callee_expr.get()),
                                call.callee_expr->type);
        for (llvm::Value* v : emit_operands(call.args)) {
            arg_vals.push_back(v);
            env_fields.push_back(v->getType());
        }
        if (takes_region) {
            arg_vals.push_back(emit_region_argument(call));
            env_fields.push_back(ptr_ty_);
        }
        if (is_indirect) {
            arg_vals.push_back(callee);
            env_fields.push_back(closure_ty_);
        }

        const std::string thunk_name =
            std::format("__coro_thunk_{}_{}", call.callee_name, thunk_counter_++);
        auto* thunk_ft = llvm::FunctionType::get(i64_ty_, {ptr_ty_}, false);
        auto* thunk = llvm::Function::Create(
            thunk_ft, llvm::Function::InternalLinkage, thunk_name, mod_);

        llvm::Value* env_ptr = llvm::ConstantPointerNull::get(ptr_ty_);
        llvm::StructType* env_ty = nullptr;
        if (!env_fields.empty()) {
            env_ty = llvm::StructType::create(ctx_, env_fields,
                                              thunk_name + ".env");
            const std::uint64_t sz =
                mod_.getDataLayout().getTypeAllocSize(env_ty);
            env_ptr = builder_.CreateCall(
                rt_fn("malloc", ptr_ty_, {i64_ty_}),
                {llvm::ConstantInt::get(i64_ty_, sz == 0 ? 8 : sz)});
            for (std::uint32_t i = 0; i < arg_vals.size(); ++i) {
                llvm::Value* slot = builder_.CreateStructGEP(env_ty, env_ptr, i);
                builder_.CreateStore(arg_vals[i], slot);
            }
        }

        // Build thunk body in a saved insertion point.
        auto saved_ip = builder_.saveIP();
        auto* tb = llvm::BasicBlock::Create(ctx_, "entry", thunk);
        builder_.SetInsertPoint(tb);
        std::vector<llvm::Value*> call_args;
        if (env_ty != nullptr) {
            llvm::Value* ep = thunk->getArg(0);
            for (std::uint32_t i = 0; i < env_fields.size(); ++i) {
                llvm::Value* slot = builder_.CreateStructGEP(env_ty, ep, i);
                call_args.push_back(builder_.CreateLoad(env_fields[i], slot));
            }
            builder_.CreateCall(rt_fn("free", void_ty_, {ptr_ty_}), {ep});
        }
        llvm::Value* ret_v = nullptr;
        if (is_indirect) {
            llvm::Value* fn_val = call_args.back();
            call_args.pop_back();
            ret_v = emit_indirect_call(fn_val, call_args, ret);
            emit_handle_call("slang_rt_shared_drop", fn_val,
                             call.callee_expr->type);
        } else {
            ret_v = builder_.CreateCall(fn_map_.at(call.callee_name), call_args);
        }
        // encode_word() places its slots in the current function's entry block.
        llvm::Function* const saved_fn = cur_llvm_fn_;
        cur_llvm_fn_ = thunk;
        builder_.CreateRet(encode_word(ret_v, ret));
        cur_llvm_fn_ = saved_fn;
        builder_.restoreIP(saved_ip);

        llvm::Value* task = builder_.CreateCall(
            rt_fn("slang_rt_task_spawn", ptr_ty_, {ptr_ty_, ptr_ty_}),
            {thunk, env_ptr});
        if (env_ty != nullptr) {
            builder_.CreateCall(rt_fn("slang_rt_task_set_env_dtor", void_ty_,
                                      {ptr_ty_, ptr_ty_}),
                                {task, spawn_env_dtor(call, env_ty, thunk_name)});
        }
        if (llvm::Function* dtor = word_dtor(ret)) {
            builder_.CreateCall(rt_fn("slang_rt_task_set_result_dtor", void_ty_,
                                      {ptr_ty_, ptr_ty_}),
                                {task, dtor});
        }
        return task;
    }

    /// @brief Returns the destructor for the arguments of a spawned call that
    ///        was cancelled before it started.
    llvm::Value* spawn_env_dtor(const HirCall& call, llvm::StructType* env_ty,
                                const std::string& thunk_name)
    {
        const bool is_indirect = call.callee_expr != nullptr;
        const bool owns_args = is_indirect || std::ranges::any_of(call.args, [&](const auto& a) {
            return type_needs_drop(hir_, a->type);
        });
        if (!owns_args)
            return rt_fn("free", void_ty_, {ptr_ty_}).getCallee();
        return emit_helper_fn(
            thunk_name + ".drop", void_ty_, {ptr_ty_}, [&](llvm::Function* fn) {
                for (unsigned i = 0; i < call.args.size(); ++i) {
                    if (type_needs_drop(hir_, call.args[i]->type)) {
                        emit_drop_at(
                            builder_.CreateStructGEP(env_ty, fn->getArg(0), i),
                            call.args[i]->type,
                            llvm::ConstantPointerNull::get(ptr_ty_));
                    }
                }
                if (is_indirect) {
                    emit_drop_at(builder_.CreateStructGEP(
                                     env_ty, fn->getArg(0),
                                     env_ty->getNumElements() - 1),
                                 call.callee_expr->type,
                                 llvm::ConstantPointerNull::get(ptr_ty_));
                }
                builder_.CreateCall(rt_fn("free", void_ty_, {ptr_ty_}),
                                    {fn->getArg(0)});
                builder_.CreateRetVoid();
            });
    }

    llvm::Value* emit_if(const HirIf& hi, TypeId res_ty)
    {
        llvm::Type* rty = lower_type(res_ty);
        llvm::AllocaInst* result_slot =
            !rty->isVoidTy() ? create_entry_alloca(rty, "if.res") : nullptr;
        auto* merge_bb = llvm::BasicBlock::Create(ctx_, "if.end", cur_llvm_fn_);

        control_stack_.push_back(ControlTarget{
            .label = hi.label,
            .is_loop = false,
            .break_bb = nullptr,
            .continue_bb = nullptr,
            .yield_bb = merge_bb,
            .result_slot = result_slot,
            .result_ty = rty,
            .cleanup_depth = cleanups_.size(),
        });

        for (std::size_t i = 0; i < hi.branches.size(); ++i) {
            llvm::Value* cond = emit_condition(hi.branches[i].condition.get());
            auto* then_bb =
                llvm::BasicBlock::Create(ctx_, "if.then", cur_llvm_fn_);
            auto* next_bb =
                (i + 1 < hi.branches.size() || hi.else_block != nullptr)
                    ? llvm::BasicBlock::Create(ctx_, "if.next", cur_llvm_fn_)
                    : merge_bb;
            builder_.CreateCondBr(cond, then_bb, next_bb);

            builder_.SetInsertPoint(then_bb);
            if (hi.branches[i].body != nullptr)
                emit_block(*hi.branches[i].body);
            if (builder_.GetInsertBlock()->getTerminator() == nullptr)
                builder_.CreateBr(merge_bb);

            if (next_bb != merge_bb)
                builder_.SetInsertPoint(next_bb);
        }

        if (hi.else_block != nullptr) {
            emit_block(*hi.else_block);
            if (builder_.GetInsertBlock()->getTerminator() == nullptr)
                builder_.CreateBr(merge_bb);
        }

        control_stack_.pop_back();
        builder_.SetInsertPoint(merge_bb);
        return result_slot != nullptr ? builder_.CreateLoad(rty, result_slot)
                                      : nullptr;
    }

    static std::uint64_t fnv1a64(std::string_view s) noexcept
    {
        std::uint64_t h = 14695981039346656037ULL;
        for (unsigned char c : s) {
            h ^= static_cast<std::uint64_t>(c);
            h *= 1099511628211ULL;
        }
        return h;
    }

    llvm::Value* get_type_desc(TypeId ty)
    {
        const std::string tname = hir_.types.to_string(ty);
        if (auto it = type_desc_cache_.find(tname); it != type_desc_cache_.end())
            return it->second;
        const std::uint64_t tid = fnv1a64(tname);
        llvm::Type* ll_ty = lower_type(ty);
        const auto& dl = mod_.getDataLayout();
        const std::uint64_t sz =
            ll_ty->isVoidTy() ? 0 : dl.getTypeAllocSize(ll_ty);
        const std::uint64_t align =
            ll_ty->isVoidTy() ? 1 : dl.getABITypeAlign(ll_ty).value();

        auto* desc_ty = llvm::StructType::get(
            ctx_, {i64_ty_, ptr_ty_, i64_ty_, i64_ty_, i64_ty_});
        llvm::Value* name_ptr = make_global_cstr(tname);
        auto* init = llvm::ConstantStruct::get(
            desc_ty,
            {llvm::ConstantInt::get(i64_ty_, tid),
             llvm::cast<llvm::Constant>(name_ptr),
             llvm::ConstantInt::get(i64_ty_, sz),
             llvm::ConstantInt::get(i64_ty_, align),
             llvm::ConstantInt::get(i64_ty_, is_boxed_in_any(ty) ? 1 : 0)});
        auto* gv = new llvm::GlobalVariable(
            mod_, desc_ty, true, llvm::GlobalValue::InternalLinkage, init,
            std::format("__slang_td_{:016x}", tid));
        type_desc_cache_[tname] = gv;
        return gv;
    }

    /// @brief Returns whether an `Any` keeps a value of type @p id in a shared
    ///        box instead of in its payload word.
    bool is_boxed_in_any(TypeId id)
    {
        llvm::Type* ty = lower_type(id);
        return type_needs_drop(hir_, id) ||
               (!ty->isVoidTy() &&
                mod_.getDataLayout().getTypeAllocSize(ty) > 8);
    }

    llvm::Value* emit_box_any(const HirBoxAny& box)
    {
        llvm::Value* val = emit_expr(box.value.get());
        llvm::Value* desc = get_type_desc(box.source_type);
        llvm::Value* data_ptr = nullptr;
        if (is_boxed_in_any(box.source_type)) {
            llvm::Function* destroy = nullptr;
            if (type_needs_drop(hir_, box.source_type)) {
                const std::string name =
                    std::format("__slang_any_drop_{}", box.source_type);
                destroy = mod_.getFunction(name);
                if (destroy == nullptr) {
                    destroy = emit_helper_fn(
                        name, void_ty_, {ptr_ty_}, [&](llvm::Function* fn) {
                            emit_drop_at(fn->getArg(0), box.source_type,
                                         llvm::ConstantPointerNull::get(ptr_ty_));
                            builder_.CreateRetVoid();
                        });
                }
            }
            data_ptr = emit_shared_new(val->getType(), destroy);
            builder_.CreateStore(val, data_ptr);
        } else {
            llvm::AllocaInst* tmp = create_entry_alloca(i64_ty_, "any.inline");
            builder_.CreateStore(llvm::ConstantInt::get(i64_ty_, 0), tmp);
            builder_.CreateStore(val, tmp);
            data_ptr = builder_.CreateIntToPtr(
                builder_.CreateLoad(i64_ty_, tmp), ptr_ty_);
        }
        llvm::Value* agg = llvm::UndefValue::get(any_ty_);
        agg = builder_.CreateInsertValue(agg, desc, 0);
        agg = builder_.CreateInsertValue(agg, data_ptr, 1);
        return agg;
    }

    llvm::Value* emit_union_wrap(const HirUnionWrap& uw, TypeId union_ty)
    {
        llvm::Value* payload = emit_expr(uw.value.get());
        llvm::Type* u_ll = lower_type(union_ty);
        llvm::AllocaInst* slot = create_entry_alloca(u_ll, "union.wrap");
        llvm::Value* tag_ptr = builder_.CreateStructGEP(u_ll, slot, 0);
        builder_.CreateStore(llvm::ConstantInt::get(i32_ty_, uw.member_index),
                             tag_ptr);
        llvm::Value* pay_ptr = builder_.CreateStructGEP(u_ll, slot, 1);
        builder_.CreateStore(payload, pay_ptr);
        return builder_.CreateLoad(u_ll, slot);
    }

    llvm::Value* emit_intrinsic_call(std::string_view iname,
                                     const std::vector<llvm::Value*>& args,
                                     TypeId res_ty)
    {
        if ((iname == "atomic_load_i64" || iname == "atomic_load_u64") &&
            args.size() == 1) {
            auto* ld = builder_.CreateLoad(i64_ty_, args[0]);
            ld->setAlignment(llvm::Align(8));
            ld->setAtomic(llvm::AtomicOrdering::SequentiallyConsistent);
            return ld;
        }
        if (iname == "atomic_load_bool" && args.size() == 1) {
            auto* ld = builder_.CreateLoad(i8_ty_, args[0]);
            ld->setAlignment(llvm::Align(1));
            ld->setAtomic(llvm::AtomicOrdering::SequentiallyConsistent);
            return builder_.CreateICmpNE(ld, llvm::ConstantInt::get(i8_ty_, 0));
        }
        if ((iname == "atomic_store_i64" || iname == "atomic_store_u64") &&
            args.size() == 2) {
            auto* st = builder_.CreateStore(args[1], args[0]);
            st->setAlignment(llvm::Align(8));
            st->setAtomic(llvm::AtomicOrdering::SequentiallyConsistent);
            return nullptr;
        }
        if (iname == "atomic_store_bool" && args.size() == 2) {
            llvm::Value* v8 = builder_.CreateZExt(args[1], i8_ty_);
            auto* st = builder_.CreateStore(v8, args[0]);
            st->setAlignment(llvm::Align(1));
            st->setAtomic(llvm::AtomicOrdering::SequentiallyConsistent);
            return nullptr;
        }
        if ((iname == "atomic_add_i64" || iname == "atomic_add_u64") &&
            args.size() == 2) {
            return builder_.CreateAtomicRMW(
                llvm::AtomicRMWInst::Add, args[0], args[1], llvm::Align(8),
                llvm::AtomicOrdering::SequentiallyConsistent);
        }
        if ((iname == "atomic_sub_i64" || iname == "atomic_sub_u64") &&
            args.size() == 2) {
            return builder_.CreateAtomicRMW(
                llvm::AtomicRMWInst::Sub, args[0], args[1], llvm::Align(8),
                llvm::AtomicOrdering::SequentiallyConsistent);
        }
        if (iname == "atomic_xchg_bool" && args.size() == 2) {
            llvm::Value* v8 = builder_.CreateZExt(args[1], i8_ty_);
            llvm::Value* prev = builder_.CreateAtomicRMW(
                llvm::AtomicRMWInst::Xchg, args[0], v8, llvm::Align(1),
                llvm::AtomicOrdering::SequentiallyConsistent);
            return builder_.CreateICmpNE(prev,
                                         llvm::ConstantInt::get(i8_ty_, 0));
        }
        if ((iname == "atomic_cmpxchg_i64" || iname == "atomic_cmpxchg_u64") &&
            args.size() == 3) {
            llvm::Value* cmpx = builder_.CreateAtomicCmpXchg(
                args[0], args[1], args[2], llvm::Align(8),
                llvm::AtomicOrdering::SequentiallyConsistent,
                llvm::AtomicOrdering::SequentiallyConsistent);
            if (res_ty == hir_.types.bool_ty())
                return builder_.CreateExtractValue(cmpx, 1);
            llvm::Type* rty = lower_type(res_ty);
            llvm::Value* agg = llvm::UndefValue::get(rty);
            agg = builder_.CreateInsertValue(
                agg, builder_.CreateExtractValue(cmpx, 0), 0);
            agg = builder_.CreateInsertValue(
                agg, builder_.CreateExtractValue(cmpx, 1), 1);
            return agg;
        }
        if (iname == "memory_fence") {
            builder_.CreateFence(llvm::AtomicOrdering::SequentiallyConsistent);
            return nullptr;
        }
        if (iname == "region_alloc_bytes" && args.size() == 3) {
            return builder_.CreateCall(
                rt_fn("slang_rt_region_alloc", ptr_ty_,
                      {ptr_ty_, i64_ty_, i64_ty_}),
                args);
        }
        return nullptr;
    }

    llvm::Value* emit_select(const HirSelect& hs, TypeId res_ty)
    {
        llvm::Type* rty = lower_type(res_ty);
        llvm::AllocaInst* result_slot =
            !rty->isVoidTy() ? create_entry_alloca(rty, "sel.res") : nullptr;
        llvm::AllocaInst* val_slot = create_entry_alloca(i64_ty_, "sel.val");
        llvm::AllocaInst* ok_slot = create_entry_alloca(i32_ty_, "sel.ok");

        auto* loop_bb =
            llvm::BasicBlock::Create(ctx_, "sel.loop", cur_llvm_fn_);
        auto* merge_bb =
            llvm::BasicBlock::Create(ctx_, "sel.end", cur_llvm_fn_);

        control_stack_.push_back(ControlTarget{
            .label = {},
            .is_loop = false,
            .break_bb = nullptr,
            .continue_bb = nullptr,
            .yield_bb = merge_bb,
            .result_slot = result_slot,
            .result_ty = rty,
            .cleanup_depth = cleanups_.size(),
        });

        // Like in Go, every operand is evaluated once, before waiting.
        std::vector<llvm::Value*> chans(hs.arms.size(), nullptr);
        std::vector<llvm::Value*> send_words(hs.arms.size(), nullptr);
        for (std::size_t i = 0; i < hs.arms.size(); ++i) {
            const auto& arm = hs.arms[i];
            if (arm.chan != nullptr)
                chans[i] = emit_borrow(arm.chan.get());
            if (arm.kind == HirSelectArmKind::Send) {
                send_words[i] = encode_word(emit_expr(arm.send_val.get()),
                                            arm.send_val->type);
            }
        }
        // Once arm `taken` is chosen, the values of other sends are unused.
        const auto drop_unsent = [&](std::size_t taken) {
            for (std::size_t i = 0; i < hs.arms.size(); ++i) {
                if (i == taken || send_words[i] == nullptr)
                    continue;
                if (llvm::Function* dtor = word_dtor(hs.arms[i].elem_type))
                    builder_.CreateCall(dtor, {send_words[i]});
            }
        };

        builder_.CreateBr(loop_bb);
        builder_.SetInsertPoint(loop_bb);

        const HirSelectArm* default_arm = nullptr;
        for (std::size_t i = 0; i < hs.arms.size(); ++i) {
            const auto& arm = hs.arms[i];
            if (arm.kind == HirSelectArmKind::Default) {
                default_arm = &arm;
                continue;
            }
            auto* arm_bb =
                llvm::BasicBlock::Create(ctx_, "sel.arm", cur_llvm_fn_);
            auto* next_bb =
                llvm::BasicBlock::Create(ctx_, "sel.next", cur_llvm_fn_);

            llvm::Value* ch = chans[i];
            llvm::Value* ready = nullptr;
            if (arm.kind == HirSelectArmKind::Recv) {
                ready = builder_.CreateCall(
                    rt_fn("slang_rt_chan_try_recv", i32_ty_,
                          {ptr_ty_, ptr_ty_, ptr_ty_}),
                    {ch, val_slot, ok_slot});
            } else {
                ready = builder_.CreateCall(
                    rt_fn("slang_rt_chan_try_send", i32_ty_,
                          {ptr_ty_, i64_ty_}),
                    {ch, send_words[i]});
            }
            llvm::Value* cond = builder_.CreateICmpNE(
                ready, llvm::ConstantInt::get(i32_ty_, 0));
            builder_.CreateCondBr(cond, arm_bb, next_bb);

            builder_.SetInsertPoint(arm_bb);
            drop_unsent(i);
            const std::size_t arm_depth = cleanups_.size();
            if (arm.kind == HirSelectArmKind::Recv) {
                if (arm.recv_local != kInvalidLocalId) {
                    llvm::Value* raw_v = builder_.CreateLoad(i64_ty_, val_slot);
                    if (llvm::Value* v = decode_word(raw_v, arm.elem_type))
                        builder_.CreateStore(v, local_slots_[arm.recv_local]);
                    own_local(arm.recv_local,
                              builder_.CreateICmpNE(
                                  builder_.CreateLoad(i32_ty_, ok_slot),
                                  llvm::ConstantInt::get(i32_ty_, 0)));
                }
                if (arm.ok_local != kInvalidLocalId) {
                    llvm::Value* raw_ok = builder_.CreateLoad(i32_ty_, ok_slot);
                    llvm::Value* ok_b = builder_.CreateICmpNE(
                        raw_ok, llvm::ConstantInt::get(i32_ty_, 0));
                    builder_.CreateStore(ok_b, local_slots_[arm.ok_local]);
                }
            }
            if (arm.body != nullptr)
                emit_block(*arm.body);
            pop_cleanups(arm_depth);
            if (builder_.GetInsertBlock()->getTerminator() == nullptr)
                builder_.CreateBr(merge_bb);

            builder_.SetInsertPoint(next_bb);
        }

        if (default_arm != nullptr) {
            drop_unsent(hs.arms.size());
            if (default_arm->body != nullptr)
                emit_block(*default_arm->body);
            if (builder_.GetInsertBlock()->getTerminator() == nullptr)
                builder_.CreateBr(merge_bb);
        } else {
            builder_.CreateCall(rt_fn("slang_rt_coro_yield", void_ty_, {}),
                                {});
            builder_.CreateBr(loop_bb);
        }

        control_stack_.pop_back();
        builder_.SetInsertPoint(merge_bb);
        return result_slot != nullptr ? builder_.CreateLoad(rty, result_slot)
                                      : nullptr;
    }

    /// @brief Binds a match variable to the payload at @p ptr.
    /// @param owned `true` when the arm owns the payload and hands it over.
    void bind_matched(LocalId id, llvm::Value* ptr, bool owned)
    {
        llvm::Type* ty = lower_type(cur_hir_fn_->locals[id].type);
        if (ty->isVoidTy())
            return;
        if (!owned) {
            bind_borrowed(id, ptr, payload_align(ty));
            return;
        }
        builder_.CreateStore(
            builder_.CreateAlignedLoad(ty, ptr, payload_align(ty)),
            local_slots_[id]);
        own_local(id);
    }

    /// @brief Schedules the parts of an owned scrutinee that @p arm leaves
    ///        unnamed for destruction at the end of the arm.
    void own_unbound_payload(const HirMatch& hm, const HirMatchArm& arm,
                             llvm::Value* place)
    {
        const TypeId type = hm.scrutinee->type;
        const auto* et = std::get_if<EnumType>(&hir_.types.get(type).kind);
        if (et == nullptr || !arm.tag_value.has_value()) {
            if (arm.bound_locals.empty())
                push_drop(type, place, nullptr);
            return;
        }
        const auto variant = static_cast<std::uint32_t>(*arm.tag_value);
        const auto& payload = hir_.enums[et->enum_id].variants[variant].payload;
        for (std::uint32_t i = 0; i < payload.size(); ++i) {
            if (type_needs_drop(hir_, payload[i]) &&
                std::ranges::find(arm.bound_payload_indices, i) ==
                    arm.bound_payload_indices.end()) {
                push_drop(payload[i],
                          enum_payload_ptr(place, et->enum_id, variant, i),
                          nullptr);
            }
        }
    }

    llvm::Value* emit_match(const HirMatch& hm, TypeId res_ty)
    {
        // A fresh value is owned by the chosen arm. Owning values that live
        // elsewhere are matched in place so bindings can refer to them.
        const bool owning = type_needs_drop(hir_, hm.scrutinee->type);
        const bool owned = owning && !is_borrowed_value(*hm.scrutinee);
        llvm::Value* place = owning && !owned
                                 ? emit_lvalue_ptr(hm.scrutinee.get())
                                 : nullptr;
        llvm::Value* scrut =
            place != nullptr
                ? builder_.CreateLoad(lower_type(hm.scrutinee->type), place)
                : emit_expr(hm.scrutinee.get());
        if (place == nullptr)
            place = spill(scrut, "match.scrut");
        llvm::Value* tag_val = nullptr;
        const bool is_enum = std::holds_alternative<EnumType>(
            hir_.types.get(hm.scrutinee->type).kind);
        const bool is_any = std::holds_alternative<AnyType>(
            hir_.types.get(hm.scrutinee->type).kind);
        const bool is_union = std::holds_alternative<UnionType>(
            hir_.types.get(hm.scrutinee->type).kind);

        llvm::Value* any_data_ptr = nullptr;
        if (is_enum) {
            tag_val = builder_.CreateExtractValue(scrut, 0, "enum.tag");
        } else if (is_any) {
            llvm::Value* desc_ptr =
                builder_.CreateExtractValue(scrut, 0, "any.desc");
            any_data_ptr = builder_.CreateExtractValue(scrut, 1, "any.data");
            tag_val = builder_.CreateLoad(i64_ty_, desc_ptr, "any.tid");
        } else if (is_union) {
            tag_val = builder_.CreateExtractValue(scrut, 0, "union.tag");
        } else if (std::ranges::any_of(hm.arms, [](const auto& arm) {
                       return arm.tag_value.has_value();
                   })) {
            tag_val = coerce_to_i64(scrut, hm.scrutinee->type);
        }

        llvm::Type* rty = lower_type(res_ty);
        llvm::AllocaInst* result_slot =
            !rty->isVoidTy() ? create_entry_alloca(rty, "match.res") : nullptr;
        auto* merge_bb =
            llvm::BasicBlock::Create(ctx_, "match.end", cur_llvm_fn_);
        auto* default_bb =
            llvm::BasicBlock::Create(ctx_, "match.def", cur_llvm_fn_);

        // Values without a tag, such as strings, are compared with one pattern
        // after the other. These tests branch to `default_bb` in the end.
        llvm::SwitchInst* sw = nullptr;
        llvm::BasicBlock* compare_bb = nullptr;
        if (tag_val != nullptr)
            sw = builder_.CreateSwitch(tag_val, default_bb,
                                       static_cast<unsigned>(hm.arms.size()));
        else
            compare_bb = builder_.GetInsertBlock();

        control_stack_.push_back(ControlTarget{
            .label = hm.label,
            .is_loop = false,
            .break_bb = nullptr,
            .continue_bb = nullptr,
            .yield_bb = merge_bb,
            .result_slot = result_slot,
            .result_ty = rty,
            .cleanup_depth = cleanups_.size(),
        });

        bool default_used = false;
        for (const auto& arm : hm.arms) {
            llvm::BasicBlock* arm_bb = nullptr;
            if (arm.literal != nullptr) {
                builder_.SetInsertPoint(compare_bb);
                llvm::Value* is_equal = emit_binary_values(
                    ast::BinaryOp::Eq, hm.scrutinee->type, scrut,
                    emit_borrow(arm.literal.get()));
                arm_bb =
                    llvm::BasicBlock::Create(ctx_, "match.arm", cur_llvm_fn_);
                compare_bb =
                    llvm::BasicBlock::Create(ctx_, "match.next", cur_llvm_fn_);
                builder_.CreateCondBr(is_equal, arm_bb, compare_bb);
            } else if (arm.is_wildcard ||
                (!arm.tag_value.has_value() && !arm.is_type_match)) {
                arm_bb = default_used ? llvm::BasicBlock::Create(
                                            ctx_, "match.arm", cur_llvm_fn_)
                                      : default_bb;
                default_used = true;
            } else {
                arm_bb =
                    llvm::BasicBlock::Create(ctx_, "match.arm", cur_llvm_fn_);
                const std::uint64_t case_val =
                    (is_any && arm.is_type_match)
                        ? fnv1a64(hir_.types.to_string(arm.match_type))
                        : static_cast<std::uint64_t>(*arm.tag_value);
                sw->addCase(
                    llvm::ConstantInt::get(
                        llvm::cast<llvm::IntegerType>(tag_val->getType()),
                        case_val, !is_any),
                    arm_bb);
            }

            builder_.SetInsertPoint(arm_bb);
            const std::size_t arm_depth = cleanups_.size();
            if (owned)
                own_unbound_payload(hm, arm, place);
            // Bind destructured enum/Any/Union payload locals or wildcard binding.
            for (std::uint32_t i = 0; i < arm.bound_locals.size(); ++i) {
                const LocalId lid = arm.bound_locals[i];
                if (is_enum && arm.tag_value.has_value()) {
                    const auto eid =
                        std::get<EnumType>(
                            hir_.types.get(hm.scrutinee->type).kind)
                            .enum_id;
                    bind_matched(
                        lid,
                        enum_payload_ptr(
                            place, eid,
                            static_cast<std::uint32_t>(*arm.tag_value),
                            arm.bound_payload_indices[i]),
                        owned);
                } else if (is_any && arm.is_type_match) {
                    // Other copies of the Any may share the box.
                    llvm::Value* payload =
                        is_boxed_in_any(cur_hir_fn_->locals[lid].type)
                            ? any_data_ptr
                            : spill(builder_.CreatePtrToInt(any_data_ptr, i64_ty_),
                                    "any.inline");
                    bind_matched(lid, payload, false);
                } else if (is_union && arm.is_type_match) {
                    bind_matched(lid,
                                 builder_.CreateStructGEP(scrut->getType(),
                                                          place, 1, "union.pay"),
                                 owned);
                } else {
                    bind_matched(lid, place, owned);
                }
            }
            if (arm.body != nullptr)
                emit_block(*arm.body);
            pop_cleanups(arm_depth);
            if (builder_.GetInsertBlock()->getTerminator() == nullptr)
                builder_.CreateBr(merge_bb);
        }

        if (!default_used) {
            // Sema made sure that some arm matches.
            builder_.SetInsertPoint(default_bb);
            builder_.CreateUnreachable();
        }
        if (compare_bb != nullptr) {
            builder_.SetInsertPoint(compare_bb);
            builder_.CreateBr(default_bb);
        }

        control_stack_.pop_back();
        builder_.SetInsertPoint(merge_bb);
        return result_slot != nullptr ? builder_.CreateLoad(rty, result_slot)
                                      : nullptr;
    }

    llvm::Value* emit_block_expr(std::string_view label, const HirBlock* blk,
                                 TypeId res_ty)
    {
        llvm::Type* rty = lower_type(res_ty);
        llvm::AllocaInst* result_slot =
            !rty->isVoidTy() ? create_entry_alloca(rty, "blk.res") : nullptr;
        auto* merge_bb =
            llvm::BasicBlock::Create(ctx_, "blk.end", cur_llvm_fn_);

        control_stack_.push_back(ControlTarget{
            .label = std::string(label),
            .is_loop = false,
            .break_bb = nullptr,
            .continue_bb = nullptr,
            .yield_bb = merge_bb,
            .result_slot = result_slot,
            .result_ty = rty,
            .cleanup_depth = cleanups_.size(),
        });

        if (blk != nullptr)
            emit_block(*blk);
        control_stack_.pop_back();

        if (builder_.GetInsertBlock()->getTerminator() == nullptr)
            builder_.CreateBr(merge_bb);

        builder_.SetInsertPoint(merge_bb);
        return result_slot != nullptr ? builder_.CreateLoad(rty, result_slot)
                                      : nullptr;
    }

    llvm::Value* emit_region_expr(const HirRegionExpr& re, TypeId res_ty)
    {
        const std::size_t depth = cleanups_.size();
        llvm::AllocaInst* prev_slot = spill(
            builder_.CreateLoad(ptr_ty_, active_region_slot_), "prev_region");
        llvm::Value* reg = nullptr;
        if (re.from != nullptr) {
            // A stored `Region`: the block borrows it and empties it at the end.
            reg = builder_.CreateLoad(ptr_ty_, emit_borrow(re.from.get()),
                                      "pool");
        } else if (re.capacity != nullptr) {
            reg = builder_.CreateCall(
                rt_fn("slang_rt_region_with_capacity", ptr_ty_, {i64_ty_}),
                {coerce_to_i64(emit_expr(re.capacity.get()), re.capacity->type)});
        } else {
            reg = builder_.CreateCall(
                rt_fn("slang_rt_region_new", ptr_ty_, {}), {});
        }
        builder_.CreateStore(reg, active_region_slot_);
        llvm::AllocaInst* reg_slot = spill(reg, "region.own");
        cleanups_.push_back(Cleanup{.kind = Cleanup::Kind::RestoreRegion,
                                    .ptr = prev_slot,
                                    .region = reg_slot});
        // `r` is a `*mut Region` lending the block's region.
        if (re.region_local.has_value())
            builder_.CreateStore(reg_slot, local_slots_[*re.region_local]);
        if (re.from != nullptr) {
            cleanups_.push_back(
                Cleanup{.kind = Cleanup::Kind::ResetRegion, .ptr = reg_slot});
        } else {
            push_drop(hir_.types.region_ty(), reg_slot, nullptr);
        }

        llvm::Value* res = emit_block_expr(re.label, re.body.get(), res_ty);
        // The block's own value leaves this region too.
        if (res != nullptr && !is_terminated() &&
            type_needs_relocate(hir_, res_ty)) {
            res = relocate_value(res, res_ty, {cleanups_[depth].region},
                                 builder_.CreateLoad(ptr_ty_, prev_slot));
        }

        pop_cleanups(depth);
        return res;
    }

    llvm::LLVMContext& ctx_;
    llvm::Module& mod_;
    const HirModule& hir_;
    const EmitOptions& opts_;
    llvm::IRBuilder<> builder_;
    std::unique_ptr<llvm::DIBuilder> dib_;
    std::vector<llvm::DIFile*> di_files_; ///< Indexed by `SourceLocation::file`.
    llvm::DICompileUnit* di_cu_ = nullptr;
    llvm::DISubprogram* cur_di_sp_ = nullptr;

    llvm::PointerType* ptr_ty_ = nullptr;
    llvm::IntegerType* i1_ty_ = nullptr;
    llvm::IntegerType* i8_ty_ = nullptr;
    llvm::IntegerType* i32_ty_ = nullptr;
    llvm::IntegerType* i64_ty_ = nullptr;
    llvm::Type* f32_ty_ = nullptr;
    llvm::Type* f64_ty_ = nullptr;
    llvm::Type* void_ty_ = nullptr;
    llvm::StructType* str_ty_ = nullptr;
    llvm::StructType* fat_ptr_ty_ = nullptr;
    llvm::StructType* closure_ty_ = nullptr;
    llvm::StructType* any_ty_ = nullptr;

    std::vector<llvm::StructType*> struct_types_;
    std::vector<llvm::StructType*> enum_types_;
    std::vector<bool> struct_defined_;
    std::vector<bool> enum_defined_;
    std::string internal_error_;
    std::unordered_map<TypeId, llvm::StructType*> union_types_;
    std::unordered_map<std::string, llvm::Value*> type_desc_cache_;
    std::unordered_map<std::string, const HirConst*> const_map_;
    /// Globals made for constant arrays, on first use.
    std::unordered_map<std::string, llvm::GlobalVariable*> const_arrays_;
    std::unordered_map<std::string, llvm::Function*> fn_map_;
    std::unordered_map<std::string, const HirFunction*> fn_meta_;

    const HirFunction* cur_hir_fn_ = nullptr;
    llvm::Function* cur_llvm_fn_ = nullptr;
    std::vector<llvm::AllocaInst*> local_slots_;
    std::vector<llvm::AllocaInst*> alias_slots_; ///< Address of borrowed locals.
    std::vector<llvm::AllocaInst*> local_flags_; ///< Ownership flag per local.
    std::vector<Cleanup> cleanups_;              ///< Pending scope-exit work.
    const HirExpr* block_lived_ = nullptr; ///< Temporary extended to its block.
    std::unordered_map<TypeId, llvm::Function*> drop_glue_;
    std::unordered_map<TypeId, llvm::Function*> relocate_glue_;
    /// Region blocks around each local's declaration.
    std::vector<std::size_t> local_region_depth_;
    std::vector<llvm::Type*> local_types_;
    llvm::AllocaInst* active_region_slot_ = nullptr;
    std::vector<ControlTarget> control_stack_;
    std::size_t thunk_counter_ = 0;
};

} // namespace

std::expected<std::unique_ptr<llvm::Module>, std::string>
emit_llvm_ir(LlvmBackendContext& backend, const hir::HirModule& hir_mod,
             const EmitOptions& opts, support::Logger* logger)
{
    support::ScopedPhaseTimer timer(logger, support::LogCategory::Codegen,
                                    "emit_llvm_ir");
    auto llvm_mod = backend.create_module(hir_mod.name);
    IrEmitter emitter(backend.context(), *llvm_mod, hir_mod, opts);
    if (auto res = emitter.emit(); !res)
        return std::unexpected(res.error());
    if (auto verified = backend.verify_module(*llvm_mod); !verified)
        return std::unexpected(verified.error());
    return llvm_mod;
}

std::expected<std::unique_ptr<llvm::Module>, std::string>
emit_llvm_ir(LlvmBackendContext& backend, const hir::HirModule& hir_mod,
             support::Logger* logger, bool emit_entry_shim)
{
    EmitOptions opts;
    opts.emit_entry_shim = emit_entry_shim;
    return emit_llvm_ir(backend, hir_mod, opts, logger);
}

} // namespace slang::codegen
