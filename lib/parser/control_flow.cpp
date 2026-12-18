/// @file
/// @brief Parsing of the expressions that choose between blocks.

#include "slang/parser/parser.hpp"

#include "parser_internal.hpp"
#include "slang/bigint/bigint.hpp"
#include "slang/support/format.hpp"

#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace slang::parser {

using diag::Code;

const ast::Expr* Parser::parse_region_expr(ast::BumpArena& arena,
                                           std::string_view label)
{
    const auto start = advance().span.start; // 'region'
    std::string_view name;
    const ast::Expr* cap = nullptr;
    const ast::Expr* from = nullptr;

    if (check(lexer::TokenKind::Identifier))
        name = arena.intern(advance().lexeme);
    const auto options = peek().span;
    if (match(lexer::TokenKind::LBracket)) {
        fail(Code::P0006, "the size of a region is written 'region r(cap: n)'",
             options);
        parse_expr(arena);
        expect(lexer::TokenKind::RBracket, "']'");
    } else if (match(lexer::TokenKind::LParen)) {
        if (name.empty())
            fail(Code::P0006, "a region with options needs a name: "
                              "'region r(cap: n)'",
                 options);
        const bool is_from = peek().lexeme == "from";
        if (is_from || peek().lexeme == "cap")
            advance();
        else
            fail(Code::P0006, "expected 'cap' or 'from' in region header",
                 peek().span);
        expect(lexer::TokenKind::Colon, "':' after the region option");
        (is_from ? from : cap) = parse_expr(arena);
        expect(lexer::TokenKind::RParen, "')' closing region options");
    }

    const ast::BlockStmt* body = parse_block(arena);
    return arena.make<ast::Expr>(ast::Expr{
        .span = merge_span(start, body->span),
        .kind = ast::RegionExpr{
            .label = label,
            .name = name,
            .cap = cap,
            .from = from,
            .body = body},
    });
}

const ast::Expr* Parser::parse_if_expr(ast::BumpArena& arena,
                                       std::string_view label)
{
    const auto start = advance().span.start; // 'if'
    std::vector<ast::IfBranch> branches;

    auto parse_branch = [&](source::SourceLocation bstart) -> ast::IfBranch {
        if (check(lexer::TokenKind::KwConst) ||
            check(lexer::TokenKind::KwVar)) {
            const bool is_mut = match(lexer::TokenKind::KwVar);
            if (!is_mut)
                advance(); // 'const'
            const ast::Pattern* pat = parse_pattern(arena);
            expect(lexer::TokenKind::Equal, "'=' after pattern in if binding");
            const ast::Expr* scrut = parse_expr(arena);
            const ast::BlockStmt* body = parse_block(arena);
            return ast::IfBranch{
                .is_pattern_branch = true,
                .is_mut = is_mut,
                .pattern = pat,
                .scrutinee = scrut,
                .body = body,
                .span = merge_span(bstart, body->span),
            };
        }
        const ast::Expr* cond = parse_expr(arena);
        const ast::BlockStmt* body = parse_block(arena);
        return ast::IfBranch{
            .condition = cond,
            .body = body,
            .span = merge_span(bstart, body->span),
        };
    };

    branches.push_back(parse_branch(start));

    const ast::BlockStmt* else_blk = nullptr;
    while (check(lexer::TokenKind::KwElif) || check(lexer::TokenKind::KwElse)) {
        const bool is_else = match(lexer::TokenKind::KwElse);
        if (is_else && !check(lexer::TokenKind::KwIf)) {
            else_blk = parse_block(arena);
            break;
        }
        // One spelling; the rest is read as if it had been used.
        if (is_else)
            diag_.report(Code::P0001, "'else if' is written 'elif'",
                         merge_span(previous().span.start, peek().span));
        advance();
        const auto bstart = previous().span.start;
        branches.push_back(parse_branch(bstart));
    }

    return arena.make<ast::Expr>(ast::Expr{
        .span = merge_span(start, previous().span),
        .kind = ast::IfExpr{.label = label,
                            .branches = arena.alloc_span(branches),
                            .else_block = else_blk},
    });
}

