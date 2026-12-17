/// @file
/// @brief Parsing of imports, attributes, and top-level declarations.

#include "slang/parser/parser.hpp"
#include "slang/support/format.hpp"

#include "parser_internal.hpp"

#include <span>
#include <string_view>
#include <vector>

namespace slang::parser {

using diag::Code;

ast::ImportDecl Parser::parse_import(ast::BumpArena& arena)
{
    const auto start = advance().span.start; // 'import'
    std::vector<std::string_view> path;

    if (check(lexer::TokenKind::Identifier)) {
        path.push_back(arena.intern(advance().lexeme));
        while (match(lexer::TokenKind::Dot)) {
            if (check(lexer::TokenKind::Identifier)) {
                path.push_back(arena.intern(advance().lexeme));
            } else {
                expect(lexer::TokenKind::Identifier, "module path segment");
                break;
            }
        }
    } else {
        expect(lexer::TokenKind::Identifier, "module path");
    }

    std::string_view alias;
    if (match(lexer::TokenKind::KwAs)) {
        if (check(lexer::TokenKind::Identifier))
            alias = arena.intern(advance().lexeme);
        else
            expect(lexer::TokenKind::Identifier, "import alias");
    }

    expect(lexer::TokenKind::Semicolon, "';' after import declaration");
    return ast::ImportDecl{
        .path = arena.alloc_span(path),
        .alias = alias,
        .span = merge_span(start, previous().span),
    };
}

std::span<ast::Attribute> Parser::parse_attributes(ast::BumpArena& arena)
{
    std::vector<ast::Attribute> attrs;
    while (check(lexer::TokenKind::At) &&
           check(lexer::TokenKind::LBracket, 1)) {
        const auto start = advance().span.start; // '@'
        advance();                               // '['
        std::string_view name;
        if (check(lexer::TokenKind::Identifier))
            name = arena.intern(advance().lexeme);
        else
            expect(lexer::TokenKind::Identifier, "compiler directive name");

        std::string_view arg;
        if (match(lexer::TokenKind::LParen)) {
            if (check(lexer::TokenKind::String) ||
                check(lexer::TokenKind::Identifier)) {
                arg = arena.intern(advance().lexeme);
            } else {
                expect(lexer::TokenKind::String, "directive argument");
            }
            expect(lexer::TokenKind::RParen, "')' closing directive argument");
        }
        expect(lexer::TokenKind::RBracket, "']' closing compiler directive");
        attrs.push_back(ast::Attribute{
            .name = name,
            .arg = arg,
            .span = merge_span(start, previous().span),
        });
    }
    return arena.alloc_span(attrs);
}

const ast::Item* Parser::parse_top_item(ast::BumpArena& arena)
{
    const std::string_view doc = take_doc_comments(arena);
    const auto start = peek().span.start;
    auto attrs = parse_attributes(arena);
    const bool is_pub = match(lexer::TokenKind::KwPub);

    if (check(lexer::TokenKind::Identifier) && peek().lexeme == "extern") {
        advance(); // 'extern'
        std::string_view abi = arena.intern("C");
        if (check(lexer::TokenKind::String))
            abi = arena.intern(advance().lexeme);
        else
            expect(lexer::TokenKind::String, "ABI string (e.g. \"C\") after 'extern'");
        if (!check(lexer::TokenKind::KwFun)) {
            expect(lexer::TokenKind::KwFun, "'fun' after extern ABI");
            return nullptr;
        }
        auto fn = parse_fun_decl(arena, is_pub, doc, false, FunPlace::Extern);
        fn.is_extern = true;
        fn.extern_abi = abi;
        fn.attrs = attrs;
        return arena.make<ast::Item>(
            ast::Item{.span = merge_span(start, fn.span), .kind = fn});
    }

    if (check(lexer::TokenKind::KwFun)) {
        bool has_intrinsic = false;
        for (const auto& a : attrs) {
            if (a.name == "intrinsic") {
                has_intrinsic = true;
                break;
            }
        }
        auto fn = parse_fun_decl(arena, is_pub, doc, !has_intrinsic,
                                 FunPlace::TopLevel);
        fn.attrs = attrs;
        return arena.make<ast::Item>(
            ast::Item{.span = merge_span(start, fn.span), .kind = fn});
    }
    if (check(lexer::TokenKind::KwPacked)) {
        advance();
        if (!check(lexer::TokenKind::KwStruct)) {
            expect(lexer::TokenKind::KwStruct, "'struct' after 'packed'");
            return nullptr;
        }
        auto st = parse_struct_decl(arena, is_pub, true, doc);
        st.attrs = attrs;
        return arena.make<ast::Item>(
            ast::Item{.span = merge_span(start, st.span), .kind = st});
    }
    if (check(lexer::TokenKind::KwStruct)) {
        auto st = parse_struct_decl(arena, is_pub, false, doc);
        st.attrs = attrs;
        return arena.make<ast::Item>(
            ast::Item{.span = merge_span(start, st.span), .kind = st});
    }
    if (check(lexer::TokenKind::KwEnum)) {
        auto en = parse_enum_decl(arena, is_pub, doc);
        return arena.make<ast::Item>(
            ast::Item{.span = merge_span(start, en.span), .kind = en});
    }
    if (check(lexer::TokenKind::KwInterface)) {
        auto iface = parse_interface_decl(arena, is_pub, doc);
        return arena.make<ast::Item>(
            ast::Item{.span = merge_span(start, iface.span), .kind = iface});
    }
    if (check(lexer::TokenKind::KwType)) {
        auto ta = parse_type_alias(arena, is_pub, doc);
        return arena.make<ast::Item>(
            ast::Item{.span = merge_span(start, ta.span), .kind = ta});
    }
    if (check(lexer::TokenKind::KwConst)) {
        auto cd = parse_const_decl(arena, is_pub, doc);
        return arena.make<ast::Item>(
            ast::Item{.span = merge_span(start, cd.span), .kind = cd});
    }

    const auto& tok = peek();
    fail(
        Code::P0002,
        support::format("unexpected token '{}' at top level",
                    lexer::to_string(tok.kind)),
        tok.span,
        "expected 'import', 'fun', 'struct', 'enum', 'interface', 'type', or 'const'");
    advance();
    return nullptr;
}

void Parser::check_param_form(const ast::Param& param, bool is_last,
                              bool is_called_by_name)
{
    const bool has_default = param.default_value != nullptr;
    if (!param.is_variadic && (!has_default || is_called_by_name))
        return;
    if (!is_called_by_name && param.is_variadic)
        diag_.report(Code::P0016,
                     support::format("'...{}' needs a function that is called by "
                                     "its name",
                                     param.name),
                     param.span, "take a slice, such as '[]i64'");
    else if (!is_called_by_name)
        diag_.report(Code::P0016,
                     support::format("'{}' has a default, but this function gets "
                                     "every argument",
                                     param.name),
                     param.span, "leave the default out");
    else if (!is_last)
        diag_.report(Code::P0016,
                     support::format("'...{}' takes all arguments that are left, "
                                     "so it comes last",
                                     param.name),
                     param.span);
    else if (has_default)
        diag_.report(Code::P0016,
                     support::format("'...{}' has no default: without "
                                     "arguments it is empty",
                                     param.name),
                     param.span);
    else if (param.type == nullptr ||
             !std::holds_alternative<ast::SliceType>(param.type->kind))
        diag_.report(Code::P0016,
                     support::format("'...{}' is a slice of the arguments, so "
                                     "its type is written '[]T'",
                                     param.name),
                     param.span);
}

std::span<ast::Param> Parser::parse_param_list(ast::BumpArena& arena,
                                              bool is_method,
                                              bool is_called_by_name)
{
    std::vector<ast::Param> params;
    while (!at_eof() && !check(lexer::TokenKind::RParen)) {
        const auto pstart = peek().span.start;
        if (match(lexer::TokenKind::KwSelf)) {
            bool is_ptr = false;
            bool is_mut = false;
            bool is_move = false;

            if (!is_method || !params.empty()) {
                diag_.report(
                    Code::P0013,
                    is_method ? "'self' must be the first parameter"
                              : "'self' belongs to a method, and this function "
                                "is not part of a type",
                    previous().span,
                    is_method ? "" : "give the parameter another name and a type");
            }
            expect(lexer::TokenKind::Colon, "':' after 'self'");
            if (match(lexer::TokenKind::Star)) {
                is_ptr = true;
                is_mut = match(lexer::TokenKind::KwMut);
            } else {
                is_move = match(lexer::TokenKind::KwMove);
            }
            expect(lexer::TokenKind::KwSelfType, "'Self'");

            params.push_back(ast::Param{
                .is_self = true,
                .is_move = is_move,
                .is_mut_self = is_mut,
                .is_ptr_self = is_ptr,
                .name = arena.intern("self"),
                .span = merge_span(pstart, previous().span),
            });
        } else {
            const bool is_variadic = match(lexer::TokenKind::DotDotDot);
            const bool is_move = match(lexer::TokenKind::KwMove);
            std::string_view name;
            if (check(lexer::TokenKind::Identifier)) {
                name = arena.intern(advance().lexeme);
            } else {
                expect(lexer::TokenKind::Identifier, "parameter name");
                break;
            }
            expect(lexer::TokenKind::Colon, "':' after parameter name");
            const ast::TypeNode* ty = parse_type(arena);
            const ast::Expr* def_val = nullptr;
            if (match(lexer::TokenKind::Equal))
                def_val = parse_expr(arena);
            else if (!is_variadic && !params.empty() &&
                     params.back().default_value != nullptr)
                fail(Code::P0014,
                     support::format("'{}' needs a default, or a place before "
                                     "the parameters that have one",
                                     name),
                     merge_span(pstart, previous().span));
            params.push_back(ast::Param{
                .is_self = false,
                .is_move = is_move,
                .is_mut_self = false,
                .is_ptr_self = false,
                .is_variadic = is_variadic,
                .name = name,
                .type = ty,
                .default_value = def_val,
                .span = merge_span(pstart, previous().span),
            });
        }

        if (!match(lexer::TokenKind::Comma))
            break;
    }
    for (std::size_t i = 0; i < params.size(); ++i)
        check_param_form(params[i], i + 1 == params.size(), is_called_by_name);
    return arena.alloc_span(params);
}

ast::FunDecl Parser::parse_fun_decl(ast::BumpArena& arena, bool is_pub,
                                    std::string_view doc, bool require_body,
                                    FunPlace place)
{
    const auto start = advance().span.start; // 'fun'
    std::string_view name;
    if (check(lexer::TokenKind::Identifier))
        name = arena.intern(advance().lexeme);
    else
        expect(lexer::TokenKind::Identifier, "function name");

    auto generics = parse_generic_params(arena);
    std::string owner;
    std::span<ast::GenericParam> owner_generics;
    while (place == FunPlace::TopLevel && match(lexer::TokenKind::Dot)) {
        owner += owner.empty() ? "" : ".";
        owner += name;
        owner_generics = generics;
        if (!check(lexer::TokenKind::Identifier)) {
            expect(lexer::TokenKind::Identifier, "method name");
            break;
        }
        name = arena.intern(advance().lexeme);
        generics = parse_generic_params(arena);
    }
    expect(lexer::TokenKind::LParen, "'(' for parameter list");
    const bool is_method = place == FunPlace::Type || !owner.empty();
    auto params = parse_param_list(arena, is_method,
                                   require_body || place == FunPlace::TopLevel);
    expect(lexer::TokenKind::RParen, "')' closing parameter list");

    const ast::TypeNode* ret_type = nullptr;
    if (match(lexer::TokenKind::Arrow))
        ret_type = parse_type(arena);

    const ast::BlockStmt* body = nullptr;
    if (require_body)
        body = parse_block(arena);
    else
        expect(lexer::TokenKind::Semicolon, "';' after interface method signature");

    return ast::FunDecl{
        .is_pub = is_pub,
        .is_extern = false,
        .extern_abi = {},
        .attrs = {},
        .doc_comment = doc,
        .owner = arena.intern(owner),
        .owner_generics = owner_generics,
        .name = name,
        .generics = generics,
        .params = params,
        .ret_type = ret_type,
        .body = body,
        .span = merge_span(start, previous().span),
    };
}

ast::StructDecl Parser::parse_struct_decl(ast::BumpArena& arena, bool is_pub,
                                          bool is_packed, std::string_view doc)
{
    const auto start = advance().span.start; // 'struct'
    std::string_view name;
    if (check(lexer::TokenKind::Identifier))
        name = arena.intern(advance().lexeme);
    else
        expect(lexer::TokenKind::Identifier, "struct name");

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

        if (check(lexer::TokenKind::KwFun)) {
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
                            lexer::to_string(tok.kind)),
                tok.span, "expected field declaration or 'fun' method");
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
    if (check(lexer::TokenKind::Identifier))
        name = arena.intern(advance().lexeme);
    else
        expect(lexer::TokenKind::Identifier, "enum name");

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
            check(lexer::TokenKind::At)) {
            auto mattrs = parse_attributes(arena);
            const bool mpub = match(lexer::TokenKind::KwPub);
            if (!check(lexer::TokenKind::KwFun)) {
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
            !check(lexer::TokenKind::At) && !check(lexer::TokenKind::RBrace)) {
            expect(lexer::TokenKind::Comma, "',' after enum variant");
            if (!recover(Boundary::Member))
                break;
        }
    }

    expect(lexer::TokenKind::RBrace, "'}' closing enum body");
    return ast::EnumDecl{
        .is_pub = is_pub,
        .doc_comment = doc,
        .name = name,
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
    if (check(lexer::TokenKind::Identifier))
        name = arena.intern(advance().lexeme);
    else
        expect(lexer::TokenKind::Identifier, "interface name");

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
    if (check(lexer::TokenKind::Identifier))
        name = arena.intern(advance().lexeme);
    else
        expect(lexer::TokenKind::Identifier, "type alias name");

    auto generics = parse_generic_params(arena);
    expect(lexer::TokenKind::Equal, "'=' in type alias");
    const ast::TypeNode* target = parse_type(arena);
    expect(lexer::TokenKind::Semicolon, "';' after type alias");

    return ast::TypeAliasDecl{
        .is_pub = is_pub,
        .doc_comment = doc,
        .name = name,
        .generics = generics,
        .target = target,
        .span = merge_span(start, previous().span),
    };
}

ast::ConstDecl Parser::parse_const_decl(ast::BumpArena& arena, bool is_pub,
                                        std::string_view doc)
{
    const auto start = advance().span.start; // 'const'
    std::string_view name;
    if (check(lexer::TokenKind::Identifier))
        name = arena.intern(advance().lexeme);
    else
        expect(lexer::TokenKind::Identifier, "constant name");

    const ast::TypeNode* ty = nullptr;
    if (match(lexer::TokenKind::Colon))
        ty = parse_type(arena);

    expect(lexer::TokenKind::Equal, "'=' in const declaration");
    const ast::Expr* init = parse_expr(arena);
    expect(lexer::TokenKind::Semicolon, "';' after const declaration");

    return ast::ConstDecl{
        .is_pub = is_pub,
        .doc_comment = doc,
        .name = name,
        .type = ty,
        .init = init,
        .span = merge_span(start, previous().span),
    };
}

} // namespace slang::parser
