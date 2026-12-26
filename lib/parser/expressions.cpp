/// @file
/// @brief Parsing of operators, operands, and what follows them.

#include "slang/ast/expressions.hpp"

#include "parser_internal.hpp"

#include "slang/ast/operators.hpp"
#include "slang/ast/statements.hpp"
#include "slang/ast/types.hpp"
#include "slang/diag/codes.hpp"
#include "slang/parser/parser.hpp"
#include "slang/support/format.hpp"

#include <algorithm>
#include <array>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace slang::parser {

using diag::Code;

namespace {

/// @brief Pratt binding powers `{left_bp, right_bp}` and ast::BinaryOp for infix tokens.
struct InfixInfo {
  int left_bp;
  int right_bp;
  ast::BinaryOp op;
};

/// @brief Looks up Pratt infix operator precedence and associativity.
/// @param kind Candidate operator token kind.
/// @return InfixInfo if @p kind is a binary operator, otherwise `std::nullopt`.
std::optional<InfixInfo> lookup_infix(lexer::TokenKind kind) noexcept {
  using ast::BinaryOp;
  using lexer::TokenKind;
  switch (kind) {
  case TokenKind::KwOr:
    return InfixInfo{1, 2, BinaryOp::Or};
  case TokenKind::KwAnd:
    return InfixInfo{3, 4, BinaryOp::And};
  case TokenKind::EqualEqual:
    return InfixInfo{5, 6, BinaryOp::Eq};
  case TokenKind::BangEqual:
    return InfixInfo{5, 6, BinaryOp::Ne};
  case TokenKind::Less:
    return InfixInfo{5, 6, BinaryOp::Lt};
  case TokenKind::LessEqual:
    return InfixInfo{5, 6, BinaryOp::Le};
  case TokenKind::Greater:
    return InfixInfo{5, 6, BinaryOp::Gt};
  case TokenKind::GreaterEqual:
    return InfixInfo{5, 6, BinaryOp::Ge};
  case TokenKind::Spaceship:
    return InfixInfo{5, 6, BinaryOp::Order};
  case TokenKind::Pipe:
    return InfixInfo{7, 8, BinaryOp::BitOr};
  case TokenKind::Caret:
    return InfixInfo{9, 10, BinaryOp::BitXor};
  case TokenKind::Amp:
    return InfixInfo{11, 12, BinaryOp::BitAnd};
  case TokenKind::LessLess:
    return InfixInfo{13, 14, BinaryOp::Shl};
  case TokenKind::GreaterGreater:
    return InfixInfo{13, 14, BinaryOp::Shr};
  case TokenKind::Plus:
    return InfixInfo{15, 16, BinaryOp::Add};
  case TokenKind::Minus:
    return InfixInfo{15, 16, BinaryOp::Sub};
  case TokenKind::Star:
    return InfixInfo{17, 18, BinaryOp::Mul};
  case TokenKind::Slash:
    return InfixInfo{17, 18, BinaryOp::Div};
  case TokenKind::Percent:
    return InfixInfo{17, 18, BinaryOp::Mod};
  // Exponentiation `**` is right-associative: right_bp < left_bp.
  case TokenKind::StarStar:
    return InfixInfo{20, 19, BinaryOp::Pow};
  default:
    return std::nullopt;
  }
}

/// @brief Finds the operator that a token is in front of an operand.
/// @param kind The token.
/// @return The operator, or nothing.
std::optional<ast::UnaryOp> prefix_operator(lexer::TokenKind kind) noexcept {
  switch (kind) {
  case lexer::TokenKind::Minus:
    return ast::UnaryOp::Neg;
  case lexer::TokenKind::Plus:
    return ast::UnaryOp::Pos;
  case lexer::TokenKind::Tilde:
    return ast::UnaryOp::BitNot;
  case lexer::TokenKind::KwNot:
    return ast::UnaryOp::Not;
  case lexer::TokenKind::KwCor:
    return ast::UnaryOp::Cor;
  case lexer::TokenKind::KwWait:
    return ast::UnaryOp::Wait;
  case lexer::TokenKind::KwMove:
    return ast::UnaryOp::Move;
  case lexer::TokenKind::LeftArrow:
    return ast::UnaryOp::ChanRecv;
  default:
    return std::nullopt;
  }
}

/// @brief Writes a token that is a sign in front of a number.
/// @param kind The token.
/// @return `-`, `+` or `~`, or nothing for other tokens.
std::string_view sign_text(lexer::TokenKind kind) noexcept {
  switch (kind) {
  case lexer::TokenKind::Minus:
    return "-";
  case lexer::TokenKind::Plus:
    return "+";
  case lexer::TokenKind::Tilde:
    return "~";
  default:
    return {};
  }
}

} // namespace

