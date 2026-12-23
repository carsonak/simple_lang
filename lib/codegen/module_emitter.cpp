/// @file
/// @brief Functions, the entry point, and debug information.

#include "param_attributes.hpp"
#include "cleanup.hpp"
#include "task_emitter.hpp"
#include "formatting.hpp"
#include "ir_emitter_impl.hpp"
#include "runtime_attributes.hpp"
#include "slang/codegen/target_cpu.hpp"
#include "slang/support/target_features.hpp"

#include <llvm/BinaryFormat/Dwarf.h>
#include <llvm/IR/Attributes.h>
#include <llvm/IR/BasicBlock.h>
#include <llvm/IR/Constants.h>
#include <llvm/IR/DebugInfoMetadata.h>
#include <llvm/IR/DerivedTypes.h>
#include <llvm/IR/Function.h>
#include <llvm/IR/Instructions.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <variant>
#include <vector>
#include "slang/hir/module.hpp"
#include "slang/hir/walk.hpp"

namespace slang::codegen {

using namespace slang::hir;

namespace {

bool stmt_uses_coro(const HirStmt* stmt);

/// @brief Returns true if @p blk contains a direct coroutine operation.
bool block_uses_coro(const HirBlock* blk)
{
    if (blk == nullptr)
        return false;
    return std::ranges::any_of(blk->stmts, [](const auto& st) {
        return stmt_uses_coro(st.get());
    });
}

/// @brief Returns true if @p expr contains a direct coroutine operation (`cor`, `wait`, `select`).
bool expr_uses_coro(const HirExpr* expr)
{
    if (expr == nullptr)
        return false;
    return std::visit(
        [](const auto& k) -> bool {
            using T = std::decay_t<decltype(k)>;
            if constexpr (std::is_same_v<T, HirCall>) {
                if (k.is_coro_spawn ||
                    k.callee_name == "slang_rt_task_wait" ||
                    k.callee_name == "slang_rt_task_take" ||
                    k.callee_name == "slang_rt_task_cancel" ||
                    k.callee_name == "slang_rt_task_done_within" ||
                    k.callee_name == "slang_rt_coro_yield")
                    return true;
                if (expr_uses_coro(k.callee_expr.get()) ||
                    expr_uses_coro(k.region_override.get()))
                    return true;
                return std::ranges::any_of(k.args, [](const auto& a) {
                    return expr_uses_coro(a.get());
                });
            } else if constexpr (std::is_same_v<T, HirSelect>) {
                return true;
            } else if constexpr (std::is_same_v<T, HirUnary>) {
                return k.op == ast::UnaryOp::Wait ||
                       expr_uses_coro(k.operand.get());
            } else if constexpr (std::is_same_v<T, HirBinary>) {
                return expr_uses_coro(k.lhs.get()) ||
                       expr_uses_coro(k.rhs.get());
            } else if constexpr (std::is_same_v<T, HirCast>) {
                return expr_uses_coro(k.operand.get());
            } else if constexpr (std::is_same_v<T, HirField>) {
                return expr_uses_coro(k.target.get());
            } else if constexpr (std::is_same_v<T, HirIndex>) {
                return expr_uses_coro(k.target.get()) ||
                       expr_uses_coro(k.index.get());
            } else if constexpr (std::is_same_v<T, HirSlice>) {
                return expr_uses_coro(k.target.get()) ||
                       expr_uses_coro(k.start.get()) ||
                       expr_uses_coro(k.end.get());
            } else if constexpr (std::is_same_v<T, HirDeref>) {
                return expr_uses_coro(k.target.get());
            } else if constexpr (std::is_same_v<T, HirAddrOf>) {
                return expr_uses_coro(k.target.get());
            } else if constexpr (std::is_same_v<T, HirTry>) {
                return expr_uses_coro(k.target.get());
            } else if constexpr (std::is_same_v<T, HirStructLit>) {
                return std::ranges::any_of(k.fields, [](const auto& f) {
                    return expr_uses_coro(f.get());
                });
            } else if constexpr (std::is_same_v<T, HirArrayLit>) {
                return std::ranges::any_of(k.elements, [](const auto& el) {
                    return expr_uses_coro(el.get());
                });
            } else if constexpr (std::is_same_v<T, HirTupleLit>) {
                return std::ranges::any_of(k.elements, [](const auto& el) {
                    return expr_uses_coro(el.get());
                });
            } else if constexpr (std::is_same_v<T, HirEnumLit>) {
                return std::ranges::any_of(k.payload, [](const auto& el) {
                    return expr_uses_coro(el.get());
                });
            } else if constexpr (std::is_same_v<T, HirIf>) {
                for (const auto& br : k.branches) {
                    if (expr_uses_coro(br.condition.get()) ||
                        block_uses_coro(br.body.get()))
                        return true;
                }
                return block_uses_coro(k.else_block.get());
            } else if constexpr (std::is_same_v<T, HirMatch>) {
                if (expr_uses_coro(k.scrutinee.get()))
                    return true;
                return std::ranges::any_of(k.arms, [](const auto& arm) {
                    return expr_uses_coro(arm.literal.get()) ||
                           block_uses_coro(arm.body.get());
                });
            } else if constexpr (std::is_same_v<T, HirBlockExpr>) {
                return block_uses_coro(k.body.get());
            } else if constexpr (std::is_same_v<T, HirRegionExpr>) {
                return expr_uses_coro(k.cap.get()) ||
                       expr_uses_coro(k.from.get()) ||
                       block_uses_coro(k.body.get());
            } else {
                return false;
            }
        },
        expr->kind);
}

/// @brief Returns true if @p stmt contains a direct coroutine operation.
bool stmt_uses_coro(const HirStmt* stmt)
{
    if (stmt == nullptr)
        return false;
    return std::visit(
        [](const auto& s) -> bool {
            using T = std::decay_t<decltype(s)>;
            if constexpr (std::is_same_v<T, HirLocalInit>) {
                return expr_uses_coro(s.init.get());
            } else if constexpr (std::is_same_v<T, HirAssign>) {
                return expr_uses_coro(s.target.get()) ||
                       expr_uses_coro(s.value.get());
            } else if constexpr (std::is_same_v<T, HirExprStmt>) {
                return expr_uses_coro(s.expr.get());
            } else if constexpr (std::is_same_v<T, HirReturn>) {
                return expr_uses_coro(s.value.get());
            } else if constexpr (std::is_same_v<T, HirYield>) {
                return expr_uses_coro(s.value.get());
            } else if constexpr (std::is_same_v<T, HirChanSend>) {
                return expr_uses_coro(s.channel.get()) ||
                       expr_uses_coro(s.value.get());
            } else if constexpr (std::is_same_v<T, HirFor>) {
                return expr_uses_coro(s.iterable.get()) ||
                       expr_uses_coro(s.range_end.get()) ||
                       expr_uses_coro(s.range_step.get()) ||
                       expr_uses_coro(s.condition.get()) ||
                       stmt_uses_coro(s.init.get()) ||
                       stmt_uses_coro(s.post.get()) ||
                       block_uses_coro(s.body.get()) ||
                       block_uses_coro(s.then_block.get()) ||
                       block_uses_coro(s.finally_block.get());
            } else if constexpr (std::is_same_v<T, HirBlock>) {
                return block_uses_coro(&s);
            } else {
                return false;
            }
        },
        stmt->kind);
}

/// @brief Returns true if @p root or any directly reachable function uses coroutines or blocking sync primitives.
bool test_fn_uses_coro(const HirModule& hir, const HirFunction& root)
{
    std::unordered_map<std::string_view, const HirFunction*> by_name;
    by_name.reserve(hir.functions.size());
    for (const auto& fn : hir.functions)
        by_name[fn.name] = &fn;

    std::unordered_set<const HirFunction*> visited;
    std::vector<const HirFunction*> queue{&root};
    visited.insert(&root);
    bool found = false;

    for (std::size_t i = 0; i < queue.size() && !found; ++i) {
        const HirFunction* fn = queue[i];
        if (fn->body == nullptr)
            continue;
        if (block_uses_coro(fn->body.get()))
            return true;
        hir::for_each_expression(fn->body.get(), [&](const HirExpr& expr) {
            if (found)
                return;
            if (const auto* call = std::get_if<HirCall>(&expr.kind)) {
                const auto it = by_name.find(call->callee_name);
                if (it == by_name.end())
                    return;
                found = it->second->is_extern && it->second->is_suspending;
                if (visited.insert(it->second).second)
                    queue.push_back(it->second);
            }
        });
    }
    return found;
}

} // namespace

bool uses_coroutines(const HirModule& hir)
{
    for (const auto& fn : hir.functions) {
        if (fn.body == nullptr)
            continue;
        for (const auto& st : fn.body->stmts) {
            if (stmt_uses_coro(st.get()))
                return true;
        }
    }
    return false;
}

IrEmitter::IrEmitter(llvm::LLVMContext& ctx, llvm::Module& mod,
                     const HirModule& hir, const EmitOptions& opts)
    : EmitterState(ctx, mod, hir, opts)
{
    ptr_ty_ = llvm::PointerType::getUnqual(ctx_);
    i1_ty_ = llvm::Type::getInt1Ty(ctx_);
    i8_ty_ = llvm::Type::getInt8Ty(ctx_);
    i32_ty_ = llvm::Type::getInt32Ty(ctx_);
    i64_ty_ = llvm::Type::getInt64Ty(ctx_);
    f32_ty_ = llvm::Type::getFloatTy(ctx_);
    f64_ty_ = llvm::Type::getDoubleTy(ctx_);
    void_ty_ = llvm::Type::getVoidTy(ctx_);
    // Literal types, not named ones: LLVM makes all literal types of one
    // shape the same type, so when ThinLTO copies a function into another
    // module its parameters keep the types of the calls, and it can be
    // inlined. A named type could be taken for another of the same shape.
    str_ty_ = llvm::StructType::get(ctx_, {ptr_ty_, i64_ty_});
    fat_ptr_ty_ = llvm::StructType::get(ctx_, {ptr_ty_, ptr_ty_, i64_ty_});
    closure_ty_ = llvm::StructType::get(ctx_, {ptr_ty_, ptr_ty_});
    any_ty_ = llvm::StructType::get(ctx_, {ptr_ty_, ptr_ty_});
}

std::expected<void, std::string> IrEmitter::emit()
{
    // `--trace=lines` needs only the line tables; `-g` adds the rest.
    if (opts_.emit_debug_info || opts_.emit_line_tables) {
        mod_.addModuleFlag(llvm::Module::Warning, "Dwarf Version", 5);
        mod_.addModuleFlag(llvm::Module::Warning, "Debug Info Version",
                           llvm::DEBUG_METADATA_VERSION);
        dib_ = std::make_unique<llvm::DIBuilder>(mod_);
        for (const auto* file : opts_.sources)
            di_files_.push_back(create_di_file(file->name()));
        if (di_files_.empty())
            di_files_.push_back(create_di_file(hir_.name));
        di_cu_ = dib_->createCompileUnit(
            llvm::dwarf::DW_LANG_C, di_files_.front(), "slangc", false, "", 0, "",
            opts_.emit_debug_info ? llvm::DICompileUnit::FullDebug
                                  : llvm::DICompileUnit::LineTablesOnly);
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

    program_uses_coro_ = uses_coroutines(hir_);

    // Step 2: Declare the functions. A unit declares only what its code
    // calls, when it first calls it.
    for (const auto& fn : hir_.functions)
        fn_meta_[fn.name] = &fn;
    if (opts_.unit) {
        fn_map_.set_declarer([this](const std::string& name) {
            if (const auto fn = fn_meta_.find(name); fn != fn_meta_.end())
                declare_function(*fn->second);
        });
        coro_fn_map_.set_declarer([this](const std::string& name) {
            if (const auto fn = fn_meta_.find(name); fn != fn_meta_.end())
                declare_function(*fn->second);
        });
    } else {
        for (const auto& fn : hir_.functions)
            declare_function(fn);
    }

    // Step 3: Emit function bodies. A program needs only those that its entry
    // leads to; without an entry, anything of its own may be called from outside.
    llvm::Function* run_entry = nullptr;
    if (opts_.emit_entry_shim || opts_.emit_run_entry)
        run_entry = emit_run_entry();
    emit_function_bodies(run_entry == nullptr);

    // Step 4: Optional C-ABI `int main(int argc, char** argv)` entry shim for AOT binaries.
    if (opts_.emit_entry_shim && run_entry != nullptr) {
        if (const auto user_main = fn_map_.find("main");
            user_main != fn_map_.end()) {
            user_main->second->setName("__slang_main");
            user_main->second->setLinkage(llvm::Function::InternalLinkage);
        }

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
        llvm::Value* have_ended = builder_.CreateCall(
            rt_fn("slang_rt_tasks_finish", i32_ty_, {}), {});

        if (pflags != 0U) {
            builder_.CreateCall(
                rt_fn("slang_rt_profile_flush", void_ty_, {}), {});
        }
        if (opts_.instrument_functions) {
            builder_.CreateCall(
                rt_fn("slang_rt_trace_flush", void_ty_, {}), {});
        }

        llvm::Value* exit_status = builder_.CreateTrunc(status, i32_ty_);
        // Returning destroys what coroutines that did not stop may still use.
        auto* leave_bb = llvm::BasicBlock::Create(ctx_, "leave", entry_fn);
        auto* return_bb = llvm::BasicBlock::Create(ctx_, "return", entry_fn);
        builder_.CreateCondBr(builder_.CreateIsNotNull(have_ended), return_bb, leave_bb);
        builder_.SetInsertPoint(leave_bb);
        builder_.CreateCall(rt_fn("slang_rt_process_exit", void_ty_, {i32_ty_}),
                            {exit_status});
        builder_.CreateUnreachable();
        builder_.SetInsertPoint(return_bb);
        builder_.CreateRet(exit_status);
    }
    if (dib_ != nullptr)
        dib_->finalize();
    if (!internal_error_.empty())
        return std::unexpected(internal_error_);
    return {};
}

void IrEmitter::emit_function_bodies(bool all)
{
    // In a unit, a function that any module may need is made where it is
    // used; the rest belongs to the module whose source holds it.
    const auto on_demand = [](const HirFunction& fn) {
        return fn.is_instance || fn.is_closure_lifted;
    };
    std::vector<const HirFunction*> waiting;
    for (const auto& fn : hir_.functions) {
        if (fn.is_extern || !fn.intrinsic_name.empty() || fn.body == nullptr)
            continue;
        if (opts_.unit && !on_demand(fn) && fn.module != *opts_.unit)
            continue;
        waiting.push_back(&fn);
    }
    // Sort by canonical name so on-demand generic emission order does not
    // depend on monomorphization order across unrelated modules.
    std::ranges::sort(waiting, {}, &HirFunction::name);
    std::vector<const HirFunction*> copies;
    // Each body can be the first to use other functions.
    for (bool found = true; found;) {
        found = false;
        std::vector<const HirFunction*> unused;
        for (const HirFunction* fn : waiting) {
            const bool optional =
                opts_.unit ? on_demand(*fn)
                           : !all || is_std_declaration(fn->name);
            const bool used_plain =
                fn_map_.declared(fn->name) && !fn_map_.at(fn->name)->use_empty();
            const bool used_coro =
                coro_fn_map_.declared(fn->name) &&
                !coro_fn_map_.at(fn->name)->use_empty();
            if (optional && !used_plain && !used_coro) {
                unused.push_back(fn);
                continue;
            }
            if (opts_.unit && on_demand(*fn)) {
                fn_map_.at(fn->name)->setLinkage(
                    llvm::Function::LinkOnceODRLinkage);
                if (has_coro_copy(*fn)) {
                    coro_fn_map_.at(fn->name)->setLinkage(
                        llvm::Function::LinkOnceODRLinkage);
                }
            } else if (has_coro_copy(*fn) && !fn->is_pub && !fn->is_test &&
                       fn->name != "main" && !on_demand(*fn)) {
                coro_fn_map_.at(fn->name)->setLinkage(
                    llvm::Function::InternalLinkage);
            }
            emit_function_body(*fn);
            // Other modules may start what a library exports.
            const bool exports_copy = opts_.unit && !opts_.unit->empty() &&
                                      fn->is_pub && !on_demand(*fn);
            if (has_coro_copy(*fn) && (fn->is_suspending || exports_copy))
                TaskEmitter(*this).emit_coroutine_copy(*fn);
            else if (has_coro_copy(*fn))
                copies.push_back(fn);
            found = true;
        }
        waiting = std::move(unused);
        found = emit_started_copies(copies) || found;
    }
    waiting.insert(waiting.end(), copies.begin(), copies.end());
    for (const HirFunction* fn : waiting) {
        if (fn_map_.declared(fn->name) && fn_map_.at(fn->name)->isDeclaration()) {
            fn_map_.at(fn->name)->eraseFromParent();
            fn_map_.erase(fn->name);
        }
        if (coro_fn_map_.declared(fn->name)) {
            coro_fn_map_.at(fn->name)->eraseFromParent();
            coro_fn_map_.erase(fn->name);
        }
    }
}

bool IrEmitter::emit_started_copies(std::vector<const HirFunction*>& waiting)
{
    const std::size_t before = waiting.size();
    std::vector<const HirFunction*> unused;
    for (const HirFunction* fn : waiting) {
        if (coro_fn_map_.at(fn->name)->use_empty())
            unused.push_back(fn);
        else
            TaskEmitter(*this).emit_coroutine_copy(*fn);
    }
    waiting = std::move(unused);
    return waiting.size() != before;
}

llvm::Function* IrEmitter::emit_run_entry()
{
    llvm::Function* entry = nullptr;
    if (opts_.tests.empty()) {
        if (!fn_map_.contains("main"))
            return nullptr;
        entry = emit_status_function(kRunEntry, "main");
    } else {
        std::vector<llvm::Function*> tests;
        for (const std::string& test : opts_.tests)
            tests.push_back(emit_status_function("__slang_test." + test, test));
        entry = emit_helper_fn(kRunEntry, i64_ty_, {}, [&](llvm::Function* fn) {
            llvm::Value* index = builder_.CreateCall(
                rt_fn("slang_rt_test_index", i64_ty_, {}), {});
            auto* none = llvm::BasicBlock::Create(ctx_, "none", fn);
            auto* choice = builder_.CreateSwitch(
                index, none, static_cast<unsigned>(tests.size()));
            for (std::size_t i = 0; i < tests.size(); ++i) {
                auto* block = llvm::BasicBlock::Create(ctx_, "test", fn);
                choice->addCase(llvm::ConstantInt::get(i64_ty_, i), block);
                builder_.SetInsertPoint(block);
                builder_.CreateRet(builder_.CreateCall(
                    rt_fn("slang_rt_test_status", i64_ty_, {i64_ty_}),
                    {builder_.CreateCall(tests[i], {})}));
            }
            builder_.SetInsertPoint(none);
            builder_.CreateRet(llvm::ConstantInt::get(i64_ty_, 2));
        });
    }
    entry->setLinkage(llvm::Function::ExternalLinkage);
    return entry;
}

llvm::Function* IrEmitter::emit_status_function(const std::string& symbol,
                                                const std::string& target)
{
    const HirFunction& meta = *fn_meta_.at(target);
    const TypeId ret = meta.ret_type;
    llvm::Function* status_of = emit_result_status(symbol + ".status", ret);
    return emit_helper_fn(
        symbol, i64_ty_, {}, [&](llvm::Function*) {
            builder_.CreateCall(rt_fn("slang_rt_stack_watch", void_ty_, {}),
                                {});
            active_region_slot_ =
                create_entry_alloca(ptr_ty_, "__active_region");
            llvm::Value* no_region =
                llvm::ConstantPointerNull::get(ptr_ty_);
            builder_.CreateStore(no_region, active_region_slot_);
            std::vector<llvm::Value*> args;
            llvm::Type* rty = lower_type(ret);
            llvm::Value* place = no_region;
            if (!rty->isVoidTy())
                place = create_entry_alloca(rty, "main.ret");
            const bool run_as_coro =
                program_uses_coro_ && meta.is_suspending &&
                (!meta.is_test || test_fn_uses_coro(hir_, meta));
            if (run_as_coro) {
                args.push_back(place);
                if (meta.allocates && target != "main")
                    args.push_back(no_region);
                llvm::CallInst* frame = builder_.CreateCall(
                    coro_fn_map_.at(target), args);
                frame->setIsNoInline();
                builder_.CreateRet(builder_.CreateCall(
                    rt_fn("slang_rt_coro_run_main", i64_ty_, {ptr_ty_, ptr_ty_, ptr_ty_}),
                    {frame, status_of, place}));
            } else {
                if (meta.allocates && target != "main")
                    args.push_back(no_region);
                llvm::CallInst* call_res =
                    builder_.CreateCall(fn_map_.at(target), args);
                // Inlined, its frame would be made before the stack is watched, and
                // the lines of the program would be lost: there is no debug info here.
                call_res->setIsNoInline();
                if (!rty->isVoidTy())
                    builder_.CreateStore(call_res, place);
                builder_.CreateRet(builder_.CreateCall(status_of, {place}));
            }
        });
}

llvm::Function* IrEmitter::emit_result_status(const std::string& symbol, TypeId type)
{
    return emit_helper_fn(symbol, i64_ty_, {ptr_ty_}, [&](llvm::Function* fn) {
        active_region_slot_ = create_entry_alloca(ptr_ty_, "__active_region");
        builder_.CreateStore(llvm::ConstantPointerNull::get(ptr_ty_), active_region_slot_);
        llvm::Type* stored = lower_type(type);
        llvm::Value* result =
            stored->isVoidTy() ? nullptr : builder_.CreateLoad(stored, fn->getArg(0));
        if (const auto* choice = std::get_if<EnumType>(&hir_.types.get(type).kind)) {
            emit_error_status(result, type, choice->enum_id);
            return;
        }
        builder_.CreateRet(result != nullptr && stored->isIntegerTy()
                               ? builder_.CreateSExtOrTrunc(result, i64_ty_)
                               : llvm::ConstantInt::get(i64_ty_, 0));
    });
}

void IrEmitter::emit_error_status(llvm::Value* res, TypeId type,
                                  std::uint32_t enum_id)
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
        const std::size_t depth = cleanups_.size();
        llvm::Value* buf = Formatting(*this).begin_print();
        Formatting(*this).emit_append_cstr(buf, "error: ");
        llvm::Value* payload = builder_.CreateLoad(
            lower_type(err->payload[0]),
            enum_payload_ptr(place, enum_id, err->tag, 0));
        Formatting(*this).emit_value_to_fmt_buf(buf, payload, err->payload[0], false);
        Formatting(*this).end_print(buf, true, true);
        CleanupEmitter(*this).end_statement(depth);
    }
    builder_.CreateBr(end_bb);

