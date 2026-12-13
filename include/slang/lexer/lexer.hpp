#ifndef SLANG_LEXER_LEXER_HPP
#define SLANG_LEXER_LEXER_HPP

#include <vector>

#include "slang/diag/diagnostic.hpp"
#include "slang/lexer/token.hpp"
#include "slang/source/source_buffer.hpp"
#include "slang/source/source_reader.hpp"
#include "slang/support/logger.hpp"

namespace slang::lexer {

/// Configuration options for lexical analysis.
struct LexerOptions {
    bool emit_comments = false;
};

/// Lexical analyzer with configurable comment emission, caret diagnostics,
/// and phase/trace logging.
class Lexer {
public:
    Lexer(const source::SourceBuffer& buffer, diag::DiagnosticEngine& diag,
          support::Logger* logger = nullptr,
          LexerOptions options = {}) noexcept;

    [[nodiscard]] Token next_token();
    [[nodiscard]] std::vector<Token> tokenize_all();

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
