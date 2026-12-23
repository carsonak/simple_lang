/// @file
/// @brief The token cursor, error recovery, and the entry points of the parser.

#include "slang/parser/parser.hpp"

#include "parser_internal.hpp"
#include "slang/lexer/lexer.hpp"
#include "slang/support/format.hpp"
#include "slang/support/logger.hpp"
#include "slang/support/spelling.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include "slang/diag/codes.hpp"
#include "slang/ast/declarations.hpp"
#include "slang/ast/expressions.hpp"

namespace slang::parser {

using diag::Code;

Parser::Parser(const source::SourceBuffer& buffer, diag::DiagnosticEngine& diag,
               support::Logger* logger)
    : diag_(diag), logger_(logger),
      is_test_file_(buffer.name().ends_with("_test.sl"))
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
    if (kind == lexer::TokenKind::Semicolon && !failed_ && starts_line() &&
        tok.kind != lexer::TokenKind::Invalid) {
        // Forgotten at the end of the line above: point there, and go on as
        // if it were there.
        source::SourceSpan end = previous().span;
        end.start.column += end.length;
        end.start.offset += end.length;
        end.length = 1;
        diag_.report(Code::P0001, support::format("expected {}", expected_desc),
                     end);
        return false;
    }
    // `retrun x;` reads as the name `retrun` followed by a stray `x`.
    std::string hint = opened_at(kind);
    if (hint.empty() && previous_starts_statement())
        hint = keyword_hint(previous());
    fail(Code::P0001,
         support::format("expected {}, found {}", expected_desc,
                         lexer::describe(tok)),
         tok.span, std::move(hint));
    return false;
}

std::string Parser::opened_at(lexer::TokenKind closing) const
{
    using lexer::TokenKind;
    const auto opens = [closing](TokenKind k) {
        switch (closing) {
        case TokenKind::RParen: return k == TokenKind::LParen;
        case TokenKind::RBracket:
            return k == TokenKind::LBracket || k == TokenKind::GenericOpen;
        case TokenKind::RBrace:
            return k == TokenKind::LBrace || k == TokenKind::DotLBrace;
        default: return false;
        }
    };
    // Walk back over pairs that are closed already.
    std::size_t depth = 0;
    for (std::size_t i = std::min(pos_, tokens_.size()); i > 0; --i) {
        const lexer::Token& tok = tokens_[i - 1];
        if (tok.kind == closing)
            ++depth;
        else if (opens(tok.kind) && depth-- == 0) {
            if (tok.span.start.line == peek().span.start.line)
                return {};
            return support::format("the {} it closes is on line {}",
                                   lexer::describe(tok), tok.span.start.line);
        }
    }
    return {};
}

void Parser::fail(diag::Code code, std::string message, source::SourceSpan span,
                  std::string hint)
{
    if (!failed_ && !check(lexer::TokenKind::Invalid))
        diag_.report(code, std::move(message), span, std::move(hint));
    if (!failed_)
        failed_at_ = pos_;
    failed_ = true;
}

std::string Parser::keyword_hint(const lexer::Token& word)
{
    if (word.kind != lexer::TokenKind::Identifier)
        return {};
    support::Closest closest(word.lexeme);
    for (const std::string_view keyword : lexer::keywords())
        closest.offer(keyword);
    return closest.hint();
}

bool Parser::previous_starts_statement() const noexcept
{
    // Skip the previous token itself, then the comments before it.
    std::size_t idx = pos_;
    bool passed_previous = false;
    while (idx > 0) {
        --idx;
        if (lexer::is_comment(tokens_[idx].kind))
            continue;
        if (!passed_previous) {
            passed_previous = true;
            continue;
        }
        const auto kind = tokens_[idx].kind;
        return kind == lexer::TokenKind::Semicolon || kind == lexer::TokenKind::LBrace ||
               kind == lexer::TokenKind::RBrace;
    }
    return passed_previous;
}

