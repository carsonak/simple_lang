/// @file
/// @brief String formatting and `repr`/`fmt` emission.

#ifndef SLANG_LIB_CODEGEN_FORMATTING_HPP
#define SLANG_LIB_CODEGEN_FORMATTING_HPP

#include "emitter_state.hpp"

#include "slang/hir/expressions.hpp"
#include "slang/hir/module.hpp"

#include <llvm/ADT/STLFunctionalExtras.h>
#include <llvm/IR/BasicBlock.h>
#include <llvm/IR/Function.h>
#include <llvm/IR/Value.h>

#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace slang::codegen {

class IrEmitter;

/// @brief How a value is shown. The bits can be combined.
enum class Shown : std::uint32_t {
  Plain = 0,  ///< For people: `text`, `[1, 2]`.
  Part = 1,   ///< Inside another value, where text has quotes and a cycle of pointers must end.
  AsCode = 2, ///< As a program writes it: `collections.Vec![i64].from([1, 2])`.
};

/// @brief String formatting and `repr`/`fmt` emission.
class Formatting {
public:
  /// @brief Constructs the emitter part.
  /// @param emitter Owning IR emitter.
  explicit Formatting(IrEmitter& emitter) : e_(emitter) {}

  /// @brief Calls a method of `std.core.FmtBuf`.
  /// @param method Its name.
  /// @param args The buffer and what is written.
  void emit_buf_call(std::string_view method, std::initializer_list<llvm::Value*> args);

  /// @brief Appends a fixed text.
  /// @param buf Input parameter.
  /// @param text Input parameter.
  void emit_append_cstr(llvm::Value* buf, std::string_view text);

  /// @brief Creates the constant that tells the runtime how to show a value.
  /// @param spec Specification, or null for none.
  /// @return Address of a SlangFmtSpec, or a null pointer.
  llvm::Constant* format_spec(const ast::FormatSpec* spec);

  /// @brief Appends a number.
  /// @param buf Format buffer.
  /// @param val Value.
  /// @param ty Its type.
  /// @param spec How to show it, or null.
  /// @return `false` when the type is not a number; nothing is written then.
  bool emit_number_fmt(llvm::Value* buf, llvm::Value* val, TypeId ty, const ast::FormatSpec* spec);

  /// @brief Appends the value of `{value:spec}`.
  /// @param buf Format buffer.
  /// @param val Value.
  /// @param ty Its type, which understands @p spec.
  /// @param spec How to show it, or null.
  void emit_format_part(llvm::Value* buf, llvm::Value* val, TypeId ty, const ast::FormatSpec* spec);

  /// @brief Appends a value in the way of its type.
  /// @param buf Format buffer.
  /// @param val Value.
  /// @param ty Its type.
  /// @param shown How to show it.
  void emit_value_to_fmt_buf(llvm::Value* buf, llvm::Value* val, TypeId ty, Shown shown);

  /// @brief Appends a value in the way of its type.
  /// @param buf Format buffer.
  /// @param val Value.
  /// @param ty Its type.
  /// @param shown Bits of `Shown`, an `i32`.
  void emit_value_to_fmt_buf(llvm::Value* buf, llvm::Value* val, TypeId ty, llvm::Value* shown);

  /// @brief Appends an address and the value there: `0x7ffd3a10 -> 5`.
  /// @param buf Format buffer.
  /// @param val A pointer, or a value whose type has `op deref`.
  /// @param ty Its type.
  void emit_address_fmt(llvm::Value* buf, llvm::Value* val, TypeId ty);

  /// @brief Appends the parts of a format string.
  /// @param buf Input parameter.
  /// @param f Input parameter.
  void emit_format_parts(llvm::Value* buf, const HirFormatExpr& f);

  /// @brief Whether a value in a format string is, or takes, a format buffer.
  /// @param f Format string.
  /// @return `true` when writing its parts one by one could mix two texts.
  [[nodiscard]] bool uses_buffer(const HirFormatExpr& f) const;

