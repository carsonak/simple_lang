#include <catch2/catch_test_macros.hpp>

#include <memory>
#include <string>
#include <vector>

#include "legacy_c_bridge.h"

namespace {

enum LegacyTokId {
    TOK_INVALID = 0,
    TOK_ASSIGN_ADD = 1,
    TOK_ASSIGN_DIV = 2,
    TOK_ASSIGN_MOD = 3,
    TOK_ASSIGN_MUL = 4,
    TOK_ASSIGN_POW = 5,
    TOK_ASSIGN_SUB = 6,
    TOK_ASSIGN = 7,
    TOK_COMMENT_BLOCK = 8,
    TOK_COMMENT_LINE = 9,
    TOK_ID = 10,
    TOK_KW_BREAK = 11,
    TOK_KW_ELIF = 12,
    TOK_KW_ELSE = 13,
    TOK_KW_EXIT = 14,
    TOK_KW_FALSE = 15,
    TOK_KW_FN = 16,
    TOK_KW_FOR = 17,
    TOK_KW_IF = 18,
    TOK_KW_IN = 19,
    TOK_KW_RETURN = 20,
    TOK_KW_TRUE = 21,
    TOK_KW_WHILE = 22,
    TOK_NUM = 23,
    TOK_OP_ACCESS = 24,
    TOK_OP_ADD = 25,
    TOK_OP_DIV = 26,
    TOK_OP_EQ = 27,
    TOK_OP_GE = 28,
    TOK_OP_GT = 29,
    TOK_OP_LE = 30,
    TOK_OP_LT = 31,
    TOK_OP_MOD = 32,
    TOK_OP_MUL = 33,
    TOK_OP_POW = 34,
    TOK_OP_SUB = 35,
    TOK_STRING = 36,
    TOK_SYM_BSLASH = 37,
    TOK_SYM_COMMA = 38,
    TOK_SYM_CURLY_L = 39,
    TOK_SYM_CURLY_R = 40,
    TOK_SYM_PAREN_L = 41,
    TOK_SYM_PAREN_R = 42,
    TOK_SYM_SEMICOLON = 43,
    TOK_SYM_SQUARE_L = 44,
    TOK_SYM_SQUARE_R = 45,
};

struct TokenView {
    int id;
    size_t line;
    size_t column;
    std::string lexeme;
};

struct LegacyReaderDeleter {
    void operator()(LegacyReader* r) const noexcept { legacy_reader_close(r); }
};

std::vector<TokenView> lex_single_line(const std::string& input)
{
    std::unique_ptr<LegacyReader, LegacyReaderDeleter> reader(
        legacy_reader_from_memory(input.data(), input.size()));
    REQUIRE(reader != nullptr);

    LegacyTokenData* raw = nullptr;
    size_t count = 0;
    REQUIRE(legacy_lex_line(reader.get(), &raw, &count));

    std::vector<TokenView> result;
    result.reserve(count);
    for (size_t i = 0; i < count; ++i) {
        result.push_back(TokenView{
            raw[i].id,
            raw[i].line,
            raw[i].column,
            raw[i].lexeme ? std::string(raw[i].lexeme) : std::string{}
        });
    }
    legacy_free_tokens(raw, count);
    return result;
}

} // namespace

TEST_CASE("Legacy lexer recognizes keywords and identifiers", "[lexer]")
{
    auto toks = lex_single_line(
        "fn for while if elif else in return break exit true false foo_1\n");
    REQUIRE(toks.size() == 13);
    CHECK(toks[0].id == TOK_KW_FN);
    CHECK(toks[1].id == TOK_KW_FOR);
    CHECK(toks[2].id == TOK_KW_WHILE);
    CHECK(toks[3].id == TOK_KW_IF);
    CHECK(toks[4].id == TOK_KW_ELIF);
    CHECK(toks[5].id == TOK_KW_ELSE);
    CHECK(toks[6].id == TOK_KW_IN);
    CHECK(toks[7].id == TOK_KW_RETURN);
    CHECK(toks[8].id == TOK_KW_BREAK);
    CHECK(toks[9].id == TOK_KW_EXIT);
    CHECK(toks[10].id == TOK_KW_TRUE);
    CHECK(toks[11].id == TOK_KW_FALSE);
    CHECK(toks[12].id == TOK_ID);
    CHECK(toks[12].lexeme == "foo_1");
}

TEST_CASE("Legacy lexer recognizes operators, punctuation, numbers, strings",
          "[lexer]")
{
    auto toks = lex_single_line(
        "x = 123_456 + 2 ^ 3; y += \"hello world\" == <= >= < > != . \\ , { } [ ] ( )\n");
    REQUIRE(toks.size() == 27);
    CHECK(toks[0].id == TOK_ID);
    CHECK(toks[1].id == TOK_ASSIGN);
    CHECK(toks[2].id == TOK_NUM);
    CHECK(toks[2].lexeme == "123_456");
    CHECK(toks[3].id == TOK_OP_ADD);
    CHECK(toks[4].id == TOK_NUM);
    CHECK(toks[5].id == TOK_OP_POW);
    CHECK(toks[7].id == TOK_SYM_SEMICOLON);
    CHECK(toks[9].id == TOK_ASSIGN_ADD);
    CHECK(toks[10].id == TOK_STRING);
    CHECK(toks[10].lexeme == "hello world");
    CHECK(toks[11].id == TOK_OP_EQ);
    CHECK(toks[12].id == TOK_OP_LE);
    CHECK(toks[13].id == TOK_OP_GE);
    CHECK(toks[14].id == TOK_OP_LT);
    CHECK(toks[15].id == TOK_OP_GT);
    // Legacy lexer currently emits INVALID for '!' followed by ASSIGN for '='
    CHECK(toks[16].id == TOK_INVALID);
    CHECK(toks[17].id == TOK_ASSIGN);
    CHECK(toks[18].id == TOK_OP_ACCESS);
    CHECK(toks[19].id == TOK_SYM_BSLASH);
    CHECK(toks[20].id == TOK_SYM_COMMA);
    CHECK(toks[21].id == TOK_SYM_CURLY_L);
    CHECK(toks[22].id == TOK_SYM_CURLY_R);
    CHECK(toks[23].id == TOK_SYM_SQUARE_L);
    CHECK(toks[24].id == TOK_SYM_SQUARE_R);
    CHECK(toks[25].id == TOK_SYM_PAREN_L);
    CHECK(toks[26].id == TOK_SYM_PAREN_R);
}

TEST_CASE("Legacy lexer handles # line comments and nested /* */ block comments",
          "[lexer]")
{
    auto line_c = lex_single_line("42 # trailing comment\n");
    REQUIRE(line_c.size() == 2);
    CHECK(line_c[0].id == TOK_NUM);
    CHECK(line_c[1].id == TOK_COMMENT_LINE);

    auto block_c = lex_single_line("1 /* outer /* inner */ still */ + 2\n");
    REQUIRE(block_c.size() == 4);
    CHECK(block_c[0].id == TOK_NUM);
    CHECK(block_c[1].id == TOK_COMMENT_BLOCK);
    CHECK(block_c[2].id == TOK_OP_ADD);
    CHECK(block_c[3].id == TOK_NUM);
}