const ast::Expr* Parser::parse_expr(ast::BumpArena& arena, int min_bp) {
  const Nesting level(*this);
  const std::string_view sign = sign_text(peek().kind);
  const auto start = peek().span.start;
  const ast::Expr* lhs = parse_prefix(arena);
  lhs = parse_postfix(arena, lhs);

  for (bool is_first = true;; is_first = false) {
    if (!is_first)
      grow_tree();
    // Type cast `expr as T` binds tighter than `**` (left BP 21).
    if (check(lexer::TokenKind::KwAs)) {
      constexpr int kCastBp = 21;
      if (kCastBp < min_bp)
        break;
      advance();
      const ast::TypeNode* ty = parse_type(arena);
      lhs = arena.make<ast::Expr>(ast::Expr{
          .span = merge_span(lhs->span.start, ty->span),
          .kind = ast::CastExpr{.operand = lhs, .target_type = ty},
      });
      continue;
    }

    // `x fits I` and `T fits I` compare like `==` and give a `bool`.
    if (check(lexer::TokenKind::KwFits)) {
      constexpr int kFitsBp = 5;
      if (kFitsBp < min_bp)
        break;
      advance();
      const ast::TypeNode* ty = parse_type(arena);
      lhs = arena.make<ast::Expr>(ast::Expr{
          .span = merge_span(lhs->span.start, ty->span),
          .kind = ast::CastExpr{.operand = lhs, .target_type = ty, .is_fits = true},
      });
      continue;
    }

    const auto info = lookup_infix(peek().kind);
    if (!info.has_value() || info->left_bp < min_bp)
      break;

    // Mathematics reads `-2 ** 2` as `-(2 ** 2)`, and other languages as `(-2) ** 2`.
    if (!sign.empty() && info->op == ast::BinaryOp::Pow) {
      diag_.report(Code::P0020,
                   support::format("'{0}a ** b' can mean '({0}a) ** b' or '{0}(a ** b)'", sign),
                   merge_span(start, peek().span), "write the parentheses");
    }
    advance();
    const ast::Expr* rhs = parse_expr(arena, info->right_bp);
    lhs = arena.make<ast::Expr>(ast::Expr{
        .span = merge_span(lhs->span.start, rhs->span),
        .kind = ast::BinaryExpr{.op = info->op, .lhs = lhs, .rhs = rhs},
    });
  }

  return lhs;
}

