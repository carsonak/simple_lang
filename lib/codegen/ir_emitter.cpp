/// @file
/// @brief Implementation of Typed HIR to LLVM 21 IR lowering (`emit_llvm_ir`).

#include "slang/codegen/ir_emitter.hpp"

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
            const std::filesystem::path spath(
                opts_.source_filename.empty() ? hir_.name
                                              : opts_.source_filename);
            const std::string fname = spath.has_filename()
                                          ? spath.filename().string()
                                          : std::string("module.sl");
            const std::string dname = spath.has_parent_path()
                                          ? spath.parent_path().string()
                                          : std::string(".");
            di_file_ = dib_->createFile(fname, dname);
            di_cu_ = dib_->createCompileUnit(llvm::dwarf::DW_LANG_C, di_file_,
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
        if (opts_.emit_entry_shim && fn_map_.contains("main")) {
            llvm::Function* user_main = fn_map_.at("main");
            const HirFunction* meta = fn_meta_.at("main");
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

            llvm::Value* res = builder_.CreateCall(user_main, {});

            if (pflags != 0U) {
                builder_.CreateCall(
                    rt_fn("slang_rt_profile_flush", void_ty_, {}), {});
            }
            if (opts_.instrument_functions) {
                builder_.CreateCall(
                    rt_fn("slang_rt_trace_flush", void_ty_, {}), {});
            }

            const auto& rk = hir_.types.get(meta->ret_type).kind;
            if (std::holds_alternative<VoidType>(rk)) {
                builder_.CreateRet(llvm::ConstantInt::get(i32_ty_, 0));
            } else if (std::holds_alternative<EnumType>(rk)) {
                llvm::Value* tag = builder_.CreateExtractValue(res, 0);
                llvm::Value* is_ok = builder_.CreateICmpEQ(
                    tag, llvm::ConstantInt::get(i32_ty_, 0));
                llvm::Value* code = builder_.CreateSelect(
                    is_ok, llvm::ConstantInt::get(i32_ty_, 0),
                    llvm::ConstantInt::get(i32_ty_, 1));
                builder_.CreateRet(code);
            } else if (res->getType()->isIntegerTy()) {
                builder_.CreateRet(builder_.CreateIntCast(res, i32_ty_, true));
            } else {
                builder_.CreateRet(llvm::ConstantInt::get(i32_ty_, 0));
            }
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
        bool broke_flag_set = false;
        llvm::AllocaInst* broke_flag = nullptr;
    };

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

    /// @brief Returns whether @p ty travels through a 64-bit word as a heap box.
    bool is_boxed_word(llvm::Type* ty) const
    {
        return !ty->isVoidTy() && mod_.getDataLayout().getTypeAllocSize(ty) > 8;
    }

    /// @brief Packs any value into the 64-bit word used by channels and tasks.
    ///
    /// Values up to 8 bytes are stored inline; larger ones move to a heap box
    /// that decode_word() frees.
    llvm::Value* encode_word(llvm::Value* val)
    {
        if (val == nullptr || val->getType()->isVoidTy())
            return llvm::ConstantInt::get(i64_ty_, 0);
        llvm::Type* ty = val->getType();
        if (is_boxed_word(ty)) {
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
        if (!is_boxed_word(ty)) {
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
        if (!is_boxed_word(lower_type(id)))
            return nullptr;
        constexpr const char* kName = "__slang_word_free";
        if (llvm::Function* existing = mod_.getFunction(kName))
            return existing;
        auto* fn = llvm::Function::Create(
            llvm::FunctionType::get(void_ty_, {i64_ty_}, false),
            llvm::Function::InternalLinkage, kName, mod_);
        const auto saved_ip = builder_.saveIP();
        builder_.SetInsertPoint(llvm::BasicBlock::Create(ctx_, "entry", fn));
        builder_.CreateCall(rt_fn("free", void_ty_, {ptr_ty_}),
                            {builder_.CreateIntToPtr(fn->getArg(0), ptr_ty_)});
        builder_.CreateRetVoid();
        builder_.restoreIP(saved_ip);
        return fn;
    }

    /// @brief Awaits @p task and returns its result as type @p id.
    llvm::Value* emit_task_wait(llvm::Value* task, TypeId id)
    {
        // Results that own memory may be claimed once; plain words may be re-read.
        const char* fn = word_dtor(id) != nullptr ? "slang_rt_task_take"
                                                  : "slang_rt_task_wait";
        return decode_word(
            builder_.CreateCall(rt_fn(fn, i64_ty_, {ptr_ty_}), {task}), id);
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
                } else if constexpr (std::is_same_v<T, ArrayType>) {
                    return llvm::ArrayType::get(lower_type(t.elem), t.length);
                } else if constexpr (std::is_same_v<T, TupleType>) {
                    if (t.elems.empty())
                        return void_ty_;
                    std::vector<llvm::Type*> elems;
                    elems.reserve(t.elems.size());
                    for (TypeId el : t.elems)
                        elems.push_back(lower_type(el));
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

    void declare_function(const HirFunction& fn)
    {
        fn_meta_[fn.name] = &fn;
        if (!fn.intrinsic_name.empty())
            return;
        std::vector<llvm::Type*> param_tys;
        for (LocalId pid : fn.params)
            param_tys.push_back(lower_type(fn.locals[pid].type));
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
        control_stack_.clear();

        auto* entry = llvm::BasicBlock::Create(ctx_, "entry", lfn);
        builder_.SetInsertPoint(entry);

        cur_di_sp_ = nullptr;
        if (dib_ != nullptr && !fn.is_extern) {
            auto* sub_ty =
                dib_->createSubroutineType(dib_->getOrCreateTypeArray({}));
            const unsigned line = fn.span.start.line > 0 ? fn.span.start.line : 1;
            const unsigned col =
                fn.span.start.column > 0 ? fn.span.start.column : 1;
            cur_di_sp_ = dib_->createFunction(
                di_file_, fn.name, fn.name, di_file_, line, sub_ty, line,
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

        // Store incoming parameters.
        for (std::size_t i = 0; i < fn.params.size(); ++i) {
            const LocalId pid = fn.params[i];
            builder_.CreateStore(lfn->getArg(static_cast<unsigned>(i)),
                                 local_slots_[pid]);
        }

        // Unpack captured environment fields for lifted closures.
        if (fn.is_closure_lifted && !fn.capture_unpack_locals.empty()) {
            std::vector<llvm::Type*> env_tys;
            env_tys.reserve(fn.capture_unpack_types.size());
            for (TypeId ct : fn.capture_unpack_types)
                env_tys.push_back(lower_type(ct));
            auto* env_struct_ty = llvm::StructType::get(ctx_, env_tys);
            llvm::Value* env_ptr = lfn->getArg(0);
            for (std::size_t i = 0; i < fn.capture_unpack_locals.size(); ++i) {
                const LocalId clid = fn.capture_unpack_locals[i];
                llvm::Value* gep = builder_.CreateStructGEP(
                    env_struct_ty, env_ptr, static_cast<unsigned>(i));
                llvm::Value* val = builder_.CreateLoad(env_tys[i], gep);
                builder_.CreateStore(val, local_slots_[clid]);
            }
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

        if (opts_.instrument_functions && !fn.is_no_profile && !fn.is_extern) {
            builder_.CreateCall(
                rt_fn("slang_rt_trace_enter", void_ty_, {ptr_ty_}),
                {make_global_cstr(fn.name)});
        }

        if (fn.body != nullptr)
            emit_block(*fn.body);

        // Ensure every function exits with a valid LLVM terminator.
        if (builder_.GetInsertBlock()->getTerminator() == nullptr) {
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

    void emit_drops(const std::vector<HirDropStmt>& drops)
    {
        for (const auto& d : drops) {
            if (builder_.GetInsertBlock()->getTerminator() != nullptr)
                return;
            if (d.local_id >= local_slots_.size())
                continue;
            llvm::AllocaInst* slot = local_slots_[d.local_id];
            if (d.drop_fn == "slang_rt_bigint_drop" ||
                d.drop_fn == "slang_rt_bigrat_drop" ||
                d.drop_fn == "slang_rt_bigfloat_drop" ||
                d.drop_fn == "slang_rt_region_drop" ||
                d.drop_fn == "slang_rt_rcregion_drop" ||
                d.drop_fn == "slang_rt_arcregion_drop" ||
                d.drop_fn == "slang_rt_task_drop" ||
                d.drop_fn == "slang_rt_chan_drop") {
                llvm::Value* hdl = builder_.CreateLoad(ptr_ty_, slot);
                builder_.CreateCall(rt_fn(d.drop_fn, void_ty_, {ptr_ty_}),
                                    {hdl});
            } else if (fn_map_.contains(d.drop_fn)) {
                llvm::Function* dfn = fn_map_.at(d.drop_fn);
                std::vector<llvm::Value*> args{slot};
                if (fn_meta_.at(d.drop_fn)->allocates) {
                    args.push_back(
                        builder_.CreateLoad(ptr_ty_, active_region_slot_));
                }
                builder_.CreateCall(dfn, args);
            }
        }
    }

    void emit_block(const HirBlock& blk)
    {
        for (const auto& s : blk.stmts) {
            if (builder_.GetInsertBlock()->getTerminator() != nullptr)
                break;
            if (s != nullptr)
                emit_stmt(*s);
        }
        if (builder_.GetInsertBlock()->getTerminator() == nullptr)
            emit_drops(blk.exit_drops);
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
        std::visit(
            [this](const auto& s) {
                using T = std::decay_t<decltype(s)>;
                if constexpr (std::is_same_v<T, HirLocalInit>) {
                    if (s.init == nullptr) {
                        llvm::Type* lty = local_types_[s.local_id];
                        if (lty != nullptr && !lty->isVoidTy()) {
                            builder_.CreateStore(
                                llvm::Constant::getNullValue(lty),
                                local_slots_[s.local_id]);
                        }
                        return;
                    }
                    llvm::Value* val = emit_expr(s.init.get());
                    if (val != nullptr && !val->getType()->isVoidTy())
                        builder_.CreateStore(val, local_slots_[s.local_id]);
                } else if constexpr (std::is_same_v<T, HirAssign>) {
                    emit_assign(s);
                } else if constexpr (std::is_same_v<T, HirChanSend>) {
                    llvm::Value* ch = emit_expr(s.channel.get());
                    llvm::Value* val = emit_expr(s.value.get());
                    llvm::Value* word = encode_word(val);
                    builder_.CreateCall(
                        rt_fn("slang_rt_chan_send", void_ty_, {ptr_ty_, i64_ty_}),
                        {ch, word});
                } else if constexpr (std::is_same_v<T, HirFor>) {
                    emit_for(s);
                } else if constexpr (std::is_same_v<T, HirReturn>) {
                    llvm::Value* val =
                        s.value ? emit_expr(s.value.get()) : nullptr;
                    emit_drops(s.drops);
                    if (cur_llvm_fn_->getReturnType()->isVoidTy()) {
                        builder_.CreateRetVoid();
                    } else if (val != nullptr) {
                        builder_.CreateRet(val);
                    } else {
                        builder_.CreateRet(llvm::Constant::getNullValue(
                            cur_llvm_fn_->getReturnType()));
                    }
                } else if constexpr (std::is_same_v<T, HirBreak>) {
                    if (auto* tgt = find_control_target(s.label, true)) {
                        if (tgt->broke_flag != nullptr) {
                            builder_.CreateStore(
                                llvm::ConstantInt::getTrue(ctx_),
                                tgt->broke_flag);
                        }
                        emit_drops(s.drops);
                        builder_.CreateBr(tgt->break_bb);
                    }
                } else if constexpr (std::is_same_v<T, HirContinue>) {
                    if (auto* tgt = find_control_target(s.label, true)) {
                        emit_drops(s.drops);
                        builder_.CreateBr(tgt->continue_bb);
                    }
                } else if constexpr (std::is_same_v<T, HirYield>) {
                    llvm::Value* val = emit_expr(s.value.get());
                    if (auto* tgt = find_control_target(s.label, false)) {
                        if (tgt->result_slot != nullptr && val != nullptr &&
                            !val->getType()->isVoidTy()) {
                            builder_.CreateStore(val, tgt->result_slot);
                        }
                        emit_drops(s.drops);
                        builder_.CreateBr(tgt->yield_bb);
                    }
                } else if constexpr (std::is_same_v<T, HirExprStmt>) {
                    (void)emit_expr(s.expr.get());
                } else if constexpr (std::is_same_v<T, HirBlock>) {
                    emit_block(s);
                } else if constexpr (std::is_same_v<T, HirDropStmt>) {
                    emit_drops({s});
                }
            },
            stmt.kind);
    }

    ControlTarget* find_control_target(std::string_view label,
                                       bool must_be_loop) noexcept
    {
        for (std::size_t i = control_stack_.size(); i > 0; --i) {
            auto& t = control_stack_[i - 1];
            if (!label.empty()) {
                if (t.label == label)
                    return &t;
            } else if (!must_be_loop || t.is_loop) {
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
            return local_slots_[lr->local_id];
        if (const auto* fld = std::get_if<HirField>(&expr->kind)) {
            llvm::Value* base = nullptr;
            TypeId struct_tid = fld->target->type;
            if (fld->auto_deref) {
                base = emit_expr(fld->target.get());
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
        if (const auto* idx = std::get_if<HirIndex>(&expr->kind)) {
            llvm::Value* i_val = emit_expr(idx->index.get());
            const auto& tk = hir_.types.get(idx->target->type).kind;
            if (std::holds_alternative<ArrayType>(tk)) {
                llvm::Value* arr_ptr = emit_lvalue_ptr(idx->target.get());
                llvm::Type* arr_ty = lower_type(idx->target->type);
                return builder_.CreateGEP(
                    arr_ty, arr_ptr,
                    {llvm::ConstantInt::get(i64_ty_, 0), i_val});
            }
            if (const auto* sl = std::get_if<SliceType>(&tk)) {
                llvm::Value* slice_val = emit_expr(idx->target.get());
                llvm::Value* data_ptr = builder_.CreateExtractValue(slice_val, 0);
                return builder_.CreateGEP(lower_type(sl->elem), data_ptr,
                                          {i_val});
            }
        }
        if (const auto* dr = std::get_if<HirDeref>(&expr->kind)) {
            llvm::Value* pval = emit_expr(dr->target.get());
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
        llvm::Value* rhs = emit_expr(a.value.get());
        if (ptr == nullptr || rhs == nullptr)
            return;

        if (a.op == ast::AssignOp::Assign) {
            builder_.CreateStore(rhs, ptr);
            return;
        }

        llvm::Type* elem_ty = lower_type(a.target->type);
        llvm::Value* lhs = builder_.CreateLoad(elem_ty, ptr);
        ast::BinaryOp bop = ast::BinaryOp::Add;
        switch (a.op) {
        case ast::AssignOp::AddAssign: bop = ast::BinaryOp::Add; break;
        case ast::AssignOp::SubAssign: bop = ast::BinaryOp::Sub; break;
        case ast::AssignOp::MulAssign: bop = ast::BinaryOp::Mul; break;
        case ast::AssignOp::DivAssign: bop = ast::BinaryOp::Div; break;
        case ast::AssignOp::ModAssign: bop = ast::BinaryOp::Mod; break;
        case ast::AssignOp::PowAssign: bop = ast::BinaryOp::Pow; break;
        case ast::AssignOp::AndAssign: bop = ast::BinaryOp::BitAnd; break;
        case ast::AssignOp::OrAssign: bop = ast::BinaryOp::BitOr; break;
        case ast::AssignOp::XorAssign: bop = ast::BinaryOp::BitXor; break;
        case ast::AssignOp::ShlAssign: bop = ast::BinaryOp::Shl; break;
        case ast::AssignOp::ShrAssign: bop = ast::BinaryOp::Shr; break;
        default: break;
        }
        llvm::Value* updated = emit_binary_values(bop, a.target->type, lhs, rhs);
        builder_.CreateStore(updated, ptr);
    }

    void emit_for(const HirFor& f)
    {
        llvm::AllocaInst* broke_flag =
            create_entry_alloca(i1_ty_, "for_broke");
        builder_.CreateStore(llvm::ConstantInt::getFalse(ctx_), broke_flag);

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

        if (f.mode == HirFor::Mode::ThreeClause && f.init != nullptr) {
            emit_stmt(*f.init);
        } else if (f.mode == HirFor::Mode::Range && f.iterable != nullptr) {
            if (f.iterable_is_channel) {
                chan_hdl = emit_expr(f.iterable.get());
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
                        llvm::Value* aval = emit_expr(f.iterable.get());
                        auto* tmp =
                            create_entry_alloca(aval->getType(), "range.arr");
                        builder_.CreateStore(aval, tmp);
                        range_base_ptr = tmp;
                    }
                } else if (const auto* sl = std::get_if<SliceType>(&ik)) {
                    range_elem_ty = lower_type(sl->elem);
                    llvm::Value* sval = emit_expr(f.iterable.get());
                    range_base_ptr = builder_.CreateExtractValue(sval, 0);
                    range_len = builder_.CreateExtractValue(sval, 1);
                }
            }
        }

        builder_.CreateBr(header_bb);
        builder_.SetInsertPoint(header_bb);

        if (f.mode == HirFor::Mode::Infinite) {
            builder_.CreateBr(body_bb);
        } else if (f.mode == HirFor::Mode::Condition ||
                   f.mode == HirFor::Mode::ThreeClause) {
            if (f.condition != nullptr) {
                llvm::Value* cond = emit_expr(f.condition.get());
                builder_.CreateCondBr(cond, body_bb, normal_exit_bb);
            } else {
                builder_.CreateBr(body_bb);
            }
        } else if (f.mode == HirFor::Mode::Range) {
            if (f.iterable_is_channel && chan_hdl != nullptr) {
                auto* ok_slot = create_entry_alloca(i32_ty_, "chan.ok");
                llvm::Value* word = builder_.CreateCall(
                    rt_fn("slang_rt_chan_recv", i64_ty_, {ptr_ty_, ptr_ty_}),
                    {chan_hdl, ok_slot});
                llvm::Value* ok = builder_.CreateICmpNE(
                    builder_.CreateLoad(i32_ty_, ok_slot),
                    llvm::ConstantInt::get(i32_ty_, 0));
                if (f.item_local.has_value()) {
                    const TypeId ity = cur_hir_fn_->locals[*f.item_local].type;
                    if (llvm::Value* item = decode_word(word, ity))
                        builder_.CreateStore(item, local_slots_[*f.item_local]);
                }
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
        if (f.mode == HirFor::Mode::Range && !f.iterable_is_channel &&
            range_idx != nullptr && range_base_ptr != nullptr) {
            llvm::Value* i_val = builder_.CreateLoad(i64_ty_, range_idx);
            if (f.index_local.has_value())
                builder_.CreateStore(i_val, local_slots_[*f.index_local]);
            if (f.item_local.has_value()) {
                llvm::Value* elem_ptr =
                    builder_.CreateGEP(range_elem_ty, range_base_ptr, {i_val});
                llvm::Value* elem_val =
                    builder_.CreateLoad(range_elem_ty, elem_ptr);
                builder_.CreateStore(elem_val, local_slots_[*f.item_local]);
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
            .broke_flag_set = true,
            .broke_flag = broke_flag,
        });

        if (f.body != nullptr)
            emit_block(*f.body);
        control_stack_.pop_back();

        if (builder_.GetInsertBlock()->getTerminator() == nullptr)
            builder_.CreateBr(step_bb);

        builder_.SetInsertPoint(step_bb);
        if (f.mode == HirFor::Mode::ThreeClause && f.post != nullptr) {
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
        if (f.finally_block != nullptr)
            emit_block(*f.finally_block);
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
                return is_unsigned_type(ty)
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
                        const double d = std::stod(e.value.to_string());
                        return llvm::ConstantFP::get(lower_type(expr->type), d);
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
                    return llvm::ConstantFP::get(lower_type(expr->type), e.value);
                } else if constexpr (std::is_same_v<T, HirCharLit>) {
                    return llvm::ConstantInt::get(i32_ty_, e.codepoint);
                } else if constexpr (std::is_same_v<T, HirStringLit>) {
                    return make_slang_str(e.value);
                } else if constexpr (std::is_same_v<T, HirBoolLit>) {
                    return llvm::ConstantInt::get(i1_ty_, e.value ? 1 : 0);
                } else if constexpr (std::is_same_v<T, HirLocalRef>) {
                    return builder_.CreateLoad(local_types_[e.local_id],
                                               local_slots_[e.local_id], e.name);
                } else if constexpr (std::is_same_v<T, HirGlobalRef>) {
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
                                    tparams.push_back(lower_type(pt));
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
                                for (unsigned i = 1; i < tramp->arg_size(); ++i)
                                    fwd.push_back(tramp->getArg(i));
                                if (const auto* meta = fn_meta_.contains(e.name)
                                                           ? fn_meta_.at(e.name)
                                                           : nullptr;
                                    meta != nullptr && meta->allocates &&
                                    meta->name != "main" && !meta->is_extern) {
                                    fwd.push_back(
                                        llvm::ConstantPointerNull::get(ptr_ty_));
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
                            llvm::AllocaInst* tmp = create_entry_alloca(
                                lower_type(e.target->type), "slice_arr_tmp");
                            builder_.CreateStore(emit_expr(e.target.get()), tmp);
                            arr_ptr = tmp;
                        }
                        base_ptr = builder_.CreateGEP(
                            lower_type(e.target->type), arr_ptr,
                            {llvm::ConstantInt::get(i64_ty_, 0),
                             llvm::ConstantInt::get(i64_ty_, 0)});
                    } else {
                        if (const auto* sl = std::get_if<SliceType>(&tk))
                            elem_llvm_ty = lower_type(sl->elem);
                        llvm::Value* sv = emit_expr(e.target.get());
                        base_ptr = builder_.CreateExtractValue(sv, 0);
                        total_len = builder_.CreateExtractValue(sv, 1);
                    }
                    llvm::Value* lo =
                        e.start != nullptr
                            ? coerce_to_i64(emit_expr(e.start.get()),
                                            e.start->type)
                            : llvm::ConstantInt::get(i64_ty_, 0);
                    llvm::Value* hi =
                        e.end != nullptr
                            ? coerce_to_i64(emit_expr(e.end.get()), e.end->type)
                            : total_len;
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
                    llvm::Value* agg = emit_expr(e.target.get());
                    return builder_.CreateExtractValue(agg, e.field_index);
                } else if constexpr (std::is_same_v<T, HirDeref>) {
                    llvm::Value* pval = emit_expr(e.target.get());
                    if (const auto* pt = std::get_if<PointerType>(
                            &hir_.types.get(e.target->type).kind)) {
                        if (pt->is_region_fat)
                            pval = emit_checked_fat_ptr(pval, e.check_gen_required);
                    }
                    return builder_.CreateLoad(lower_type(expr->type), pval);
                } else if constexpr (std::is_same_v<T, HirAddrOf>) {
                    llvm::Value* raw_ptr = emit_lvalue_ptr(e.target.get());
                    if (raw_ptr == nullptr) {
                        llvm::Value* v = emit_expr(e.target.get());
                        auto* tmp = create_entry_alloca(v->getType(), "addr.tmp");
                        builder_.CreateStore(v, tmp);
                        raw_ptr = tmp;
                    }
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
                    builder_.CreateRet(builder_.CreateLoad(fn_ret_ty, err_slot));

                    builder_.SetInsertPoint(ok_bb);
                    if (expr->type == hir_.types.void_ty())
                        return nullptr;
                    return load_enum_payload(val_slot, et->enum_id, e.ok_tag, 0);
                } else if constexpr (std::is_same_v<T, HirStructLit>) {
                    llvm::Type* sty = struct_types_[e.struct_id];
                    llvm::Value* agg = llvm::Constant::getNullValue(sty);
                    for (std::uint32_t i = 0; i < e.fields.size(); ++i) {
                        if (e.fields[i] != nullptr) {
                            agg = builder_.CreateInsertValue(
                                agg, emit_expr(e.fields[i].get()), i);
                        }
                    }
                    return agg;
                } else if constexpr (std::is_same_v<T, HirEnumLit>) {
                    llvm::Type* ety = enum_types_[e.enum_id];
                    std::vector<llvm::Value*> payload;
                    payload.reserve(e.payload.size());
                    for (const auto& p : e.payload)
                        payload.push_back(emit_expr(p.get()));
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
                    llvm::Type* aty = lower_type(expr->type);
                    llvm::Value* agg = llvm::Constant::getNullValue(aty);
                    for (std::uint32_t i = 0; i < e.elements.size(); ++i) {
                        agg = builder_.CreateInsertValue(
                            agg, emit_expr(e.elements[i].get()), i);
                    }
                    return agg;
                } else if constexpr (std::is_same_v<T, HirTupleLit>) {
                    if (e.elements.empty())
                        return nullptr;
                    llvm::Type* tty = lower_type(expr->type);
                    llvm::Value* agg = llvm::Constant::getNullValue(tty);
                    for (std::uint32_t i = 0; i < e.elements.size(); ++i) {
                        agg = builder_.CreateInsertValue(
                            agg, emit_expr(e.elements[i].get()), i);
                    }
                    return agg;
                } else if constexpr (std::is_same_v<T, HirFormatExpr>) {
                    return emit_format_expr(e);
                } else if constexpr (std::is_same_v<T, HirClosure>) {
                    llvm::Function* lfn = fn_map_.at(e.lifted_fn_name);
                    llvm::Value* env_ptr =
                        llvm::ConstantPointerNull::get(ptr_ty_);
                    if (!e.capture_locals.empty()) {
                        std::vector<llvm::Type*> env_tys;
                        env_tys.reserve(e.capture_types.size());
                        for (TypeId ct : e.capture_types)
                            env_tys.push_back(lower_type(ct));
                        auto* env_struct_ty =
                            llvm::StructType::get(ctx_, env_tys);
                        env_ptr = create_entry_alloca(env_struct_ty, "clo_env");
                        for (std::size_t i = 0; i < e.capture_locals.size();
                             ++i) {
                            const LocalId lid = e.capture_locals[i];
                            llvm::Value* cv = builder_.CreateLoad(
                                local_types_[lid], local_slots_[lid]);
                            llvm::Value* gep = builder_.CreateStructGEP(
                                env_struct_ty, env_ptr,
                                static_cast<unsigned>(i));
                            builder_.CreateStore(cv, gep);
                        }
                    }
                    llvm::Value* agg =
                        llvm::Constant::getNullValue(closure_ty_);
                    agg = builder_.CreateInsertValue(agg, lfn, 0);
                    agg = builder_.CreateInsertValue(agg, env_ptr, 1);
                    return agg;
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
                    auto* ity = llvm::cast<llvm::IntegerType>(lower_type(c.type));
                    const std::string dec = v.to_string();
                    const bool neg = !dec.empty() && dec[0] == '-';
                    llvm::APInt ap(ity->getBitWidth(),
                                   neg ? dec.substr(1) : dec, 10);
                    if (neg) ap.negate();
                    return llvm::ConstantInt::get(ity, ap);
                } else if constexpr (std::is_same_v<T, double>) {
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
            llvm::Value* task = emit_expr(u.operand.get());
            return emit_task_wait(task, res_ty);
        }
        if (u.op == ast::UnaryOp::ChanRecv) {
            llvm::Value* ch = emit_expr(u.operand.get());
            auto* ok_slot = create_entry_alloca(i32_ty_, "recv.ok");
            llvm::Value* word = builder_.CreateCall(
                rt_fn("slang_rt_chan_recv", i64_ty_, {ptr_ty_, ptr_ty_}),
                {ch, ok_slot});
            return decode_word(word, res_ty);
        }

        llvm::Value* val = emit_expr(u.operand.get());
        if (u.op == ast::UnaryOp::Pos || u.op == ast::UnaryOp::Move)
            return val;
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

        llvm::Value* lhs = emit_expr(b.lhs.get());
        llvm::Value* rhs = emit_expr(b.rhs.get());
        llvm::Value* res = emit_binary_values(b.op, b.lhs->type, lhs, rhs);
        // Drop anonymous temporary bigint operands (e.g. literals or nested subexpressions).
        if (is_bigint_type(b.lhs->type) &&
            !std::holds_alternative<HirLocalRef>(b.lhs->kind)) {
            builder_.CreateCall(
                rt_fn("slang_rt_bigint_drop", void_ty_, {ptr_ty_}), {lhs});
        }
        if (is_bigint_type(b.rhs->type) &&
            !std::holds_alternative<HirLocalRef>(b.rhs->kind)) {
            builder_.CreateCall(
                rt_fn("slang_rt_bigint_drop", void_ty_, {ptr_ty_}), {rhs});
        }
        if (is_bigrat_type(b.lhs->type) &&
            !std::holds_alternative<HirLocalRef>(b.lhs->kind)) {
            builder_.CreateCall(
                rt_fn("slang_rt_bigrat_drop", void_ty_, {ptr_ty_}), {lhs});
        }
        if (is_bigrat_type(b.rhs->type) &&
            !std::holds_alternative<HirLocalRef>(b.rhs->kind)) {
            builder_.CreateCall(
                rt_fn("slang_rt_bigrat_drop", void_ty_, {ptr_ty_}), {rhs});
        }
        if (is_bigfloat_type(b.lhs->type) &&
            !std::holds_alternative<HirLocalRef>(b.lhs->kind)) {
            builder_.CreateCall(
                rt_fn("slang_rt_bigfloat_drop", void_ty_, {ptr_ty_}), {lhs});
        }
        if (is_bigfloat_type(b.rhs->type) &&
            !std::holds_alternative<HirLocalRef>(b.rhs->kind)) {
            builder_.CreateCall(
                rt_fn("slang_rt_bigfloat_drop", void_ty_, {ptr_ty_}), {rhs});
        }
        return res;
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
            }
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
            case ast::BinaryOp::Ne: return builder_.CreateFCmpONE(lhs, rhs);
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
        case ast::BinaryOp::Div:
            return is_u ? builder_.CreateUDiv(lhs, rhs)
                        : builder_.CreateSDiv(lhs, rhs);
        case ast::BinaryOp::Mod:
            return is_u ? builder_.CreateURem(lhs, rhs)
                        : builder_.CreateSRem(lhs, rhs);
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
        case ast::BinaryOp::Shl: return builder_.CreateShl(lhs, rhs);
        case ast::BinaryOp::Shr:
            return is_u ? builder_.CreateLShr(lhs, rhs)
                        : builder_.CreateAShr(lhs, rhs);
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

    llvm::Value* emit_cast(const HirCast& c, TypeId dst_ty)
    {
        llvm::Value* src = emit_expr(c.operand.get());
        const TypeId src_ty = c.operand->type;
        if (src_ty == dst_ty)
            return src;

        if (is_bigint_type(dst_ty)) {
            return builder_.CreateCall(
                rt_fn("slang_rt_bigint_from_i64", ptr_ty_, {i64_ty_}),
                {coerce_to_i64(src, src_ty)});
        }
        if (is_bigint_type(src_ty)) {
            llvm::Value* i64_v = builder_.CreateCall(
                rt_fn("slang_rt_bigint_to_i64", i64_ty_, {ptr_ty_}), {src});
            return coerce_from_i64(i64_v, dst_ty);
        }

        llvm::Type* ldst = lower_type(dst_ty);
        llvm::Type* lsrc = src->getType();
        if (lsrc->isIntegerTy() && ldst->isIntegerTy()) {
            const unsigned sb = lsrc->getIntegerBitWidth();
            const unsigned db = ldst->getIntegerBitWidth();
            if (db == sb) return src;
            if (db < sb) return builder_.CreateTrunc(src, ldst);
            return is_unsigned_type(src_ty) ? builder_.CreateZExt(src, ldst)
                                            : builder_.CreateSExt(src, ldst);
        }
        if (lsrc->isIntegerTy() && ldst->isFloatingPointTy()) {
            return is_unsigned_type(src_ty) ? builder_.CreateUIToFP(src, ldst)
                                            : builder_.CreateSIToFP(src, ldst);
        }
        if (lsrc->isFloatingPointTy() && ldst->isIntegerTy()) {
            return is_unsigned_type(dst_ty) ? builder_.CreateFPToUI(src, ldst)
                                            : builder_.CreateFPToSI(src, ldst);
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

    llvm::Value* emit_format_expr(const HirFormatExpr& f)
    {
        llvm::Value* buf =
            builder_.CreateCall(rt_fn("slang_rt_fmt_begin", ptr_ty_, {}), {});

        for (const auto& part : f.parts) {
            if (!part.is_expr) {
                emit_append_cstr(buf, part.text);
                continue;
            }
            llvm::Value* val = emit_expr(part.expr.get());
            emit_value_to_fmt_buf(buf, val, part.expr->type, part.spec_raw,
                                  false);
        }

        llvm::Value* active_reg =
            builder_.CreateLoad(ptr_ty_, active_region_slot_, "fmt_reg");
        return builder_.CreateCall(
            rt_fn("slang_rt_fmt_finish_in_region", str_ty_,
                  {ptr_ty_, ptr_ty_}),
            {buf, active_reg});
    }

    llvm::Value* emit_call(const HirCall& call, TypeId res_ty)
    {
        if (call.callee_name == "__slang_fmt_write_str" &&
            call.args.size() == 2) {
            llvm::Value* buf = emit_expr(call.args[0].get());
            if (const auto* fexpr =
                    std::get_if<HirFormatExpr>(&call.args[1]->kind)) {
                for (const auto& part : fexpr->parts) {
                    if (!part.is_expr) {
                        emit_append_cstr(buf, part.text);
                    } else {
                        llvm::Value* pv = emit_expr(part.expr.get());
                        emit_value_to_fmt_buf(buf, pv, part.expr->type,
                                              part.spec_raw, false);
                    }
                }
                return nullptr;
            }
            llvm::Value* s = emit_expr(call.args[1].get());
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
                            llvm::Value* pv = emit_expr(part.expr.get());
                            emit_value_to_fmt_buf(buf, pv, part.expr->type,
                                                  part.spec_raw, false);
                        }
                    }
                } else {
                    llvm::Value* v = emit_expr(arg.get());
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

        // Runtime Region / Task helpers
        if (call.callee_name == "slang_rt_region_new") {
            return builder_.CreateCall(
                rt_fn("slang_rt_region_new", ptr_ty_, {}), {});
        }
        if (call.callee_name == "slang_rt_region_with_capacity" &&
            !call.args.empty()) {
            return builder_.CreateCall(
                rt_fn("slang_rt_region_with_capacity", ptr_ty_, {i64_ty_}),
                {coerce_to_i64(emit_expr(call.args[0].get()),
                               call.args[0]->type)});
        }
        if (call.callee_name == "slang_rt_chan_new") {
            llvm::Value* cap =
                call.args.empty()
                    ? llvm::ConstantInt::get(i64_ty_, 0)
                    : coerce_to_i64(emit_expr(call.args[0].get()),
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
            return emit_task_wait(emit_expr(call.args[0].get()), res_ty);
        }
        if (call.callee_name == "slang_rt_task_is_done" && !call.args.empty()) {
            llvm::Value* r = builder_.CreateCall(
                rt_fn("slang_rt_task_is_done", i32_ty_, {ptr_ty_}),
                {emit_expr(call.args[0].get())});
            return builder_.CreateICmpNE(r, llvm::ConstantInt::get(i32_ty_, 0));
        }
        if ((call.callee_name == "slang_rt_task_cancel" ||
             call.callee_name == "slang_rt_task_detach") &&
            !call.args.empty()) {
            builder_.CreateCall(
                rt_fn(call.callee_name, void_ty_, {ptr_ty_}),
                {emit_expr(call.args[0].get())});
            return nullptr;
        }
        if (call.callee_name == "__slang_slice_len" && call.args.size() == 1) {
            const auto& tk = hir_.types.get(call.args[0]->type).kind;
            if (const auto* ar = std::get_if<ArrayType>(&tk))
                return llvm::ConstantInt::get(i64_ty_, ar->length);
            llvm::Value* sv = emit_expr(call.args[0].get());
            return builder_.CreateExtractValue(sv, 1);
        }
        if (call.callee_name == "__slang_str_as_bytes" &&
            call.args.size() == 1) {
            return emit_expr(call.args[0].get());
        }
        if (call.callee_name == "__slang_size_of" && call.args.size() == 1) {
            llvm::Type* ty = lower_type(call.args[0]->type);
            const std::uint64_t sz =
                ty->isVoidTy() ? 0 : mod_.getDataLayout().getTypeAllocSize(ty);
            return llvm::ConstantInt::get(i64_ty_, sz);
        }
        if (call.callee_name == "__slang_ptr_offset" &&
            call.args.size() == 2) {
            llvm::Value* base = emit_expr(call.args[0].get());
            llvm::Value* off =
                coerce_to_i64(emit_expr(call.args[1].get()), call.args[1]->type);
            return builder_.CreateGEP(i8_ty_, base, off);
        }
        if (call.callee_name == "__slang_ptr_read" && call.args.size() == 1) {
            llvm::Value* p = emit_expr(call.args[0].get());
            return builder_.CreateLoad(lower_type(res_ty), p);
        }
        if (call.callee_name == "__slang_ptr_write" && call.args.size() == 2) {
            llvm::Value* p = emit_expr(call.args[0].get());
            llvm::Value* v = emit_expr(call.args[1].get());
            builder_.CreateStore(v, p);
            return nullptr;
        }
        if (call.callee_name == "__slang_slice_from_raw" &&
            call.args.size() == 2) {
            llvm::Value* p = emit_expr(call.args[0].get());
            llvm::Value* len =
                coerce_to_i64(emit_expr(call.args[1].get()), call.args[1]->type);
            llvm::Value* agg = llvm::UndefValue::get(str_ty_);
            agg = builder_.CreateInsertValue(agg, p, 0);
            agg = builder_.CreateInsertValue(agg, len, 1);
            return agg;
        }
        if (call.callee_name == "__slang_slice_ptr" && call.args.size() == 1) {
            llvm::Value* s = emit_expr(call.args[0].get());
            return builder_.CreateExtractValue(s, 0);
        }
        if (call.callee_name == "slang_rt_bigrat_from_i64" &&
            call.args.size() == 2) {
            return builder_.CreateCall(
                rt_fn("slang_rt_bigrat_from_i64", ptr_ty_, {i64_ty_, i64_ty_}),
                {coerce_to_i64(emit_expr(call.args[0].get()),
                               call.args[0]->type),
                 coerce_to_i64(emit_expr(call.args[1].get()),
                               call.args[1]->type)});
        }
        if (call.callee_name == "slang_rt_bigfloat_from_i64" &&
            call.args.size() == 2) {
            return builder_.CreateCall(
                rt_fn("slang_rt_bigfloat_from_i64", ptr_ty_, {i64_ty_, i64_ty_}),
                {coerce_to_i64(emit_expr(call.args[0].get()),
                               call.args[0]->type),
                 coerce_to_i64(emit_expr(call.args[1].get()),
                               call.args[1]->type)});
        }
        if (call.callee_name == "slang_rt_bigfloat_from_f64" &&
            call.args.size() == 2) {
            return builder_.CreateCall(
                rt_fn("slang_rt_bigfloat_from_f64", ptr_ty_, {f64_ty_, i64_ty_}),
                {emit_expr(call.args[0].get()),
                 coerce_to_i64(emit_expr(call.args[1].get()),
                               call.args[1]->type)});
        }
        if (call.callee_name == "slang_rt_bigfloat_from_bigint" &&
            call.args.size() == 2) {
            return builder_.CreateCall(
                rt_fn("slang_rt_bigfloat_from_bigint", ptr_ty_,
                      {ptr_ty_, i64_ty_}),
                {emit_expr(call.args[0].get()),
                 coerce_to_i64(emit_expr(call.args[1].get()),
                               call.args[1]->type)});
        }
        if (call.callee_name == "slang_rt_bigfloat_sqrt" &&
            call.args.size() == 1) {
            llvm::Value* arg = emit_expr(call.args[0].get());
            llvm::Value* res = builder_.CreateCall(
                rt_fn("slang_rt_bigfloat_sqrt", ptr_ty_, {ptr_ty_}), {arg});
            if (!std::holds_alternative<HirLocalRef>(call.args[0]->kind)) {
                builder_.CreateCall(
                    rt_fn("slang_rt_bigfloat_drop", void_ty_, {ptr_ty_}),
                    {arg});
            }
            return res;
        }

        // `cor foo(args...)`: synthesize a thunk unpacking heap-allocated env and spawn onto M:N scheduler.
        if (call.is_coro_spawn && fn_map_.contains(call.callee_name)) {
            return emit_coro_spawn(call);
        }

        std::vector<llvm::Value*> args;
        for (const auto& a : call.args)
            args.push_back(emit_expr(a.get()));

        if (!call.callee_name.empty() && fn_meta_.contains(call.callee_name)) {
            const auto* meta = fn_meta_.at(call.callee_name);
            if (!meta->intrinsic_name.empty())
                return emit_intrinsic_call(meta->intrinsic_name, args, res_ty);
        }

        if (!call.callee_name.empty() && fn_map_.contains(call.callee_name)) {
            llvm::Function* callee = fn_map_.at(call.callee_name);
            const auto* meta = fn_meta_.at(call.callee_name);
            if (meta->allocates && meta->name != "main" && !meta->is_extern) {
                llvm::Value* reg =
                    call.region_override != nullptr
                        ? emit_expr(call.region_override.get())
                        : builder_.CreateLoad(ptr_ty_, active_region_slot_);
                args.push_back(reg);
            }
            return builder_.CreateCall(callee, args);
        }

        if (call.callee_expr != nullptr) {
            llvm::Value* clo = emit_expr(call.callee_expr.get());
            llvm::Value* fn_ptr = builder_.CreateExtractValue(clo, 0);
            llvm::Value* env_ptr = builder_.CreateExtractValue(clo, 1);
            std::vector<llvm::Type*> ptys{ptr_ty_};
            for (llvm::Value* a : args)
                ptys.push_back(a->getType());
            auto* ft = llvm::FunctionType::get(lower_type(res_ty), ptys, false);
            std::vector<llvm::Value*> full_args{env_ptr};
            full_args.insert(full_args.end(), args.begin(), args.end());
            return builder_.CreateCall(ft, fn_ptr, full_args);
        }

        return nullptr;
    }

    llvm::Value* emit_coro_spawn(const HirCall& call)
    {
        llvm::Function* target = fn_map_.at(call.callee_name);
        const auto* meta = fn_meta_.at(call.callee_name);

        std::vector<llvm::Value*> arg_vals;
        std::vector<llvm::Type*> env_fields;
        for (const auto& a : call.args) {
            llvm::Value* v = emit_expr(a.get());
            arg_vals.push_back(v);
            env_fields.push_back(v->getType());
        }
        if (meta->allocates && meta->name != "main") {
            llvm::Value* reg =
                call.region_override != nullptr
                    ? emit_expr(call.region_override.get())
                    : builder_.CreateLoad(ptr_ty_, active_region_slot_);
            arg_vals.push_back(reg);
            env_fields.push_back(ptr_ty_);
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
        llvm::Value* ret_v = builder_.CreateCall(target, call_args);
        // encode_word() places its slots in the current function's entry block.
        llvm::Function* const saved_fn = cur_llvm_fn_;
        cur_llvm_fn_ = thunk;
        builder_.CreateRet(encode_word(ret_v));
        cur_llvm_fn_ = saved_fn;
        builder_.restoreIP(saved_ip);

        llvm::Value* task = builder_.CreateCall(
            rt_fn("slang_rt_task_spawn", ptr_ty_, {ptr_ty_, ptr_ty_}),
            {thunk, env_ptr});
        if (env_ty != nullptr) {
            builder_.CreateCall(rt_fn("slang_rt_task_set_env_dtor", void_ty_,
                                      {ptr_ty_, ptr_ty_}),
                                {task,
                                 rt_fn("free", void_ty_, {ptr_ty_}).getCallee()});
        }
        if (llvm::Function* dtor = word_dtor(meta->ret_type)) {
            builder_.CreateCall(rt_fn("slang_rt_task_set_result_dtor", void_ty_,
                                      {ptr_ty_, ptr_ty_}),
                                {task, dtor});
        }
        return task;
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
        });

        for (std::size_t i = 0; i < hi.branches.size(); ++i) {
            llvm::Value* cond = emit_expr(hi.branches[i].condition.get());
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
            ctx_, {i64_ty_, ptr_ty_, i64_ty_, i64_ty_});
        llvm::Value* name_ptr = make_global_cstr(tname);
        auto* init = llvm::ConstantStruct::get(
            desc_ty,
            {llvm::ConstantInt::get(i64_ty_, tid),
             llvm::cast<llvm::Constant>(name_ptr),
             llvm::ConstantInt::get(i64_ty_, sz),
             llvm::ConstantInt::get(i64_ty_, align)});
        auto* gv = new llvm::GlobalVariable(
            mod_, desc_ty, true, llvm::GlobalValue::InternalLinkage, init,
            std::format("__slang_td_{:016x}", tid));
        type_desc_cache_[tname] = gv;
        return gv;
    }

    llvm::Value* emit_box_any(const HirBoxAny& box)
    {
        llvm::Value* val = emit_expr(box.value.get());
        llvm::Value* desc = get_type_desc(box.source_type);
        const auto& dl = mod_.getDataLayout();
        const std::uint64_t sz = dl.getTypeAllocSize(val->getType());
        llvm::Value* data_ptr = nullptr;
        if (sz <= 8) {
            llvm::AllocaInst* tmp = create_entry_alloca(i64_ty_, "any.box");
            builder_.CreateStore(llvm::ConstantInt::get(i64_ty_, 0), tmp);
            builder_.CreateStore(val, tmp);
            llvm::Value* bits = builder_.CreateLoad(i64_ty_, tmp);
            data_ptr = builder_.CreateIntToPtr(bits, ptr_ty_);
        } else {
            llvm::Value* reg =
                builder_.CreateLoad(ptr_ty_, active_region_slot_);
            llvm::Value* has_reg = builder_.CreateICmpNE(
                reg, llvm::ConstantPointerNull::get(ptr_ty_));
            auto* reg_bb =
                llvm::BasicBlock::Create(ctx_, "any.reg", cur_llvm_fn_);
            auto* stk_bb =
                llvm::BasicBlock::Create(ctx_, "any.stk", cur_llvm_fn_);
            auto* done_bb =
                llvm::BasicBlock::Create(ctx_, "any.done", cur_llvm_fn_);
            llvm::AllocaInst* ptr_slot =
                create_entry_alloca(ptr_ty_, "any.ptr");
            llvm::AllocaInst* stk_slot =
                create_entry_alloca(val->getType(), "any.stk");
            builder_.CreateCondBr(has_reg, reg_bb, stk_bb);
            builder_.SetInsertPoint(reg_bb);
            const std::uint64_t align =
                dl.getABITypeAlign(val->getType()).value();
            llvm::Value* rptr = builder_.CreateCall(
                rt_fn("slang_rt_region_alloc", ptr_ty_,
                      {ptr_ty_, i64_ty_, i64_ty_}),
                {reg, llvm::ConstantInt::get(i64_ty_, sz),
                 llvm::ConstantInt::get(i64_ty_, align)});
            builder_.CreateStore(rptr, ptr_slot);
            builder_.CreateBr(done_bb);
            builder_.SetInsertPoint(stk_bb);
            builder_.CreateStore(stk_slot, ptr_slot);
            builder_.CreateBr(done_bb);
            builder_.SetInsertPoint(done_bb);
            data_ptr = builder_.CreateLoad(ptr_ty_, ptr_slot);
            builder_.CreateStore(val, data_ptr);
        }
        llvm::Value* agg = llvm::UndefValue::get(any_ty_);
        agg = builder_.CreateInsertValue(agg, desc, 0);
        agg = builder_.CreateInsertValue(agg, data_ptr, 1);
        return agg;
    }

    llvm::Value* emit_union_wrap(const HirUnionWrap& uw, TypeId union_ty)
    {
        llvm::Type* u_ll = lower_type(union_ty);
        llvm::AllocaInst* slot = create_entry_alloca(u_ll, "union.wrap");
        llvm::Value* tag_ptr = builder_.CreateStructGEP(u_ll, slot, 0);
        builder_.CreateStore(llvm::ConstantInt::get(i32_ty_, uw.member_index),
                             tag_ptr);
        llvm::Value* pay_ptr = builder_.CreateStructGEP(u_ll, slot, 1);
        llvm::Value* val = emit_expr(uw.value.get());
        builder_.CreateStore(val, pay_ptr);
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
        });

        builder_.CreateBr(loop_bb);
        builder_.SetInsertPoint(loop_bb);

        const HirSelectArm* default_arm = nullptr;
        for (const auto& arm : hs.arms) {
            if (arm.kind == HirSelectArmKind::Default) {
                default_arm = &arm;
                continue;
            }
            auto* arm_bb =
                llvm::BasicBlock::Create(ctx_, "sel.arm", cur_llvm_fn_);
            auto* next_bb =
                llvm::BasicBlock::Create(ctx_, "sel.next", cur_llvm_fn_);

            llvm::Value* ch = emit_expr(arm.chan.get());
            llvm::Value* ready = nullptr;
            llvm::Value* send_word = nullptr;
            if (arm.kind == HirSelectArmKind::Recv) {
                ready = builder_.CreateCall(
                    rt_fn("slang_rt_chan_try_recv", i32_ty_,
                          {ptr_ty_, ptr_ty_, ptr_ty_}),
                    {ch, val_slot, ok_slot});
            } else {
                send_word = encode_word(emit_expr(arm.send_val.get()));
                ready = builder_.CreateCall(
                    rt_fn("slang_rt_chan_try_send", i32_ty_,
                          {ptr_ty_, i64_ty_}),
                    {ch, send_word});
            }
            llvm::Value* cond = builder_.CreateICmpNE(
                ready, llvm::ConstantInt::get(i32_ty_, 0));
            llvm::Function* unsent_dtor =
                send_word != nullptr ? word_dtor(arm.elem_type) : nullptr;
            if (unsent_dtor != nullptr) {
                // A send that was not accepted still owns its box.
                auto* unsent_bb =
                    llvm::BasicBlock::Create(ctx_, "sel.unsent", cur_llvm_fn_);
                builder_.CreateCondBr(cond, arm_bb, unsent_bb);
                builder_.SetInsertPoint(unsent_bb);
                builder_.CreateCall(unsent_dtor, {send_word});
                builder_.CreateBr(next_bb);
            } else {
                builder_.CreateCondBr(cond, arm_bb, next_bb);
            }

            builder_.SetInsertPoint(arm_bb);
            if (arm.kind == HirSelectArmKind::Recv) {
                if (arm.recv_local != kInvalidLocalId) {
                    llvm::Value* raw_v = builder_.CreateLoad(i64_ty_, val_slot);
                    if (llvm::Value* v = decode_word(raw_v, arm.elem_type))
                        builder_.CreateStore(v, local_slots_[arm.recv_local]);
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
            if (builder_.GetInsertBlock()->getTerminator() == nullptr)
                builder_.CreateBr(merge_bb);

            builder_.SetInsertPoint(next_bb);
        }

        if (default_arm != nullptr) {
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

    llvm::Value* emit_match(const HirMatch& hm, TypeId res_ty)
    {
        llvm::Value* scrut = emit_expr(hm.scrutinee.get());
        llvm::Value* tag_val = nullptr;
        const bool is_enum = std::holds_alternative<EnumType>(
            hir_.types.get(hm.scrutinee->type).kind);
        const bool is_any = std::holds_alternative<AnyType>(
            hir_.types.get(hm.scrutinee->type).kind);
        const bool is_union = std::holds_alternative<UnionType>(
            hir_.types.get(hm.scrutinee->type).kind);

        llvm::Value* any_data_ptr = nullptr;
        llvm::AllocaInst* union_slot = nullptr;
        llvm::AllocaInst* enum_slot = nullptr;
        if (is_enum) {
            enum_slot = spill(scrut, "enum.scrut");
            tag_val = builder_.CreateExtractValue(scrut, 0, "enum.tag");
        } else if (is_any) {
            llvm::Value* desc_ptr =
                builder_.CreateExtractValue(scrut, 0, "any.desc");
            any_data_ptr = builder_.CreateExtractValue(scrut, 1, "any.data");
            tag_val = builder_.CreateLoad(i64_ty_, desc_ptr, "any.tid");
        } else if (is_union) {
            union_slot = create_entry_alloca(scrut->getType(), "union.scrut");
            builder_.CreateStore(scrut, union_slot);
            tag_val = builder_.CreateExtractValue(scrut, 0, "union.tag");
        } else {
            tag_val = coerce_to_i64(scrut, hm.scrutinee->type);
        }

        llvm::Type* rty = lower_type(res_ty);
        llvm::AllocaInst* result_slot =
            !rty->isVoidTy() ? create_entry_alloca(rty, "match.res") : nullptr;
        auto* merge_bb =
            llvm::BasicBlock::Create(ctx_, "match.end", cur_llvm_fn_);
        auto* default_bb =
            llvm::BasicBlock::Create(ctx_, "match.def", cur_llvm_fn_);

        auto* sw = builder_.CreateSwitch(tag_val, default_bb,
                                         static_cast<unsigned>(hm.arms.size()));

        control_stack_.push_back(ControlTarget{
            .label = hm.label,
            .is_loop = false,
            .break_bb = nullptr,
            .continue_bb = nullptr,
            .yield_bb = merge_bb,
            .result_slot = result_slot,
            .result_ty = rty,
        });

        bool default_used = false;
        for (const auto& arm : hm.arms) {
            llvm::BasicBlock* arm_bb = nullptr;
            if (arm.is_wildcard ||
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
            // Bind destructured enum/Any/Union payload locals or wildcard binding.
            for (std::uint32_t i = 0; i < arm.bound_locals.size(); ++i) {
                const LocalId lid = arm.bound_locals[i];
                if (is_enum && arm.tag_value.has_value()) {
                    const auto eid =
                        std::get<EnumType>(
                            hir_.types.get(hm.scrutinee->type).kind)
                            .enum_id;
                    if (llvm::Value* pv = load_enum_payload(
                            enum_slot, eid,
                            static_cast<std::uint32_t>(*arm.tag_value),
                            arm.bound_payload_indices[i]))
                        builder_.CreateStore(pv, local_slots_[lid]);
                } else if (is_any && arm.is_type_match) {
                    llvm::Type* lty =
                        lower_type(cur_hir_fn_->locals[lid].type);
                    const std::uint64_t lsz =
                        mod_.getDataLayout().getTypeAllocSize(lty);
                    if (lsz <= 8) {
                        llvm::Value* bits =
                            builder_.CreatePtrToInt(any_data_ptr, i64_ty_);
                        llvm::AllocaInst* tmp =
                            create_entry_alloca(i64_ty_, "any.unbox");
                        builder_.CreateStore(bits, tmp);
                        builder_.CreateStore(builder_.CreateLoad(lty, tmp),
                                             local_slots_[lid]);
                    } else {
                        builder_.CreateStore(
                            builder_.CreateLoad(lty, any_data_ptr),
                            local_slots_[lid]);
                    }
                } else if (is_union && arm.is_type_match) {
                    llvm::Type* lty =
                        lower_type(cur_hir_fn_->locals[lid].type);
                    llvm::Value* pay_ptr = builder_.CreateStructGEP(
                        scrut->getType(), union_slot, 1, "union.pay");
                    builder_.CreateStore(builder_.CreateLoad(lty, pay_ptr),
                                         local_slots_[lid]);
                } else {
                    builder_.CreateStore(scrut, local_slots_[lid]);
                }
            }
            if (arm.body != nullptr)
                emit_block(*arm.body);
            if (builder_.GetInsertBlock()->getTerminator() == nullptr)
                builder_.CreateBr(merge_bb);
        }

        if (!default_used) {
            builder_.SetInsertPoint(default_bb);
            builder_.CreateBr(merge_bb);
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
        llvm::Value* prev_reg =
            builder_.CreateLoad(ptr_ty_, active_region_slot_);
        llvm::Value* reg = nullptr;
        if (re.capacity != nullptr) {
            reg = builder_.CreateCall(
                rt_fn("slang_rt_region_with_capacity", ptr_ty_, {i64_ty_}),
                {coerce_to_i64(emit_expr(re.capacity.get()), re.capacity->type)});
        } else {
            reg = builder_.CreateCall(
                rt_fn("slang_rt_region_new", ptr_ty_, {}), {});
        }
        builder_.CreateStore(reg, active_region_slot_);
        if (re.region_local.has_value())
            builder_.CreateStore(reg, local_slots_[*re.region_local]);

        llvm::Value* res = emit_block_expr(re.label, re.body.get(), res_ty);

        // Deterministically drop the region after the merge block (covers both
        // fallthrough and `yield` exits).
        builder_.CreateCall(
            rt_fn("slang_rt_region_drop", void_ty_, {ptr_ty_}), {reg});
        builder_.CreateStore(prev_reg, active_region_slot_);
        return res;
    }

    llvm::LLVMContext& ctx_;
    llvm::Module& mod_;
    const HirModule& hir_;
    const EmitOptions& opts_;
    llvm::IRBuilder<> builder_;
    std::unique_ptr<llvm::DIBuilder> dib_;
    llvm::DIFile* di_file_ = nullptr;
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
    std::unordered_map<std::string, llvm::Function*> fn_map_;
    std::unordered_map<std::string, const HirFunction*> fn_meta_;

    const HirFunction* cur_hir_fn_ = nullptr;
    llvm::Function* cur_llvm_fn_ = nullptr;
    std::vector<llvm::AllocaInst*> local_slots_;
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
