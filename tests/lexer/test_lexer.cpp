#include <catch2/catch_test_macros.hpp>

#include <sstream>
#include <string>
#include <vector>

#include "slang/diag/diagnostic.hpp"
#include "slang/lexer/lexer.hpp"
#include "slang/source/source_buffer.hpp"
#include "slang/support/logger.hpp"

using namespace slang::lexer;
using namespace slang::source;
using namespace slang::diag;
using namespace slang::support;

namespace {

std::vector<Token> lex_text(std::string text, DiagnosticEngine& diag,
                            LexerOptions opts = {}, Logger* logger = nullptr)
{
    SourceBuffer buf("test.sl", std::move(text));
    Lexer lexer(buf, diag, logger, opts);
    return lexer.tokenize_all();
}

} // namespace

TEST_CASE("Lexer recognizes fun, unified for, and word logic operators",
          "[lexer]")
{
    DiagnosticEngine diag;
    auto toks = lex_text(
        "fun add(a, b) { for i in xs { if not done and ok or err { return break elif else exit true false; } } }\n"
        "let while fn = 1;",
        diag);
    CHECK_FALSE(diag.has_errors());

    REQUIRE(toks.size() >= 30);
    CHECK(toks[0].kind == TokenKind::KwFun);
    CHECK(toks[1].kind == TokenKind::Identifier);
    CHECK(toks[1].lexeme == "add");
    CHECK(toks[8].kind == TokenKind::KwFor);
    CHECK(toks[10].kind == TokenKind::KwIn);
    CHECK(toks[13].kind == TokenKind::KwIf);
    CHECK(toks[14].kind == TokenKind::KwNot);
    CHECK(toks[16].kind == TokenKind::KwAnd);
    CHECK(toks[18].kind == TokenKind::KwOr);

    // `while` and legacy `fn` are ordinary identifiers now; `end` is EOF.
    bool saw_while_as_id = false;
    bool saw_fn_as_id = false;
    for (const auto& t : toks) {
        if (t.kind == TokenKind::Identifier && t.lexeme == "while")
            saw_while_as_id = true;
        if (t.kind == TokenKind::Identifier && t.lexeme == "fn")
            saw_fn_as_id = true;
    }
    CHECK(saw_while_as_id);
    CHECK(saw_fn_as_id);
    CHECK(toks.back().kind == TokenKind::EndOfFile);
}

TEST_CASE("Lexer skips // and nested /* */ comments by default and emits when configured",
          "[lexer][comments]")
{
    const std::string src =
        "42 // trailing comment at line\n"
        "/* outer /* inner */ outer */ 7 // eof comment without newline";

    {
        DiagnosticEngine diag;
        auto toks = lex_text(src, diag, LexerOptions{.emit_comments = false});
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
        auto toks = lex_text(src, diag, LexerOptions{.emit_comments = true});
        CHECK_FALSE(diag.has_errors());
        REQUIRE(toks.size() == 6);
        CHECK(toks[0].kind == TokenKind::Integer);
        CHECK(toks[1].kind == TokenKind::CommentLine);
        CHECK(toks[2].kind == TokenKind::CommentBlock);
        CHECK(toks[3].kind == TokenKind::Integer);
        CHECK(toks[4].kind == TokenKind::CommentLine);
        CHECK(toks[4].lexeme == " eof comment without newline");
        CHECK(toks[5].kind == TokenKind::EndOfFile);
    }
}

TEST_CASE("Lexer handles 0b/0o/0x/0z numbers, !=, string escapes, and spans",
          "[lexer]")
{
    DiagnosticEngine diag;
    auto toks = lex_text(
        "0b1010_1 0o755 0xDead_BEEF 0zZ9a != \"a\\nb\\t\\\"\\\\\\0\";",
        diag);
    CHECK_FALSE(diag.has_errors());
    REQUIRE(toks.size() == 8); // 4 nums + != + string + ; + EOF

    CHECK(toks[0].kind == TokenKind::Integer);
    CHECK(toks[0].lexeme == "0b1010_1");
    CHECK(toks[0].span.start == (SourceLocation{1, 1, 0}));
    CHECK(toks[0].span.length == 8);

    CHECK(toks[1].lexeme == "0o755");
    CHECK(toks[2].lexeme == "0xDead_BEEF");
    CHECK(toks[3].lexeme == "0zZ9a");
    CHECK(toks[4].kind == TokenKind::BangEqual);
    CHECK(toks[5].kind == TokenKind::String);
    CHECK(toks[5].lexeme == std::string("a\nb\t\"\\\0", 7));
    CHECK(toks[6].kind == TokenKind::Semicolon);
}

TEST_CASE("Lexer reports structured caret diagnostics and logs phases",
          "[lexer][diag]")
{
    std::ostringstream log_sink;
    Logger logger(LoggerConfig{.level = LogLevel::Debug,
                               .categories = LogCategory::Lexer},
                  &log_sink);

    SourceBuffer buf("bad.sl", "let x = 0b102;\nlet s = \"unclosed\n/* still open");
    DiagnosticEngine diag;
    Lexer lexer(buf, diag, &logger);
    const auto toks = lexer.tokenize_all();

    CHECK(diag.has_errors());
    CHECK(diag.error_count() == 3);
    CHECK(lexer.has_unclosed_block_comment());
    CHECK(toks.back().kind == TokenKind::EndOfFile);

    std::ostringstream rendered;
    render_diagnostic(diag.diagnostics().front(), buf, rendered, 0);
    CHECK(rendered.str().find("^~~~~") != std::string::npos);

    CHECK(log_sink.str().find("[debug][lexer] begin tokenize_all") !=
          std::string::npos);
    CHECK(log_sink.str().find("[debug][lexer] end tokenize_all") !=
          std::string::npos);
}
