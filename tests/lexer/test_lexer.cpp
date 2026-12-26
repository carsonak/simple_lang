#include "slang/diag/codes.hpp"
#include "slang/diag/diagnostic.hpp"
#include "slang/lexer/lexer.hpp"
#include "slang/source/source_buffer.hpp"
#include "slang/support/logger.hpp"

#include <catch2/catch_test_macros.hpp>

#include <fstream>
#include <iterator>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

using namespace slang::lexer;
using namespace slang::source;
using namespace slang::diag;
using namespace slang::support;

namespace {

std::vector<Token> lex_text(std::string text, DiagnosticEngine& diag, LexerOptions opts = {},
                            Logger* logger = nullptr) {
  SourceBuffer buf("test.sl", std::move(text));
  Lexer lexer(buf, diag, logger, opts);
  return lexer.tokenize_all();
}

} // namespace

TEST_CASE("Lexer recognizes the keywords and treats other words as identifiers",
          "[lexer][keywords]") {
  DiagnosticEngine diag;
  const auto toks = lex_text("and as break const continue cor else enum false finally fits for fun "
                             "if import interface match move mut not or packed pub region return "
                             "self Self struct then true type var wait yield "
                             "let in exit while fn elif",
                             diag);
  CHECK_FALSE(diag.has_errors());

  const std::vector<TokenKind> expected_keywords = {
      TokenKind::KwAnd,      TokenKind::KwAs,      TokenKind::KwBreak,    TokenKind::KwConst,
      TokenKind::KwContinue, TokenKind::KwCor,     TokenKind::KwElse,     TokenKind::KwEnum,
      TokenKind::KwFalse,    TokenKind::KwFinally, TokenKind::KwFits,     TokenKind::KwFor,
      TokenKind::KwFun,      TokenKind::KwIf,      TokenKind::KwImport,   TokenKind::KwInterface,
      TokenKind::KwMatch,    TokenKind::KwMove,    TokenKind::KwMut,      TokenKind::KwNot,
      TokenKind::KwOr,       TokenKind::KwPacked,  TokenKind::KwPub,      TokenKind::KwRegion,
      TokenKind::KwReturn,   TokenKind::KwSelf,    TokenKind::KwSelfType, TokenKind::KwStruct,
      TokenKind::KwThen,     TokenKind::KwTrue,    TokenKind::KwType,     TokenKind::KwVar,
      TokenKind::KwWait,     TokenKind::KwYield,
  };

  REQUIRE(toks.size() == expected_keywords.size() + 7); // keywords, 6 names, EOF
  for (std::size_t i = 0; i < expected_keywords.size(); ++i) {
    CHECK(toks[i].kind == expected_keywords[i]);
    CHECK(is_keyword(toks[i].kind));
  }

  const std::vector<std::string> names = {"let", "in", "exit", "while", "fn", "elif"};
  for (std::size_t i = 0; i < names.size(); ++i) {
    const auto& tok = toks[expected_keywords.size() + i];
    CHECK(tok.kind == TokenKind::Identifier);
    CHECK_FALSE(is_keyword(tok.kind));
    CHECK(tok.lexeme == names[i]);
  }
  CHECK(toks.back().kind == TokenKind::EndOfFile);
}

