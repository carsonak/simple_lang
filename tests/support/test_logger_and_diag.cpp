#include <catch2/catch_test_macros.hpp>

#include <sstream>
#include <string>

#include "slang/diag/diagnostic.hpp"
#include "slang/source/source_buffer.hpp"
#include "slang/support/logger.hpp"
#include "slang/diag/codes.hpp"

using namespace slang::support;
using namespace slang::source;
using namespace slang::diag;

TEST_CASE("Logger filters by level and category with zero noise when off",
          "[support][logger]")
{
    std::ostringstream sink;
    Logger logger(LoggerConfig{
                      .level = LogLevel::Off,
                      .categories = LogCategory::All,
                      .timestamps = false,
                  },
                  &sink);

    logger.error(LogCategory::Driver, "should not appear");
    CHECK(sink.str().empty());

    logger.set_config(LoggerConfig{
        .level = LogLevel::Info,
        .categories = LogCategory::Lexer | LogCategory::Driver,
        .timestamps = false,
    });

    logger.debug(LogCategory::Lexer, "debug filtered out");
    logger.info(LogCategory::BigInt, "category filtered out");
    logger.info(LogCategory::Lexer, "lexing started");
    logger.warn(LogCategory::Driver, "retrying input");

    CHECK(sink.str() ==
          "[info][lexer] lexing started\n"
          "[warn][driver] retrying input\n");
}

TEST_CASE("Logger parses CLI level and filter flags", "[support][logger]")
{
    auto lvl = parse_log_level("DEBUG");
    REQUIRE(lvl.has_value());
    CHECK(*lvl == LogLevel::Debug);
    CHECK_FALSE(parse_log_level("verbose").has_value());

    auto filter = parse_log_filter("lexer, parser, sema, hir, module, runtime, codegen");
    REQUIRE(filter.has_value());
    CHECK(has_category(*filter, LogCategory::Lexer));
    CHECK(has_category(*filter, LogCategory::Parser));
    CHECK(has_category(*filter, LogCategory::Sema));
    CHECK(has_category(*filter, LogCategory::Hir));
    CHECK(has_category(*filter, LogCategory::Module));
    CHECK(has_category(*filter, LogCategory::Runtime));
    CHECK(has_category(*filter, LogCategory::Codegen));
    CHECK_FALSE(has_category(*filter, LogCategory::Driver));

    CHECK_FALSE(parse_log_filter("").has_value());
    CHECK_FALSE(parse_log_filter("lexer,bogus").has_value());
}

TEST_CASE("ScopedPhaseTimer emits start and end duration when enabled",
          "[support][logger]")
{
    std::ostringstream sink;
    Logger logger(LoggerConfig{
                      .level = LogLevel::Debug,
                      .categories = LogCategory::Codegen,
                  },
                  &sink);

    {
        ScopedPhaseTimer timer(&logger, LogCategory::Codegen, "ir_verify");
    }

    const std::string output = sink.str();
    CHECK(output.find("[debug][codegen] begin ir_verify\n") != std::string::npos);
    CHECK(output.find("[debug][codegen] end ir_verify (") != std::string::npos);
    CHECK(output.find(" us)\n") != std::string::npos);
}

TEST_CASE("SourceBuffer computes lines and byte offsets accurately",
          "[source][buffer]")
{
    SourceBuffer buf("sample.sl", "const x = 1;\r\nconst y = \"abc\";\nreturn x;");
    CHECK(buf.name() == "sample.sl");
    CHECK(buf.line_count() == 3);
    CHECK(buf.line_text(1) == "const x = 1;");
    CHECK(buf.line_text(2) == "const y = \"abc\";");
    CHECK(buf.line_text(3) == "return x;");
    CHECK(buf.line_text(4).empty());

    // Start of line 2 ("const y...") is after "const x = 1;\r\n" -> 14 bytes
    const SourceLocation loc2 = buf.location_for_offset(14);
    CHECK(loc2.line == 2);
    CHECK(loc2.column == 1);
    CHECK(loc2.offset == 14);

    const SourceLocation loc3 = buf.location_for_offset(24); // '"' in line 2
    CHECK(loc3.line == 2);
    CHECK(loc3.column == 11);
}

TEST_CASE("DiagnosticEngine and renderer highlight source context with carets",
          "[diag]")
{
    SourceBuffer buf("example.sl",
                     "const x = 42;\n"
                     "\tconst s = \"hello;\n"
                     "return x;\n");

    DiagnosticEngine engine;
    engine.report(Code::L0004, "unterminated string literal",
                  SourceSpan{SourceLocation{2, 12, 25}, 6},
                  "add a closing '\"' before the end of the line");
    REQUIRE(engine.has_errors());
    CHECK(engine.error_count() == 1);

    std::ostringstream out;
    render_diagnostic(engine.diagnostics().front(), buf, out, 1);
    CHECK(out.str() ==
          "error[L0004]: unterminated string literal\n"
          "  --> example.sl:2:12\n"
          "   |\n"
          " 1 | const x = 42;\n"
          " 2 | \tconst s = \"hello;\n"
          "   | \t          ^~~~~~\n"
          " 3 | return x;\n"
          "   |\n"
          "   = hint: add a closing '\"' before the end of the line\n");
}

TEST_CASE("The short format is one line for each diagnostic", "[diag]")
{
    const SourceBuffer buf("example.sl", "one\ntwo\n");
    const auto render = [&buf](DiagnosticSeverity severity, std::string message,
                               SourceSpan span) {
        std::ostringstream out;
        render_short(Diagnostic{.severity = severity,
                                .code = Code::S0041,
                                .message = std::move(message),
                                .span = span,
                                .hint = "not shown"},
                     buf, out);
        return out.str();
    };
    CHECK(render(DiagnosticSeverity::Error, "first\nsecond",
                 SourceSpan{SourceLocation{2, 3, 6}, 1}) ==
          "example.sl:2:3: error[S0041]: first second\n");
    CHECK(render(DiagnosticSeverity::Warning, "no place", SourceSpan{}) ==
          "example.sl:1:1: warning[S0041]: no place\n");
}

TEST_CASE("Every code is found by its name", "[diag]")
{
    for (const CodeInfo& entry : all_codes()) {
        CHECK(find_code(entry.name) == entry.code);
        CHECK(&info(entry.code) == &entry);
        CHECK_FALSE(entry.title.empty());
        CHECK(entry.name.starts_with("RT") == (entry.kind == CodeKind::Trap));
    }
    CHECK_FALSE(find_code("S9999").has_value());
    CHECK_FALSE(find_code("").has_value());
}
