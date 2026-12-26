/// @file
/// @brief Parsing of literals, closures, and expressions in parentheses.

#include "parser_internal.hpp"

#include "slang/ast/declarations.hpp"
#include "slang/ast/expressions.hpp"
#include "slang/ast/operators.hpp"
#include "slang/ast/statements.hpp"
#include "slang/ast/types.hpp"
#include "slang/bigint/bigint.hpp"
#include "slang/diag/codes.hpp"
#include "slang/parser/parser.hpp"
#include "slang/support/format.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <type_traits>
#include <utility>
#include <vector>

namespace slang::parser {

using diag::Code;

namespace {

/// @brief Reads a number with a fraction or an exponent.
/// @tparam Float `float` or `double`; the text is rounded to it once.
/// @param digits Spelling without `_`.
/// @return The nearest number, 0 or infinity when it is out of range.
template <class Float> Float parse_float(const std::string& digits) {
  Float value{};
  const char* const end = digits.data() + digits.size();
  if (const auto [ptr, ec] = std::from_chars(digits.data(), end, value);
      ec == std::errc{} && ptr == end)
    return value;
  if constexpr (std::is_same_v<Float, float>)
    return std::strtof(digits.c_str(), nullptr);
  else
    return std::strtod(digits.c_str(), nullptr);
}

} // namespace

const ast::Expr* Parser::parse_literal(ast::BumpArena& arena) {
  const auto& tok = peek();
  const auto make = [&](ast::Expr::Kind kind) {
    advance();
    return arena.make<ast::Expr>(ast::Expr{.span = tok.span, .kind = std::move(kind)});
  };
  switch (tok.kind) {
  case lexer::TokenKind::Integer: {
    auto parsed = bigint::BigInt::parse(tok.lexeme);
    return make(ast::IntLitExpr{.raw = arena.intern(tok.lexeme),
                                .value = parsed ? std::move(*parsed) : bigint::BigInt{}});
  }
  case lexer::TokenKind::Float: {
    std::string digits = tok.lexeme;
    std::erase(digits, '_');
    return make(ast::FloatLitExpr{.raw = arena.intern(tok.lexeme),
                                  .value = parse_float<double>(digits),
                                  .value_f32 = parse_float<float>(digits)});
  }
  case lexer::TokenKind::Char:
    return make(ast::CharLitExpr{.codepoint = decode_utf8_scalar(tok.lexeme),
                                 .utf8 = arena.intern(tok.lexeme)});
  case lexer::TokenKind::String:
  case lexer::TokenKind::ByteString:
    return make(ast::StringLitExpr{.value = arena.intern(tok.lexeme),
                                   .is_bytes = tok.kind == lexer::TokenKind::ByteString});
  case lexer::TokenKind::KwTrue:
  case lexer::TokenKind::KwFalse:
    return make(ast::BoolLitExpr{.value = tok.kind == lexer::TokenKind::KwTrue});
  case lexer::TokenKind::FStringStart:
    return parse_fstring(arena);
  default:
    return nullptr;
  }
}

const ast::Expr* Parser::parse_array_literal(ast::BumpArena& arena) {
  const auto start = advance().span.start; // '['
  std::vector<const ast::Expr*> elems;
  const ast::Expr* repeat = nullptr;
  while (!at_eof() && !check(lexer::TokenKind::RBracket)) {
    elems.push_back(parse_expr(arena));
    if (elems.size() == 1 && match(lexer::TokenKind::Semicolon)) {
      repeat = parse_expr(arena);
      break;
    }
    if (!match(lexer::TokenKind::Comma))
      break;
  }
  expect(lexer::TokenKind::RBracket, "']' closing array literal");
  return arena.make<ast::Expr>(ast::Expr{
      .span = merge_span(start, previous().span),
      .kind = ast::ArrayLitExpr{.elements = arena.alloc_span(elems), .repeat = repeat},
  });
}

const ast::Expr* Parser::parse_parenthesized(ast::BumpArena& arena) {
  const auto start = advance().span.start; // '('
  std::vector<const ast::Expr*> elems;
  bool had_comma = false;
  while (!at_eof() && !check(lexer::TokenKind::RParen)) {
    elems.push_back(parse_expr(arena));
    if (!match(lexer::TokenKind::Comma))
      break;
    had_comma = true;
  }
  expect(lexer::TokenKind::RParen, "')' closing parenthesized or tuple expression");
  if (elems.size() == 1 && !had_comma)
    return elems[0];
  return arena.make<ast::Expr>(ast::Expr{
      .span = merge_span(start, previous().span),
      .kind = ast::TupleLitExpr{.elements = arena.alloc_span(elems)},
  });
}

const ast::Expr* Parser::parse_fstring(ast::BumpArena& arena) {
  const auto start = advance().span.start; // FStringStart
  std::vector<ast::FormatPart> parts;

  while (!at_eof() && !check(lexer::TokenKind::FStringEnd)) {
    if (check(lexer::TokenKind::FStringText)) {
      const auto& tok = advance();
      parts.push_back(ast::FormatPart{
          .is_expr = false,
          .text = arena.intern(tok.lexeme),
          .expr = nullptr,
          .spec = std::nullopt,
          .span = tok.span,
      });
      continue;
    }
    if (check(lexer::TokenKind::FStringExprStart)) {
      const auto estart = advance().span.start;
      const ast::Expr* expr = parse_expr(arena);
      std::optional<ast::FormatSpec> spec;
      if (check(lexer::TokenKind::FStringFormatSpec))
        spec = parse_format_spec(arena, advance());
      expect(lexer::TokenKind::FStringExprEnd, "'}' closing interpolated format expression");
      parts.push_back(ast::FormatPart{
          .is_expr = true,
          .text = {},
          .expr = expr,
          .spec = spec,
          .span = merge_span(estart, previous().span),
      });
      continue;
    }
    // Rejected by the lexer. The string goes on only after a stray '}'.
    expect(lexer::TokenKind::FStringEnd, "closing '\"' of format string");
    advance();
    if (!check(lexer::TokenKind::FStringText) && !check(lexer::TokenKind::FStringExprStart))
      break;
  }

  expect(lexer::TokenKind::FStringEnd, "closing '\"' of format string");
  return arena.make<ast::Expr>(ast::Expr{
      .span = merge_span(start, previous().span),
      .kind = ast::FormatStringExpr{.parts = arena.alloc_span(parts)},
  });
}

namespace {

/// @brief Reads the character that a text starts with.
/// @param text Text, which may be anything.
/// @return Scalar value and number of bytes; 0 and the whole length when it is not UTF-8.
std::pair<std::uint32_t, std::size_t> first_character(std::string_view text) {
  const std::pair<std::uint32_t, std::size_t> none{0, text.size()};
  if (text.empty())
    return none;
  const auto lead = static_cast<unsigned char>(text[0]);
  if (lead < 0x80U)
    return {lead, 1};
  const std::size_t length = lead >= 0xF0U ? 4 : (lead >= 0xE0U ? 3 : (lead >= 0xC2U ? 2 : 0));
  if (length == 0 || lead > 0xF4U || text.size() < length)
    return none;
  std::uint32_t code = lead & (0x7FU >> length);
  for (const char c : text.substr(1, length - 1)) {
    const auto byte = static_cast<unsigned char>(c);
    if ((byte & 0xC0U) != 0x80U)
      return none;
    code = (code << 6U) | (byte & 0x3FU);
  }
  constexpr std::array<std::uint32_t, 5> kSmallest{0, 0, 0x80, 0x800, 0x10000};
  const bool is_surrogate = code >= 0xD800U && code <= 0xDFFFU;
  if (code < kSmallest[length] || code > 0x10FFFFU || is_surrogate)
    return none;
  return {code, length};
}

} // namespace

std::optional<ast::FormatSpec> Parser::parse_format_spec(ast::BumpArena& arena,
                                                         const lexer::Token& spec_tok) {
  const std::string_view raw = arena.intern(spec_tok.lexeme);
  ast::FormatSpec out{.raw = raw, .span = spec_tok.span};
  std::size_t i = 0;
  const auto next_is = [&](std::string_view any) {
    return i < raw.size() && any.contains(raw[i]);
  };
  // As wide as any terminal or file needs; more is a mistake.
  constexpr std::uint32_t kMost = 65535;
  const auto number = [&] {
    std::uint32_t value = 0;
    for (; next_is("0123456789"); ++i)
      value = std::min(value * 10U + static_cast<std::uint32_t>(raw[i] - '0'), kMost + 1U);
    if (value > kMost)
      diag_.report(Code::P0012,
                   support::format("a number in the format spec ':{}' is "
                                   "too large",
                                   raw),
                   spec_tok.span, support::format("the largest is {}", kMost));
    return value;
  };

  // Any character can fill the width, also one of several bytes.
  if (const auto [first, length] = first_character(raw);
      length < raw.size() && std::string_view("<>^").contains(raw[length])) {
    out.fill = first;
    out.align = raw[length];
    i = length + 1;
  } else if (next_is("<>^")) {
    out.align = raw[i++];
  }
  if (next_is("+- "))
    out.sign = raw[i++];
  if (next_is("#")) {
    out.alternate = true;
    ++i;
  }
  if (next_is("0")) {
    out.zero_pad = true;
    ++i;
  }
  if (next_is("0123456789"))
    out.width = number();
  if (next_is(".")) {
    ++i;
    if (!next_is("0123456789")) {
      diag_.report(Code::P0012, support::format("invalid precision in format spec ':{}'", raw),
                   spec_tok.span);
      return out;
    }
    out.precision = number();
  }

  if (i < raw.size()) {
    const char t = raw[i++];
    if (t == 'd' || t == 'x' || t == 'X' || t == 'b' || t == 'o' || t == 'z' || t == 'f' ||
        t == 'e' || t == 'E' || t == 'g' || t == 's' || t == 'r' || t == 'p') {
      out.type = t;
    } else {
      diag_.report(Code::P0012, support::format("unknown format type '{}' in ':{}'", t, raw),
                   spec_tok.span, "supported format types: d, x, X, b, o, z, f, e, E, g, s, r, p");
      return out;
    }
  }

  if (i != raw.size()) {
    diag_.report(Code::P0012,
                 support::format("unexpected trailing characters in format spec ':{}'", raw),
                 spec_tok.span);
  }
  return out;
}

namespace {

/// @brief Finds the variable that an item of a capture list names.
/// @param value Item as parsed.
/// @return Name of the variable; empty when the item has another form.
std::string_view captured_name(const ast::Expr* value) {
  const auto* prefix = std::get_if<ast::UnaryExpr>(&value->kind);
  if (const auto* lent = std::get_if<ast::AddrOfExpr>(&value->kind))
    value = lent->target;
  else if (prefix != nullptr && prefix->op == ast::UnaryOp::Move)
    value = prefix->operand;
  if (const auto* self = std::get_if<ast::SelfExpr>(&value->kind))
    return self->is_type ? "" : "self";
  const auto* name = std::get_if<ast::IdentExpr>(&value->kind);
  return name != nullptr && name->generic_args.empty() ? name->name : "";
}

} // namespace

const ast::Expr* Parser::parse_closure(ast::BumpArena& arena, source::SourceLocation start) {
  std::vector<ast::CaptureItem> captures;
  if (match(lexer::TokenKind::LBracket)) {
    while (!at_eof() && !check(lexer::TokenKind::RBracket)) {
      const ast::Expr* value = parse_expr(arena);
      const std::string_view cname = captured_name(value);
      if (cname.empty()) {
        // An expression that could not be read has had its error.
        if (!std::holds_alternative<ast::ErrorExpr>(value->kind))
          diag_.report(Code::P0015,
                       "a closure captures variables, not other "
                       "expressions",
                       value->span,
                       "write 'x', 'x.&', 'x.&mut', or 'move x'; "
                       "give anything else a name first");
      } else {
        captures.push_back(ast::CaptureItem{.value = value, .name = cname, .span = value->span});
      }
      if (!match(lexer::TokenKind::Comma))
        break;
    }
    expect(lexer::TokenKind::RBracket, "']' closing closure capture list");
  }

  // The body sees only what is captured.
  auto* outer_names = std::exchange(default_names_, nullptr);
  expect(lexer::TokenKind::LParen, "'(' for closure parameter list");
  const std::span<ast::Param> params =
      arena.alloc_span(parse_param_list(arena, false, false, false, false).params);
  expect(lexer::TokenKind::RParen, "')' closing closure parameter list");

  const ast::TypeNode* ret = nullptr;
  if (match(lexer::TokenKind::Arrow))
    ret = parse_type(arena);

  const ast::BlockStmt* body = parse_block(arena);
  default_names_ = outer_names;
  return arena.make<ast::Expr>(ast::Expr{
      .span = merge_span(start, body->span),
      .kind =
          ast::ClosureExpr{
              .captures = arena.alloc_span(captures),
              .params = params,
              .ret_type = ret,
              .body = body,
          },
  });
}

const ast::Expr* Parser::parse_struct_literal_tail(ast::BumpArena& arena, const ast::TypeNode* type,
                                                   source::SourceLocation start) {
  expect(lexer::TokenKind::DotLBrace, "'.{' starting struct literal");
  std::vector<ast::FieldInit> fields;
  while (!at_eof() && !check(lexer::TokenKind::RBrace)) {
    const auto fstart = peek().span.start;
    std::string_view fname;
    if (check(lexer::TokenKind::Identifier)) {
      fname = arena.intern(advance().lexeme);
      field_inits_.push_back(previous().span.start.offset);
    } else {
      expect(lexer::TokenKind::Identifier, "struct field name");
      if (!recover(Boundary::Element))
        break;
      continue;
    }
    expect(lexer::TokenKind::Colon, "':' after field name in struct literal");
    const ast::Expr* val = parse_expr(arena);
    fields.push_back(ast::FieldInit{
        .name = fname,
        .value = val,
        .span = merge_span(fstart, previous().span),
    });
    if (failed_) {
      if (!recover(Boundary::Element))
        break;
      continue;
    }
    if (!match(lexer::TokenKind::Comma))
      break;
  }
  expect(lexer::TokenKind::RBrace, "'}' closing struct literal");
  return arena.make<ast::Expr>(ast::Expr{
      .span = merge_span(start, previous().span),
      .kind = ast::StructLitExpr{.type = type, .fields = arena.alloc_span(fields)},
  });
}

} // namespace slang::parser