TEST_CASE("Lexer distinguishes regular comments and /// / /** */ doc comments",
          "[lexer][comments]") {
  const std::string src = "/// doc line\n"
                          "//// plain line\n"
                          "/** doc /* nested */ block */ 42\n"
                          "/* plain /* nested */ block */ 7 // eof comment";

  {
    DiagnosticEngine diag;
    const auto toks = lex_text(src, diag);
    CHECK_FALSE(diag.has_errors());
    REQUIRE(toks.size() == 3);
    CHECK(toks[0].kind == TokenKind::Integer);
    CHECK(toks[0].lexeme == "42");
    CHECK(toks[1].kind == TokenKind::Integer);
    CHECK(toks[1].lexeme == "7");
    CHECK(toks[2].kind == TokenKind::EndOfFile);
  }

  {
    DiagnosticEngine diag;
    const auto toks = lex_text(src, diag, LexerOptions{.emit_doc_comments = true});
    CHECK_FALSE(diag.has_errors());
    REQUIRE(toks.size() == 5);
    CHECK(toks[0].kind == TokenKind::DocCommentLine);
    CHECK(toks[0].lexeme == " doc line");
    CHECK(toks[1].kind == TokenKind::DocCommentBlock);
    CHECK(toks[1].lexeme == " doc /* nested */ block ");
    CHECK(toks[2].kind == TokenKind::Integer);
    CHECK(toks[3].kind == TokenKind::Integer);
    CHECK(toks[4].kind == TokenKind::EndOfFile);
  }

  {
    DiagnosticEngine diag;
    const auto toks = lex_text(src, diag, LexerOptions{.emit_comments = true});
    CHECK_FALSE(diag.has_errors());
    REQUIRE(toks.size() == 8);
    CHECK(toks[0].kind == TokenKind::DocCommentLine);
    CHECK(toks[1].kind == TokenKind::CommentLine);
    CHECK(toks[1].lexeme == "// plain line");
    CHECK(toks[2].kind == TokenKind::DocCommentBlock);
    CHECK(toks[3].kind == TokenKind::Integer);
    CHECK(toks[4].kind == TokenKind::CommentBlock);
    CHECK(toks[5].kind == TokenKind::Integer);
    CHECK(toks[6].kind == TokenKind::CommentLine);
    CHECK(toks[6].lexeme == " eof comment");
    CHECK(toks[7].kind == TokenKind::EndOfFile);
  }
}

TEST_CASE("Lexer tokenizes all operators, arrows, generic opener, and struct literal opener",
          "[lexer][operators]") {
  DiagnosticEngine diag;
  const auto toks = lex_text("+ - * ** / % & | ^ ~ << >> = == != < <= > >= "
                             "+= -= *= **= /= %= &= |= ^= <<= >>= "
                             "-> => <- ![ .{ . : ? @ ( ) { } [ ] , ; \\",
                             diag);
  CHECK_FALSE(diag.has_errors());

  const std::vector<TokenKind> expected = {
      TokenKind::Plus,         TokenKind::Minus,         TokenKind::Star,
      TokenKind::StarStar,     TokenKind::Slash,         TokenKind::Percent,
      TokenKind::Amp,          TokenKind::Pipe,          TokenKind::Caret,
      TokenKind::Tilde,        TokenKind::LessLess,      TokenKind::GreaterGreater,
      TokenKind::Equal,        TokenKind::EqualEqual,    TokenKind::BangEqual,
      TokenKind::Less,         TokenKind::LessEqual,     TokenKind::Greater,
      TokenKind::GreaterEqual, TokenKind::PlusEqual,     TokenKind::MinusEqual,
      TokenKind::StarEqual,    TokenKind::StarStarEqual, TokenKind::SlashEqual,
      TokenKind::PercentEqual, TokenKind::AmpEqual,      TokenKind::PipeEqual,
      TokenKind::CaretEqual,   TokenKind::LessLessEqual, TokenKind::GreaterGreaterEqual,
      TokenKind::Arrow,        TokenKind::FatArrow,      TokenKind::LeftArrow,
      TokenKind::GenericOpen,  TokenKind::DotLBrace,     TokenKind::Dot,
      TokenKind::Colon,        TokenKind::Question,      TokenKind::At,
      TokenKind::LParen,       TokenKind::RParen,        TokenKind::LBrace,
      TokenKind::RBrace,       TokenKind::LBracket,      TokenKind::RBracket,
      TokenKind::Comma,        TokenKind::Semicolon,     TokenKind::Backslash,
      TokenKind::EndOfFile,
  };

  REQUIRE(toks.size() == expected.size());
  for (std::size_t i = 0; i < expected.size(); ++i)
    CHECK(toks[i].kind == expected[i]);

  CHECK(to_string(TokenKind::Caret) == "OP_BIT_XOR");
  CHECK(to_string(TokenKind::CaretEqual) == "ASSIGN_BIT_XOR");
  CHECK(to_string(TokenKind::StarStar) == "OP_POW");
  CHECK(to_string(TokenKind::StarStarEqual) == "ASSIGN_POW");
  CHECK(to_string(TokenKind::LeftArrow) == "OP_LEFT_ARROW");
}