const ast::Expr* Parser::parse_prefix(ast::BumpArena& arena) {
  const auto& tok = peek();
  const auto start = tok.span.start;

  // Binding power 22
  if (const auto uop = prefix_operator(tok.kind)) {
    const Nesting level(*this);
    advance();
    // `wait t?` is `(wait t)?`: a task itself cannot fail.
    const ast::Expr* operand = uop == ast::UnaryOp::Wait
                                   ? parse_postfix(arena, parse_prefix(arena), false)
                                   : parse_expr(arena, 22);
    return arena.make<ast::Expr>(ast::Expr{
        .span = merge_span(start, operand->span),
        .kind = ast::UnaryExpr{.op = *uop, .operand = operand},
    });
  }

  if (const ast::Expr* literal = parse_literal(arena))
    return literal;

  if (tok.kind == lexer::TokenKind::KwSelf || tok.kind == lexer::TokenKind::KwSelfType) {
    const bool is_type = (tok.kind == lexer::TokenKind::KwSelfType);
    if (default_names_ != nullptr && !is_type)
      default_names_->emplace_back("self");
    advance();
    return arena.make<ast::Expr>(
        ast::Expr{.span = tok.span, .kind = ast::SelfExpr{.is_type = is_type}});
  }

  if (tok.kind == lexer::TokenKind::KwFun) {
    advance();
    return parse_closure(arena, start);
  }

  if (tok.kind == lexer::TokenKind::KwIf)
    return parse_if_expr(arena);

  if (tok.kind == lexer::TokenKind::KwMatch)
    return parse_match_expr(arena);

  if (tok.kind == lexer::TokenKind::KwRegion)
    return parse_region_expr(arena);

  if (tok.kind == lexer::TokenKind::Colon && check(lexer::TokenKind::Identifier, 1))
    return parse_labeled_expr(arena);

  if (tok.kind == lexer::TokenKind::DotLBrace)
    return parse_struct_literal_tail(arena, nullptr, start);

  if (tok.kind == lexer::TokenKind::LBracket)
    return parse_array_literal(arena);

  if (tok.kind == lexer::TokenKind::LParen)
    return parse_parenthesized(arena);

  if (tok.kind == lexer::TokenKind::LBrace) {
    const ast::BlockStmt* blk = parse_block(arena);
    return arena.make<ast::Expr>(ast::Expr{
        .span = blk->span,
        .kind = ast::BlockExpr{.label = {}, .block = blk},
    });
  }

  if (tok.kind == lexer::TokenKind::Identifier && tok.lexeme == "select" &&
      check(lexer::TokenKind::LBrace, 1)) {
    return parse_select_expr(arena);
  }

  if (tok.kind == lexer::TokenKind::Identifier)
    return parse_name(arena);

  fail(Code::P0009, support::format("expected expression, found {}", lexer::describe(tok)),
       tok.span);
  if (!at_eof() && tok.kind != lexer::TokenKind::Semicolon &&
      tok.kind != lexer::TokenKind::RBrace && tok.kind != lexer::TokenKind::RParen) {
    advance();
  }
  return arena.make<ast::Expr>(ast::Expr{.span = tok.span, .kind = ast::ErrorExpr{}});
}

const ast::Expr* Parser::parse_labeled_expr(ast::BumpArena& arena) {
  const source::SourceSpan colon = advance().span;
  const std::string_view label = arena.intern(advance().lexeme);
  if (check(lexer::TokenKind::KwIf))
    return parse_if_expr(arena, label);
  if (check(lexer::TokenKind::KwMatch))
    return parse_match_expr(arena, label);
  if (check(lexer::TokenKind::KwRegion))
    return parse_region_expr(arena, label);
  if (check(lexer::TokenKind::LBrace)) {
    const ast::BlockStmt* blk = parse_block(arena, label);
    return arena.make<ast::Expr>(ast::Expr{
        .span = merge_span(colon.start, blk->span),
        .kind = ast::BlockExpr{.label = label, .block = blk},
    });
  }
  fail(Code::P0008, "expected 'if', 'match', 'region', or '{' after expression label", peek().span);
  return arena.make<ast::Expr>(ast::Expr{.span = colon, .kind = ast::ErrorExpr{}});
}

const ast::Expr* Parser::parse_name(ast::BumpArena& arena) {
  const auto start = peek().span.start;
  const std::string_view name = arena.intern(advance().lexeme);
  auto gargs = parse_generic_args(arena);
  if (check(lexer::TokenKind::DotLBrace)) {
    std::array<std::string_view, 1> seg{name};
    const auto* ty = arena.make<ast::TypeNode>(ast::TypeNode{
        .span = merge_span(start, previous().span),
        .kind = ast::NamedType{.path = arena.alloc_span(std::span<const std::string_view>(seg)),
                               .generic_args = gargs},
    });
    return parse_struct_literal_tail(arena, ty, start);
  }
  if (default_names_ != nullptr)
    default_names_->push_back(name);
  return arena.make<ast::Expr>(ast::Expr{
      .span = merge_span(start, previous().span),
      .kind = ast::IdentExpr{.name = name, .generic_args = gargs},
  });
}

