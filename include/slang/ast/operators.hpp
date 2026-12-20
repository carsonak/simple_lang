/// @file
/// @brief AST operator enums and format specifier representation.

#ifndef SLANG_AST_OPERATORS_HPP
#define SLANG_AST_OPERATORS_HPP

#include <cstdint>
#include <optional>
#include <string_view>

#include "slang/source/source_buffer.hpp"

namespace slang::ast {

/// @brief Prefix unary operators supported in expressions.
enum class UnaryOp : std::uint8_t {
    Neg,      ///< `-x` arithmetic negation.
    Pos,      ///< `+x` unary plus.
    BitNot,   ///< `~x` bitwise complement.
    Not,      ///< `not x` logical negation.
    Cor,      ///< `cor call(...)` coroutine spawn.
    Wait,     ///< `wait task` coroutine await.
    Move,     ///< `move x` explicit ownership transfer.
    ChanRecv, ///< `<-ch` channel receive.
};

/// @brief Infix binary operators ordered by precedence.
enum class BinaryOp : std::uint8_t {
    Or,     ///< Logical `or`.
    And,    ///< Logical `and`.
    Eq,     ///< `==` equality.
    Ne,     ///< `!=` inequality.
    Lt,     ///< `<` less-than.
    Le,     ///< `<=` less-or-equal.
    Gt,     ///< `>` greater-than.
    Ge,     ///< `>=` greater-or-equal.
    Order,  ///< `<=>` three-way comparison, an `Ordering`.
    BitOr,  ///< `|` bitwise OR.
    BitXor, ///< `^` bitwise XOR.
    BitAnd, ///< `&` bitwise AND.
    Shl,    ///< `<<` left shift.
    Shr,    ///< `>>` right shift.
    Add,    ///< `+` addition.
    Sub,    ///< `-` subtraction.
    Mul,    ///< `*` multiplication.
    Div,    ///< `/` division.
    Mod,    ///< `%` remainder.
    Pow,    ///< `**` right-associative exponentiation.
};

/// @brief Assignment and compound-assignment operators.
enum class AssignOp : std::uint8_t {
    Assign,    ///< `=`
    AddAssign, ///< `+=`
    SubAssign, ///< `-=`
    MulAssign, ///< `*=`
    DivAssign, ///< `/=`
    ModAssign, ///< `%=`
    PowAssign, ///< `**=`
    AndAssign, ///< `&=`
    OrAssign,  ///< `|=`
    XorAssign, ///< `^=`
    ShlAssign, ///< `<<=`
    ShrAssign, ///< `>>=`
};

/// @brief Returns the operator that a compound assignment applies.
/// @param op Any operator except AssignOp::Assign.
/// @return `Add` for `+=`, and so on.
[[nodiscard]] constexpr BinaryOp compound_operator(AssignOp op) noexcept
{
    switch (op) {
    case AssignOp::Assign:
    case AssignOp::AddAssign: return BinaryOp::Add;
    case AssignOp::SubAssign: return BinaryOp::Sub;
    case AssignOp::MulAssign: return BinaryOp::Mul;
    case AssignOp::DivAssign: return BinaryOp::Div;
    case AssignOp::ModAssign: return BinaryOp::Mod;
    case AssignOp::PowAssign: return BinaryOp::Pow;
    case AssignOp::AndAssign: return BinaryOp::BitAnd;
    case AssignOp::OrAssign: return BinaryOp::BitOr;
    case AssignOp::XorAssign: return BinaryOp::BitXor;
    case AssignOp::ShlAssign: return BinaryOp::Shl;
    case AssignOp::ShrAssign: return BinaryOp::Shr;
    }
    return BinaryOp::Add;
}

/// @brief Converts a UnaryOp to its canonical operator spelling.
/// @param op Unary operator enum value.
/// @return Static string view naming @p op.
[[nodiscard]] std::string_view to_string(UnaryOp op) noexcept;

/// @brief Converts a BinaryOp to its canonical operator spelling.
/// @param op Binary operator enum value.
/// @return Static string view naming @p op.
[[nodiscard]] std::string_view to_string(BinaryOp op) noexcept;

/// @brief Converts an AssignOp to its canonical operator spelling.
/// @param op Assignment operator enum value.
/// @return Static string view naming @p op.
[[nodiscard]] std::string_view to_string(AssignOp op) noexcept;

/// @brief Parsed format specifier from an `f"{expr:spec}"` interpolation.
struct FormatSpec {
    std::string_view raw;                 ///< Raw unparsed specifier text after `:`.
    source::SourceSpan span;              ///< Where it stands.
    std::uint32_t fill = ' ';             ///< Padding fill character.
    char align = '\0';                    ///< Optional alignment (`'<'`, `'>'`, `'^'`).
    char sign = '\0';                     ///< Optional sign specifier (`'+'`, `'-'`, `' '`).
    bool alternate = false;               ///< `#` alternate prefix (`0x`, `0b`, `0o`, `0z`).
    bool zero_pad = false;                ///< `0` zero-padding flag.
    std::optional<std::uint32_t> width = std::nullopt;     ///< Minimum field width.
    std::optional<std::uint32_t> precision = std::nullopt; ///< Fractional precision (`.N`).
    char type = '\0';                     ///< Format conversion (`'d'`, `'x'`, `'X'`, `'b'`, `'o'`, `'z'`, `'f'`, `'e'`, `'s'`).
};

} // namespace slang::ast

#endif // SLANG_AST_OPERATORS_HPP