TEST_CASE("Lexer handles untyped radix integers, scientific floats, and method calls on ints",
          "[lexer][numbers]") {
  DiagnosticEngine diag;
  const auto toks =
      lex_text("0b1010_1 0o755 0xDead_BEEF 0zZ9n 3.14 1_000.5e-3 1e10 2_5E+3 123.abs()", diag);
  CHECK_FALSE(diag.has_errors());
  REQUIRE(toks.size() == 14); // 4 ints + 4 floats + 123 . abs ( ) + EOF

  CHECK(toks[0].kind == TokenKind::Integer);
  CHECK(toks[0].lexeme == "0b1010_1");
  CHECK(toks[0].span.start == (SourceLocation{1, 1, 0}));
  CHECK(toks[0].span.length == 8);

  CHECK(toks[1].kind == TokenKind::Integer);
  CHECK(toks[1].lexeme == "0o755");
  CHECK(toks[2].kind == TokenKind::Integer);
  CHECK(toks[2].lexeme == "0xDead_BEEF");
  // Base-62 'n' is a valid digit (49) because no 'n' suffix exists.
  CHECK(toks[3].kind == TokenKind::Integer);
  CHECK(toks[3].lexeme == "0zZ9n");

  CHECK(toks[4].kind == TokenKind::Float);
  CHECK(toks[4].lexeme == "3.14");
  CHECK(toks[5].kind == TokenKind::Float);
  CHECK(toks[5].lexeme == "1_000.5e-3");
  CHECK(toks[6].kind == TokenKind::Float);
  CHECK(toks[6].lexeme == "1e10");
  CHECK(toks[7].kind == TokenKind::Float);
  CHECK(toks[7].lexeme == "2_5E+3");

  // 123.abs() stays Integer Dot Identifier LParen RParen.
  CHECK(toks[8].kind == TokenKind::Integer);
  CHECK(toks[8].lexeme == "123");
  CHECK(toks[9].kind == TokenKind::Dot);
  CHECK(toks[10].kind == TokenKind::Identifier);
  CHECK(toks[10].lexeme == "abs");
  CHECK(toks[11].kind == TokenKind::LParen);
  CHECK(toks[12].kind == TokenKind::RParen);
}

TEST_CASE("Lexer handles strings with hex/unicode escapes, raw strings, and char literals",
          "[lexer][literals]") {
  DiagnosticEngine diag;
  const auto toks = lex_text("\"a\\nb\\t\\\"\\\\\\0\\x41\\u{1F600}\" "
                             "r\"raw\\npath\" r#\"quote \" here\"# r "
                             "'a' '\\n' '\\x7F' '\\u{03BB}' 'λ'",
                             diag);
  CHECK_FALSE(diag.has_errors());
  REQUIRE(toks.size() == 10); // str, raw1, raw2, id(r), 5 chars, EOF

  CHECK(toks[0].kind == TokenKind::String);
  const std::string expected_str = std::string("a\nb\t\"\\\0A", 8) + "\xF0\x9F\x98\x80";
  CHECK(toks[0].lexeme == expected_str);

  CHECK(toks[1].kind == TokenKind::String);
  CHECK(toks[1].lexeme == "raw\\npath");

  CHECK(toks[2].kind == TokenKind::String);
  CHECK(toks[2].lexeme == "quote \" here");

  // Standalone `r` remains an identifier.
  CHECK(toks[3].kind == TokenKind::Identifier);
  CHECK(toks[3].lexeme == "r");

  CHECK(toks[4].kind == TokenKind::Char);
  CHECK(toks[4].lexeme == "a");
  CHECK(toks[5].kind == TokenKind::Char);
  CHECK(toks[5].lexeme == "\n");
  CHECK(toks[6].kind == TokenKind::Char);
  CHECK(toks[6].lexeme == "\x7F");
  CHECK(toks[7].kind == TokenKind::Char);
  CHECK(toks[7].lexeme == "\xCE\xBB");
  CHECK(toks[8].kind == TokenKind::Char);
  CHECK(toks[8].lexeme == "\xCE\xBB");
}

