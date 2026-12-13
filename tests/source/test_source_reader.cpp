#include <catch2/catch_test_macros.hpp>

#include <cstdio>
#include <cstring>
#include <memory>
#include <string>

#include "legacy_c_bridge.h"

namespace {

struct LegacyReaderDeleter {
    void operator()(LegacyReader* r) const noexcept { legacy_reader_close(r); }
};

using LegacyReaderPtr = std::unique_ptr<LegacyReader, LegacyReaderDeleter>;

LegacyReaderPtr open_text(const std::string& text)
{
    LegacyReaderPtr ptr(legacy_reader_from_memory(text.data(), text.size()));
    REQUIRE(ptr != nullptr);
    return ptr;
}

} // namespace

TEST_CASE("Legacy reader peeks, gets, and tracks line/column", "[source]")
{
    auto r = open_text("ab\ncd");

    CHECK(legacy_reader_line(r.get()) == 1);
    CHECK(legacy_reader_column(r.get()) == 0);

    CHECK(legacy_reader_peekc(r.get()) == 'a');
    CHECK(legacy_reader_column(r.get()) == 0);
    CHECK(legacy_reader_getc(r.get()) == 'a');
    CHECK(legacy_reader_column(r.get()) == 1);

    CHECK(legacy_reader_getc(r.get()) == 'b');
    CHECK(legacy_reader_column(r.get()) == 2);

    CHECK(legacy_reader_getc(r.get()) == '\n');
    CHECK(legacy_reader_line(r.get()) == 2);
    CHECK(legacy_reader_column(r.get()) == 0);

    CHECK(legacy_reader_getc(r.get()) == 'c');
    CHECK(legacy_reader_getc(r.get()) == 'd');
    CHECK(legacy_reader_peekc(r.get()) == EOF);
    CHECK(legacy_reader_getc(r.get()) == EOF);
}

TEST_CASE("Legacy reader getline reads full lines and EOF", "[source]")
{
    auto r = open_text("first line\nsecond");

    char* l1 = legacy_reader_getline(r.get());
    REQUIRE(l1 != nullptr);
    CHECK(std::string(l1) == "first line\n");
    legacy_free_str(l1);

    char* l2 = legacy_reader_getline(r.get());
    REQUIRE(l2 != nullptr);
    CHECK(std::string(l2) == "second");
    legacy_free_str(l2);

    char* l3 = legacy_reader_getline(r.get());
    REQUIRE(l3 != nullptr);
    CHECK(std::string(l3).empty());
    legacy_free_str(l3);
}
