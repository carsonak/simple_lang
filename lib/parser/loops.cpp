/// @file
/// @brief Parsing of `for` and of what decides how often it runs.

#include "parser_internal.hpp"

#include "slang/ast/expressions.hpp"
#include "slang/ast/statements.hpp"
#include "slang/parser/parser.hpp"

#include <string_view>
#include <variant>

namespace slang::parser {

const ast::Stmt* Parser::parse_for_stmt(ast::BumpArena& arena, std::string_view label) {
  const auto start = advance().span.start; // 'for'
  const ast::ForStmt::Clause clause = parse_loop_clause(arena);
  const ast::BlockStmt* body = parse_block(arena);
  const ast::BlockStmt* then_block = nullptr;
  const ast::BlockStmt* finally_block = nullptr;
  if (match(lexer::TokenKind::KwThen))
    then_block = parse_block(arena);
  if (match(lexer::TokenKind::KwFinally))
    finally_block = parse_block(arena);

  return make_stmt(arena, merge_span(start, previous().span),
                   ast::ForStmt{
                       .label = label,
                       .clause = clause,
                       .body = body,
                       .then_block = then_block,
                       .finally_block = finally_block,
                   });
}

ast::ForStmt::Clause Parser::parse_loop_clause(ast::BumpArena& arena) {
  using lexer::TokenKind;
  if (check(TokenKind::LBrace))
    return ast::ForInfinite{};
  if (check(TokenKind::Identifier) &&
      (check(TokenKind::LeftArrow, 1) ||
       (check(TokenKind::Comma, 1) && check(TokenKind::Identifier, 2) &&
        check(TokenKind::LeftArrow, 3))))
    return parse_loop_over(arena);
  if (check(TokenKind::KwVar) || check(TokenKind::KwConst))
    return parse_loop_condition_and_step(arena, parse_var_decl(arena, true));

  const ast::Stmt* first = parse_loop_step(arena);
  const auto* alone = std::get_if<ast::ExprStmt>(&first->kind);
  if (alone == nullptr) {
    expect(TokenKind::Semicolon, "';' after for-loop initializer");
  } else if (!match(TokenKind::Semicolon)) {
    return ast::ForCondition{.condition = alone->expr};
  }
  return parse_loop_condition_and_step(arena, first);
}

ast::ForRange Parser::parse_loop_over(ast::BumpArena& arena) {
  using lexer::TokenKind;
  ast::ForRange over;
  if (check(TokenKind::Comma, 1)) {
    over.index_span = peek().span;
    over.index_var = arena.intern(advance().lexeme);
    advance(); // ','
  }
  over.item_span = peek().span;
  over.item_var = arena.intern(advance().lexeme);
  advance(); // '<-'

  // Only a loop without an index goes over a range.
  const bool has_index = !over.index_var.empty();
  if (!has_index && stepped_range_ahead()) {
    advance(); // '('
    over.iterable = parse_expr(arena);
    expect(TokenKind::DotDot, "'..' in a range");
    over.end = parse_expr(arena);
    expect(TokenKind::RParen, "')' closing the range");
    advance(); // '.'
    advance(); // 'by'
    expect(TokenKind::LParen, "'(' before the step");
    over.step = parse_expr(arena);
    expect(TokenKind::RParen, "')' after the step");
    return over;
  }
  over.iterable = parse_expr(arena);
  if (!has_index && match(TokenKind::DotDot))
    over.end = parse_expr(arena);
  return over;
}

ast::ForThreeClause Parser::parse_loop_condition_and_step(ast::BumpArena& arena,
                                                          const ast::Stmt* init) {
  const ast::Expr* condition = nullptr;
  if (!check(lexer::TokenKind::Semicolon))
    condition = parse_expr(arena);
  expect(lexer::TokenKind::Semicolon, "';' after for-loop condition");
  const ast::Stmt* step = nullptr;
  if (!check(lexer::TokenKind::LBrace))
    step = parse_loop_step(arena);
  return ast::ForThreeClause{.init = init, .condition = condition, .post = step};
}

const ast::Stmt* Parser::parse_loop_step(ast::BumpArena& arena) {
  const auto start = peek().span.start;
  const ast::Expr* expr = parse_expr(arena);
  const auto op = assignment_operator(peek().kind);
  if (!op)
    return make_stmt(arena, expr->span, ast::ExprStmt{.expr = expr});
  advance();
  const ast::Expr* value = parse_expr(arena);
  return make_stmt(arena, merge_span(start, previous().span),
                   ast::AssignStmt{.op = *op, .target = expr, .value = value});
}

} // namespace slang::parser