const ast::Expr* Parser::parse_match_expr(ast::BumpArena& arena,
                                          std::string_view label)
{
    const auto start = advance().span.start; // 'match'
    const ast::Expr* scrutinee = parse_expr(arena);
    expect(lexer::TokenKind::LBrace, "'{' starting match arms");

    std::vector<ast::MatchArm> arms;
    while (!at_eof() && !check(lexer::TokenKind::RBrace)) {
        const auto astart = peek().span.start;
        const ast::Pattern* pat = parse_pattern(arena);
        expect(lexer::TokenKind::FatArrow, "'=>' in match arm");

        const ast::BlockStmt* blk = nullptr;
        const ast::Expr* expr = nullptr;
        if (check(lexer::TokenKind::LBrace)) {
            blk = parse_block(arena);
            match(lexer::TokenKind::Comma);
        } else {
            expr = parse_expr(arena);
            if (!check(lexer::TokenKind::RBrace))
                expect(lexer::TokenKind::Comma, "',' after match arm expression");
            else
                match(lexer::TokenKind::Comma);
        }

        arms.push_back(ast::MatchArm{
            .pattern = pat,
            .block_body = blk,
            .expr_body = expr,
            .span = merge_span(astart, previous().span),
        });
        if (!recover(Boundary::Element))
            break;
    }

    expect(lexer::TokenKind::RBrace, "'}' closing match expression");
    return arena.make<ast::Expr>(ast::Expr{
        .span = merge_span(start, previous().span),
        .kind = ast::MatchExpr{.label = label,
                               .scrutinee = scrutinee,
                               .arms = arena.alloc_span(arms)},
    });
}

const ast::Expr* Parser::parse_select_expr(ast::BumpArena& arena)
{
    const auto start = advance().span.start; // 'select'
    expect(lexer::TokenKind::LBrace, "'{' starting select arms");

    std::vector<ast::SelectArm> arms;
    while (!at_eof() && !check(lexer::TokenKind::RBrace)) {
        const auto astart = peek().span.start;
        if (check(lexer::TokenKind::Identifier) && peek().lexeme == "_" &&
            check(lexer::TokenKind::LBrace, 1)) {
            advance(); // '_'
            const ast::BlockStmt* body = parse_block(arena);
            arms.push_back(ast::SelectArm{
                .kind = ast::SelectArmKind::Default,
                .body = body,
                .span = merge_span(astart, body->span),
            });
        } else if (check(lexer::TokenKind::Identifier) &&
                   check(lexer::TokenKind::Comma, 1) &&
                   check(lexer::TokenKind::Identifier, 2) &&
                   check(lexer::TokenKind::LeftArrow, 3)) {
            const std::string_view rname = arena.intern(advance().lexeme);
            advance(); // ','
            const std::string_view okname = arena.intern(advance().lexeme);
            advance(); // '<-'
            const ast::Expr* ch = parse_expr(arena);
            const ast::BlockStmt* body = parse_block(arena);
            arms.push_back(ast::SelectArm{
                .kind = ast::SelectArmKind::Recv,
                .recv_name = rname,
                .ok_name = okname,
                .chan = ch,
                .body = body,
                .span = merge_span(astart, body->span),
            });
        } else {
            const ast::Expr* lhs = parse_expr(arena);
            expect(lexer::TokenKind::LeftArrow, "'<-' in select arm");
            const ast::Expr* rhs = parse_expr(arena);
            const ast::BlockStmt* body = parse_block(arena);
            std::string_view maybe_recv;
            if (const auto* id = std::get_if<ast::IdentExpr>(&lhs->kind))
                maybe_recv = id->name;
            arms.push_back(ast::SelectArm{
                .kind = ast::SelectArmKind::Send,
                .recv_name = maybe_recv,
                .chan = lhs,
                .send_val = rhs,
                .body = body,
                .span = merge_span(astart, body->span),
            });
        }
        match(lexer::TokenKind::Comma);
        if (!recover(Boundary::Element))
            break;
    }

    expect(lexer::TokenKind::RBrace, "'}' closing select expression");
    return arena.make<ast::Expr>(ast::Expr{
        .span = merge_span(start, previous().span),
        .kind = ast::SelectExpr{.arms = arena.alloc_span(arms)},
    });
}

