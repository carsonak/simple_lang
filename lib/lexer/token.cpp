/// @file
/// @brief Implementation of TokenKind naming and Token formatting.

#include "slang/lexer/token.hpp"

#include <format>

namespace slang::lexer {

std::string_view to_string(TokenKind kind) noexcept
{
    switch (kind) {
    case TokenKind::EndOfFile: return "EOF";
    case TokenKind::Invalid: return "INVALID";
    case TokenKind::CommentLine: return "COMMENT_LINE";
    case TokenKind::CommentBlock: return "COMMENT_BLOCK";
    case TokenKind::Identifier: return "ID";
    case TokenKind::Integer: return "NUM";
    case TokenKind::String: return "STRING";
    case TokenKind::KwBreak: return "KW_BREAK";
    case TokenKind::KwElif: return "KW_ELIF";
    case TokenKind::KwElse: return "KW_ELSE";
    case TokenKind::KwExit: return "KW_EXIT";
    case TokenKind::KwFalse: return "KW_FALSE";
    case TokenKind::KwFor: return "KW_FOR";
    case TokenKind::KwFun: return "KW_FUN";
    case TokenKind::KwIf: return "KW_IF";
    case TokenKind::KwIn: return "KW_IN";
    case TokenKind::KwReturn: return "KW_RETURN";
    case TokenKind::KwTrue: return "KW_TRUE";
    case TokenKind::KwAnd: return "KW_AND";
    case TokenKind::KwOr: return "KW_OR";
    case TokenKind::KwNot: return "KW_NOT";
    case TokenKind::Plus: return "OP_ADD";
    case TokenKind::Minus: return "OP_SUB";
    case TokenKind::Star: return "OP_MUL";
    case TokenKind::Slash: return "OP_DIV";
    case TokenKind::Percent: return "OP_MOD";
    case TokenKind::Caret: return "OP_POW";
    case TokenKind::Equal: return "ASSIGN";
    case TokenKind::EqualEqual: return "OP_EQ";
    case TokenKind::BangEqual: return "OP_NE";
    case TokenKind::Less: return "OP_LT";
    case TokenKind::LessEqual: return "OP_LE";
    case TokenKind::Greater: return "OP_GT";
    case TokenKind::GreaterEqual: return "OP_GE";
    case TokenKind::PlusEqual: return "ASSIGN_ADD";
    case TokenKind::MinusEqual: return "ASSIGN_SUB";
    case TokenKind::StarEqual: return "ASSIGN_MUL";
    case TokenKind::SlashEqual: return "ASSIGN_DIV";
    case TokenKind::PercentEqual: return "ASSIGN_MOD";
    case TokenKind::CaretEqual: return "ASSIGN_POW";
    case TokenKind::Dot: return "OP_ACCESS";
    case TokenKind::LParen: return "SYM_PAREN_L";
    case TokenKind::RParen: return "SYM_PAREN_R";
    case TokenKind::LBrace: return "SYM_CURLY_L";
    case TokenKind::RBrace: return "SYM_CURLY_R";
    case TokenKind::LBracket: return "SYM_SQUARE_L";
    case TokenKind::RBracket: return "SYM_SQUARE_R";
    case TokenKind::Comma: return "SYM_COMMA";
    case TokenKind::Semicolon: return "SYM_SEMICOLON";
    case TokenKind::Backslash: return "SYM_BSLASH";
    }
    return "INVALID";
}

std::string format_token(const Token& token)
{
    const auto line = token.span.start.line;
    const auto col = token.span.start.column;
    const auto kind = to_string(token.kind);

    if (token.kind == TokenKind::Identifier ||
        token.kind == TokenKind::Integer ||
        token.kind == TokenKind::CommentLine ||
        token.kind == TokenKind::CommentBlock) {
        return std::format(":{}:{} {} = {}", line, col, kind, token.lexeme);
    }
    if (token.kind == TokenKind::String)
        return std::format(":{}:{} {} = \"{}\"", line, col, kind, token.lexeme);

    return std::format(":{}:{} {}", line, col, kind);
}

} // namespace slang::lexer
