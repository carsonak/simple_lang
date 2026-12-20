/// @file
/// @brief Words, comments, operators, and the loop that yields tokens.

#include "slang/lexer/lexer.hpp"

#include "characters.hpp"
#include "unicode.hpp"
#include "slang/support/format.hpp"
#include "slang/support/logger.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include "slang/diag/codes.hpp"

namespace slang::lexer {

using diag::Code;

namespace {

/// @brief A reserved word and its token.
struct Entry {
    std::string_view word; ///< Spelling.
    TokenKind kind;       ///< Token it makes.
};
// Sorted strictly in ASCII lexicographic order for O(log K) binary search.
constexpr std::array<Entry, 35> kKeywords = {{
    {"Self", TokenKind::KwSelfType},
    {"and", TokenKind::KwAnd},
    {"as", TokenKind::KwAs},
    {"break", TokenKind::KwBreak},
    {"const", TokenKind::KwConst},
    {"continue", TokenKind::KwContinue},
    {"cor", TokenKind::KwCor},
    {"else", TokenKind::KwElse},
    {"enum", TokenKind::KwEnum},
    {"false", TokenKind::KwFalse},
    {"finally", TokenKind::KwFinally},
    {"fits", TokenKind::KwFits},
    {"for", TokenKind::KwFor},
    {"fun", TokenKind::KwFun},
    {"if", TokenKind::KwIf},
    {"import", TokenKind::KwImport},
    {"interface", TokenKind::KwInterface},
    {"match", TokenKind::KwMatch},
    {"move", TokenKind::KwMove},
    {"mut", TokenKind::KwMut},
    {"not", TokenKind::KwNot},
    {"op", TokenKind::KwOp},
    {"or", TokenKind::KwOr},
    {"packed", TokenKind::KwPacked},
    {"pub", TokenKind::KwPub},
    {"region", TokenKind::KwRegion},
    {"return", TokenKind::KwReturn},
    {"self", TokenKind::KwSelf},
    {"struct", TokenKind::KwStruct},
    {"then", TokenKind::KwThen},
    {"true", TokenKind::KwTrue},
    {"type", TokenKind::KwType},
    {"var", TokenKind::KwVar},
    {"wait", TokenKind::KwWait},
    {"yield", TokenKind::KwYield},
}};

static_assert(std::ranges::is_sorted(
    kKeywords, [](const Entry& a, const Entry& b) { return a.word < b.word; }));


/// @brief The spellings of kKeywords, in the same order.
constexpr auto kKeywordWords = [] {
    std::array<std::string_view, kKeywords.size()> words{};
    for (std::size_t i = 0; i < kKeywords.size(); ++i)
        words[i] = kKeywords[i].word;
    return words;
}();

/// @brief Maps a scanned identifier spelling to its keyword TokenKind if reserved.
/// @param text Identifier text.
/// @return Matching keyword TokenKind, or TokenKind::Identifier.
TokenKind classify_keyword(std::string_view text) noexcept
{
    const auto it = std::ranges::lower_bound(
        kKeywords, text, {}, &Entry::word);
    if (it != kKeywords.end() && it->word == text)
        return it->kind;
    return TokenKind::Identifier;
}

} // namespace

std::span<const std::string_view> keywords() noexcept
{
    return kKeywordWords;
}

Lexer::Lexer(const source::SourceBuffer& buffer, diag::DiagnosticEngine& diag,
             support::Logger* logger, LexerOptions options) noexcept
    : reader_(buffer), diag_(diag), logger_(logger), options_(options)
{
}

void Lexer::skip_whitespace()
{
    while (auto ch = reader_.peek()) {
        if (*ch == ' ' || *ch == '\t' || *ch == '\r' || *ch == '\n' ||
            *ch == '\v' || *ch == '\f') {
            reader_.advance();
        } else {
            break;
        }
    }
}

Token Lexer::make_token(TokenKind kind, source::SourceLocation start,
                        std::string lexeme)
{
    const std::size_t end_off = reader_.location().offset;
    const std::size_t len = end_off > start.offset ? (end_off - start.offset) : 1;
    Token tok{
        .kind = kind,
        .lexeme = std::move(lexeme),
        .span = source::SourceSpan{start, len},
    };
    if (logger_ != nullptr) {
        logger_->log_lazy(support::LogLevel::Trace,
                          support::LogCategory::Lexer,
                          [&tok]() { return format_token(tok); });
    }
    return tok;
}

Token Lexer::lex_comment_line(source::SourceLocation start)
{
    // `///` (not `////`) is preserved as a doc-comment line.
    bool is_doc = false;
    if (reader_.peek() == '/' && reader_.peek(1) != '/') {
        reader_.advance();
        is_doc = true;
    }

    std::string body;
    while (auto ch = reader_.peek()) {
        if (*ch == '\n')
            break;
        if (*ch == '\r' && reader_.peek(1) == '\n')
            break;
        body.push_back(*reader_.advance());
    }
    return make_token(is_doc ? TokenKind::DocCommentLine
                             : TokenKind::CommentLine,
                      start, std::move(body));
}

Token Lexer::lex_comment_block(source::SourceLocation start)
{
    // `/**` (not `/**/` or `/***`) opens a doc-comment block while still
    // tracking arbitrary nested `/* ... */` depth.
    bool is_doc = false;
    if (reader_.peek() == '*' && reader_.peek(1) != '*' &&
        reader_.peek(1) != '/') {
        reader_.advance();
        is_doc = true;
    }

    std::string body;
    int depth = 1;

    while (depth > 0) {
        auto ch = reader_.advance();
        if (!ch.has_value()) {
            unclosed_block_comment_ = true;
            diag_.report(
                Code::L0001, "unterminated block comment",
                source::SourceSpan{start, 2},
                "add closing '*/' before end of file");
            return make_token(TokenKind::Invalid, start);
        }

        if (*ch == '/' && reader_.peek() == '*') {
            body.push_back(*ch);
            body.push_back(*reader_.advance());
            ++depth;
        } else if (*ch == '*' && reader_.peek() == '/') {
            reader_.advance();
            --depth;
            if (depth > 0)
                body += "*/";
        } else {
            body.push_back(*ch);
        }
    }

    return make_token(is_doc ? TokenKind::DocCommentBlock
                             : TokenKind::CommentBlock,
                      start, std::move(body));
}

Token Lexer::lex_identifier_or_keyword(source::SourceLocation start, char first)
{
    // Format string prefix `f"..."` enters stateful interpolation mode.
    if (first == 'f' && reader_.peek() == '"') {
        reader_.advance();
        fstring_stack_.push_back(FStringFrame{.in_expr = false, .delimiter_depth = 0});
        return make_token(TokenKind::FStringStart, start);
    }

    // Byte string `b"..."`: the same escapes, giving bytes rather than text.
    if (first == 'b' && reader_.peek() == '"') {
        reader_.advance();
        Token token = lex_string(start);
        if (token.kind == TokenKind::String)
            token.kind = TokenKind::ByteString;
        return token;
    }

    // Raw string prefix `r"..."` or `r#+"..."#+` without breaking identifier `r`.
    if (first == 'r') {
        std::size_t hashes = 0;
        while (reader_.peek(hashes) == '#')
            ++hashes;
        if (reader_.peek(hashes) == '"') {
            for (std::size_t i = 0; i < hashes; ++i)
                reader_.advance();
            reader_.advance(); // consume opening '"'
            return lex_raw_string(start, hashes);
        }
    }

    std::string ident;
    ident.push_back(first);
    bool beyond_ascii = false;
    if (static_cast<unsigned char>(first) >= 0x80U) {
        // The dispatch has checked that the whole character may start a name.
        beyond_ascii = true;
        const auto size = decode_after(first, reader_, 0).size;
        for (std::size_t k = 1; k < size; ++k)
            ident.push_back(*reader_.advance());
    }

    while (auto ch = reader_.peek()) {
        if (is_id_continue(*ch)) {
            ident.push_back(*reader_.advance());
            continue;
        }
        if (static_cast<unsigned char>(*ch) < 0x80U)
            break;
        const CodePoint c = decode_after(*ch, reader_, 1);
        if (c.size == 0 || !is_xid_continue(c.value))
            break;
        beyond_ascii = true;
        for (std::size_t k = 0; k < c.size; ++k)
            ident.push_back(*reader_.advance());
    }
    if (beyond_ascii)
        check_unicode_name(ident, start);

    const TokenKind kind = classify_keyword(ident);
    return make_token(kind, start,
                      kind == TokenKind::Identifier ? std::move(ident)
                                                    : std::string{});
}

void Lexer::check_unicode_name(std::string_view name, source::SourceLocation start)
{
    // Each name is reported once per file, where it first appears.
    if (!checked_names_.emplace(name).second)
        return;
    const source::SourceSpan span{start, name.size()};
    if (const auto nfc = nfc_problem(name)) {
        diag_.report(Code::L0011,
                     support::format("'{}' is not in Unicode normal form C", name),
                     span,
                     nfc->empty() ? std::string("save the file in NFC")
                                  : support::format("write '{}'", *nfc));
        return;
    }
    if (const auto scripts = mixed_scripts(name); !scripts.empty())
        diag_.report(Code::W0009,
                     support::format("'{}' mixes {} letters", name, scripts),
                     span, "write every letter of the name in one script");
}

Token Lexer::lex_operator_or_punct(source::SourceLocation start, char first)
{
    auto consume_if = [this](char expected) -> bool {
        if (reader_.peek() == expected) {
            reader_.advance();
            return true;
        }
        return false;
    };

    switch (first) {
    case '+':
        return make_token(consume_if('=') ? TokenKind::PlusEqual : TokenKind::Plus,
                          start);
    case '-':
        if (consume_if('>'))
            return make_token(TokenKind::Arrow, start);
        return make_token(consume_if('=') ? TokenKind::MinusEqual : TokenKind::Minus,
                          start);
    case '*':
        if (consume_if('*')) {
            return make_token(consume_if('=') ? TokenKind::StarStarEqual
                                              : TokenKind::StarStar,
                              start);
        }
        return make_token(consume_if('=') ? TokenKind::StarEqual : TokenKind::Star,
                          start);
    case '/':
        return make_token(consume_if('=') ? TokenKind::SlashEqual : TokenKind::Slash,
                          start);
    case '%':
        return make_token(consume_if('=') ? TokenKind::PercentEqual
                                          : TokenKind::Percent,
                          start);
    case '&':
        return make_token(consume_if('=') ? TokenKind::AmpEqual : TokenKind::Amp,
                          start);
    case '|':
        return make_token(consume_if('=') ? TokenKind::PipeEqual : TokenKind::Pipe,
                          start);
    case '^':
        return make_token(consume_if('=') ? TokenKind::CaretEqual : TokenKind::Caret,
                          start);
    case '~': return make_token(TokenKind::Tilde, start);
    case '=':
        if (consume_if('>'))
            return make_token(TokenKind::FatArrow, start);
        return make_token(consume_if('=') ? TokenKind::EqualEqual : TokenKind::Equal,
                          start);
    case '<':
        if (consume_if('<')) {
            return make_token(consume_if('=') ? TokenKind::LessLessEqual
                                              : TokenKind::LessLess,
                              start);
        }
        if (consume_if('='))
            return make_token(consume_if('>') ? TokenKind::Spaceship
                                              : TokenKind::LessEqual,
                              start);
        if (consume_if('-'))
            return make_token(TokenKind::LeftArrow, start);
        return make_token(TokenKind::Less, start);
    case '>':
        if (consume_if('>')) {
            return make_token(consume_if('=') ? TokenKind::GreaterGreaterEqual
                                              : TokenKind::GreaterGreater,
                              start);
        }
        return make_token(consume_if('=') ? TokenKind::GreaterEqual
                                          : TokenKind::Greater,
                          start);
    case '!':
        if (consume_if('='))
            return make_token(TokenKind::BangEqual, start);
        if (consume_if('['))
            return make_token(TokenKind::GenericOpen, start);
        diag_.report(Code::L0005, "unexpected character '!'",
                     source::SourceSpan{start, 1},
                     "use 'not' for logical negation, '!=', or '!['");
        return make_token(TokenKind::Invalid, start, "!");
    case '.':
        if (consume_if('{'))
            return make_token(TokenKind::DotLBrace, start);
        if (consume_if('.'))
            return make_token(consume_if('.') ? TokenKind::DotDotDot
                                              : TokenKind::DotDot,
                              start);
        return make_token(TokenKind::Dot, start);
    case ':': return make_token(TokenKind::Colon, start);
    case '?': return make_token(TokenKind::Question, start);
    case '@': return make_token(TokenKind::At, start);
    case '(': return make_token(TokenKind::LParen, start);
    case ')': return make_token(TokenKind::RParen, start);
    case '{': return make_token(TokenKind::LBrace, start);
    case '}': return make_token(TokenKind::RBrace, start);
    case '[': return make_token(TokenKind::LBracket, start);
    case ']': return make_token(TokenKind::RBracket, start);
    case ',': return make_token(TokenKind::Comma, start);
    case ';': return make_token(TokenKind::Semicolon, start);
    case '\\': return make_token(TokenKind::Backslash, start);
    default: {
        // A character beyond ASCII is shown whole, and all its bytes go.
        std::string text(1, first);
        const auto size = decode_after(first, reader_, 0).size;
        for (std::size_t k = 1; k < size; ++k)
            text.push_back(*reader_.advance());
        diag_.report(
            Code::L0006, support::format("unexpected character '{}'", text),
            source::SourceSpan{start, text.size()});
        return make_token(TokenKind::Invalid, start, std::move(text));
    }
    }
}

Token Lexer::next_token()
{
    while (true) {
        if (!fstring_stack_.empty() && !fstring_stack_.back().in_expr)
            return lex_fstring_text();

        skip_whitespace();
        const auto start = reader_.location();
        auto ch = reader_.advance();
        if (!ch.has_value()) {
            if (!fstring_stack_.empty()) {
                fstring_stack_.clear();
                diag_.report(Code::L0004, "unterminated format string expression",
                             source::SourceSpan{start, 1},
                             "close interpolated expression with '}' and '\"'");
            }
            return make_token(TokenKind::EndOfFile, start);
        }

        if (*ch == '/' && reader_.peek() == '/') {
            reader_.advance();
            Token comment = lex_comment_line(start);
            const bool emit = comment.kind == TokenKind::DocCommentLine
                                  ? (options_.emit_doc_comments ||
                                     options_.emit_comments)
                                  : options_.emit_comments;
            if (emit)
                return comment;
            continue;
        }
        if (*ch == '/' && reader_.peek() == '*') {
            reader_.advance();
            Token comment = lex_comment_block(start);
            if (comment.kind == TokenKind::Invalid)
                return comment;
            const bool emit = comment.kind == TokenKind::DocCommentBlock
                                  ? (options_.emit_doc_comments ||
                                     options_.emit_comments)
                                  : options_.emit_comments;
            if (emit)
                return comment;
            continue;
        }

        // Format-string expression termination (`}`) and format specifier (`:spec`)
        // trigger only at top-level delimiter depth inside `{ ... }`.
        if (!fstring_stack_.empty() && fstring_stack_.back().in_expr) {
            auto& frame = fstring_stack_.back();
            if (*ch == '}' && frame.delimiter_depth == 0) {
                frame.in_expr = false;
                return make_token(TokenKind::FStringExprEnd, start);
            }
            if (*ch == ':' && frame.delimiter_depth == 0)
                return lex_fstring_format_spec(start);
        }

        if (is_id_start(*ch) ||
            (static_cast<unsigned char>(*ch) >= 0x80U &&
             is_xid_start(decode_after(*ch, reader_, 0).value)))
            return lex_identifier_or_keyword(start, *ch);
        if (is_ascii_digit(*ch))
            return lex_number(start, *ch);
        if (*ch == '"')
            return lex_string(start);
        if (*ch == '\'')
            return lex_char(start);

        Token tok = lex_operator_or_punct(start, *ch);
        if (!fstring_stack_.empty() && fstring_stack_.back().in_expr) {
            auto& frame = fstring_stack_.back();
            if (tok.kind == TokenKind::LBrace ||
                tok.kind == TokenKind::DotLBrace ||
                tok.kind == TokenKind::LParen ||
                tok.kind == TokenKind::LBracket ||
                tok.kind == TokenKind::GenericOpen) {
                ++frame.delimiter_depth;
            } else if ((tok.kind == TokenKind::RBrace ||
                        tok.kind == TokenKind::RParen ||
                        tok.kind == TokenKind::RBracket) &&
                       frame.delimiter_depth > 0) {
                --frame.delimiter_depth;
            }
        }
        return tok;
    }
}

std::vector<Token> Lexer::tokenize_all()
{
    support::ScopedPhaseTimer timer(logger_, support::LogCategory::Lexer,
                                    "tokenize_all");
    std::vector<Token> tokens;

    while (true) {
        Token tok = next_token();
        if (tok.kind == TokenKind::EndOfFile) {
            tokens.push_back(std::move(tok));
            break;
        }
        tokens.push_back(std::move(tok));
    }

    if (logger_ != nullptr) {
        logger_->log_lazy(support::LogLevel::Debug,
                          support::LogCategory::Lexer, [&tokens]() {
                              return support::format("lexed {} tokens (incl. EOF)",
                                                 tokens.size());
                          });
    }
    return tokens;
}

} // namespace slang::lexer
