/// @file
/// @brief Implementation of TokenKind naming and Token formatting.

#include "slang/lexer/token.hpp"

#include "slang/support/format.hpp"

namespace slang::lexer {

std::string_view to_string(TokenKind kind) noexcept
{
    switch (kind) {
    case TokenKind::EndOfFile: return "EOF";
    case TokenKind::Invalid: return "INVALID";
    case TokenKind::CommentLine: return "COMMENT_LINE";
    case TokenKind::CommentBlock: return "COMMENT_BLOCK";
    case TokenKind::DocCommentLine: return "DOC_COMMENT_LINE";
    case TokenKind::DocCommentBlock: return "DOC_COMMENT_BLOCK";
    case TokenKind::Identifier: return "ID";
    case TokenKind::Integer: return "NUM";
    case TokenKind::Float: return "FLOAT";
    case TokenKind::Char: return "CHAR";
    case TokenKind::String: return "STRING";
    case TokenKind::ByteString: return "BYTE_STRING";
    case TokenKind::FStringStart: return "FSTRING_START";
    case TokenKind::FStringText: return "FSTRING_TEXT";
    case TokenKind::FStringExprStart: return "FSTRING_EXPR_START";
    case TokenKind::FStringFormatSpec: return "FSTRING_FORMAT_SPEC";
    case TokenKind::FStringExprEnd: return "FSTRING_EXPR_END";
    case TokenKind::FStringEnd: return "FSTRING_END";
    case TokenKind::KwAnd: return "KW_AND";
    case TokenKind::KwAs: return "KW_AS";
    case TokenKind::KwBreak: return "KW_BREAK";
    case TokenKind::KwConst: return "KW_CONST";
    case TokenKind::KwContinue: return "KW_CONTINUE";
    case TokenKind::KwCor: return "KW_COR";
    case TokenKind::KwElif: return "KW_ELIF";
    case TokenKind::KwElse: return "KW_ELSE";
    case TokenKind::KwEnum: return "KW_ENUM";
    case TokenKind::KwFalse: return "KW_FALSE";
    case TokenKind::KwFinally: return "KW_FINALLY";
    case TokenKind::KwFor: return "KW_FOR";
    case TokenKind::KwFun: return "KW_FUN";
    case TokenKind::KwOp: return "KW_OP";
    case TokenKind::KwIf: return "KW_IF";
    case TokenKind::KwImport: return "KW_IMPORT";
    case TokenKind::KwInterface: return "KW_INTERFACE";
    case TokenKind::KwMatch: return "KW_MATCH";
    case TokenKind::KwMove: return "KW_MOVE";
    case TokenKind::KwMut: return "KW_MUT";
    case TokenKind::KwNot: return "KW_NOT";
    case TokenKind::KwOr: return "KW_OR";
    case TokenKind::KwPacked: return "KW_PACKED";
    case TokenKind::KwPub: return "KW_PUB";
    case TokenKind::KwRegion: return "KW_REGION";
    case TokenKind::KwReturn: return "KW_RETURN";
    case TokenKind::KwSelf: return "KW_SELF";
    case TokenKind::KwSelfType: return "KW_SELF_TYPE";
    case TokenKind::KwStruct: return "KW_STRUCT";
    case TokenKind::KwThen: return "KW_THEN";
    case TokenKind::KwTrue: return "KW_TRUE";
    case TokenKind::KwType: return "KW_TYPE";
    case TokenKind::KwVar: return "KW_VAR";
    case TokenKind::KwWait: return "KW_WAIT";
    case TokenKind::KwYield: return "KW_YIELD";
    case TokenKind::Plus: return "OP_ADD";
    case TokenKind::Minus: return "OP_SUB";
    case TokenKind::Star: return "OP_MUL";
    case TokenKind::StarStar: return "OP_POW";
    case TokenKind::Slash: return "OP_DIV";
    case TokenKind::Percent: return "OP_MOD";
    case TokenKind::Amp: return "OP_BIT_AND";
    case TokenKind::Pipe: return "OP_BIT_OR";
    case TokenKind::Caret: return "OP_BIT_XOR";
    case TokenKind::Tilde: return "OP_BIT_NOT";
    case TokenKind::LessLess: return "OP_SHL";
    case TokenKind::GreaterGreater: return "OP_SHR";
    case TokenKind::Equal: return "ASSIGN";
    case TokenKind::EqualEqual: return "OP_EQ";
    case TokenKind::BangEqual: return "OP_NE";
    case TokenKind::Less: return "OP_LT";
    case TokenKind::LessEqual: return "OP_LE";
    case TokenKind::Spaceship: return "OP_SPACESHIP";
    case TokenKind::Greater: return "OP_GT";
    case TokenKind::GreaterEqual: return "OP_GE";
    case TokenKind::PlusEqual: return "ASSIGN_ADD";
    case TokenKind::MinusEqual: return "ASSIGN_SUB";
    case TokenKind::StarEqual: return "ASSIGN_MUL";
    case TokenKind::StarStarEqual: return "ASSIGN_POW";
    case TokenKind::SlashEqual: return "ASSIGN_DIV";
    case TokenKind::PercentEqual: return "ASSIGN_MOD";
    case TokenKind::AmpEqual: return "ASSIGN_BIT_AND";
    case TokenKind::PipeEqual: return "ASSIGN_BIT_OR";
    case TokenKind::CaretEqual: return "ASSIGN_BIT_XOR";
    case TokenKind::LessLessEqual: return "ASSIGN_SHL";
    case TokenKind::GreaterGreaterEqual: return "ASSIGN_SHR";
    case TokenKind::Arrow: return "SYM_ARROW";
    case TokenKind::FatArrow: return "SYM_FAT_ARROW";
    case TokenKind::LeftArrow: return "OP_LEFT_ARROW";
    case TokenKind::GenericOpen: return "SYM_GENERIC_L";
    case TokenKind::DotLBrace: return "SYM_DOT_LBRACE";
    case TokenKind::DotDot: return "OP_DOTDOT";
    case TokenKind::DotDotDot: return "OP_DOTDOTDOT";
    case TokenKind::Dot: return "OP_ACCESS";
    case TokenKind::Colon: return "SYM_COLON";
    case TokenKind::Question: return "OP_TRY";
    case TokenKind::At: return "SYM_AT";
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
        token.kind == TokenKind::Integer || token.kind == TokenKind::Float ||
        token.kind == TokenKind::CommentLine ||
        token.kind == TokenKind::CommentBlock ||
        token.kind == TokenKind::DocCommentLine ||
        token.kind == TokenKind::DocCommentBlock ||
        token.kind == TokenKind::FStringFormatSpec) {
        return support::format(":{}:{} {} = {}", line, col, kind, token.lexeme);
    }
    if (token.kind == TokenKind::String || token.kind == TokenKind::FStringText)
        return support::format(":{}:{} {} = \"{}\"", line, col, kind, token.lexeme);
    if (token.kind == TokenKind::Char)
        return support::format(":{}:{} {} = '{}'", line, col, kind, token.lexeme);

    return support::format(":{}:{} {}", line, col, kind);
}

} // namespace slang::lexer
