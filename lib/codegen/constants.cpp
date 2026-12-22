/// @file
/// @brief Literals, constants, and functions used as values.

#include "coroutine_calls.hpp"
#include "ir_emitter_impl.hpp"

#include "slang/support/format.hpp"

#include <llvm/ADT/APInt.h>
#include <llvm/IR/BasicBlock.h>
#include <llvm/IR/Constants.h>
#include <llvm/IR/DerivedTypes.h>
#include <llvm/IR/Function.h>
#include <llvm/IR/GlobalVariable.h>

#include <cstdint>
#include <string>
#include <type_traits>
#include <variant>
#include <vector>
#include "slang/hir/expressions.hpp"
#include "slang/hir/items.hpp"

namespace slang::codegen {

using namespace slang::hir;

llvm::Value* IrEmitter::emit_int_lit(const HirIntLit& e, TypeId type)
{
    if (is_bigint_type(type)) {
        return builder_.CreateCall(
            rt_fn("slang_rt_bigint_from_str", ptr_ty_, {ptr_ty_}),
            {make_global_cstr(e.value.to_string())});
    }
    if (is_float_type(type)) {
        return llvm::ConstantFP::get(lower_type(type),
                                     e.value.to_double());
    }
    if (is_bigrat_type(type) ||
        is_bigfloat_type(type)) {
        return emit_from_bigint_temp(
            builder_.CreateCall(
                rt_fn("slang_rt_bigint_from_str", ptr_ty_,
                      {ptr_ty_}),
                {make_global_cstr(e.value.to_string())}),
            type);
    }
    auto* ity = llvm::cast<llvm::IntegerType>(lower_type(type));
    const std::string dec = e.value.to_string();
    const bool neg = !dec.empty() && dec[0] == '-';
    llvm::APInt ap(ity->getBitWidth(),
                   neg ? dec.substr(1) : dec, 10);
    if (neg)
        ap.negate();
    return llvm::ConstantInt::get(ity, ap);
}

llvm::Value* IrEmitter::emit_global_ref(const HirGlobalRef& e,
                                        const HirExpr* expr)
{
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
                support::format("__tramp_{}", e.name);
            llvm::Function* tramp = mod_.getFunction(tramp_name);
            const auto* meta = fn_meta_.contains(e.name)
                                   ? fn_meta_.at(e.name)
                                   : nullptr;
            const bool has_region =
                meta != nullptr && meta->allocates &&
                meta->name != "main" && !meta->is_extern;
            const auto& ft = std::get<FunctionType>(
                hir_.types.get(expr->type).kind);
            if (tramp == nullptr) {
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
                if (has_region)
                    fwd.push_back(tramp->getArg(region));
                llvm::Value* r =
                    builder_.CreateCall(target_fn, fwd);
                if (tft->getReturnType()->isVoidTy())
                    builder_.CreateRetVoid();
                else
                    builder_.CreateRet(r);
                builder_.restoreIP(saved_ip);
            }
            llvm::Function* coro_tramp = nullptr;
            if (meta != nullptr && has_coro_copy(*meta)) {
                const std::string coro_tramp_name = tramp_name + "$coro";
                coro_tramp = mod_.getFunction(coro_tramp_name);
                if (coro_tramp == nullptr) {
                    std::vector<llvm::Type*> cparams{ptr_ty_, ptr_ty_};
                    for (TypeId pt : ft.params)
                        cparams.push_back(storage_type(pt));
                    cparams.push_back(ptr_ty_); // Active region.
                    auto* cft = llvm::FunctionType::get(ptr_ty_, cparams, false);
                    coro_tramp = llvm::Function::Create(
                        cft, llvm::Function::InternalLinkage,
                        coro_tramp_name, mod_);
                    auto saved_ip = builder_.saveIP();
                    auto* tb = llvm::BasicBlock::Create(ctx_, "entry", coro_tramp);
                    builder_.SetInsertPoint(tb);
                    std::vector<llvm::Value*> fwd{coro_tramp->getArg(0)};
                    const unsigned region = coro_tramp->arg_size() - 1;
                    for (unsigned i = 2; i < region; ++i)
                        fwd.push_back(coro_tramp->getArg(i));
                    if (has_region)
                        fwd.push_back(coro_tramp->getArg(region));
                    builder_.CreateRet(builder_.CreateCall(
                        coro_fn_map_.at(e.name), fwd));
                    builder_.restoreIP(saved_ip);
                }
            }
            llvm::GlobalVariable* desc = CoroutineCalls(*this).fn_descriptor(
                tramp_name, tramp, coro_tramp,
                meta != nullptr && meta->is_suspending);
            llvm::Value* agg =
                llvm::Constant::getNullValue(closure_ty_);
            agg = builder_.CreateInsertValue(agg, desc, 0);
            agg = builder_.CreateInsertValue(
                agg, llvm::ConstantPointerNull::get(ptr_ty_), 1);
            return agg;
        }
        return target_fn;
    }
    return llvm::ConstantPointerNull::get(ptr_ty_);
}

const HirConst* IrEmitter::const_array(const HirExpr& expr) const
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

llvm::GlobalVariable* IrEmitter::const_array_global(const HirConst& c)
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

llvm::Value* IrEmitter::emit_const_value(const HirConst& c)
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

} // namespace slang::codegen