std::span<const ast::Expr*> Parser::parse_call_args(ast::BumpArena& arena) {
  std::vector<const ast::Expr*> args;
  while (!at_eof() && !check(lexer::TokenKind::RParen)) {
    const auto start = peek().span.start;
    const auto add = [&](ast::Expr::Kind kind) {
      args.push_back(arena.make<ast::Expr>(
          ast::Expr{.span = merge_span(start, previous().span), .kind = std::move(kind)}));
    };
    if (match(lexer::TokenKind::DotDotDot)) {
      if (check(lexer::TokenKind::Identifier) && peek(1).kind == lexer::TokenKind::Colon) {
        diag_.report(Code::P0017, "a spread argument cannot have a parameter name",
                     merge_span(start, peek(1).span), "write '...expr' without a name");
        advance(); // name
        advance(); // ':'
      }
      const ast::Expr* value = parse_expr(arena);
      add(ast::SpreadExpr{.value = value});
    } else if (check(lexer::TokenKind::Identifier) && peek(1).kind == lexer::TokenKind::Colon) {
      const std::string_view name = arena.intern(advance().lexeme);
      advance(); // ':'
      if (match(lexer::TokenKind::DotDotDot)) {
        diag_.report(Code::P0017, "a spread argument cannot have a parameter name",
                     merge_span(start, previous().span), "write '...expr' without a name");
      }
      const ast::Expr* value = parse_expr(arena);
      add(ast::NamedArgExpr{.name = name, .value = value});
    } else {
      args.push_back(parse_expr(arena));
    }
    if (!match(lexer::TokenKind::Comma))
      break;
  }
  expect(lexer::TokenKind::RParen, "')' closing call arguments");
  return arena.alloc_span(args);
}

