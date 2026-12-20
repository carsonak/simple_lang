/// @file
/// @brief Parsing of types and of generic parameters and arguments.

#include "slang/parser/parser.hpp"
#include "slang/support/format.hpp"

#include "parser_internal.hpp"

#include <span>
#include <string_view>
#include <vector>
#include "slang/diag/codes.hpp"
#include "slang/ast/declarations.hpp"
#include "slang/ast/expressions.hpp"
#include "slang/ast/types.hpp"

namespace slang::parser {

using diag::Code;

std::span<ast::GenericParam>
Parser::parse_generic_params(ast::BumpArena& arena)
{
    if (!match(lexer::TokenKind::GenericOpen))
        return {};

    std::vector<ast::GenericParam> params;
    while (!at_eof() && !check(lexer::TokenKind::RBracket)) {
        const auto pstart = peek().span.start;
        std::string_view name;
        if (check(lexer::TokenKind::Identifier)) {
            name = arena.intern(advance().lexeme);
        } else {
            expect(lexer::TokenKind::Identifier, "generic parameter name");
            break;
        }

        std::vector<const ast::TypeNode*> bounds;
        if (match(lexer::TokenKind::Colon)) {
            bounds.push_back(parse_type(arena));
            while (match(lexer::TokenKind::Plus))
                bounds.push_back(parse_type(arena));
        }

        params.push_back(ast::GenericParam{
            .name = name,
            .bounds = arena.alloc_span(bounds),
            .span = merge_span(pstart, previous().span),
        });
        if (!match(lexer::TokenKind::Comma))
            break;
    }

    expect(lexer::TokenKind::RBracket, "']' closing generic parameter list");
    return arena.alloc_span(params);
}

std::span<const ast::TypeNode*>
Parser::parse_generic_args(ast::BumpArena& arena)
{
    if (!match(lexer::TokenKind::GenericOpen))
        return {};

    std::vector<const ast::TypeNode*> args;
    while (!at_eof() && !check(lexer::TokenKind::RBracket)) {
        if (check(lexer::TokenKind::Integer)) {
            // Only a literal: 'SIZE * 2' would start like a type.
            const ast::Expr* value = parse_expr(arena, 100);
            args.push_back(arena.make<ast::TypeNode>(ast::TypeNode{
                .span = value->span, .kind = ast::LengthArg{.value = value}}));
        } else {
            args.push_back(parse_type(arena));
        }
        if (!match(lexer::TokenKind::Comma))
            break;
    }
    expect(lexer::TokenKind::RBracket, "']' closing generic argument list");
    return arena.alloc_span(args);
}

const ast::TypeNode* Parser::parse_type(ast::BumpArena& arena)
{
    const auto start = peek().span.start;

    // `**T` is a pointer to a pointer, though the lexer reads a power.
    const bool is_double = match(lexer::TokenKind::StarStar);
    if (is_double || match(lexer::TokenKind::Star)) {
        const bool is_mut = match(lexer::TokenKind::KwMut);
        const ast::TypeNode* pointee = parse_type(arena);
        const auto span = merge_span(start, pointee->span);
        const auto* pointer = arena.make<ast::TypeNode>(ast::TypeNode{
            .span = span,
            .kind = ast::PointerType{.is_mut = is_mut, .pointee = pointee},
        });
        if (!is_double)
            return pointer;
        return arena.make<ast::TypeNode>(ast::TypeNode{
            .span = span,
            .kind = ast::PointerType{.is_mut = false, .pointee = pointer},
        });
    }

    if (match(lexer::TokenKind::LBracket)) {
        if (match(lexer::TokenKind::RBracket)) {
            const bool is_mut = match(lexer::TokenKind::KwMut);
            const ast::TypeNode* elem = parse_type(arena);
            return arena.make<ast::TypeNode>(ast::TypeNode{
                .span = merge_span(start, elem->span),
                .kind = ast::SliceType{.elem = elem, .is_mut = is_mut},
            });
        }
        const ast::Expr* length = parse_expr(arena);
        expect(lexer::TokenKind::RBracket, "']' after array length");
        const ast::TypeNode* elem = parse_type(arena);
        return arena.make<ast::TypeNode>(ast::TypeNode{
            .span = merge_span(start, elem->span),
            .kind = ast::ArrayType{.length = length, .elem = elem},
        });
    }

    if (match(lexer::TokenKind::LParen)) {
        std::vector<const ast::TypeNode*> elems;
        bool had_comma = false;
        while (!at_eof() && !check(lexer::TokenKind::RParen)) {
            elems.push_back(parse_type(arena));
            if (!match(lexer::TokenKind::Comma))
                break;
            had_comma = true;
        }
        expect(lexer::TokenKind::RParen, "')' closing tuple type");
        if (elems.size() == 1 && !had_comma)
            return elems[0];
        return arena.make<ast::TypeNode>(ast::TypeNode{
            .span = merge_span(start, previous().span),
            .kind = ast::TupleType{.elems = arena.alloc_span(elems)},
        });
    }

    if (match(lexer::TokenKind::KwFun)) {
        expect(lexer::TokenKind::LParen, "'(' in function type");
        std::vector<const ast::TypeNode*> params;
        while (!at_eof() && !check(lexer::TokenKind::RParen)) {
            params.push_back(parse_type(arena));
            if (!match(lexer::TokenKind::Comma))
                break;
        }
        expect(lexer::TokenKind::RParen, "')' closing function type parameters");
        const ast::TypeNode* ret = nullptr;
        if (match(lexer::TokenKind::Arrow))
            ret = parse_type(arena);
        return arena.make<ast::TypeNode>(ast::TypeNode{
            .span = merge_span(start, previous().span),
            .kind = ast::FunType{.params = arena.alloc_span(params), .ret = ret},
        });
    }

    if (check(lexer::TokenKind::Identifier) ||
        check(lexer::TokenKind::KwSelfType)) {
        std::vector<std::string_view> path;
        const auto& first_tok = advance();
        path.push_back(first_tok.kind == lexer::TokenKind::KwSelfType
                           ? arena.intern("Self")
                           : arena.intern(first_tok.lexeme));
        while (match(lexer::TokenKind::Dot)) {
            if (check(lexer::TokenKind::Identifier)) {
                path.push_back(arena.intern(advance().lexeme));
            } else {
                expect(lexer::TokenKind::Identifier, "qualified type segment");
                break;
            }
        }
        auto gargs = parse_generic_args(arena);
        return arena.make<ast::TypeNode>(ast::TypeNode{
            .span = merge_span(start, previous().span),
            .kind = ast::NamedType{.path = arena.alloc_span(path),
                                   .generic_args = gargs},
        });
    }

    const auto& tok = peek();
    fail(
        Code::P0004,
        support::format("expected type, found {}", lexer::describe(tok)),
        tok.span);
    return arena.make<ast::TypeNode>(
        ast::TypeNode{.span = tok.span, .kind = ast::ErrorType{}});
}

} // namespace slang::parser