    builder_.SetInsertPoint(end_bb);
    CleanupEmitter(*this).emit_drop_at(place, type, llvm::ConstantPointerNull::get(ptr_ty_));
    builder_.CreateRet(builder_.CreateZExt(is_err, i64_ty_));
}

std::string IrEmitter::symbol_name(const HirFunction& fn)
{
    if (fn.is_extern || fn.name == "main" || fn.name.contains('.'))
        return fn.name;
    return "_." + fn.name;
}

void IrEmitter::declare_function(const HirFunction& fn)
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
    // A C function may be declared already, by a call the compiler made
    // itself (`rt_fn`) before the program named it.
    llvm::Function* lfn = mod_.getFunction(symbol_name(fn));
    // A use may have declared it already, for example a value printed with
    // its own `fmt`: the definition takes over that declaration.
    if (lfn == nullptr || lfn->getFunctionType() != ft ||
        (!fn.is_extern && !lfn->isDeclaration()))
        lfn = llvm::Function::Create(ft, llvm::Function::ExternalLinkage,
                                     symbol_name(fn), mod_);
    if (fn.is_extern)
        apply_runtime_attributes(*lfn);
    else
        add_param_attributes(*lfn, fn, hir_, [this](TypeId t) { return lower_type(t); });
    if (fn.is_inline) {
        if (fn.target_features.empty())
            lfn->addFnAttr(llvm::Attribute::AlwaysInline);
        else
            lfn->addFnAttr(llvm::Attribute::InlineHint);
    }
    if (fn.is_noinline)
        lfn->addFnAttr(llvm::Attribute::NoInline);
    add_target_features(*lfn, fn);
    if (opts_.frame_pointers || opts_.emit_debug_info)
        lfn->addFnAttr("frame-pointer", "all");
    fn_map_[fn.name] = lfn;
    fn_meta_[fn.name] = &fn;
    if (has_coro_copy(fn))
        declare_coro_function(fn);
}

