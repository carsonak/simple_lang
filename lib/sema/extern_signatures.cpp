/// @file
/// @brief Implementation of the check of `extern` signatures.

#include "extern_signatures.hpp"

#include "slang/ast/declarations.hpp"
#include "slang/diag/codes.hpp"
#include "slang/hir/module.hpp"
#include "slang/hir/packed.hpp"
#include "slang/support/format.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <variant>

namespace slang::sema {
namespace {

using namespace slang::hir;
using diag::Code;

/// @brief Finds a struct whose fields may be stored in another order than declared, in a type that
///        crosses to another language: the other language reads the fields where it declared them.
/// @param mod The module, for its types and structs.
/// @param type A parameter or result type of an `extern` function.
/// @return The struct, through pointers and arrays, or kInvalidTypeId.
TypeId reorderable_struct(const HirModule& mod, TypeId type) {
  const auto& kind = mod.types.get(type).kind;
  if (const auto* p = std::get_if<PointerType>(&kind))
    return reorderable_struct(mod, p->pointee);
  if (const auto* a = std::get_if<ArrayType>(&kind))
    return reorderable_struct(mod, a->elem);
  const auto* st = std::get_if<StructType>(&kind);
  if (st == nullptr)
    return kInvalidTypeId;
  const HirStruct& hs = mod.structs[st->struct_id];
  return hs.keeps_order || hs.is_packed ? kInvalidTypeId : type;
}

/// @brief Tells whether a value holds a vector, itself or in its parts.
/// @param mod The module, for its types.
/// @param type The value's type. What a pointer in it leads to does not count.
/// @return `true` for a vector and for what contains one.
bool holds_vector(const HirModule& mod, TypeId type) {
  const auto holds = [&mod](TypeId part) {
    return holds_vector(mod, part);
  };
  const auto& kind = mod.types.get(type).kind;
  if (std::holds_alternative<SimdType>(kind))
    return true;
  if (const auto* array = std::get_if<ArrayType>(&kind))
    return holds(array->elem);
  if (const auto* tuple = std::get_if<TupleType>(&kind))
    return std::ranges::any_of(tuple->elems, holds);
  if (const auto* sum = std::get_if<UnionType>(&kind))
    return std::ranges::any_of(sum->members, holds);
  if (const auto* structure = std::get_if<StructType>(&kind))
    return std::ranges::any_of(mod.structs[structure->struct_id].fields, holds,
                               &HirStructField::type);
  if (const auto* choice = std::get_if<EnumType>(&kind)) {
    return std::ranges::any_of(
        mod.enums[choice->enum_id].variants,
        [&](const HirEnumVariant& variant) { return std::ranges::any_of(variant.payload, holds); });
  }
  return false;
}

/// @brief Tells whether C compilers pass a value that holds a vector in different ways.
/// @param mod The module, for its types.
/// @param type A parameter or result type of an `extern` function.
/// @return `false` for a value without vectors, and for a vector alone that fills a register which
///         every processor has.
bool is_vector_unsafe_in_c(const HirModule& mod, TypeId type) {
  const auto* vector = std::get_if<SimdType>(&mod.types.get(type).kind);
  if (vector == nullptr)
    return holds_vector(mod, type);
  constexpr std::uint32_t kRegisterBits = 128;
  return plain_bits(mod, vector->elem).value_or(0) * vector->lanes != kRegisterBits;
}

} // namespace

void check_extern_signature(ModuleAnalyzer& sema, const FnSig& sig) {
  const HirModule& mod = sema.mod_;
  const auto check = [&](TypeId type, source::SourceSpan span) {
    if (const TypeId reordered = reorderable_struct(mod, type); reordered != kInvalidTypeId) {
      const std::string name = mod.types.to_string(reordered);
      sema.report_once(Code::S0065,
                       support::format("'{}' is passed to another language, but "
                                       "its fields may be stored in any order",
                                       name),
                       span, support::format("mark '{}' with '@[layout(c)]'", name));
    } else if (is_vector_unsafe_in_c(mod, type)) {
      const std::string name = mod.types.to_string(type);
      sema.report_once(Code::S0067,
                       support::format("'{}' cannot be passed to another language by value", name),
                       span, support::format("pass a pointer, '*{}'", name));
    }
  };
  check(sig.ret_type, sig.ast->span);
  for (std::size_t i = 0; i < sig.ast->params.size(); ++i)
    check(sig.param_types[i], sig.ast->params[i].span);
}

} // namespace slang::sema