  /// @brief Makes the buffer of a call that prints, or of a message.
  /// @return Buffer, which is destroyed with the statement.
  llvm::AllocaInst* begin_print();

  /// @brief Writes a buffer out and empties it.
  /// @param buf Buffer from begin_print().
  /// @param newline Whether a line break follows.
  /// @param to_stderr Whether it goes to stderr instead of stdout.
  void end_print(llvm::Value* buf, bool newline, bool to_stderr);

  /// @brief Whether a type is formatted by a function of its own.
  /// @param ty Type of the value.
  /// @return Emitted value or status.
  [[nodiscard]] bool is_formatted_in_parts(TypeId ty) const;

  /// @brief Returns the function that formats values of a type made of parts.
  /// @param ty Type for which is_formatted_in_parts() holds.
  /// @return `void (ptr value, ptr buf, i32 shown)`, with the bits of `Shown`.
  llvm::Function* formatter(TypeId ty);

  /// @brief Formats a struct or an enum: with its `fmt` or `repr`, as what its `op deref` refers
  /// to,
  ///        or part by part.
  /// @param place Address of the value.
  /// @param buf Format buffer.
  /// @param shown Bits of `Shown`, an `i32`.
  /// @param ty Its type.
  void emit_nominal_fmt(llvm::Value* place, llvm::Value* buf, llvm::Value* shown, TypeId ty);

  /// @brief Formats a struct field by field.
  /// @param buf Format buffer.
  /// @param place Address of the value.
  /// @param st Its type.
  /// @param type_id The same type in the table.
  /// @param shown Bits of `Shown`, an `i32`.
  void emit_struct_fmt(llvm::Value* buf, llvm::Value* place, const StructType& st, TypeId type_id,
                       llvm::Value* shown);

  /// @brief Formats an enum by variant.
  /// @param buf Format buffer.
  /// @param place Address of the value.
  /// @param et Its type.
  /// @param type_id The same type in the table.
  /// @param shown Bits of `Shown`, an `i32`.
  void emit_enum_fmt(llvm::Value* buf, llvm::Value* place, const EnumType& et, TypeId type_id,
                     llvm::Value* shown);

  /// @brief Formats the elements of an array or slice in a loop.
  /// @param buf Format buffer.
  /// @param first Address of the first element.
  /// @param count Number of elements, a `usize`.
  /// @param elem Type of an element.
  /// @param shown Bits of `Shown` for the whole list, an `i32`.
  void emit_elements_fmt(llvm::Value* buf, llvm::Value* first, llvm::Value* count, TypeId elem,
                         llvm::Value* shown);

  /// @brief Formats what a union holds.
  /// @param buf Input parameter.
  /// @param place Input parameter.
  /// @param ty Input parameter.
  /// @param type Input parameter.
  /// @param shown Bits of `Shown`, an `i32`.
  void emit_union_fmt(llvm::Value* buf, llvm::Value* place, TypeId ty, const UnionType& type,
                      llvm::Value* shown);

  /// @brief Formats the value at an address.
  /// @param buf Format buffer.
  /// @param place Address of the value.
  /// @param ty Type of the value.
  /// @param shown Bits of `Shown`, an `i32`.
  void emit_place_fmt(llvm::Value* buf, llvm::Value* place, TypeId ty, llvm::Value* shown);

  /// @brief Makes the `i32` for a way to show a value.
  /// @param shown The way.
  /// @return The constant.
  [[nodiscard]] llvm::Constant* shown_as(Shown shown) const;

  /// @brief Creates the function through which an `Any` formats a type.
  /// @param ty Type held by the `Any`.
  /// @return Function as from formatter().
  llvm::Function* any_formatter(TypeId ty);

  /// @brief `emit_format_expr`.
  /// @param f Input parameter.
  /// @return Emitted value or status.
  llvm::Value* emit_format_expr(const HirFormatExpr& f);

