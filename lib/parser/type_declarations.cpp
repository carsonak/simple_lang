/// @file
/// @brief Parsing of the declarations of types: structs, enums, interfaces and type aliases.

#include "slang/parser/parser.hpp"
#include "slang/support/format.hpp"

#include "parser_internal.hpp"

#include <algorithm>
#include <array>
#include <span>
#include <string_view>
#include <utility>
#include <vector>
#include "slang/diag/codes.hpp"
#include "slang/ast/declarations.hpp"
#include "slang/ast/types.hpp"

namespace slang::parser {

using diag::Code;

ast::StructDecl Parser::parse_struct_decl(ast::BumpArena& arena, bool is_pub,
                                          bool is_packed, std::string_view doc)
{
    const auto start = advance().span.start; // 'struct'
    std::string_view name;
    source::SourceSpan name_span{};
    if (check(lexer::TokenKind::Identifier)) {
        name = arena.intern(advance().lexeme);
        name_span = previous().span;
    } else {
        expect(lexer::TokenKind::Identifier, "struct name");
    }

    auto generics = parse_generic_params(arena);
    expect(lexer::TokenKind::LBrace, "'{' starting struct body");

    std::vector<ast::StructField> fields;
    std::vector<const ast::FunDecl*> methods;

    while (!at_eof() && !check(lexer::TokenKind::RBrace)) {
        const std::string_view member_doc = take_doc_comments(arena);
        if (check(lexer::TokenKind::RBrace) || at_eof())
            break;
        const auto mstart = peek().span.start;
        auto mattrs = parse_attributes(arena);
        const bool mpub = match(lexer::TokenKind::KwPub);

        if (check(lexer::TokenKind::KwFun) || check(lexer::TokenKind::KwOp)) {
            auto fn = parse_fun_decl(arena, mpub, member_doc, true);
            fn.attrs = mattrs;
            methods.push_back(arena.make<ast::FunDecl>(fn));
        } else if (check(lexer::TokenKind::Identifier)) {
            const std::string_view fname = arena.intern(advance().lexeme);
            expect(lexer::TokenKind::Colon, "':' after struct field name");
            const ast::TypeNode* fty = parse_type(arena);
            expect(lexer::TokenKind::Semicolon, "';' after struct field");
            fields.push_back(ast::StructField{
                .is_pub = mpub,
                .doc_comment = member_doc,
                .name = fname,
                .type = fty,
                .span = merge_span(mstart, previous().span),
            });
        } else {
            const auto& tok = peek();
            fail(
                Code::P0003,
                support::format("unexpected token '{}' in struct body",
                            lexer::describe(tok)),
                tok.span, [&] {
                    std::string hint = keyword_hint(tok);
                    return hint.empty() ? std::string{"expected field declaration or 'fun' method"}
                                        : hint;
                }());
            advance();
        }
        if (!recover(Boundary::Member))
            break;
    }

    expect(lexer::TokenKind::RBrace, "'}' closing struct body");
    return ast::StructDecl{
        .is_pub = is_pub,
        .is_packed = is_packed,
        .attrs = {},
        .doc_comment = doc,
        .name = name,
        .name_span = name_span,
        .generics = generics,
        .fields = arena.alloc_span(fields),
        .methods = arena.alloc_span(methods),
        .span = merge_span(start, previous().span),
    };
}

ast::EnumDecl Parser::parse_enum_decl(ast::BumpArena& arena, bool is_pub,
                                      std::string_view doc)
{
    const auto start = advance().span.start; // 'enum'
    std::string_view name;
    source::SourceSpan name_span{};
    if (check(lexer::TokenKind::Identifier)) {
        name = arena.intern(advance().lexeme);
        name_span = previous().span;
    } else {
        expect(lexer::TokenKind::Identifier, "enum name");
    }

    auto generics = parse_generic_params(arena);
    expect(lexer::TokenKind::LBrace, "'{' starting enum body");

    std::vector<ast::EnumVariant> variants;
    std::vector<const ast::FunDecl*> methods;
    while (!at_eof() && !check(lexer::TokenKind::RBrace)) {
        const std::string_view vdoc = take_doc_comments(arena);
        if (check(lexer::TokenKind::RBrace) || at_eof())
            break;
        // Methods follow the variants, each ended by its own body.
        if (check(lexer::TokenKind::KwPub) || check(lexer::TokenKind::KwFun) ||
            check(lexer::TokenKind::KwOp) || check(lexer::TokenKind::At)) {
            auto mattrs = parse_attributes(arena);
            const bool mpub = match(lexer::TokenKind::KwPub);
            if (!check(lexer::TokenKind::KwFun) && !check(lexer::TokenKind::KwOp)) {
                expect(lexer::TokenKind::KwFun, "'fun' starting enum method");
                advance();
                if (!recover(Boundary::Member))
                    break;
                continue;
            }
            auto fn = parse_fun_decl(arena, mpub, vdoc, true);
            fn.attrs = mattrs;
            methods.push_back(arena.make<ast::FunDecl>(fn));
            if (!recover(Boundary::Member))
                break;
            continue;
        }
        if (!methods.empty()) {
            expect(lexer::TokenKind::RBrace,
                   "'}' closing enum body (variants go before methods)");
            advance();
            if (!recover(Boundary::Member))
                break;
            continue;
        }
        const auto vstart = peek().span.start;
        if (!check(lexer::TokenKind::Identifier)) {
            expect(lexer::TokenKind::Identifier, "enum variant name");
            if (!recover(Boundary::Element))
                break;
            continue;
        }
        const std::string_view vname = arena.intern(advance().lexeme);
        std::vector<const ast::TypeNode*> payload;
        if (match(lexer::TokenKind::LParen)) {
            while (!at_eof() && !check(lexer::TokenKind::RParen)) {
                payload.push_back(parse_type(arena));
                if (!match(lexer::TokenKind::Comma))
                    break;
            }
            expect(lexer::TokenKind::RParen, "')' closing enum variant payload");
        }
        variants.push_back(ast::EnumVariant{
            .doc_comment = vdoc,
            .name = vname,
            .fields = arena.alloc_span(payload),
            .span = merge_span(vstart, previous().span),
        });
        // The comma after the last variant is optional, also before a method.
        if (!match(lexer::TokenKind::Comma) &&
            !check(lexer::TokenKind::KwPub) && !check(lexer::TokenKind::KwFun) &&
            !check(lexer::TokenKind::KwOp) && !check(lexer::TokenKind::At) && !check(lexer::TokenKind::RBrace)) {
            expect(lexer::TokenKind::Comma, "',' after enum variant");
            if (!recover(Boundary::Member))
                break;
        }
    }

    expect(lexer::TokenKind::RBrace, "'}' closing enum body");
    return ast::EnumDecl{
        .is_pub = is_pub,
        .attrs = {},
        .doc_comment = doc,
        .name = name,
        .name_span = name_span,
        .generics = generics,
        .variants = arena.alloc_span(variants),
        .methods = arena.alloc_span(methods),
        .span = merge_span(start, previous().span),
    };
}

ast::InterfaceDecl Parser::parse_interface_decl(ast::BumpArena& arena,
                                                bool is_pub,
                                                std::string_view doc)
{
    const auto start = advance().span.start; // 'interface'
    std::string_view name;
    source::SourceSpan name_span{};
    if (check(lexer::TokenKind::Identifier)) {
        name = arena.intern(advance().lexeme);
        name_span = previous().span;
    } else {
        expect(lexer::TokenKind::Identifier, "interface name");
    }

    auto generics = parse_generic_params(arena);
    expect(lexer::TokenKind::LBrace, "'{' starting interface body");

    std::vector<const ast::FunDecl*> methods;
    while (!at_eof() && !check(lexer::TokenKind::RBrace)) {
        const std::string_view mdoc = take_doc_comments(arena);
        if (check(lexer::TokenKind::RBrace) || at_eof())
            break;
        if (check(lexer::TokenKind::KwFun)) {
            auto fn = parse_fun_decl(arena, true, mdoc, false);
            methods.push_back(arena.make<ast::FunDecl>(fn));
        } else {
            expect(lexer::TokenKind::KwFun, "'fun' method signature in interface");
            advance();
        }
        if (!recover(Boundary::Member))
            break;
    }

    expect(lexer::TokenKind::RBrace, "'}' closing interface body");
    return ast::InterfaceDecl{
        .is_pub = is_pub,
        .doc_comment = doc,
        .name = name,
        .name_span = name_span,
        .generics = generics,
        .methods = arena.alloc_span(methods),
        .span = merge_span(start, previous().span),
    };
}

ast::TypeAliasDecl Parser::parse_type_alias(ast::BumpArena& arena, bool is_pub,
                                            std::string_view doc)
{
    const auto start = advance().span.start; // 'type'
    std::string_view name;
    source::SourceSpan name_span{};
    if (check(lexer::TokenKind::Identifier)) {
        name = arena.intern(advance().lexeme);
        name_span = previous().span;
    } else {
        expect(lexer::TokenKind::Identifier, "type alias name");
    }

    auto generics = parse_generic_params(arena);
    expect(lexer::TokenKind::Equal, "'=' in type alias");
    const ast::TypeNode* target = parse_type(arena);
    expect(lexer::TokenKind::Semicolon, "';' after type alias");

    return ast::TypeAliasDecl{
        .is_pub = is_pub,
        .doc_comment = doc,
        .name = name,
        .name_span = name_span,
        .generics = generics,
        .target = target,
        .span = merge_span(start, previous().span),
    };
}

} // namespace slang::parser
