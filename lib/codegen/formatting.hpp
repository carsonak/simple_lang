/// @file
/// @brief String formatting and `repr`/`fmt` emission.

#ifndef SLANG_LIB_CODEGEN_FORMATTING_HPP
#define SLANG_LIB_CODEGEN_FORMATTING_HPP

#include "emitter_state.hpp"
#include "slang/hir/expressions.hpp"
#include "slang/hir/module.hpp"

#include <llvm/IR/BasicBlock.h>
#include <llvm/IR/Function.h>
#include <llvm/IR/Value.h>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace slang::codegen {

class IrEmitter;

/// @brief String formatting and `repr`/`fmt` emission.
class Formatting {
public:
    /// @brief Constructs the emitter part.
    /// @param emitter Owning IR emitter.
    explicit Formatting(IrEmitter& emitter) : e_(emitter) {}

    /// @brief Calls a method of `std.core.FmtBuf`.
    /// @param method Its name.
    /// @param args The buffer and what is written.
    void emit_buf_call(std::string_view method,
                       std::initializer_list<llvm::Value*> args);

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
    bool emit_number_fmt(llvm::Value* buf, llvm::Value* val, TypeId ty,
                         const ast::FormatSpec* spec);

    /// @brief Appends the value of `{value:spec}`.
    /// @param buf Format buffer.
    /// @param val Value.
    /// @param ty Its type, which understands @p spec.
    /// @param spec How to show it, or null.
    void emit_format_part(llvm::Value* buf, llvm::Value* val, TypeId ty,
                          const ast::FormatSpec* spec);

    /// @brief Appends a value in the way of its type.
    /// @param buf Format buffer.
    /// @param val Value.
    /// @param ty Its type.
    /// @param as_code Whether to write it as in a program.
    void emit_value_to_fmt_buf(llvm::Value* buf, llvm::Value* val, TypeId ty,
                               bool as_code);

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
    /// @return `void (ptr value, ptr buf, i32 repr)`. `repr` asks for the value
    ///         as it is written in a program.
    llvm::Function* formatter(TypeId ty);

    /// @brief Calls the type's own `fmt` or `repr`.
    /// @param place Address of the value.
    /// @param buf Format buffer.
    /// @param repr Whether `repr` is wanted, an `i32`.
    /// @param type_name Canonical name of the struct or enum.
    /// @return `false` when the caller has to write the parts itself.
    bool emit_custom_fmt(llvm::Value* place, llvm::Value* buf,
                         llvm::Value* repr, const std::string& type_name);

    /// @brief Formats a struct field by field.
    /// @param buf Input parameter.
    /// @param place Input parameter.
    /// @param st Input parameter.
    /// @param type_id Input parameter.
    void emit_struct_fmt(llvm::Value* buf, llvm::Value* place,
                         const StructType& st, TypeId type_id);

    /// @brief Formats an enum by variant.
    /// @param buf Input parameter.
    /// @param place Input parameter.
    /// @param et Input parameter.
    /// @param type_id Input parameter.
    void emit_enum_fmt(llvm::Value* buf, llvm::Value* place,
                       const EnumType& et, TypeId type_id);

    /// @brief Formats the elements of an array or slice in a loop.
    /// @param buf Format buffer.
    /// @param first Address of the first element.
    /// @param count Number of elements, an `i64`.
    /// @param elem Type of an element.
    void emit_elements_fmt(llvm::Value* buf, llvm::Value* first,
                           llvm::Value* count, TypeId elem);

    /// @brief Formats what a union holds.
    /// @param buf Input parameter.
    /// @param place Input parameter.
    /// @param ty Input parameter.
    /// @param type Input parameter.
    /// @param repr Input parameter.
    void emit_union_fmt(llvm::Value* buf, llvm::Value* place, TypeId ty,
                        const UnionType& type, llvm::Value* repr);

    /// @brief Formats the value at an address.
    /// @param buf Format buffer.
    /// @param place Address of the value.
    /// @param ty Type of the value.
    /// @param repr Whether to write it as in a program, an `i32`.
    void emit_place_fmt(llvm::Value* buf, llvm::Value* place, TypeId ty,
                        llvm::Value* repr);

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
    IrEmitter& e_;
};

} // namespace slang::codegen

#endif // SLANG_LIB_CODEGEN_FORMATTING_HPP