  /// @brief Emits `print`, `dbg`, and writing to a format buffer.
  /// @return Nothing when @p call is none of them.
  /// @param call Input parameter.
  std::optional<llvm::Value*> emit_print_call(const HirCall& call);

  /// @brief Returns the `String` that a view, or a slice of one, looks into.
  /// @param expr Input parameter.
  /// @return Emitted value or status.
  static const HirExpr* viewed_string(const HirExpr& expr);

  /// @brief Lends the content of the `String` at @p place as a `str`.
  /// @param place Input parameter.
  /// @return Emitted value or status.
  llvm::Value* emit_string_view(llvm::Value* place);

  /// @brief Evaluates a `String`, and lends its content as a `str`.
  /// @param string Input parameter.
  /// @return Emitted value or status.
  llvm::Value* emit_string_lend(const HirExpr& string);

  /// @brief Emits `panic(msg)`.
  /// @param call Call expression.
  void emit_panic_call(const HirCall& call);

  /// @brief Emits `assert(cond)` or `check(cond)`.
  /// @param call Call expression.
  void emit_assert_call(const HirCall& call);

private:
  /// @brief A type whose values stand for another one: `Rc![T]`, `Owned![T]`, a guard of a lock.
  struct Holder {
    std::string deref; ///< Name of its `op deref`.
    TypeId pointee;    ///< Type that it refers to.
    bool is_shared;    ///< Whether others may refer to the same value.
  };

  /// @brief Finds the `op deref` of a type.
  /// @param ty Any type.
  /// @return Nothing when it has none.
  [[nodiscard]] std::optional<Holder> holder_of(TypeId ty) const;

  /// @brief Whether values of a type can lead back to themselves through pointers or shared owners,
  ///        as in a list whose end refers to its start.
  /// @param start The type.
  [[nodiscard]] bool leads_back(TypeId start) const;

  /// @brief Appends the value behind a pointer; its address where that could go on forever.
  /// @param buf Format buffer.
  /// @param pointer Address, with the table of its methods for an interface.
  /// @param pointee Type of the value.
  /// @param shown Bits of `Shown`, an `i32`.
  void emit_target_fmt(llvm::Value* buf, llvm::Value* pointer, TypeId pointee, llvm::Value* shown);

  /// @brief Appends a `str`, with quotes unless it is shown plain.
  /// @param buf Format buffer.
  /// @param text The `str`.
  /// @param shown Bits of `Shown`, an `i32`.
  void emit_text_fmt(llvm::Value* buf, llvm::Value* text, llvm::Value* shown);

  /// @brief Appends the name of a struct or enum: `Pair`, or `app.Pair![i64, str]` as code.
  /// @param buf Format buffer.
  /// @param ty The type.
  /// @param shown Bits of `Shown`, an `i32`.
  void emit_type_name(llvm::Value* buf, TypeId ty, llvm::Value* shown);

  /// @brief Calls a method that the language calls by itself.
  /// @param name Name of the function.
  /// @param args Its arguments.
  /// @return What it returns.
  llvm::Value* emit_method_call(const std::string& name, std::vector<llvm::Value*> args);

  /// @brief Returns the bits for the parts of a value.
  /// @param shown Bits of `Shown` for the whole value, an `i32`.
  llvm::Value* shown_as_part(llvm::Value* shown);

  /// @brief Emits one of two ways to show a value, or a branch when only the running program knows.
  /// @param shown Bits of `Shown`, an `i32`.
  /// @param ways The bits asked for.
  /// @param then Emits what is done when one of them is set.
  /// @param otherwise Emits what is done when none is.
  void emit_if_shown(llvm::Value* shown, std::initializer_list<Shown> ways,
                     llvm::function_ref<void()> then, llvm::function_ref<void()> otherwise);

  IrEmitter& e_;
};

} // namespace slang::codegen

#endif // SLANG_LIB_CODEGEN_FORMATTING_HPP