bool Parser::stepped_range_ahead() const noexcept
{
    if (!check(lexer::TokenKind::LParen))
        return false;
    std::size_t depth = 0;
    bool has_range = false;
    for (std::size_t i = 0;; ++i) {
        const lexer::TokenKind kind = peek(i).kind;
        if (kind == lexer::TokenKind::EndOfFile)
            return false;
        if (kind == lexer::TokenKind::LParen || kind == lexer::TokenKind::LBracket ||
            kind == lexer::TokenKind::LBrace)
            ++depth;
        else if (kind == lexer::TokenKind::RParen || kind == lexer::TokenKind::RBracket ||
                 kind == lexer::TokenKind::RBrace)
            --depth;
        else if (kind == lexer::TokenKind::DotDot && depth == 1)
            has_range = true;
        if (depth == 0)
            return has_range && check(lexer::TokenKind::Dot, i + 1) &&
                   peek(i + 2).kind == lexer::TokenKind::Identifier &&
                   peek(i + 2).lexeme == "by" && check(lexer::TokenKind::LParen, i + 3);
    }
}

bool Parser::starts_line() const noexcept
{
    return pos_ == 0 || at_eof() ||
           previous().span.start.line < peek().span.start.line;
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

bool Parser::recover(Boundary boundary) noexcept
{
    using lexer::TokenKind;
    if (!failed_)
        return true;

    const auto starts_item = [this] {
        switch (peek().kind) {
        case TokenKind::KwImport:
        case TokenKind::KwPub:
        case TokenKind::KwFun:
        case TokenKind::KwOp:
        case TokenKind::KwStruct:
        case TokenKind::KwPacked:
        case TokenKind::KwEnum:
        case TokenKind::KwInterface:
        case TokenKind::KwFits:
        case TokenKind::KwType:
        case TokenKind::KwConst:
        case TokenKind::At: return true;
        default: return false;
        }
    };
    const auto starts_stmt = [this] {
        switch (peek().kind) {
        case TokenKind::KwConst:
        case TokenKind::KwVar:
        case TokenKind::KwFor:
        case TokenKind::KwIf:
        case TokenKind::KwMatch:
        case TokenKind::KwRegion:
        case TokenKind::KwReturn:
        case TokenKind::KwBreak:
        case TokenKind::KwContinue:
        case TokenKind::KwYield: return true;
        default: return false;
        }
    };
    // A statement where an element belongs: the list was not closed. Not so when
    // the keyword is used as a name, as in `type: 1` or `const => 2`.
    const auto leaves_list = [&] {
        if (!starts_line() || !starts_stmt())
            return false;
        const TokenKind after = peek(1).kind;
        return after != TokenKind::Colon && after != TokenKind::Comma &&
               after != TokenKind::FatArrow;
    };
    // Looking only at the start of lines keeps the rest of a broken line from
    // being taken for something new.
    const auto is_here = [&](bool closed) {
        const TokenKind before = previous().kind;
        const bool ended =
            closed || before == TokenKind::Semicolon || before == TokenKind::RBrace;
        switch (boundary) {
        case Boundary::Item: return starts_line() && (ended || starts_item());
        case Boundary::Body: return check(TokenKind::LBrace);
        case Boundary::Member:
            return starts_line() && (ended || check(TokenKind::KwFun) ||
                                     check(TokenKind::KwOp) ||
                                     check(TokenKind::KwPub));
        case Boundary::Statement: return starts_line() && (ended || starts_stmt());
        case Boundary::Element:
            return starts_line() && (closed || before == TokenKind::Comma);
        }
        return false;
    };

    // Going on with the wrong token itself would find the same error again.
    // It stays only where it may begin the next thing to read, and only once, so
    // that every caller makes progress.
    const bool may_resume_here = [&] {
        if (recovered_at_ == pos_)
            return false;
        switch (boundary) {
        case Boundary::Item: return starts_item();
        case Boundary::Body: return true;
        case Boundary::Member:
            return check(TokenKind::KwFun) || check(TokenKind::KwPub) ||
                   starts_item();
        case Boundary::Statement: return starts_item() || starts_stmt();
        case Boundary::Element: return leaves_list();
        }
        return false;
    }();
    if (pos_ == failed_at_ && !check(TokenKind::RBrace) && !may_resume_here)
        advance();

    std::size_t depth = 0;
    bool closed = false; // The last token ended a pair of braces.
    while (!at_eof()) {
        const bool at_edge = peek().span.start.column == 1 && starts_line();
        // At the left edge there are only items: a brace is missing.
        if (at_edge && starts_item() && (depth > 0 || boundary != Boundary::Item))
            return false;
        if (depth == 0) {
            if (boundary == Boundary::Body && starts_line() &&
                !check(TokenKind::LBrace) && (starts_item() || starts_stmt()))
                return false;
            if (boundary == Boundary::Element && leaves_list())
                return false;
            if (is_here(closed)) {
                failed_ = false;
                recovered_at_ = pos_;
                return true;
            }
            if (check(TokenKind::RBrace) && boundary != Boundary::Item) {
                // The end of what encloses this; its caller reads the brace.
                failed_ = boundary == Boundary::Body;
                return !failed_;
            }
        }
        closed = false;
        if (check(TokenKind::LBrace) || check(TokenKind::DotLBrace)) {
            ++depth;
        } else if (check(TokenKind::RBrace) && depth > 0) {
            --depth;
            closed = depth == 0;
        }
        advance();
    }
    failed_ = boundary != Boundary::Item;
    return !failed_;
}

ParseResult Parser::parse_program()
{
    support::ScopedPhaseTimer timer(logger_, support::LogCategory::Parser,
                                    "parse_program");
    ParseResult result;
    const auto start = peek().span.start;

    std::vector<ast::ImportDecl> imports;
    std::vector<const ast::Item*> items;
    std::vector<ast::FitsDecl> fits;

    while (!at_eof()) {
        const std::size_t before = pos_;
        if (check(lexer::TokenKind::KwImport)) {
            imports.push_back(parse_import(result.arena));
        } else if (check(lexer::TokenKind::KwFits)) {
            fits.push_back(parse_fits(result.arena, items));
        } else {
            const ast::Item* item = parse_top_item(result.arena);
            if (item != nullptr)
                items.push_back(item);
        }
        recover(Boundary::Item);
        if (pos_ == before)
            advance(); // Guarantee forward progress on malformed input.
    }

    result.program.imports = result.arena.alloc_span(imports);
    result.program.items = result.arena.alloc_span(items);
    result.program.fits = result.arena.alloc_span(fits);
    // Every name written outside the imports, to find an import that is not
    // used: also in a generic function that nothing instantiates.
    std::vector<std::pair<std::string_view, bool>> names;
    std::ranges::sort(field_inits_);
    lexer::TokenKind before = lexer::TokenKind::EndOfFile;
    for (const lexer::Token& tok : tokens_) {
        // `wait` is a name where a method is declared or called. Keywords have no text.
        const bool is_wait_method =
            tok.kind == lexer::TokenKind::KwWait &&
            (before == lexer::TokenKind::Dot || before == lexer::TokenKind::KwFun);
        before = tok.kind;
        if (tok.kind != lexer::TokenKind::Identifier && !is_wait_method)
            continue;
        const bool in_import = std::ranges::any_of(
            imports, [&tok](const ast::ImportDecl& import) {
                return tok.span.start.offset >= import.span.start.offset &&
                       tok.span.start.offset <
                           import.span.start.offset + import.span.length;
            });
        if (!in_import)
            names.emplace_back(is_wait_method ? std::string_view("wait")
                                              : std::string_view(tok.lexeme),
                               !std::ranges::binary_search(field_inits_,
                                                           tok.span.start.offset));
    }
    std::ranges::sort(names);
    // How often each name is written, to find declarations that nothing uses.
    std::vector<std::uint32_t> counts;
    std::vector<std::string_view> unique;
    for (const auto& [name, counts_as_use] : names) {
        if (unique.empty() || unique.back() != name) {
            unique.push_back(name);
            counts.push_back(0);
        }
        counts.back() += counts_as_use ? 1 : 0;
    }
    // The tokens end with the parser; the tree keeps its own copies.
    for (auto& name : unique)
        name = result.arena.intern(name);
    result.program.names = result.arena.alloc_span(unique);
    result.program.name_counts = result.arena.alloc_span(counts);
    result.program.span = merge_span(start, peek().span);
    result.program.is_test_file = is_test_file_;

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
