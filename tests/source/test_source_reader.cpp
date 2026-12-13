#include <catch2/catch_test_macros.hpp>

#include <sstream>
#include <string>

#include "slang/source/source_buffer.hpp"
#include "slang/source/source_reader.hpp"

using slang::source::SourceBuffer;
using slang::source::SourceLocation;
using slang::source::SourceReader;

TEST_CASE("SourceReader tracks 1-based line, column, offset, and lookahead",
          "[source][reader]")
{
    const SourceBuffer buf("unit.sl", "ab\ncd");
    SourceReader reader(buf);

    CHECK(reader.location() == (SourceLocation{1, 1, 0}));
    CHECK(reader.peek(0) == 'a');
    CHECK(reader.peek(1) == 'b');
    CHECK(reader.peek(2) == '\n');
    CHECK(reader.peek(3) == 'c');
    CHECK_FALSE(reader.peek(5).has_value());

    CHECK(reader.advance() == 'a');
    CHECK(reader.location() == (SourceLocation{1, 2, 1}));

    CHECK(reader.advance() == 'b');
    CHECK(reader.location() == (SourceLocation{1, 3, 2}));

    CHECK(reader.advance() == '\n');
    CHECK(reader.location() == (SourceLocation{2, 1, 3}));

    CHECK(reader.advance() == 'c');
    CHECK(reader.advance() == 'd');
    CHECK(reader.eof());
    CHECK_FALSE(reader.peek().has_value());
    CHECK_FALSE(reader.advance().has_value());
}

TEST_CASE("SourceReader distinguishes 0xFF byte from EOF cleanly",
          "[source][reader]")
{
    const std::string raw = std::string("a") + static_cast<char>(0xFF) + "b";
    std::istringstream iss(raw);
    SourceReader reader(iss);

    CHECK(reader.advance() == 'a');
    auto byte_ff = reader.advance();
    REQUIRE(byte_ff.has_value());
    CHECK(static_cast<unsigned char>(*byte_ff) == 0xFFU);
    CHECK_FALSE(reader.eof());
    CHECK(reader.advance() == 'b');
    CHECK(reader.eof());
}

TEST_CASE("SourceReader read_line handles LF, CRLF, empty lines, and EOF",
          "[source][reader]")
{
    std::istringstream iss("first line\r\n\nsecond");
    SourceReader reader(iss);

    CHECK(reader.read_line() == std::string("first line"));
    CHECK(reader.read_line() == std::string(""));
    CHECK(reader.read_line() == std::string("second"));
    CHECK_FALSE(reader.read_line().has_value());
}