TEST_CASE("Lexer handles stateful f-strings with expressions, format specs, braces, and nesting",
          "[lexer][fstring]") {
  DiagnosticEngine diag;
  const auto toks = lex_text(
      R"(f"val={x + 1:x}, b62={n:z}, {{braces}}, nested={f"inner={p.{ a: 1 }:>4}"}" f)", diag);
  CHECK_FALSE(diag.has_errors());

  const std::vector<TokenKind> expected_kinds = {
      TokenKind::FStringStart,
      TokenKind::FStringText,       // "val="
      TokenKind::FStringExprStart,  // {
      TokenKind::Identifier,        // x
      TokenKind::Plus,              // +
      TokenKind::Integer,           // 1
      TokenKind::FStringFormatSpec, // x
      TokenKind::FStringExprEnd,    // }
      TokenKind::FStringText,       // ", b62="
      TokenKind::FStringExprStart,  // {
      TokenKind::Identifier,        // n
      TokenKind::FStringFormatSpec, // z
      TokenKind::FStringExprEnd,    // }
      TokenKind::FStringText,       // ", {braces}, nested="
      TokenKind::FStringExprStart,  // {
      TokenKind::FStringStart,      // nested f"
      TokenKind::FStringText,       // "inner="
      TokenKind::FStringExprStart,  // {
      TokenKind::Identifier,        // p
      TokenKind::DotLBrace,         // .{
      TokenKind::Identifier,        // a
      TokenKind::Colon,             // : (inside .{ ... }, NOT a format spec!)
      TokenKind::Integer,           // 1
      TokenKind::RBrace,            // } (closes .{ ... })
      TokenKind::FStringFormatSpec, // >4
      TokenKind::FStringExprEnd,    // }
      TokenKind::FStringEnd,        // closing nested "
      TokenKind::FStringExprEnd,    // }
      TokenKind::FStringEnd,        // closing outer "
      TokenKind::Identifier,        // standalone `f`
      TokenKind::EndOfFile,
  };

  REQUIRE(toks.size() == expected_kinds.size());
  for (std::size_t i = 0; i < expected_kinds.size(); ++i)
    CHECK(toks[i].kind == expected_kinds[i]);

  CHECK(toks[1].lexeme == "val=");
  CHECK(toks[6].lexeme == "x");
  CHECK(toks[11].lexeme == "z");
  CHECK(toks[13].lexeme == ", {braces}, nested=");
  CHECK(toks[24].lexeme == ">4");
  CHECK(toks[29].lexeme == "f");
}

TEST_CASE("Lexer reports structured caret diagnostics for malformed tokens and recovers",
          "[lexer][diag]") {
  std::ostringstream log_sink;
  Logger logger(LoggerConfig{.level = LogLevel::Debug, .categories = LogCategory::Lexer},
                &log_sink);

  SourceBuffer buf("bad.sl", "const a = 0b102;\n"
                             "const b = 1.5e;\n"
                             "const c = '';\n"
                             "const d = 'ab';\n"
                             "const e = \"\\u{D800}\";\n"
                             "const s = f\"bad } brace\";\n"
                             "const u = \"unclosed\n"
                             "/* still open");
  DiagnosticEngine diag;
  Lexer lexer(buf, diag, &logger);
  const auto toks = lexer.tokenize_all();

  CHECK(diag.has_errors());
  CHECK(diag.error_count() == 8);
  CHECK(lexer.has_unclosed_block_comment());
  CHECK(toks.back().kind == TokenKind::EndOfFile);

  std::ostringstream rendered;
  render_diagnostic(diag.diagnostics().front(), buf, rendered, 0);
  CHECK(rendered.str().contains("^~~~~"));

  CHECK(log_sink.str().contains("[debug][lexer] begin tokenize_all"));
  CHECK(log_sink.str().contains("[debug][lexer] end tokenize_all"));
}

TEST_CASE("Names may use letters beyond ASCII, in normal form C", "[lexer][unicode]") {
  DiagnosticEngine diag;
  const auto toks = lex_text("größe 计数器 Δt _ñ x١ カウント数", diag);
  CHECK_FALSE(diag.has_errors());
  CHECK(diag.diagnostics().empty());
  REQUIRE(toks.size() == 7);
  CHECK(toks[0].kind == TokenKind::Identifier);
  CHECK(toks[0].lexeme == "größe");
  CHECK(toks[1].lexeme == "计数器");
  CHECK(toks[2].lexeme == "Δt");
  CHECK(toks[4].lexeme == "x١");
  CHECK(toks[5].lexeme == "カウント数");
}

TEST_CASE("A name with a separate accent is not in normal form C", "[lexer][unicode]") {
  DiagnosticEngine diag;
  // "cafe" and U+0301, which NFC joins with the 'e' into U+00E9.
  const auto toks = lex_text("cafe\xCC\x81 cafe\xCC\x81", diag);
  REQUIRE(diag.diagnostics().size() == 1);
  CHECK(diag.diagnostics()[0].code == Code::L0011);
  CHECK(diag.diagnostics()[0].hint == "write 'caf\xC3\xA9'");
}