void IrEmitter::add_target_features(llvm::Function& lfn, const HirFunction& fn)
{
    if (fn.target_features.empty())
        return;
    const TargetCpu cpu = target_cpu();
    const support::TargetInfo info = current_target_info();
    if (!cpu.name.empty())
        lfn.addFnAttr("target-cpu", cpu.name);
    std::string features = cpu.features;
    for (const std::string& f : fn.target_features) {
        if (const auto llvm_feat =
                support::llvm_feature_for(info.arch, f)) {
            if (!features.empty())
                features += ',';
            features += '+';
            features += *llvm_feat;
        }
    }
    if (!features.empty())
        lfn.addFnAttr("target-features", features);
}

bool IrEmitter::has_coro_copy(const HirFunction& fn) const
{
    return program_uses_coro_ && (fn.is_suspending || fn.has_loop) &&
           !fn.is_extern && fn.intrinsic_name.empty();
}

void IrEmitter::declare_coro_function(const HirFunction& fn)
{
    std::vector<llvm::Type*> param_tys{ptr_ty_};
    for (LocalId pid : fn.params)
        param_tys.push_back(storage_type(fn.locals[pid].type));
    const bool hidden_region =
        fn.allocates && fn.name != "main" && !fn.is_extern;
    if (hidden_region)
        param_tys.push_back(ptr_ty_);

    auto* ft = llvm::FunctionType::get(ptr_ty_, param_tys, false);
    const std::string cname = symbol_name(fn) + "$coro";
    const auto linkage =
        (fn.is_instance || fn.is_closure_lifted)
            ? llvm::Function::LinkOnceODRLinkage
            : llvm::Function::ExternalLinkage;
    llvm::Function* lfn = mod_.getFunction(cname);
    if (lfn == nullptr || lfn->getFunctionType() != ft || !lfn->isDeclaration())
        lfn = llvm::Function::Create(ft, linkage, cname, mod_);
    if (opts_.frame_pointers || opts_.emit_debug_info)
        lfn->addFnAttr("frame-pointer", "all");
    add_target_features(*lfn, fn);
    coro_fn_map_[fn.name] = lfn;
}

