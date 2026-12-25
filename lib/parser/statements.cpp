/// @file
/// @brief Parsing of blocks and of statements other than loops.

#include "slang/ast/statements.hpp"

#include "parser_internal.hpp"

#include "slang/ast/expressions.hpp"
#include "slang/ast/operators.hpp"
#include "slang/ast/types.hpp"
#include "slang/diag/codes.hpp"
#include "slang/parser/parser.hpp"

#include <cstddef>
#include <optional>
#include <string_view>
#include <variant>
#include <vector>

namespace slang::parser {

using diag::Code;

namespace {

/// @brief Tests whether @p expr is block-terminated and does not require a trailing `;` as a
/// statement.
/// @param expr Parsed expression node.
/// @return `true` for `if`, `match`, `region`, and `{ ... }` block expressions.
bool is_block_like_expr(const ast::Expr* expr) noexcept {
  if (expr == nullptr)
    return false;
  return std::holds_alternative<ast::IfExpr>(expr->kind) ||
         std::holds_alternative<ast::MatchExpr>(expr->kind) ||
         std::holds_alternative<ast::SelectExpr>(expr->kind) ||
         std::holds_alternative<ast::BlockExpr>(expr->kind) ||
         std::holds_alternative<ast::RegionExpr>(expr->kind);
}

} // namespace

std::optional<ast::AssignOp> assignment_operator(lexer::TokenKind kind) noexcept {
  using ast::AssignOp;
  using lexer::TokenKind;
  switch (kind) {
  case TokenKind::Equal:
    return AssignOp::Assign;
  case TokenKind::PlusEqual:
    return AssignOp::AddAssign;
  case TokenKind::MinusEqual:
    return AssignOp::SubAssign;
  case TokenKind::StarEqual:
    return AssignOp::MulAssign;
  case TokenKind::SlashEqual:
    return AssignOp::DivAssign;
  case TokenKind::PercentEqual:
    return AssignOp::ModAssign;
  case TokenKind::StarStarEqual:
    return AssignOp::PowAssign;
  case TokenKind::AmpEqual:
    return AssignOp::AndAssign;
  case TokenKind::PipeEqual:
    return AssignOp::OrAssign;
  case TokenKind::CaretEqual:
    return AssignOp::XorAssign;
  case TokenKind::LessLessEqual:
    return AssignOp::ShlAssign;
  case TokenKind::GreaterGreaterEqual:
    return AssignOp::ShrAssign;
  default:
    return std::nullopt;
  }
}

const ast::BlockStmt* Parser::parse_block(ast::BumpArena& arena, std::string_view label) {
  const Nesting level(*this);
  const auto start = peek().span.start;
  std::vector<const ast::Stmt*> stmts;
  // Whatever is wrong before a block says nothing about the block.
  if (!recover(Boundary::Body) || !expect(lexer::TokenKind::LBrace, "'{' starting block")) {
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

const ast::Stmt* Parser::parse_stmt(ast::BumpArena& arena) {
  using lexer::TokenKind;
  // Blocks inside each other go through here once for each level, so what only one kind of
  // statement needs on the stack is in a function of its own.
  if (check(TokenKind::KwConst) || check(TokenKind::KwVar))
    return parse_var_decl(arena, true);
  if (check(TokenKind::KwFun) && check(TokenKind::Identifier, 1))
    return parse_local_function(arena);
  if (check(TokenKind::Colon) && check(TokenKind::Identifier, 1))
    return parse_labeled_stmt(arena);
  if (check(TokenKind::KwFor))
    return parse_for_stmt(arena);
  if (check(TokenKind::KwReturn))
    return parse_return(arena);
  if (check(TokenKind::KwBreak) || check(TokenKind::KwContinue) || check(TokenKind::KwYield))
    return parse_jump(arena);
  if (check(TokenKind::LBrace)) {
    const ast::BlockStmt* block = parse_block(arena);
    return make_stmt(arena, block->span, *block);
  }
  return parse_expr_stmt(arena);
}

const ast::Stmt* Parser::parse_local_function(ast::BumpArena& arena) {
  const auto start = advance().span.start; // 'fun'
  const std::string_view name = arena.intern(advance().lexeme);
  const ast::Expr* closure = parse_closure(arena, start);
  return make_stmt(arena, merge_span(start, closure->span),
                   ast::VarDeclStmt{
                       .is_const = true,
                       .name = name,
                       .tuple_names = {},
                       .type = nullptr,
                       .init = closure,
                   });
}

const ast::Stmt* Parser::parse_labeled_stmt(ast::BumpArena& arena) {
  using lexer::TokenKind;
  const auto start = peek().span.start;
  const std::string_view label = parse_label(arena);
  if (check(TokenKind::KwFor))
    return parse_for_stmt(arena, label);
  if (check(TokenKind::LBrace)) {
    const ast::BlockStmt* block = parse_block(arena, label);
    return make_stmt(arena, merge_span(start, block->span), *block);
  }

  const ast::Expr* expr = nullptr;
  if (check(TokenKind::KwIf)) {
    expr = parse_if_expr(arena, label);
  } else if (check(TokenKind::KwMatch)) {
    expr = parse_match_expr(arena, label);
  } else if (check(TokenKind::KwRegion)) {
    expr = parse_region_expr(arena, label);
  } else {
    fail(Code::P0005, "expected 'for', 'if', 'match', 'region', or '{' after label", peek().span);
    return make_stmt(arena, merge_span(start, previous().span), ast::ErrorStmt{});
  }
  match(TokenKind::Semicolon);
  return make_stmt(arena, merge_span(start, expr->span), ast::ExprStmt{.expr = expr});
}

std::string_view Parser::parse_label(ast::BumpArena& arena) {
  if (!check(lexer::TokenKind::Colon) || !check(lexer::TokenKind::Identifier, 1))
    return {};
  advance(); // ':'
  return arena.intern(advance().lexeme);
}

const ast::Stmt* Parser::parse_return(ast::BumpArena& arena) {
  const auto start = advance().span.start; // 'return'
  const ast::Expr* value = nullptr;
  if (!check(lexer::TokenKind::Semicolon) && !check(lexer::TokenKind::RBrace))
    value = parse_expr(arena);
  expect(lexer::TokenKind::Semicolon, "';' after return statement");
  return make_stmt(arena, merge_span(start, previous().span), ast::ReturnStmt{.value = value});
}

const ast::Stmt* Parser::parse_jump(ast::BumpArena& arena) {
  using lexer::TokenKind;
  const lexer::Token word = advance(); // 'break', 'continue' or 'yield'
  const auto start = word.span.start;
  const std::string_view label = parse_label(arena);
  if (word.kind == TokenKind::KwContinue) {
    expect(TokenKind::Semicolon, "';' after continue statement");
    return make_stmt(arena, merge_span(start, previous().span), ast::ContinueStmt{.label = label});
  }

  const ast::Expr* value = nullptr;
  if (word.kind == TokenKind::KwBreak) {
    if (!check(TokenKind::Semicolon) && !check(TokenKind::RBrace))
      value = parse_expr(arena);
    expect(TokenKind::Semicolon, "';' after break statement");
    return make_stmt(arena, merge_span(start, previous().span),
                     ast::BreakStmt{.label = label, .value = value});
  }
  // Bare `yield;` suspends the current coroutine to let others run.
  if (!label.empty() || !check(TokenKind::Semicolon))
    value = parse_expr(arena);
  expect(TokenKind::Semicolon, "';' after yield statement");
  return make_stmt(arena, merge_span(start, previous().span),
                   ast::YieldStmt{.label = label, .value = value});
}

const ast::Stmt* Parser::parse_expr_stmt(ast::BumpArena& arena) {
  using lexer::TokenKind;
  const auto start = peek().span.start;
  const ast::Expr* expr = parse_expr(arena);

  if (match(TokenKind::LeftArrow)) {
    const ast::Expr* value = parse_expr(arena);
    expect(TokenKind::Semicolon, "';' after channel send");
    return make_stmt(arena, merge_span(start, previous().span),
                     ast::ChannelSendStmt{.channel = expr, .value = value});
  }
  if (const auto op = assignment_operator(peek().kind)) {
    advance();
    const ast::Expr* value = parse_expr(arena);
    expect(TokenKind::Semicolon, "';' after assignment");
    return make_stmt(arena, merge_span(start, previous().span),
                     ast::AssignStmt{.op = *op, .target = expr, .value = value});
  }

  if (is_block_like_expr(expr)) {
    match(TokenKind::Semicolon);
  } else {
    expect(TokenKind::Semicolon, "';' after expression");
  }
  return make_stmt(arena, merge_span(start, previous().span), ast::ExprStmt{.expr = expr});
}

const ast::Stmt* Parser::parse_var_decl(ast::BumpArena& arena, bool require_semicolon) {
  const auto& kw = advance(); // 'const' or 'var'
  const bool is_const = (kw.kind == lexer::TokenKind::KwConst);

  std::string_view name;
  std::vector<std::string_view> tuple_names;
  if (match(lexer::TokenKind::LParen)) {
    while (!at_eof() && !check(lexer::TokenKind::RParen)) {
      if (check(lexer::TokenKind::Identifier)) {
        tuple_names.push_back(arena.intern(advance().lexeme));
      } else {
        expect(lexer::TokenKind::Identifier, "variable name in tuple destructuring");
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

} // namespace slang::parser
