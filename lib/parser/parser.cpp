/// @file
/// @brief The token cursor, error recovery, and the entry points of the parser.

#include "slang/parser/parser.hpp"

#include "parser_internal.hpp"
#include "slang/lexer/lexer.hpp"
#include "slang/support/format.hpp"
#include "slang/support/logger.hpp"

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace slang::parser {

using diag::Code;

Parser::Parser(const source::SourceBuffer& buffer, diag::DiagnosticEngine& diag,
               support::Logger* logger)
    : diag_(diag), logger_(logger)
{
    lexer::Lexer lex(buffer, diag_, logger_,
                     lexer::LexerOptions{.emit_comments = false,
                                         .emit_doc_comments = true});
    tokens_ = lex.tokenize_all();
}

const lexer::Token& Parser::peek(std::size_t offset) const noexcept
{
    std::size_t idx = pos_;
    std::size_t seen = 0;
    while (idx < tokens_.size()) {
        const auto kind = tokens_[idx].kind;
        if (lexer::is_comment(kind)) {
            ++idx;
            continue;
        }
        if (seen == offset)
            return tokens_[idx];
        ++seen;
        ++idx;
    }
    return tokens_.back();
}

const lexer::Token& Parser::previous() const noexcept
{
    if (pos_ == 0)
        return tokens_.front();
    std::size_t idx = pos_ - 1;
    while (idx > 0 && lexer::is_comment(tokens_[idx].kind))
        --idx;
    return tokens_[idx];
}

void Parser::skip_trivia() noexcept
{
    while (pos_ < tokens_.size() && lexer::is_comment(tokens_[pos_].kind))
        ++pos_;
}

bool Parser::at_eof() const noexcept
{
    return peek().kind == lexer::TokenKind::EndOfFile;
}

bool Parser::check(lexer::TokenKind kind, std::size_t offset) const noexcept
{
    return peek(offset).kind == kind;
}

const lexer::Token& Parser::advance() noexcept
{
    skip_trivia();
    if (pos_ < tokens_.size() &&
        tokens_[pos_].kind != lexer::TokenKind::EndOfFile) {
        return tokens_[pos_++];
    }
    return tokens_.back();
}

bool Parser::match(lexer::TokenKind kind) noexcept
{
    if (check(kind)) {
        advance();
        return true;
    }
    return false;
}

bool Parser::expect(lexer::TokenKind kind, std::string_view expected_desc)
{
    if (check(kind)) {
        advance();
        return true;
    }
    const auto& tok = peek();
    diag_.report(
        Code::P0001,
        support::format("expected {}, found '{}'", expected_desc,
                    lexer::to_string(tok.kind)),
        tok.span);
    return false;
}

std::string_view Parser::take_doc_comments(ast::BumpArena& arena)
{
    std::string combined;
    while (pos_ < tokens_.size() && lexer::is_comment(tokens_[pos_].kind)) {
        if (tokens_[pos_].kind == lexer::TokenKind::DocCommentLine ||
            tokens_[pos_].kind == lexer::TokenKind::DocCommentBlock) {
            if (!combined.empty())
                combined.push_back('\n');
            combined += tokens_[pos_].lexeme;
        }
        ++pos_;
    }
    return arena.intern(combined);
}

void Parser::synchronize_top_item() noexcept
{
    while (!at_eof()) {
        const auto k = peek().kind;
        if (k == lexer::TokenKind::KwPub || k == lexer::TokenKind::KwFun ||
            k == lexer::TokenKind::KwStruct || k == lexer::TokenKind::KwPacked ||
            k == lexer::TokenKind::KwEnum ||
            k == lexer::TokenKind::KwInterface ||
            k == lexer::TokenKind::KwType || k == lexer::TokenKind::KwConst ||
            k == lexer::TokenKind::KwImport) {
            return;
        }
        advance();
    }
}

void Parser::synchronize_stmt() noexcept
{
    while (!at_eof()) {
        if (previous().kind == lexer::TokenKind::Semicolon)
            return;
        const auto k = peek().kind;
        if (k == lexer::TokenKind::RBrace || k == lexer::TokenKind::KwConst ||
            k == lexer::TokenKind::KwVar || k == lexer::TokenKind::KwFor ||
            k == lexer::TokenKind::KwIf || k == lexer::TokenKind::KwMatch ||
            k == lexer::TokenKind::KwRegion ||
            k == lexer::TokenKind::KwReturn || k == lexer::TokenKind::KwBreak ||
            k == lexer::TokenKind::KwContinue ||
            k == lexer::TokenKind::KwYield || k == lexer::TokenKind::KwFun ||
            k == lexer::TokenKind::KwStruct || k == lexer::TokenKind::KwEnum) {
            return;
        }
        advance();
    }
}

ParseResult Parser::parse_program()
{
    support::ScopedPhaseTimer timer(logger_, support::LogCategory::Parser,
                                    "parse_program");
    ParseResult result;
    const auto start = peek().span.start;

    std::vector<ast::ImportDecl> imports;
    std::vector<const ast::Item*> items;

    while (!at_eof()) {
        if (check(lexer::TokenKind::KwImport)) {
            imports.push_back(parse_import(result.arena));
        } else {
            const ast::Item* item = parse_top_item(result.arena);
            if (item != nullptr)
                items.push_back(item);
        }
    }

    result.program.imports = result.arena.alloc_span(imports);
    result.program.items = result.arena.alloc_span(items);
    result.program.span = merge_span(start, peek().span);

    if (logger_ != nullptr) {
        logger_->log_lazy(support::LogLevel::Debug,
                          support::LogCategory::Parser, [&result]() {
                              return support::format(
                                  "parsed {} imports and {} top-level items",
                                  result.program.imports.size(),
                                  result.program.items.size());
                          });
    }
    return result;
}

const ast::Expr* Parser::parse_single_expr(ast::BumpArena& arena)
{
    return parse_expr(arena, 1);
}

} // namespace slang::parser
