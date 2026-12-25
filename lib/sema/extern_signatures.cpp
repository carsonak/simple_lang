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

/// @brief Reports a value that does not mean the same to a C function as to the program.
/// @param sema Owning semantic analyzer.
/// @param type The value's type.
/// @param span Where to report it.
/// @param may_be_nothing Whether there may be no value.
/// @param is_for_the_runtime Whether the function is made for the language: the runtime knows a
/// `str`
///        and a `bigint`.
/// @return Whether the value is right.
bool check_value(ModuleAnalyzer& sema, TypeId type, source::SourceSpan span, bool may_be_nothing,
                 bool is_for_the_runtime = false) {
  const HirModule& mod = sema.mod_;
  std::set<TypeId> seen;
  if (const TypeId reordered = reorderable_struct(mod, type, seen); reordered != kInvalidTypeId) {
    const std::string name = mod.types.to_string(reordered);
    sema.report_once(Code::S0065,
                     support::format("'{}' is passed to another language, but "
                                     "its fields may be stored in any order",
                                     name),
                     span, support::format("mark '{}' with '@[layout(C)]'", name));
    return false;
  }
  const bool is_nothing = std::holds_alternative<VoidType>(mod.types.get(type).kind);
  if (is_for_the_runtime || (is_nothing ? may_be_nothing : is_known_to_c(mod, type)))
    return true;
  sema.report_once(Code::S0067,
                   support::format("'{}' cannot be passed to another language by value",
                                   mod.types.to_string(type)),
                   span, replacement_for(mod, type));
  return false;
}

/// @brief Finds the type that a value gets before it goes to the `...` of a C function.
/// @param sema Owning semantic analyzer.
/// @param type The value's type, which C knows.
/// @return The type of C's rules, which can be the same.
TypeId promoted_type(ModuleAnalyzer& sema, TypeId type) {
  TypeTable& types = sema.mod_.types;
  if (type == types.f32_ty())
    return types.f64_ty();
  const std::uint32_t int_bits = sema.target_info_.c_int_bits;
  const auto& kind = types.get(type).kind;
  const auto* with_sign = std::get_if<SignedIntType>(&kind);
  const auto* without = std::get_if<UnsignedIntType>(&kind);
  // An int holds every value of a narrower type, with or without a sign
  if (type == types.bool_ty() || (with_sign != nullptr && with_sign->bits < int_bits) ||
      (without != nullptr && without->bits < int_bits))
    return types.intern_signed(int_bits);
  return type;
}

} // namespace

void check_extern_signature(ModuleAnalyzer& sema, const FnSig& sig) {
  const bool is_for_the_runtime = sig.ast->name.starts_with("slang_rt_");
  (void)check_value(sema, sig.ret_type, sig.ast->span, true, is_for_the_runtime);
  for (std::size_t i = 0; i < sig.ast->params.size(); ++i)
    (void)check_value(sema, sig.param_types[i], sig.ast->params[i].span, false, is_for_the_runtime);
}

std::unique_ptr<hir::HirExpr> as_variadic_argument(ModuleAnalyzer& sema,
                                                   std::unique_ptr<hir::HirExpr> arg) {
  const auto& kind = sema.mod_.types.get(arg->type).kind;
  if (std::holds_alternative<ErrorType>(kind))
    return arg;
  if (std::holds_alternative<ArrayType>(kind)) {
    sema.report_once(Code::S0067,
                     support::format("'{}' cannot be passed to another language by value",
                                     sema.mod_.types.to_string(arg->type)),
                     arg->span,
                     "pass the address of the first element as 'RawPtr', and the length");
    return arg;
  }
  if (!check_value(sema, arg->type, arg->span, false))
    return arg;
  const TypeId type = promoted_type(sema, arg->type);
  if (type == arg->type)
    return arg;
  const source::SourceSpan span = arg->span;
  return std::make_unique<HirExpr>(
      HirExpr{.type = type, .span = span, .kind = HirCast{.operand = std::move(arg)}});
}

} // namespace slang::sema
