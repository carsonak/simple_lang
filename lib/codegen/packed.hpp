/// @file
/// @brief Packed struct bit-field read and write emission.

#ifndef SLANG_LIB_CODEGEN_PACKED_HPP
#define SLANG_LIB_CODEGEN_PACKED_HPP

#include "emitter_state.hpp"
#include "slang/hir/expressions.hpp"
#include "slang/hir/module.hpp"

#include <llvm/IR/Value.h>

#include <cstdint>

namespace slang::codegen {

class IrEmitter;

/// @brief Emits bit-packed struct field loads and stores.
class PackedEmitter {
public:
    /// @brief Constructs the packed-field emitter.
    /// @param emitter Owning IR emitter.
    explicit PackedEmitter(IrEmitter& emitter) : e_(emitter) {}

    /// @brief Returns the integer that covers the bytes of a packed struct.
    /// @param type LLVM type of the struct.
    /// @return Emitted value or status.
    llvm::IntegerType* packed_word_type(llvm::Type* type);
    /// @brief Returns the bits of a value that a packed struct can hold.
    /// @param value The value.
    /// @param type Its type.
    /// @return Emitted value or status.
    llvm::Value* value_to_bits(llvm::Value* value, TypeId type);
    /// @brief Undoes value_to_bits().
    /// @param bits Integer as wide as the type.
    /// @param type Type of the result.
    /// @return Emitted value or status.
    llvm::Value* bits_to_value(llvm::Value* bits, TypeId type);
    /// @brief Takes a field out of the bytes of a packed struct.
    /// @param word All of them, as one integer.
    /// @param offset Bits before the field.
    /// @param type Type of the field.
    /// @return Emitted value or status.
    llvm::Value* field_of_word(llvm::Value* word, std::uint32_t offset,
                               TypeId type);
    /// @brief Reads a field of a packed struct.
    /// @param field Access to the field.
    /// @param owner The struct.
    /// @param type Type of the field.
    /// @return Emitted value or status.
    llvm::Value* emit_packed_field(const HirField& field,
                                   const HirStruct& owner, TypeId type);
    /// @brief Builds a packed struct from its fields.
    /// @param e The literal.
    /// @return Emitted value or status.
    llvm::Value* emit_packed_literal(const HirStructLit& e);
    /// @brief Assigns to a field of a packed struct, leaving the others alone.
    /// @param a Assignment whose target is such a field.
    void emit_packed_assign(const HirAssign& a);

private:
    IrEmitter& e_;
};

} // namespace slang::codegen

#endif // SLANG_LIB_CODEGEN_PACKED_HPP
