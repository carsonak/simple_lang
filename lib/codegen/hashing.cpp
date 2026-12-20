/// @file
/// @brief Hashes of values, and the keys of hash maps.
///
/// As for comparisons, each type gets one function, which hashes its parts in turn
/// or calls the `op hash` of the type.

#include "ir_emitter_impl.hpp"

#include "slang/support/format.hpp"

#include <llvm/IR/Constants.h>
#include <llvm/IR/DerivedTypes.h>

#include <string>
#include <string_view>
#include <variant>
#include <vector>
#include "slang/hir/expressions.hpp"

namespace slang::codegen {

using namespace slang::hir;

void IrEmitter::emit_hash_word(llvm::Value* word, llvm::Value* hasher)
{
    builder_.CreateCall(fn_map_.at("std.core.Hasher.write_u64"),
                        {hasher, builder_.CreateZExtOrTrunc(word, i64_ty_)});
}

void IrEmitter::emit_hash_at(TypeId type, llvm::Value* place,
                             llvm::Value* hasher, llvm::MaybeAlign align)
{
    std::vector<llvm::Value*> places{place};
    emit_borrowed_forms(type, places);
    place = places[0];
    llvm::Type* lowered = lower_type(type);
    if (lowered->isVoidTy())
        return;
    const auto* slice = std::get_if<SliceType>(&hir_.types.get(type).kind);
    const auto is_byte = [&](TypeId elem) {
        const auto* number =
            std::get_if<UnsignedIntType>(&hir_.types.get(elem).kind);
        return number != nullptr && number->bits == 8;
    };
    if (type == hir_.types.str_ty() ||
        (slice != nullptr && is_byte(slice->elem))) {
        builder_.CreateCall(
            fn_map_.at("std.core.Hasher.write_bytes"),
            {hasher, builder_.CreateAlignedLoad(lowered, place, align)});
        return;
    }
    if (!is_compared_by_parts(type)) {
        llvm::Value* value = builder_.CreateAlignedLoad(lowered, place, align);
        const unsigned bits = lowered->getIntegerBitWidth();
        for (unsigned at = 0; at < bits; at += 64)
            emit_hash_word(at == 0 ? value : builder_.CreateLShr(value, at),
                           hasher);
        return;
    }
    const std::string name = support::format("__slang_hash_{}", type);
    llvm::Function* glue = compare_glue_[name];
    if (glue == nullptr) {
        glue = emit_helper_fn(
            name, void_ty_, {ptr_ty_, ptr_ty_}, [&](llvm::Function* fn) {
                // Registered first, for a recursive type.
                compare_glue_[name] = fn;
                llvm::Value* into = fn->getArg(1);
                if (!emit_operator(type, "op hash", {fn->getArg(0), into})) {
                    emit_each_part(
                        type, {fn->getArg(0)},
                        PartVisitor{
                            .part =
                                [&](TypeId part,
                                    const std::vector<llvm::Value*>& at,
                                    llvm::MaybeAlign part_align) {
                                    emit_hash_at(part, at[0], into, part_align);
                                },
                            .count =
                                [&](const std::vector<llvm::Value*>& counts) {
                                    emit_hash_word(counts[0], into);
                                },
                        });
                }
                builder_.CreateRetVoid();
            });
    }
    builder_.CreateCall(glue, {place, hasher});
}

llvm::Value* IrEmitter::emit_key_call(const HirCall& call, std::string_view name,
                                      const std::vector<llvm::Value*>& args,
                                      TypeId res_ty)
{
    const auto pointee = [&](TypeId pointer) {
        return std::get<PointerType>(hir_.types.get(pointer).kind).pointee;
    };
    const auto is_pointer = [&](TypeId type) {
        return std::holds_alternative<PointerType>(hir_.types.get(type).kind);
    };
    if (name == "key_lend") {
        if (is_pointer(res_ty))
            return args[0];
        TypeId type = pointee(call.args[0]->type);
        std::vector<llvm::Value*> places{args[0]};
        if (res_ty != type)
            emit_borrowed_forms(type, places);
        return builder_.CreateLoad(lower_type(res_ty), places[0]);
    }
    // The key of a lookup; pointers are never keys themselves.
    const std::size_t last = name == "key_same" ? 1 : 0;
    TypeId wanted = pointee(call.args[last]->type);
    llvm::Value* place = args[last];
    if (is_pointer(wanted)) {
        place = builder_.CreateLoad(ptr_ty_, place);
        wanted = pointee(wanted);
    }
    if (name == "key_hash") {
        emit_hash_at(wanted, place, args[1]);
        return nullptr;
    }
    TypeId type = pointee(call.args[0]->type);
    std::vector<llvm::Value*> places{args[0]};
    if (type != wanted)
        emit_borrowed_forms(type, places);
    return builder_.CreateICmpEQ(
        emit_compare_at(wanted, places[0], place, false),
        llvm::ConstantInt::get(i32_ty_, 0));
}

} // namespace slang::codegen