const ast::Pattern* Parser::parse_pattern(ast::BumpArena& arena)
{
    const auto& tok = peek();
    // `_: T` tests the type without a name for the value.
    if (tok.kind == lexer::TokenKind::Identifier && tok.lexeme == "_" &&
        !check(lexer::TokenKind::Colon, 1)) {
        advance();
        return arena.make<ast::Pattern>(
            ast::Pattern{.span = tok.span, .kind = ast::WildcardPattern{}});
    }
    const bool is_negative = tok.kind == lexer::TokenKind::Minus &&
                             check(lexer::TokenKind::Integer, 1);
    if (is_negative || tok.kind == lexer::TokenKind::Integer) {
        const auto start = tok.span.start;
        if (is_negative)
            advance();
        const auto& number = advance();
        BigInt value = BigInt::parse(number.lexeme).value_or(BigInt{});
        return arena.make<ast::Pattern>(ast::Pattern{
            .span = merge_span(start, number.span),
            .kind = ast::IntPattern{
                .raw = arena.intern(
                    support::format("{}{}", is_negative ? "-" : "", number.lexeme)),
                .value = is_negative ? -value : std::move(value)},
        });
    }
    if (tok.kind == lexer::TokenKind::Char) {
        advance();
        return arena.make<ast::Pattern>(ast::Pattern{
            .span = tok.span,
            .kind = ast::CharPattern{.codepoint = decode_utf8_scalar(tok.lexeme),
                                     .utf8 = arena.intern(tok.lexeme)},
        });
    }
    if (tok.kind == lexer::TokenKind::String) {
        advance();
        return arena.make<ast::Pattern>(ast::Pattern{
            .span = tok.span,
            .kind = ast::StringPattern{.value = arena.intern(tok.lexeme)},
        });
    }
    if (tok.kind == lexer::TokenKind::KwTrue ||
        tok.kind == lexer::TokenKind::KwFalse) {
        const bool val = (tok.kind == lexer::TokenKind::KwTrue);
        advance();
        return arena.make<ast::Pattern>(ast::Pattern{
            .span = tok.span, .kind = ast::BoolPattern{.value = val}});
    }
    if (tok.kind == lexer::TokenKind::Identifier) {
        const auto start = tok.span.start;
        if (check(lexer::TokenKind::Colon, 1)) {
            const std::string_view binding = arena.intern(advance().lexeme);
            advance(); // ':'
            const ast::TypeNode* ty = parse_type(arena);
            return arena.make<ast::Pattern>(ast::Pattern{
                .span = merge_span(start, previous().span),
                .kind = ast::TypePattern{.binding = binding, .type = ty},
            });
        }
        std::vector<std::string_view> path;
        path.push_back(arena.intern(advance().lexeme));
        while (match(lexer::TokenKind::Dot)) {
            if (check(lexer::TokenKind::Identifier))
                path.push_back(arena.intern(advance().lexeme));
            else
                expect(lexer::TokenKind::Identifier, "enum variant name");
        }
        std::vector<const ast::Pattern*> subs;
        bool has_parens = false;
        if (match(lexer::TokenKind::LParen)) {
            has_parens = true;
            while (!at_eof() && !check(lexer::TokenKind::RParen)) {
                subs.push_back(parse_pattern(arena));
                if (!match(lexer::TokenKind::Comma))
                    break;
            }
            expect(lexer::TokenKind::RParen, "')' closing pattern arguments");
        }
        return arena.make<ast::Pattern>(ast::Pattern{
            .span = merge_span(start, previous().span),
            .kind = ast::PathPattern{.path = arena.alloc_span(path),
                                     .subpatterns = arena.alloc_span(subs),
                                     .has_parens = has_parens},
        });
    }

    fail(
        Code::P0007,
        support::format("expected pattern, found {}", lexer::describe(tok)),
        tok.span);
    advance();
    return arena.make<ast::Pattern>(
        ast::Pattern{.span = tok.span, .kind = ast::WildcardPattern{}});
}

} // namespace slang::parser
