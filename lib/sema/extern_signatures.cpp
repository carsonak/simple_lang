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
#include <set>
#include <string>
#include <variant>

namespace slang::sema {
namespace {

using namespace slang::hir;
using diag::Code;

/// @brief Finds a struct whose fields may be stored in another order than declared, in a type that
///        crosses to another language: the other language reads the fields where it declared them.
/// @param mod The module, for its types and structs.
/// @param type A type in the signature of an `extern` function, or a part of one.
/// @param seen The structs looked at so far, which may point to each other.
/// @return The struct, through pointers, arrays and fields, or kInvalidTypeId.
TypeId reorderable_struct(const HirModule& mod, TypeId type, std::set<TypeId>& seen) {
  const auto& kind = mod.types.get(type).kind;
  if (const auto* p = std::get_if<PointerType>(&kind))
    return reorderable_struct(mod, p->pointee, seen);
  if (const auto* a = std::get_if<ArrayType>(&kind))
    return reorderable_struct(mod, a->elem, seen);
  const auto* st = std::get_if<StructType>(&kind);
  if (st == nullptr || !seen.insert(type).second)
    return kInvalidTypeId;
  const HirStruct& hs = mod.structs[st->struct_id];
  if (!hs.keeps_order && !hs.is_packed)
    return type;
  for (const HirStructField& field : hs.fields) {
    if (const TypeId inner = reorderable_struct(mod, field.type, seen); inner != kInvalidTypeId)
      return inner;
  }
  return kInvalidTypeId;
}

/// @brief The widest vectors that every processor has registers for, and the widest numbers of C.
constexpr std::uint32_t kMostBitsInC = 128;

/// @brief Tells whether a value means the same to a C function as to the program.
/// @param mod The module, for its types and structs.
/// @param type The value's type. What a pointer leads to does not count.
/// @param is_part Whether the value is a part of a struct or an array.
/// @return `true` for what C has too: numbers, pointers, and structs and arrays of those.
bool is_known_to_c(const HirModule& mod, TypeId type, bool is_part = false) {
  const auto part_is_known = [&mod](TypeId part) {
    return is_known_to_c(mod, part, true);
  };
  const auto& kind = mod.types.get(type).kind;
  if (const auto* array = std::get_if<ArrayType>(&kind))
    return part_is_known(array->elem);
  if (const auto* vector = std::get_if<SimdType>(&kind)) {
    // For other vectors, and for structs that hold one, C compilers go by their own options
    return !is_part && plain_bits(mod, vector->elem).value_or(0) * vector->lanes == kMostBitsInC;
  }
  if (std::holds_alternative<VoidType>(kind))
    return !is_part;
  if (const auto* structure = std::get_if<StructType>(&kind)) {
    const HirStruct& hs = mod.structs[structure->struct_id];
    if (hs.name == "std.core.String")
      return false;
    if (!hs.is_packed)
      return std::ranges::all_of(hs.fields, part_is_known, &HirStructField::type);
  }
  if (const auto bits = plain_bits(mod, type))
    return *bits <= kMostBitsInC;
  return std::holds_alternative<PointerType>(kind) || std::holds_alternative<RawPtrType>(kind) ||
         std::holds_alternative<CharType>(kind) || std::holds_alternative<NeverType>(kind) ||
         std::holds_alternative<ErrorType>(kind);
}

/// @brief Suggests what to pass instead of a value that C does not know.
/// @param mod The module, for its types.
/// @param type The value's type.
/// @return Text for a hint.
std::string replacement_for(const HirModule& mod, TypeId type) {
  const auto& kind = mod.types.get(type).kind;
  if (std::holds_alternative<VoidType>(kind))
    return "leave the parameter out";
  if (std::holds_alternative<FunctionType>(kind))
    return "C cannot call a function of the program";
  if (std::holds_alternative<StrType>(kind) || std::holds_alternative<SliceType>(kind))
    return "pass the address of the first element as 'RawPtr', and the length";
  return support::format("pass a pointer, '*{}'", mod.types.to_string(type));
}

} // namespace

void check_extern_signature(ModuleAnalyzer& sema, const FnSig& sig) {
  const HirModule& mod = sema.mod_;
  // The runtime is made for the language: it knows a `str` and a `bigint`.
  const bool is_for_the_runtime = sig.ast->name.starts_with("slang_rt_");
  const auto is_nothing = [&mod](TypeId type) {
    return std::holds_alternative<VoidType>(mod.types.get(type).kind);
  };
  const auto check = [&](TypeId type, source::SourceSpan span, bool is_result) {
    std::set<TypeId> seen;
    if (const TypeId reordered = reorderable_struct(mod, type, seen); reordered != kInvalidTypeId) {
      const std::string name = mod.types.to_string(reordered);
      sema.report_once(Code::S0065,
                       support::format("'{}' is passed to another language, but "
                                       "its fields may be stored in any order",
                                       name),
                       span, support::format("mark '{}' with '@[layout(C)]'", name));
    } else if (!is_for_the_runtime && !is_known_to_c(mod, type, !is_result && is_nothing(type))) {
      sema.report_once(Code::S0067,
                       support::format("'{}' cannot be passed to another language by value",
                                       mod.types.to_string(type)),
                       span, replacement_for(mod, type));
    }
  };
  check(sig.ret_type, sig.ast->span, true);
  for (std::size_t i = 0; i < sig.ast->params.size(); ++i)
    check(sig.param_types[i], sig.ast->params[i].span, false);
}

} // namespace slang::sema
