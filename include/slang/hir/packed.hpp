/// @file
/// @brief Layout of packed structs, whose fields take exactly their bits.

#ifndef SLANG_HIR_PACKED_HPP
#define SLANG_HIR_PACKED_HPP

#include "slang/hir/fwd.hpp"
#include "slang/hir/types.hpp"

#include <cstdint>
#include <optional>

namespace slang::hir {

/// @brief Returns how many bits the values of a plain type have.
/// @param mod Module that owns the types.
/// @param id Type to query.
/// @return Bits of a `bool`, integer, float, or packed struct; nothing for any
///         other type, which cannot be a field of a packed struct.
[[nodiscard]] std::optional<std::uint32_t> plain_bits(const HirModule& mod,
                                                      TypeId id);

/// @brief Returns where a field of a packed struct begins.
/// @param mod Module that owns the types.
/// @param owner The packed struct.
/// @param field Index of the field.
/// @return Bits before it; the first field has the lowest ones.
[[nodiscard]] std::uint32_t packed_offset(const HirModule& mod,
                                          const HirStruct& owner,
                                          std::uint32_t field);

/// @brief Finds the packed struct that an expression reads a field of.
/// @param mod Module that owns the types.
/// @param expr Expression to look at.
/// @return The struct, or null when @p expr is not such a field.
[[nodiscard]] const HirStruct* packed_owner(const HirModule& mod,
                                            const HirExpr& expr);

} // namespace slang::hir

#endif // SLANG_HIR_PACKED_HPP
