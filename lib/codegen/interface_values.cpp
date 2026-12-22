/// @file
/// @brief Interfaces as values: their tables of methods, and calls through them.
///
/// A pointer to an interface is `{ptr value, ptr table}`. A table is a constant,
/// made once for each type and interface, and is laid out as `SlangObjectTable` in
/// `rt_shared.h`, with the methods after it in the order of the interface. Every
/// method in it takes a region as its last argument, whether it needs one or not.

#include "cleanup.hpp"
#include "coroutine_calls.hpp"
#include "relocation.hpp"
#include "ir_emitter_impl.hpp"

#include "slang/hir/drop_info.hpp"
#include "slang/support/format.hpp"

#include <llvm/IR/Constants.h>
#include <llvm/IR/DerivedTypes.h>
#include <llvm/IR/Function.h>
#include <llvm/IR/GlobalVariable.h>
#include <llvm/IR/Instructions.h>

#include <string>
#include <variant>
#include <vector>
#include "slang/hir/expressions.hpp"

namespace slang::codegen {

using namespace slang::hir;

namespace {

/// Words in a table before its first method.
constexpr unsigned kTableHead = 3;

} // namespace

llvm::Constant* IrEmitter::interface_table(TypeId type, TypeId iface)
{
    const std::string name =
        support::format("__slang_table_{}_{}", hir_.types.to_string(type),
                        hir_.types.to_string(iface));
    if (auto* made = mod_.getNamedGlobal(name))
        return made;
    const auto& kind = hir_.types.get(type).kind;
    const auto* st = std::get_if<StructType>(&kind);
    const std::string& owner =
        st != nullptr ? st->name : std::get<EnumType>(kind).name;

    llvm::Constant* none = llvm::ConstantPointerNull::get(ptr_ty_);
    llvm::Constant* destroy = none;
    if (type_needs_drop(hir_, type)) {
        destroy = emit_helper_fn(
            support::format("__slang_object_drop_{}", name), void_ty_, {ptr_ty_},
            [&](llvm::Function* fn) {
                CleanupEmitter(*this).emit_drop_at(fn->getArg(0), type, none);
                builder_.CreateRetVoid();
            });
    }
    std::vector<llvm::Constant*> entries{
        destroy,
        llvm::ConstantExpr::getIntToPtr(
            llvm::ConstantInt::get(
                i64_ty_, mod_.getDataLayout().getTypeAllocSize(lower_type(type))),
            ptr_ty_),
        type_needs_relocate(hir_, type) ? Relocation(*this).relocate_glue(type) : none};
    const auto& wanted = std::get<InterfaceType>(hir_.types.get(iface).kind);
    for (const auto& method : hir_.interfaces[wanted.iface_id].methods) {
        const std::string callee = support::format("{}.{}", owner, method.name);
        auto found = fn_map_.find(callee);
        if (found == fn_map_.end() && method.name == "dup")
            found = fn_map_.find(callee + "$derived");
        if (found == fn_map_.end()) {
            report_internal_error(support::format(
                "internal error: method '{}' was not lowered", callee));
            return none;
        }
        const auto* meta = fn_meta_.at(callee);
        llvm::Function* fn = found->second;
        if (!meta->allocates) {
            std::vector<llvm::Type*> params(fn->getFunctionType()->params());
            params.push_back(ptr_ty_);
            fn = emit_helper_fn(
                support::format("{}.{}", name, method.name), fn->getReturnType(),
                params, [&](llvm::Function* with_region) {
                    std::vector<llvm::Value*> args;
                    for (llvm::Argument& arg : with_region->args())
                        args.push_back(&arg);
                    args.pop_back();
                    llvm::CallInst* result =
                        builder_.CreateCall(found->second, args);
                    if (result->getType()->isVoidTy())
                        builder_.CreateRetVoid();
                    else
                        builder_.CreateRet(result);
                });
        }
        llvm::Function* coro_fn = nullptr;
        if (has_coro_copy(*meta)) {
            llvm::Function* raw_coro = coro_fn_map_.at(callee);
            coro_fn = raw_coro;
            if (!meta->allocates) {
                std::vector<llvm::Type*> params(raw_coro->getFunctionType()->params());
                params.push_back(ptr_ty_);
                coro_fn = emit_helper_fn(
                    support::format("{}.{}$coro", name, method.name), ptr_ty_,
                    params, [&](llvm::Function* with_region) {
                        std::vector<llvm::Value*> args;
                        for (llvm::Argument& arg : with_region->args())
                            args.push_back(&arg);
                        args.pop_back();
                        builder_.CreateRet(builder_.CreateCall(raw_coro, args));
                    });
            }
        }
        entries.push_back(CoroutineCalls(*this).fn_descriptor(
            support::format("{}.{}", name, method.name), fn, coro_fn,
            meta->is_suspending));
    }
    auto* layout = llvm::ArrayType::get(ptr_ty_, entries.size());
    return new llvm::GlobalVariable(mod_, layout, true,
                                    llvm::GlobalValue::InternalLinkage,
                                    llvm::ConstantArray::get(layout, entries),
                                    name);
}

llvm::Value* IrEmitter::emit_interface_value(const HirInterfaceValue& made,
                                             TypeId type)
{
    llvm::Value* from = emit_expr(made.value.get());
    llvm::Value* table = interface_table(made.source_type, made.interface);
    llvm::Value* out = llvm::PoisonValue::get(lower_type(type));
    if (from->getType()->isPointerTy()) {
        out = builder_.CreateInsertValue(out, from, 0);
        return builder_.CreateInsertValue(out, table, 1);
    }
    // `Owned` is its address and arena; `OwnedObject` has the table between.
    out = builder_.CreateInsertValue(
        out, builder_.CreateExtractValue(from, 0), 0);
    out = builder_.CreateInsertValue(out, table, 1);
    return builder_.CreateInsertValue(
        out, builder_.CreateExtractValue(from, 1), 2);
}

llvm::Value* IrEmitter::emit_interface_call(const HirCall& call,
                                            std::vector<llvm::Value*> args,
                                            bool starts_task)
{
    llvm::Value* object = args.front();
    args.front() = builder_.CreateExtractValue(object, 0);
    llvm::Value* desc_ptr = builder_.CreateLoad(
        ptr_ty_, builder_.CreateConstInBoundsGEP1_64(
                     ptr_ty_, builder_.CreateExtractValue(object, 1),
                     kTableHead + call.interface_method));
    const auto& type = std::get<FunctionType>(hir_.types.get(call.type_arg).kind);
    return CoroutineCalls(*this).emit_descriptor_call(desc_ptr, args, type.ret,
                                                  starts_task);
}

} // namespace slang::codegen
