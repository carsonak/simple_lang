/// @file
/// @brief Configurable lexical analyzer emitting Tokens and caret Diagnostics.

#ifndef SLANG_LEXER_LEXER_HPP
#define SLANG_LEXER_LEXER_HPP

#include <vector>

#include "slang/diag/diagnostic.hpp"
#include "slang/lexer/token.hpp"
#include "slang/source/source_buffer.hpp"
#include "slang/source/source_reader.hpp"
#include "slang/support/logger.hpp"

namespace slang::lexer {

/// @brief Configuration options controlling lexical analysis behavior.
struct LexerOptions {
    bool emit_comments = false; ///< When `true`, emits CommentLine and CommentBlock tokens.
};

/// @brief Lexical analyzer with nested block comments, radix literals,
///        structured diagnostics, and optional Logger phase/trace hooks.
class Lexer {
public:
    /// @brief Constructs a lexer scanning @p buffer.
    /// @param buffer Immutable source buffer (must outlive this lexer).
    /// @param diag Diagnostic engine receiving lexical error reports.
    /// @param logger Optional logger for phase timings and token traces (`nullptr` disables).
    /// @param options Behavioral flags such as comment emission.
    Lexer(const source::SourceBuffer& buffer, diag::DiagnosticEngine& diag,
          support::Logger* logger = nullptr,
          LexerOptions options = {}) noexcept;

    /// @brief Scans and returns the next lexical token from the buffer.
    /// @return Next Token, ending with TokenKind::EndOfFile.
    [[nodiscard]] Token next_token();

    /// @brief Tokenizes the entire source buffer up to and including TokenKind::EndOfFile.
    /// @return Vector of all scanned tokens terminating with TokenKind::EndOfFile.
    [[nodiscard]] std::vector<Token> tokenize_all();

    /// @brief Reports whether scanning encountered an unclosed `/* ... */` block comment.
    /// @return `true` if EOF was reached inside a block comment (used by interactive prompts).
    [[nodiscard]] bool has_unclosed_block_comment() const noexcept
    {
        return unclosed_block_comment_;
    }

private:
    void skip_whitespace();
    Token make_token(TokenKind kind, source::SourceLocation start,
                     std::string lexeme = {});

    Token lex_comment_line(source::SourceLocation start);
    Token lex_comment_block(source::SourceLocation start);
    Token lex_identifier_or_keyword(source::SourceLocation start, char first);
    Token lex_number(source::SourceLocation start, char first);
    Token lex_string(source::SourceLocation start);
    Token lex_operator_or_punct(source::SourceLocation start, char first);

    source::SourceReader reader_;
    diag::DiagnosticEngine& diag_;
    support::Logger* logger_;
    LexerOptions options_;
    bool unclosed_block_comment_ = false;
};

} // namespace slang::lexer

#endif // SLANG_LEXER_LEXER_HPP
