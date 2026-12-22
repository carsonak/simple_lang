/// @file
/// @brief Hashes of values, and the keys of hash maps.
///
/// As for comparisons, each type gets one function, which hashes its parts in turn
/// or calls the `op hash` of the type.

#include "hashing.hpp"
#include "comparison.hpp"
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

void Hashing::emit_hash_word(llvm::Value* word, llvm::Value* hasher)
{
    e_.builder_.CreateCall(e_.fn_map_.at("std.core.Hasher.write_u64"),
                        {hasher, e_.builder_.CreateZExtOrTrunc(word, e_.i64_ty_)});
}

void Hashing::emit_hash_at(TypeId type, llvm::Value* place,
                             llvm::Value* hasher, llvm::MaybeAlign align)
{
    std::vector<llvm::Value*> places{place};
    Comparison(e_).emit_borrowed_forms(type, places);
    place = places[0];
    llvm::Type* lowered = e_.lower_type(type);
    if (lowered->isVoidTy())
        return;
    const auto* slice = std::get_if<SliceType>(&e_.hir_.types.get(type).kind);
    const auto is_byte = [&](TypeId elem) {
        const auto* number =
            std::get_if<UnsignedIntType>(&e_.hir_.types.get(elem).kind);
        return number != nullptr && number->bits == 8;
    };
    if (type == e_.hir_.types.str_ty() ||
        (slice != nullptr && is_byte(slice->elem))) {
        e_.builder_.CreateCall(
            e_.fn_map_.at("std.core.Hasher.write_bytes"),
            {hasher, e_.builder_.CreateAlignedLoad(lowered, place, align)});
        return;
    }
    if (const auto* sv = std::get_if<SimdType>(&e_.hir_.types.get(type).kind)) {
        llvm::Value* vec = e_.builder_.CreateAlignedLoad(lowered, place, align);
        for (std::uint32_t i = 0; i < sv->lanes; ++i) {
            llvm::Value* lane = e_.builder_.CreateExtractElement(vec, i);
            emit_hash_word(lane, hasher);
        }
        return;
    }
    if (!Comparison(e_).is_compared_by_parts(type)) {
        llvm::Value* value = e_.builder_.CreateAlignedLoad(lowered, place, align);
        const unsigned bits = lowered->getIntegerBitWidth();
        for (unsigned at = 0; at < bits; at += 64)
            emit_hash_word(at == 0 ? value : e_.builder_.CreateLShr(value, at),
                           hasher);
        return;
    }
    const std::string name =
        support::format("__slang_hash_{}", e_.hir_.types.to_string(type));
    llvm::Function* glue = e_.compare_glue_[name];
    if (glue == nullptr) {
        glue = e_.emit_helper_fn(
            name, e_.void_ty_, {e_.ptr_ty_, e_.ptr_ty_}, [&](llvm::Function* fn) {
                // Registered first, for a recursive type.
                e_.compare_glue_[name] = fn;
                llvm::Value* into = fn->getArg(1);
                if (!Comparison(e_).emit_operator(type, "op hash", {fn->getArg(0), into})) {
                    Comparison(e_).emit_each_part(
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
                e_.builder_.CreateRetVoid();
            });
    }
    e_.builder_.CreateCall(glue, {place, hasher});
}

llvm::Value* Hashing::emit_key_call(const HirCall& call, std::string_view name,
                                      const std::vector<llvm::Value*>& args,
                                      TypeId res_ty)
{
    const auto pointee = [&](TypeId pointer) {
        return std::get<PointerType>(e_.hir_.types.get(pointer).kind).pointee;
    };
    const auto is_pointer = [&](TypeId type) {
        return std::holds_alternative<PointerType>(e_.hir_.types.get(type).kind);
    };
    if (name == "key_lend") {
        if (is_pointer(res_ty))
            return args[0];
        TypeId type = pointee(call.args[0]->type);
        std::vector<llvm::Value*> places{args[0]};
        if (res_ty != type)
            Comparison(e_).emit_borrowed_forms(type, places);
        return e_.builder_.CreateLoad(e_.lower_type(res_ty), places[0]);
    }
    // The key of a lookup; pointers are never keys themselves.
    const std::size_t last = name == "key_same" ? 1 : 0;
    TypeId wanted = pointee(call.args[last]->type);
    llvm::Value* place = args[last];
    if (is_pointer(wanted)) {
        place = e_.builder_.CreateLoad(e_.ptr_ty_, place);
        wanted = pointee(wanted);
    }
    if (name == "key_hash") {
        emit_hash_at(wanted, place, args[1]);
        return nullptr;
    }
    TypeId type = pointee(call.args[0]->type);
    std::vector<llvm::Value*> places{args[0]};
    if (type != wanted)
        Comparison(e_).emit_borrowed_forms(type, places);
    return e_.builder_.CreateICmpEQ(
        Comparison(e_).emit_compare_at(wanted, places[0], place, false),
        llvm::ConstantInt::get(e_.i32_ty_, 0));
}

} // namespace slang::codegen