TEST_CASE("A name mixing Cyrillic with Latin letters is reported once", "[lexer][unicode]") {
  DiagnosticEngine diag;
  // The second letter is the Cyrillic 'а' (U+0430).
  (void)lex_text("p\xD0\xB0y p\xD0\xB0y", diag);
  REQUIRE(diag.diagnostics().size() == 1);
  CHECK(diag.diagnostics()[0].code == Code::W0009);
  CHECK_FALSE(diag.has_errors());
}

TEST_CASE("A character that starts no token is shown whole", "[lexer][unicode]") {
  DiagnosticEngine diag;
  const auto toks = lex_text("1 \xE2\x82\xAC 2", diag);
  REQUIRE(diag.diagnostics().size() == 1);
  CHECK(diag.diagnostics()[0].code == Code::L0006);
  CHECK(diag.diagnostics()[0].span.length == 3);
  CHECK(toks[1].lexeme == "\xE2\x82\xAC");
  CHECK(toks[2].kind == TokenKind::Integer);
}

TEST_CASE("An invisible character is reported by its number", "[lexer][unicode]") {
  // A zero-width space, a no-break space, and the bell.
  for (const std::string text : {"a\xE2\x80\x8B b", "a\xC2\xA0 b", "a\x07 b"}) {
    DiagnosticEngine diag;
    const auto toks = lex_text(text, diag);
    REQUIRE(diag.diagnostics().size() == 1);
    CHECK(diag.diagnostics()[0].code == Code::L0006);
    CHECK(diag.diagnostics()[0].message.contains("U+"));
    CHECK_FALSE(diag.diagnostics()[0].message.contains(text.substr(1, text.size() - 3)));
    CHECK(toks.size() == 4);
  }
}

TEST_CASE("A byte order mark in front of a program is left out", "[lexer][unicode]") {
  DiagnosticEngine diag;
  const auto toks = lex_text("\xEF\xBB\xBF"
                             "a",
                             diag);
  CHECK(diag.diagnostics().empty());
  REQUIRE(toks.size() == 2);
  CHECK(toks[0].span.start.column == 1);
  // Anywhere else it is a character like others.
  (void)lex_text("a \xEF\xBB\xBF b", diag);
  CHECK(diag.error_count() == 1);
}

TEST_CASE("A file that is not UTF-8 is reported once, wherever its first wrong byte is",
          "[lexer][unicode]") {
  // Latin-1 in a character, a text, a comment and a name; a surrogate, an overlong form, a number
  // past the last character, and a character that is cut off.
  for (const std::string text :
       {"match c { '\xE9' => 1 }", "\"\xE9t\xE9\"", "// caf\xE9\n1", "caf\xE9 = 1",
        "'\xED\xA0\x80'", "'\xC0\xAF'", "'\xF4\x90\x80\x80'", "'\xE2\x82"}) {
    CAPTURE(text);
    DiagnosticEngine diag;
    const auto toks = lex_text(text, diag);
    REQUIRE(diag.diagnostics().size() == 1);
    CHECK(diag.diagnostics()[0].code == Code::L0006);
    CHECK(static_cast<unsigned char>(text[diag.diagnostics()[0].span.start.offset]) >= 0x80);
    REQUIRE(toks.size() == 1);
    CHECK(toks[0].kind == TokenKind::EndOfFile);
  }
  DiagnosticEngine diag;
  CHECK(lex_text("'\xED\x9F\xBF' '\xF4\x8F\xBF\xBF'", diag).size() == 3);
  CHECK(diag.diagnostics().empty());
}

TEST_CASE("The grammar has every keyword", "[lexer][keywords][docs]") {
  for (const char* path : {SLANG_GRAMMAR, SLANG_LEXER_GRAMMAR}) {
    CAPTURE(path);
    std::ifstream file(path);
    const std::string grammar((std::istreambuf_iterator<char>(file)), {});
    REQUIRE(grammar.contains("grammar"));
    for (const std::string_view word : keywords()) {
      CAPTURE(word);
      CHECK(grammar.contains("'" + std::string(word) + "'"));
    }
  }
}