void IrEmitter::emit_function_body(const HirFunction& fn)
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

    begin_debug_info(fn, *lfn);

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
        CleanupEmitter(*this).own_local(pid);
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
    CleanupEmitter(*this).pop_cleanups(0);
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

void IrEmitter::begin_debug_info(const HirFunction& fn, llvm::Function& lfn)
{
    cur_di_sp_ = nullptr;
    if (dib_ == nullptr || fn.is_extern)
        return;
    auto* type = dib_->createSubroutineType(dib_->getOrCreateTypeArray({}));
    const auto line = static_cast<unsigned>(std::max<std::size_t>(fn.span.start.line, 1));
    const auto column =
        static_cast<unsigned>(std::max<std::size_t>(fn.span.start.column, 1));
    llvm::DIFile* file = di_files_.at(fn.span.start.file);
    cur_di_sp_ = dib_->createFunction(file, fn.name, lfn.getName(), file, line, type, line,
                                      llvm::DINode::FlagPrototyped,
                                      llvm::DISubprogram::SPFlagDefinition);
    lfn.setSubprogram(cur_di_sp_);
    builder_.SetCurrentDebugLocation(
        llvm::DILocation::get(ctx_, line, column, cur_di_sp_));
}

bool IrEmitter::traces_function(const HirFunction* fn) const
{
    return opts_.instrument_functions && fn != nullptr && !fn->is_no_profile &&
           !fn->is_extern;
}

llvm::DIFile* IrEmitter::create_di_file(const std::filesystem::path& path)
{
    return dib_->createFile(
        path.has_filename() ? path.filename().string() : "module.sl",
        path.has_parent_path() ? path.parent_path().string() : ".");
}

void IrEmitter::report_internal_error(std::string msg)
{
    if (internal_error_.empty())
        internal_error_ = std::move(msg);
}

bool IrEmitter::is_terminated() const
{
    return builder_.GetInsertBlock()->getTerminator() != nullptr;
}

} // namespace slang::codegen
