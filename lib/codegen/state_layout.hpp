/// @file
/// @brief Cached LLVM struct, enum, union, and type-descriptor layouts.

#ifndef SLANG_LIB_CODEGEN_STATE_LAYOUT_HPP
#define SLANG_LIB_CODEGEN_STATE_LAYOUT_HPP

#include "slang/hir/types.hpp"

#include <llvm/IR/DerivedTypes.h>
#include <llvm/IR/Value.h>

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace slang::codegen {

using namespace slang::hir;

/// @brief Lowered LLVM aggregate types and field-slot maps.
struct LayoutState {
    /// By number of the struct.
    std::vector<llvm::StructType*> struct_types_;
    /// By number of the enum.
    std::vector<llvm::StructType*> enum_types_;
    /// Structs whose body is set.
    std::vector<bool> struct_defined_;
    /// By number of the struct: where each declared field is stored, or empty
    /// when the fields are stored as declared.
    std::vector<std::vector<std::uint32_t>> field_slots_;
    /// Enums whose body is set.
    std::vector<bool> enum_defined_;
    /// Those made so far.
    std::unordered_map<TypeId, llvm::StructType*> union_types_;
    /// Type descriptions made so far.
    std::unordered_map<std::string, llvm::Value*> type_desc_cache_;
};

} // namespace slang::codegen

#endif // SLANG_LIB_CODEGEN_STATE_LAYOUT_HPP
