/// @file
/// @brief Parsing of format strings, closures, and struct literals.

#include "slang/parser/parser.hpp"
#include "slang/support/format.hpp"

#include "parser_internal.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

namespace slang::parser {

using diag::Code;

const ast::Expr* Parser::parse_fstring(ast::BumpArena& arena)
{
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
            expect(lexer::TokenKind::FStringExprEnd,
                   "'}' closing interpolated format expression");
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
        if (!check(lexer::TokenKind::FStringText) &&
            !check(lexer::TokenKind::FStringExprStart))
            break;
    }

    expect(lexer::TokenKind::FStringEnd, "closing '\"' of format string");
    return arena.make<ast::Expr>(ast::Expr{
        .span = merge_span(start, previous().span),
        .kind = ast::FormatStringExpr{.parts = arena.alloc_span(parts)},
    });
}

std::optional<ast::FormatSpec>
Parser::parse_format_spec(ast::BumpArena& arena, const lexer::Token& spec_tok)
{
    const std::string_view raw = arena.intern(spec_tok.lexeme);
    ast::FormatSpec out{.raw = raw};
    std::size_t i = 0;

    auto is_align = [](char c) { return c == '<' || c == '>' || c == '^'; };
    if (i + 1 < raw.size() && is_align(raw[i + 1])) {
        out.fill = raw[i];
        out.align = raw[i + 1];
        i += 2;
    } else if (i < raw.size() && is_align(raw[i])) {
        out.align = raw[i++];
    }

    if (i < raw.size() && (raw[i] == '+' || raw[i] == '-' || raw[i] == ' '))
        out.sign = raw[i++];

    if (i < raw.size() && raw[i] == '#') {
        out.alternate = true;
        ++i;
    }

    if (i < raw.size() && raw[i] == '0') {
        out.zero_pad = true;
        ++i;
    }

    if (i < raw.size() && raw[i] >= '0' && raw[i] <= '9') {
        std::uint32_t w = 0;
        while (i < raw.size() && raw[i] >= '0' && raw[i] <= '9') {
            w = (w * 10U) + static_cast<std::uint32_t>(raw[i] - '0');
            ++i;
        }
        out.width = w;
    }

    if (i < raw.size() && raw[i] == '.') {
        ++i;
        if (i >= raw.size() || raw[i] < '0' || raw[i] > '9') {
            diag_.report(Code::P0012,
                         support::format("invalid precision in format spec ':{}'",
                                     raw),
                         spec_tok.span);
            return out;
        }
        std::uint32_t prec = 0;
        while (i < raw.size() && raw[i] >= '0' && raw[i] <= '9') {
            prec = (prec * 10U) + static_cast<std::uint32_t>(raw[i] - '0');
            ++i;
        }
        out.precision = prec;
    }

    if (i < raw.size()) {
        const char t = raw[i++];
        if (t == 'd' || t == 'x' || t == 'X' || t == 'b' || t == 'o' ||
            t == 'z' || t == 'f' || t == 'e' || t == 'E' || t == 's' ||
            t == 'r') {
            out.type = t;
        } else {
            diag_.report(
                Code::P0012,
                support::format("unknown format type '{}' in ':{}'", t, raw),
                spec_tok.span,
                "supported format types: d, x, X, b, o, z, f, e, E, s, r");
            return out;
        }
    }

    if (i != raw.size()) {
        diag_.report(
            Code::P0012,
            support::format("unexpected trailing characters in format spec ':{}'",
                        raw),
            spec_tok.span);
    }
    return out;
}

const ast::Expr* Parser::parse_closure(ast::BumpArena& arena,
                                       source::SourceLocation start)
{
    std::vector<ast::CaptureItem> captures;
    if (match(lexer::TokenKind::LBracket)) {
        while (!at_eof() && !check(lexer::TokenKind::RBracket)) {
            const auto cstart = peek().span.start;
            const bool is_move = match(lexer::TokenKind::KwMove);
            std::string_view cname;
            if (check(lexer::TokenKind::Identifier))
                cname = arena.intern(advance().lexeme);
            else {
                expect(lexer::TokenKind::Identifier, "captured variable name");
                break;
            }
            captures.push_back(ast::CaptureItem{
                .is_move = is_move,
                .name = cname,
                .span = merge_span(cstart, previous().span),
            });
            if (!match(lexer::TokenKind::Comma))
                break;
        }
        expect(lexer::TokenKind::RBracket, "']' closing closure capture list");
    }

    expect(lexer::TokenKind::LParen, "'(' for closure parameter list");
    auto params = parse_param_list(arena, false);
    expect(lexer::TokenKind::RParen, "')' closing closure parameter list");

    const ast::TypeNode* ret = nullptr;
    if (match(lexer::TokenKind::Arrow))
        ret = parse_type(arena);

    const ast::BlockStmt* body = parse_block(arena);
    return arena.make<ast::Expr>(ast::Expr{
        .span = merge_span(start, body->span),
        .kind = ast::ClosureExpr{
            .captures = arena.alloc_span(captures),
            .params = params,
            .ret_type = ret,
            .body = body,
        },
    });
}

const ast::Expr* Parser::parse_struct_literal_tail(ast::BumpArena& arena,
                                                   const ast::TypeNode* type,
                                                   source::SourceLocation start)
{
    expect(lexer::TokenKind::DotLBrace, "'.{' starting struct literal");
    std::vector<ast::FieldInit> fields;
    while (!at_eof() && !check(lexer::TokenKind::RBrace)) {
        const auto fstart = peek().span.start;
        std::string_view fname;
        if (check(lexer::TokenKind::Identifier)) {
            fname = arena.intern(advance().lexeme);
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
        .kind = ast::StructLitExpr{.type = type,
                                   .fields = arena.alloc_span(fields)},
    });
}

} // namespace slang::parser
