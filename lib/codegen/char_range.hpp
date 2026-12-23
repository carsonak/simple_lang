/// @file
/// @brief The numbers that are characters.
#ifndef SLANG_LIB_CODEGEN_CHAR_RANGE_HPP
#define SLANG_LIB_CODEGEN_CHAR_RANGE_HPP

#include <llvm/IR/IRBuilder.h>

#include <cstdint>

namespace slang::codegen {

/// @brief Tells whether a number belongs to no character.
///
/// Characters are below 0x110000, and none has 0xD800 to 0xDFFF.
/// @param builder Where the comparison goes.
/// @param number Integer of any width.
/// @param is_unsigned Whether its type has no sign.
/// @return One bit, set when there is no such character.
inline llvm::Value* emit_is_no_char(llvm::IRBuilder<>& builder, llvm::Value* number,
                                    bool is_unsigned) {
  if (number->getType()->getIntegerBitWidth() < 32)
    number = builder.CreateIntCast(number, builder.getInt32Ty(), !is_unsigned);
  const auto same_type = [&](std::uint64_t n) {
    return llvm::ConstantInt::get(number->getType(), n);
  };
  return builder.CreateOr(
      builder.CreateICmpUGE(number, same_type(0x110000)),
      builder.CreateICmpULT(builder.CreateSub(number, same_type(0xD800)), same_type(0x800)));
}

} // namespace slang::codegen

#endif // SLANG_LIB_CODEGEN_CHAR_RANGE_HPP