const ast::Expr* Parser::parse_postfix(ast::BumpArena& arena, const ast::Expr* lhs,
                                       bool takes_try) {
  for (bool is_first = true;; is_first = false) {
    if (!is_first)
      grow_tree();
    if (match(lexer::TokenKind::LParen)) {
      const auto args = parse_call_args(arena);
      lhs = arena.make<ast::Expr>(ast::Expr{
          .span = merge_span(lhs->span.start, previous().span),
          .kind =
              ast::CallExpr{
                  .callee = lhs,
                  .options = {},
                  .args = args,
              },
      });
      continue;
    }

    // Call-site options `@(region: r)(args)`
    if (match(lexer::TokenKind::At)) {
      expect(lexer::TokenKind::LParen, "'(' after '@'");
      std::vector<ast::CallOption> opts;
      while (!at_eof() && !check(lexer::TokenKind::RParen)) {
        const auto ostart = peek().span.start;
        std::string_view oname;
        if (check(lexer::TokenKind::Identifier) || check(lexer::TokenKind::KwRegion)) {
          const auto& otok = advance();
          oname = otok.kind == lexer::TokenKind::KwRegion ? arena.intern("region")
                                                          : arena.intern(otok.lexeme);
        } else {
          expect(lexer::TokenKind::Identifier, "call option name");
          break;
        }
        expect(lexer::TokenKind::Colon, "':' after call option name");
        const ast::Expr* oval = parse_expr(arena);
        opts.push_back(ast::CallOption{
            .name = oname,
            .value = oval,
            .span = merge_span(ostart, previous().span),
        });
        if (!match(lexer::TokenKind::Comma))
          break;
      }
      expect(lexer::TokenKind::RParen, "')' closing call options");
      expect(lexer::TokenKind::LParen, "'(' for call arguments after '@(...)'");
      const auto args = parse_call_args(arena);
      lhs = arena.make<ast::Expr>(ast::Expr{
          .span = merge_span(lhs->span.start, previous().span),
          .kind =
              ast::CallExpr{
                  .callee = lhs,
                  .options = arena.alloc_span(opts),
                  .args = args,
              },
      });
      continue;
    }

    if (match(lexer::TokenKind::LBracket)) {
      const ast::Expr* start_expr = nullptr;
      const ast::Expr* end_expr = nullptr;
      bool is_slice = false;
      if (match(lexer::TokenKind::DotDot)) {
        is_slice = true;
        if (!check(lexer::TokenKind::RBracket))
          end_expr = parse_expr(arena);
      } else {
        start_expr = parse_expr(arena);
        if (match(lexer::TokenKind::DotDot)) {
          is_slice = true;
          if (!check(lexer::TokenKind::RBracket))
            end_expr = parse_expr(arena);
        }
      }
      expect(lexer::TokenKind::RBracket,
             is_slice ? "']' closing slice range" : "']' closing index expression");
      if (is_slice) {
        lhs = arena.make<ast::Expr>(ast::Expr{
            .span = merge_span(lhs->span.start, previous().span),
            .kind = ast::SliceExpr{.target = lhs, .start = start_expr, .end = end_expr},
        });
      } else {
        lhs = arena.make<ast::Expr>(ast::Expr{
            .span = merge_span(lhs->span.start, previous().span),
            .kind = ast::IndexExpr{.target = lhs, .index = start_expr},
        });
      }
      continue;
    }

    if (match(lexer::TokenKind::Dot)) {
      if (match(lexer::TokenKind::Star)) {
        lhs = arena.make<ast::Expr>(ast::Expr{
            .span = merge_span(lhs->span.start, previous().span),
            .kind = ast::DerefExpr{.target = lhs},
        });
        continue;
      }
      if (match(lexer::TokenKind::Amp)) {
        const bool is_mut = match(lexer::TokenKind::KwMut);
        lhs = arena.make<ast::Expr>(ast::Expr{
            .span = merge_span(lhs->span.start, previous().span),
            .kind = ast::AddrOfExpr{.target = lhs, .is_mut = is_mut},
        });
        continue;
      }
      if (check(lexer::TokenKind::Identifier) || check(lexer::TokenKind::KwWait) ||
          check(lexer::TokenKind::Integer)) {
        const auto& ftok = advance();
        const std::string_view fname = ftok.kind == lexer::TokenKind::KwWait
                                           ? arena.intern("wait")
                                           : arena.intern(ftok.lexeme);
        auto gargs = parse_generic_args(arena);
        lhs = arena.make<ast::Expr>(ast::Expr{
            .span = merge_span(lhs->span.start, previous().span),
            .kind = ast::FieldExpr{.target = lhs, .field = fname, .generic_args = gargs},
        });
        continue;
      }
      // `t.0.1` is two fields, which the lexer reads as one number.
      if (const std::string_view digits = peek().lexeme;
          check(lexer::TokenKind::Float) &&
          digits.find_first_not_of("0123456789.") == std::string_view::npos) {
        advance();
        const std::size_t dot = digits.find('.');
        for (const std::string_view part : {digits.substr(0, dot), digits.substr(dot + 1)}) {
          lhs = arena.make<ast::Expr>(ast::Expr{
              .span = merge_span(lhs->span.start, previous().span),
              .kind =
                  ast::FieldExpr{.target = lhs, .field = arena.intern(part), .generic_args = {}},
          });
        }
        continue;
      }
      expect(lexer::TokenKind::Identifier, "field name, '*', or '&' after '.'");
      break;
    }

    // Qualified struct literal `mod.Type.{ ... }`
    if (check(lexer::TokenKind::DotLBrace)) {
      std::vector<std::string_view> path;
      const ast::Expr* cur = lhs;
      std::span<const ast::TypeNode*> gargs;
      bool ok = true;
      while (cur != nullptr) {
        if (const auto* id = std::get_if<ast::IdentExpr>(&cur->kind)) {
          path.push_back(id->name);
          if (gargs.empty())
            gargs = id->generic_args;
          break;
        }
        if (const auto* fld = std::get_if<ast::FieldExpr>(&cur->kind)) {
          path.push_back(fld->field);
          if (gargs.empty())
            gargs = fld->generic_args;
          cur = fld->target;
        } else {
          ok = false;
          break;
        }
      }
      if (ok && !path.empty()) {
        std::ranges::reverse(path);
        const auto* ty = arena.make<ast::TypeNode>(ast::TypeNode{
            .span = lhs->span,
            .kind = ast::NamedType{.path = arena.alloc_span(path), .generic_args = gargs},
        });
        lhs = parse_struct_literal_tail(arena, ty, lhs->span.start);
        continue;
      }
    }

    if (takes_try && match(lexer::TokenKind::Question)) {
      lhs = arena.make<ast::Expr>(ast::Expr{
          .span = merge_span(lhs->span.start, previous().span),
          .kind = ast::TryExpr{.target = lhs},
      });
      continue;
    }

    break;
  }

  return lhs;
}

} // namespace slang::parser
