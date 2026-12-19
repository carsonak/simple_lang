/// @file
/// @brief How a trace spells names and frames, whatever a frame's code knows
///        of itself.

#include <catch2/catch_test_macros.hpp>

#include "rt_trace.hpp"

using slang::rt::format_frame;
using slang::rt::source_name;
using slang::rt::TraceFrame;

TEST_CASE("Symbols are shown as the source spells them", "[runtime][trace]")
{
    CHECK(source_name("_.area") == "area");
    CHECK(source_name("__slang_main") == "main");
    CHECK(source_name("std.core.String.len") == "std.core.String.len");
    CHECK(source_name("Pair__i64__str.fmt") == "Pair![i64, str].fmt");
    CHECK(source_name("std.core.Option___28usize_2c_20char_29.take") ==
          "std.core.Option![(usize, char)].take");
    CHECK(source_name("Box__std_2ecore_2eString") == "Box![std.core.String]");
    // A name of the program that holds `_` stays as it is.
    CHECK(source_name("_.read_all") == "read_all");
}

TEST_CASE("Each frame shows what is known of it", "[runtime][trace]")
{
    // Code built with --trace=lines, with --trace=names, and code without a
    // symbol (written in C, or built with --trace=none) side by side.
    CHECK(format_frame(TraceFrame{.address = 0x10, .name = "_.f", .file = "main.sl", .line = 3}) ==
          "  at f (main.sl:3)\n");
    CHECK(format_frame(TraceFrame{.address = 0x20, .name = "_.g", .file = "", .line = 0}) ==
          "  at g\n");
    CHECK(format_frame(TraceFrame{.address = 0x30, .name = "", .file = "", .line = 0}) ==
          "  at 0x30 (no name)\n");
}
