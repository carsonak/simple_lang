/// @file
/// @brief Parsing of blocks, statements, and loops.

#include "slang/parser/parser.hpp"

#include "parser_internal.hpp"

#include <cstddef>
#include <optional>
#include <string_view>
#include <variant>
#include <vector>
#include "slang/diag/codes.hpp"
#include "slang/ast/expressions.hpp"
#include "slang/ast/operators.hpp"
#include "slang/ast/statements.hpp"
#include "slang/ast/types.hpp"

namespace slang::parser {

using diag::Code;

namespace {

/// @brief Maps an assignment TokenKind to its corresponding ast::AssignOp.
/// @param kind Candidate token kind.
/// @return Matching AssignOp, or `std::nullopt`.
std::optional<ast::AssignOp> token_to_assign_op(lexer::TokenKind kind) noexcept
{
    using lexer::TokenKind;
    using ast::AssignOp;
    switch (kind) {
    case TokenKind::Equal: return AssignOp::Assign;
    case TokenKind::PlusEqual: return AssignOp::AddAssign;
    case TokenKind::MinusEqual: return AssignOp::SubAssign;
    case TokenKind::StarEqual: return AssignOp::MulAssign;
    case TokenKind::SlashEqual: return AssignOp::DivAssign;
    case TokenKind::PercentEqual: return AssignOp::ModAssign;
    case TokenKind::StarStarEqual: return AssignOp::PowAssign;
    case TokenKind::AmpEqual: return AssignOp::AndAssign;
    case TokenKind::PipeEqual: return AssignOp::OrAssign;
    case TokenKind::CaretEqual: return AssignOp::XorAssign;
    case TokenKind::LessLessEqual: return AssignOp::ShlAssign;
    case TokenKind::GreaterGreaterEqual: return AssignOp::ShrAssign;
    default: return std::nullopt;
    }
}

/// @brief Tests whether @p expr is block-terminated and does not require a trailing `;` as a statement.
/// @param expr Parsed expression node.
/// @return `true` for `if`, `match`, `region`, and `{ ... }` block expressions.
bool is_block_like_expr(const ast::Expr* expr) noexcept
{
    if (expr == nullptr)
        return false;
    return std::holds_alternative<ast::IfExpr>(expr->kind) ||
           std::holds_alternative<ast::MatchExpr>(expr->kind) ||
           std::holds_alternative<ast::SelectExpr>(expr->kind) ||
           std::holds_alternative<ast::BlockExpr>(expr->kind) ||
           std::holds_alternative<ast::RegionExpr>(expr->kind);
}

} // namespace

const ast::BlockStmt* Parser::parse_block(ast::BumpArena& arena,
                                          std::string_view label)
{
    const auto start = peek().span.start;
    std::vector<const ast::Stmt*> stmts;
    // Whatever is wrong before a block says nothing about the block.
    if (!recover(Boundary::Body) ||
        !expect(lexer::TokenKind::LBrace, "'{' starting block")) {
        return arena.make<ast::BlockStmt>(
            ast::BlockStmt{.label = label, .stmts = {}, .span = peek().span});
    }
    while (!at_eof() && !check(lexer::TokenKind::RBrace)) {
        const std::size_t before = pos_;
        stmts.push_back(parse_stmt(arena));
        if (!recover(Boundary::Statement))
            break;
        if (pos_ == before)
            advance(); // Guarantee forward progress on malformed input.
    }

    expect(lexer::TokenKind::RBrace, "'}' closing block");
    return arena.make<ast::BlockStmt>(ast::BlockStmt{
        .label = label,
        .stmts = arena.alloc_span(stmts),
        .span = merge_span(start, previous().span),
    });
}

const ast::Stmt* Parser::parse_stmt(ast::BumpArena& arena)
{
    const auto start = peek().span.start;

    if (check(lexer::TokenKind::KwConst) || check(lexer::TokenKind::KwVar))
        return parse_var_decl(arena, true);

    // Nested named function (`fun name[x](a: i64) -> i64 { ... }`), desugared
    // to an immutable local closure binding `const name = fun[x](...) { ... };`.
    if (check(lexer::TokenKind::KwFun) &&
        check(lexer::TokenKind::Identifier, 1)) {
        advance(); // 'fun'
        const std::string_view fname = arena.intern(advance().lexeme);
        const ast::Expr* clo = parse_closure(arena, start);
        return arena.make<ast::Stmt>(ast::Stmt{
            .span = merge_span(start, clo->span),
            .kind = ast::VarDeclStmt{
                .is_const = true,
                .name = fname,
                .tuple_names = {},
                .type = nullptr,
                .init = clo,
            },
        });
    }

    // Optional `:label` prefix on control-flow constructs (`for`, `if`, `match`, `region`, `{}`).
    if (check(lexer::TokenKind::Colon) && check(lexer::TokenKind::Identifier, 1)) {
        advance(); // ':'
        const std::string_view label = arena.intern(advance().lexeme);
        if (check(lexer::TokenKind::KwFor))
            return parse_for_stmt(arena, label);
        if (check(lexer::TokenKind::KwIf)) {
            const ast::Expr* e = parse_if_expr(arena, label);
            match(lexer::TokenKind::Semicolon);
            return arena.make<ast::Stmt>(ast::Stmt{
                .span = merge_span(start, e->span),
                .kind = ast::ExprStmt{.expr = e},
            });
        }
        if (check(lexer::TokenKind::KwMatch)) {
            const ast::Expr* e = parse_match_expr(arena, label);
            match(lexer::TokenKind::Semicolon);
            return arena.make<ast::Stmt>(ast::Stmt{
                .span = merge_span(start, e->span),
                .kind = ast::ExprStmt{.expr = e},
            });
        }
        if (check(lexer::TokenKind::KwRegion)) {
            const ast::Expr* e = parse_region_expr(arena, label);
            match(lexer::TokenKind::Semicolon);
            return arena.make<ast::Stmt>(ast::Stmt{
                .span = merge_span(start, e->span),
                .kind = ast::ExprStmt{.expr = e},
            });
        }
        if (check(lexer::TokenKind::LBrace)) {
            const ast::BlockStmt* blk = parse_block(arena, label);
            return arena.make<ast::Stmt>(ast::Stmt{
                .span = merge_span(start, blk->span),
                .kind = *blk,
            });
        }
        fail(
            Code::P0005, "expected 'for', 'if', 'match', 'region', or '{' after label",
            peek().span);
        return arena.make<ast::Stmt>(
            ast::Stmt{.span = merge_span(start, previous().span),
                      .kind = ast::ErrorStmt{}});
    }

    if (check(lexer::TokenKind::KwFor))
        return parse_for_stmt(arena);

    if (match(lexer::TokenKind::KwReturn)) {
        const ast::Expr* val = nullptr;
        if (!check(lexer::TokenKind::Semicolon) &&
            !check(lexer::TokenKind::RBrace)) {
            val = parse_expr(arena);
        }
        expect(lexer::TokenKind::Semicolon, "';' after return statement");
        return arena.make<ast::Stmt>(ast::Stmt{
            .span = merge_span(start, previous().span),
            .kind = ast::ReturnStmt{.value = val},
        });
    }

    if (match(lexer::TokenKind::KwBreak)) {
        std::string_view label;
        if (check(lexer::TokenKind::Colon) &&
            check(lexer::TokenKind::Identifier, 1)) {
            advance();
            label = arena.intern(advance().lexeme);
        }
        const ast::Expr* val = nullptr;
        if (!check(lexer::TokenKind::Semicolon) &&
            !check(lexer::TokenKind::RBrace)) {
            val = parse_expr(arena);
        }
        expect(lexer::TokenKind::Semicolon, "';' after break statement");
        return arena.make<ast::Stmt>(ast::Stmt{
            .span = merge_span(start, previous().span),
            .kind = ast::BreakStmt{.label = label, .value = val},
        });
    }

    if (match(lexer::TokenKind::KwContinue)) {
        std::string_view label;
        if (check(lexer::TokenKind::Colon) &&
            check(lexer::TokenKind::Identifier, 1)) {
            advance();
            label = arena.intern(advance().lexeme);
        }
        expect(lexer::TokenKind::Semicolon, "';' after continue statement");
        return arena.make<ast::Stmt>(ast::Stmt{
            .span = merge_span(start, previous().span),
            .kind = ast::ContinueStmt{.label = label},
        });
    }

    if (match(lexer::TokenKind::KwYield)) {
        std::string_view label;
        if (check(lexer::TokenKind::Colon) &&
            check(lexer::TokenKind::Identifier, 1)) {
            advance();
            label = arena.intern(advance().lexeme);
        }
        // Bare `yield;` suspends the current coroutine to let others run.
        const ast::Expr* val = nullptr;
        if (!label.empty() || !check(lexer::TokenKind::Semicolon))
            val = parse_expr(arena);
        expect(lexer::TokenKind::Semicolon, "';' after yield statement");
        return arena.make<ast::Stmt>(ast::Stmt{
            .span = merge_span(start, previous().span),
            .kind = ast::YieldStmt{.label = label, .value = val},
        });
    }

    if (check(lexer::TokenKind::LBrace)) {
        const ast::BlockStmt* blk = parse_block(arena);
        return arena.make<ast::Stmt>(
            ast::Stmt{.span = blk->span, .kind = *blk});
    }

    const ast::Expr* expr = parse_expr(arena);

    // Channel send statement: `ch <- value;`
    if (match(lexer::TokenKind::LeftArrow)) {
        const ast::Expr* val = parse_expr(arena);
        expect(lexer::TokenKind::Semicolon, "';' after channel send");
        return arena.make<ast::Stmt>(ast::Stmt{
            .span = merge_span(start, previous().span),
            .kind = ast::ChannelSendStmt{.channel = expr, .value = val},
        });
    }

    // Assignment or compound assignment: `lhs op= rhs;`
    if (auto op = token_to_assign_op(peek().kind)) {
        advance();
        const ast::Expr* rhs = parse_expr(arena);
        expect(lexer::TokenKind::Semicolon, "';' after assignment");
        return arena.make<ast::Stmt>(ast::Stmt{
            .span = merge_span(start, previous().span),
            .kind = ast::AssignStmt{.op = *op, .target = expr, .value = rhs},
        });
    }

    if (is_block_like_expr(expr)) {
        match(lexer::TokenKind::Semicolon);
    } else {
        expect(lexer::TokenKind::Semicolon, "';' after expression");
    }

    return arena.make<ast::Stmt>(ast::Stmt{
        .span = merge_span(start, previous().span),
        .kind = ast::ExprStmt{.expr = expr},
    });
}

const ast::Stmt* Parser::parse_var_decl(ast::BumpArena& arena,
                                        bool require_semicolon)
{
    const auto& kw = advance(); // 'const' or 'var'
    const bool is_const = (kw.kind == lexer::TokenKind::KwConst);

    std::string_view name;
    std::vector<std::string_view> tuple_names;
    if (match(lexer::TokenKind::LParen)) {
        while (!at_eof() && !check(lexer::TokenKind::RParen)) {
            if (check(lexer::TokenKind::Identifier)) {
                tuple_names.push_back(arena.intern(advance().lexeme));
            } else {
                expect(lexer::TokenKind::Identifier,
                       "variable name in tuple destructuring");
                break;
            }
            if (!match(lexer::TokenKind::Comma))
                break;
        }
        expect(lexer::TokenKind::RParen, "')' closing tuple destructuring");
    } else if (check(lexer::TokenKind::Identifier)) {
        name = arena.intern(advance().lexeme);
    } else {
        expect(lexer::TokenKind::Identifier, "variable name");
    }

    const ast::TypeNode* ty = nullptr;
    if (tuple_names.empty() && match(lexer::TokenKind::Colon))
        ty = parse_type(arena);

    const ast::Expr* init = nullptr;
    if (match(lexer::TokenKind::Equal)) {
        init = parse_expr(arena);
    } else if (ty == nullptr || !tuple_names.empty()) {
        expect(lexer::TokenKind::Equal, "'=' in variable declaration");
    }
    if (require_semicolon)
        expect(lexer::TokenKind::Semicolon, "';' after variable declaration");

    return arena.make<ast::Stmt>(ast::Stmt{
        .span = merge_span(kw.span.start, previous().span),
        .kind = ast::VarDeclStmt{.is_const = is_const,
                                 .name = name,
                                 .tuple_names = arena.alloc_span(tuple_names),
                                 .type = ty,
                                 .init = init},
    });
}

const ast::Stmt* Parser::parse_for_stmt(ast::BumpArena& arena,
                                        std::string_view label)
{
    const auto start = advance().span.start; // 'for'
    ast::ForStmt::Clause clause = ast::ForInfinite{};

    if (check(lexer::TokenKind::LBrace)) {
        clause = ast::ForInfinite{};
    } else if (check(lexer::TokenKind::Identifier) &&
               check(lexer::TokenKind::LeftArrow, 1)) {
        const auto item_span = peek().span;
        const std::string_view item = arena.intern(advance().lexeme);
        advance(); // '<-'
        const ast::Expr* iter = nullptr;
        const ast::Expr* end = nullptr;
        const ast::Expr* step = nullptr;
        if (stepped_range_ahead()) {
            // `(start..end).by(step)`
            advance(); // '('
            iter = parse_expr(arena);
            expect(lexer::TokenKind::DotDot, "'..' in a range");
            end = parse_expr(arena);
            expect(lexer::TokenKind::RParen, "')' closing the range");
            advance(); // '.'
            advance(); // 'by'
            expect(lexer::TokenKind::LParen, "'(' before the step");
            step = parse_expr(arena);
            expect(lexer::TokenKind::RParen, "')' after the step");
        } else {
            iter = parse_expr(arena);
            if (match(lexer::TokenKind::DotDot))
                end = parse_expr(arena);
        }
        clause = ast::ForRange{.index_var = {},
                               .item_var = item,
                               .iterable = iter,
                               .end = end,
                               .step = step,
                               .item_span = item_span};
    } else if (check(lexer::TokenKind::Identifier) &&
               check(lexer::TokenKind::Comma, 1) &&
               check(lexer::TokenKind::Identifier, 2) &&
               check(lexer::TokenKind::LeftArrow, 3)) {
        const auto index_span = peek().span;
        const std::string_view idx = arena.intern(advance().lexeme);
        advance(); // ','
        const auto item_span = peek().span;
        const std::string_view item = arena.intern(advance().lexeme);
        advance(); // '<-'
        const ast::Expr* iter = parse_expr(arena);
        clause = ast::ForRange{.index_var = idx,
                               .item_var = item,
                               .iterable = iter,
                               .index_span = index_span,
                               .item_span = item_span};
    } else if (check(lexer::TokenKind::KwVar) ||
               check(lexer::TokenKind::KwConst)) {
        const ast::Stmt* init = parse_var_decl(arena, true);
        const ast::Expr* cond = nullptr;
        if (!check(lexer::TokenKind::Semicolon))
            cond = parse_expr(arena);
        expect(lexer::TokenKind::Semicolon, "';' after for-loop condition");

        const ast::Stmt* post = nullptr;
        if (!check(lexer::TokenKind::LBrace)) {
            const auto pstart = peek().span.start;
            const ast::Expr* pe = parse_expr(arena);
            if (auto op = token_to_assign_op(peek().kind)) {
                advance();
                const ast::Expr* rhs = parse_expr(arena);
                post = arena.make<ast::Stmt>(ast::Stmt{
                    .span = merge_span(pstart, previous().span),
                    .kind = ast::AssignStmt{.op = *op, .target = pe, .value = rhs},
                });
            } else {
                post = arena.make<ast::Stmt>(ast::Stmt{
                    .span = pe->span,
                    .kind = ast::ExprStmt{.expr = pe},
                });
            }
        }
        clause =
            ast::ForThreeClause{.init = init, .condition = cond, .post = post};
    } else {
        const auto cstart = peek().span.start;
        const ast::Expr* first = parse_expr(arena);
        if (auto op = token_to_assign_op(peek().kind)) {
            advance();
            const ast::Expr* rhs = parse_expr(arena);
            const ast::Stmt* init = arena.make<ast::Stmt>(ast::Stmt{
                .span = merge_span(cstart, previous().span),
                .kind = ast::AssignStmt{.op = *op, .target = first, .value = rhs},
            });
            expect(lexer::TokenKind::Semicolon, "';' after for-loop initializer");
            const ast::Expr* cond = nullptr;
            if (!check(lexer::TokenKind::Semicolon))
                cond = parse_expr(arena);
            expect(lexer::TokenKind::Semicolon, "';' after for-loop condition");
            const ast::Stmt* post = nullptr;
            if (!check(lexer::TokenKind::LBrace)) {
                const auto pstart = peek().span.start;
                const ast::Expr* pe = parse_expr(arena);
                if (auto pop = token_to_assign_op(peek().kind)) {
                    advance();
                    const ast::Expr* prhs = parse_expr(arena);
                    post = arena.make<ast::Stmt>(ast::Stmt{
                        .span = merge_span(pstart, previous().span),
                        .kind = ast::AssignStmt{
                            .op = *pop, .target = pe, .value = prhs},
                    });
                } else {
                    post = arena.make<ast::Stmt>(ast::Stmt{
                        .span = pe->span,
                        .kind = ast::ExprStmt{.expr = pe},
                    });
                }
            }
            clause = ast::ForThreeClause{
                .init = init, .condition = cond, .post = post};
        } else if (match(lexer::TokenKind::Semicolon)) {
            const ast::Stmt* init = arena.make<ast::Stmt>(ast::Stmt{
                .span = first->span,
                .kind = ast::ExprStmt{.expr = first},
            });
            const ast::Expr* cond = nullptr;
            if (!check(lexer::TokenKind::Semicolon))
                cond = parse_expr(arena);
            expect(lexer::TokenKind::Semicolon, "';' after for-loop condition");
            const ast::Stmt* post = nullptr;
            if (!check(lexer::TokenKind::LBrace)) {
                const auto pstart = peek().span.start;
                const ast::Expr* pe = parse_expr(arena);
                if (auto pop = token_to_assign_op(peek().kind)) {
                    advance();
                    const ast::Expr* prhs = parse_expr(arena);
                    post = arena.make<ast::Stmt>(ast::Stmt{
                        .span = merge_span(pstart, previous().span),
                        .kind = ast::AssignStmt{
                            .op = *pop, .target = pe, .value = prhs},
                    });
                } else {
                    post = arena.make<ast::Stmt>(ast::Stmt{
                        .span = pe->span,
                        .kind = ast::ExprStmt{.expr = pe},
                    });
                }
            }
            clause = ast::ForThreeClause{
                .init = init, .condition = cond, .post = post};
        } else {
            clause = ast::ForCondition{.condition = first};
        }
    }

    const ast::BlockStmt* body = parse_block(arena);
    const ast::BlockStmt* then_blk = nullptr;
    const ast::BlockStmt* finally_blk = nullptr;
    if (match(lexer::TokenKind::KwThen))
        then_blk = parse_block(arena);
    if (match(lexer::TokenKind::KwFinally))
        finally_blk = parse_block(arena);

    return arena.make<ast::Stmt>(ast::Stmt{
        .span = merge_span(start, previous().span),
        .kind = ast::ForStmt{
            .label = label,
            .clause = clause,
            .body = body,
            .then_block = then_blk,
            .finally_block = finally_blk,
        },
    });
}

} // namespace slang::parser
