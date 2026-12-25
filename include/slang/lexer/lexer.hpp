/// @file
/// @brief Configurable lexical analyzer emitting Tokens and caret Diagnostics.

#ifndef SLANG_LEXER_LEXER_HPP
#define SLANG_LEXER_LEXER_HPP

#include "slang/diag/diagnostic.hpp"
#include "slang/lexer/token.hpp"
#include "slang/source/source_buffer.hpp"
#include "slang/source/source_reader.hpp"

#include <cstddef>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

namespace slang::support {
class Logger;
} // namespace slang::support

namespace slang::lexer {

/// @brief Configuration options controlling lexical analysis behavior.
struct LexerOptions {
  bool emit_comments = false;     ///< When `true`, emits CommentLine and CommentBlock tokens.
  bool emit_doc_comments = false; ///< When `true`, emits DocCommentLine and DocCommentBlock tokens.
};

/// @brief Lexical analyzer supporting full `simple_lang` syntax, nested comments,
///        radix/float/char/raw literals, stateful `f"..."` format strings, structured diagnostics,
///        and optional Logger phase/trace hooks.
class Lexer {
public:
  /// @brief Constructs a lexer scanning @p buffer.
  /// @param buffer Immutable source buffer (must outlive this lexer).
  /// @param diag Diagnostic engine receiving lexical error reports.
  /// @param logger Optional logger for phase timings and token traces (`nullptr` disables).
  /// @param options Behavioral flags controlling comment and doc-comment emission.
  Lexer(const source::SourceBuffer& buffer, diag::DiagnosticEngine& diag,
        support::Logger* logger = nullptr, LexerOptions options = {}) noexcept;

  /// @brief Scans and returns the next lexical token from the buffer.
  /// @return Next Token, ending with TokenKind::EndOfFile.
  [[nodiscard]] Token next_token();

  /// @brief Tokenizes the entire source buffer up to and including TokenKind::EndOfFile.
  /// @return Vector of all scanned tokens terminating with TokenKind::EndOfFile.
  [[nodiscard]] std::vector<Token> tokenize_all();

  /// @brief Reports whether scanning encountered an unclosed `/* ... */` block comment.
  /// @return `true` if EOF was reached inside a block comment (used by interactive prompts).
  [[nodiscard]] bool has_unclosed_block_comment() const noexcept {
    return unclosed_block_comment_;
  }

private:
  struct FStringFrame {
    bool in_expr = false;
    int delimiter_depth = 0;
  };

  void skip_whitespace();
  /// @brief Appends the next characters of the source to a text, and goes past them.
  /// @param text Receives them.
  /// @param count How many bytes; fewer at the end of the source.
  void take(std::string& text, std::size_t count = 1);
  Token make_token(TokenKind kind, source::SourceLocation start, std::string lexeme = {});

  bool decode_escape_sequence(std::string& out, bool is_char_literal);
  Token lex_comment_line(source::SourceLocation start);
  Token lex_comment_block(source::SourceLocation start);
  Token lex_identifier_or_keyword(source::SourceLocation start, char first);
  /// @brief Reports a name beyond ASCII that is not in NFC (L0011) or that mixes scripts whose
  ///        letters look alike (W0009).
  /// @param name The name, in UTF-8.
  /// @param start Where it starts.
  void check_unicode_name(std::string_view name, source::SourceLocation start);
  Token lex_number(source::SourceLocation start, char first);
  Token lex_string(source::SourceLocation start);
  Token lex_raw_string(source::SourceLocation start, std::size_t hash_count);
  Token lex_char(source::SourceLocation start);
  Token lex_fstring_text();
  Token lex_fstring_format_spec(source::SourceLocation start);
  Token lex_operator_or_punct(source::SourceLocation start, char first);

  std::string_view text_; ///< The whole source.
  source::SourceReader reader_;
  /// Names beyond ASCII already checked by check_unicode_name().
  std::unordered_set<std::string> checked_names_;
  diag::DiagnosticEngine& diag_;
  support::Logger* logger_;
  LexerOptions options_;
  std::vector<FStringFrame> fstring_stack_;
  bool unclosed_block_comment_ = false;
};

} // namespace slang::lexer

#endif // SLANG_LEXER_LEXER_HPP
