/// @file
/// @brief Parsing of imports, attributes, and top-level declarations.

#include "slang/parser/parser.hpp"
#include "slang/support/format.hpp"

#include "parser_internal.hpp"

#include <algorithm>
#include <array>
#include <span>
#include <string_view>
#include <utility>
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

    if (check(lexer::TokenKind::KwFun) || check(lexer::TokenKind::KwOp)) {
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
        en.attrs = attrs;
        return arena.make<ast::Item>(
            ast::Item{.span = merge_span(start, en.span), .kind = en});
    }
    if (check(lexer::TokenKind::KwInterface)) {
        auto iface = parse_interface_decl(arena, is_pub, doc);
        iface.attrs = attrs;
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
                    lexer::describe(tok)),
        tok.span,
        [&] {
            std::string hint = keyword_hint(tok);
            return hint.empty() ? std::string{"expected 'import', 'fun', 'struct', 'enum', 'fits', "
                                              "'interface', 'type', or 'const'"}
                                : hint;
        }());
    advance();
    return nullptr;
}

ast::FitsDecl Parser::parse_fits(ast::BumpArena& arena,
                                 std::vector<const ast::Item*>& items)
{
    const auto start = advance().span.start; // 'fits'
    ast::FitsDecl fits;
    fits.iface = parse_type(arena);
    expect(lexer::TokenKind::KwFor, "'for' and the type that fits");
    if (check(lexer::TokenKind::Identifier)) {
        fits.owner = arena.intern(advance().lexeme);
        fits.owner_generics = parse_generic_params(arena);
    } else {
        expect(lexer::TokenKind::Identifier, "the name of a type");
    }
    fits.span = merge_span(start, previous().span);
    expect(lexer::TokenKind::LBrace, "'{' and the methods of the interface");
    std::vector<const ast::FunDecl*> methods;
    while (!at_eof() && !check(lexer::TokenKind::RBrace)) {
        const std::string_view doc = take_doc_comments(arena);
        if (check(lexer::TokenKind::RBrace) || at_eof())
            break;
        const auto mstart = peek().span.start;
        auto attrs = parse_attributes(arena);
        if (!check(lexer::TokenKind::KwFun)) {
            fail(Code::P0003,
                 support::format("unexpected token '{}' in a 'fits' block",
                                 lexer::describe(peek())),
                 peek().span, "a 'fits' block holds the methods of the interface");
            advance();
            continue;
        }
        // A method of the block is one of the type's, reachable wherever the
        // type is, like the interface itself.
        auto fn = parse_fun_decl(arena, true, doc, true);
        fn.attrs = attrs;
        fn.owner = fits.owner;
        fn.owner_generics = fits.owner_generics;
        const auto* item = arena.make<ast::Item>(
            ast::Item{.span = merge_span(mstart, fn.span), .kind = fn});
        items.push_back(item);
        methods.push_back(&std::get<ast::FunDecl>(item->kind));
    }
    expect(lexer::TokenKind::RBrace, "'}' closing the 'fits' block");
    fits.methods = arena.alloc_span(methods);
    return fits;
}

void Parser::reject_dots(source::SourceSpan span, std::string_view hint)
{
    diag_.report(Code::P0017, "'...' means nothing here", span,
                 std::string(hint));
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
            if (match(lexer::TokenKind::DotDotDot))
                reject_dots(previous().span,
                            "take a slice, 'items: []T', which a call gives as a "
                            "list: 'f([a, b])'");
            const bool is_move = match(lexer::TokenKind::KwMove);
            std::string_view name;
            source::SourceSpan name_span{};
            if (check(lexer::TokenKind::Identifier)) {
                name = arena.intern(advance().lexeme);
                name_span = previous().span;
            } else {
                expect(lexer::TokenKind::Identifier, "parameter name");
                break;
            }
            expect(lexer::TokenKind::Colon, "':' after parameter name");
            const ast::TypeNode* ty = parse_type(arena);
            const ast::Expr* def_val = nullptr;
            std::vector<std::string_view> names;
            if (match(lexer::TokenKind::Equal)) {
                auto* outer = std::exchange(default_names_, &names);
                def_val = parse_expr(arena);
                default_names_ = outer;
                if (!is_called_by_name)
                    diag_.report(
                        Code::P0016,
                        support::format("'{}' has a default, but this function "
                                        "gets every argument",
                                        name),
                        merge_span(pstart, previous().span),
                        "leave the default out");
            } else if (!params.empty() &&
                       params.back().default_value != nullptr) {
                fail(Code::P0014,
                     support::format("'{}' needs a default, or a place before "
                                     "the parameters that have one",
                                     name),
                     merge_span(pstart, previous().span));
            }
            params.push_back(ast::Param{
                .is_self = false,
                .is_move = is_move,
                .is_mut_self = false,
                .is_ptr_self = false,
                .name = name,
                .name_span = name_span,
                .type = ty,
                .default_value = def_val,
                .default_names = arena.alloc_span(names),
                .span = merge_span(pstart, previous().span),
            });
        }

        if (!match(lexer::TokenKind::Comma))
            break;
    }
    return arena.alloc_span(params);
}

std::string_view Parser::parse_operator()
{
    using enum lexer::TokenKind;
    using Entry = std::pair<lexer::TokenKind, std::string_view>;
    constexpr std::array kNames{
        Entry{EqualEqual, "op =="},     Entry{Spaceship, "op <=>"},
        Entry{Plus, "op +"},            Entry{Minus, "op -"},
        Entry{Star, "op *"},            Entry{Slash, "op /"},
        Entry{Percent, "op %"},         Entry{Amp, "op &"},
        Entry{Pipe, "op |"},            Entry{Caret, "op ^"},
        Entry{LessLess, "op <<"},       Entry{GreaterGreater, "op >>"},
        Entry{Tilde, "op ~"},           Entry{PlusEqual, "op +="},
        Entry{MinusEqual, "op -="},     Entry{StarEqual, "op *="},
        Entry{SlashEqual, "op /="},     Entry{PercentEqual, "op %="},
        Entry{AmpEqual, "op &="},       Entry{PipeEqual, "op |="},
        Entry{CaretEqual, "op ^="},     Entry{LessLessEqual, "op <<="},
        Entry{GreaterGreaterEqual, "op >>="},
    };
    const lexer::Token symbol = advance();
    if (symbol.kind == LBracket) {
        const bool is_range = match(DotDot);
        if (match(RBracket)) {
            if (check(Equal)) {
                fail(Code::P0018, "a type cannot define this operator",
                     advance().span,
                     "define '[]mut', which returns the place that 'x[k] = v' "
                     "writes to");
                return "op ?";
            }
            const bool is_mut = match(KwMut);
            return is_range ? (is_mut ? "op [..]mut" : "op [..]")
                            : (is_mut ? "op []mut" : "op []");
        }
    }
    if (symbol.kind == Identifier) {
        constexpr std::array<std::string_view, 6> kWords{
            "op hash",      "op borrow", "op deref",
            "op deref_mut", "op iter",   "op iter_move"};
        const auto word = std::ranges::find_if(kWords, [&](std::string_view w) {
            return w.substr(3) == symbol.lexeme;
        });
        if (word != kWords.end())
            return *word;
    }
    if (const auto it = std::ranges::find(kNames, symbol.kind, &Entry::first);
        it != kNames.end())
        return it->second;
    const bool is_compared = symbol.kind == Less || symbol.kind == LessEqual ||
                             symbol.kind == Greater ||
                             symbol.kind == GreaterEqual;
    fail(Code::P0018, "a type cannot define this operator", symbol.span,
         symbol.kind == BangEqual
             ? "define '==', and '!=' is its opposite"
         : is_compared
             ? "define '<=>', which says how two values are ordered"
             : "a type can define '== <=> + - * / % & | ^ << >> ~', the "
               "forms with '=' such as '+=', '[]', '[]mut', '[..]', '[..]mut', "
               "'deref', 'deref_mut', 'iter', 'iter_move', 'hash', and 'borrow'");
    return "op ?";
}

ast::FunDecl Parser::parse_fun_decl(ast::BumpArena& arena, bool is_pub,
                                    std::string_view doc, bool require_body,
                                    FunPlace place)
{
    const bool is_operator = check(lexer::TokenKind::KwOp);
    const auto start = advance().span.start; // 'fun' or 'op'
    if (is_operator && is_pub)
        diag_.report(Code::P0018, "an operator needs no 'pub'",
                     merge_span(start, previous().span),
                     "whoever can use the type can use its operators");
    constexpr const char* kOwner =
        "write 'op Type.==(self: *Self, other: *Self) -> bool'";
    std::string_view name;
    source::SourceSpan name_span{};
    const bool has_owner = is_operator && place == FunPlace::TopLevel;
    if (is_operator && !has_owner)
        name = parse_operator();
    else if (check(lexer::TokenKind::Identifier)) {
        name = arena.intern(advance().lexeme);
        name_span = previous().span;
    } else if (is_operator)
        fail(Code::P0018, "an operator belongs to a type", peek().span, kOwner);
    else
        expect(lexer::TokenKind::Identifier, "function name");

    auto generics = parse_generic_params(arena);
    std::string owner;
    std::span<ast::GenericParam> owner_generics;
    while (place == FunPlace::TopLevel && match(lexer::TokenKind::Dot)) {
        owner += owner.empty() ? "" : ".";
        owner += name;
        owner_generics = generics;
        if (is_operator) {
            name = parse_operator();
            generics = {};
            break;
        }
        if (!check(lexer::TokenKind::Identifier)) {
            expect(lexer::TokenKind::Identifier, "method name");
            break;
        }
        name = arena.intern(advance().lexeme);
        name_span = previous().span;
        generics = parse_generic_params(arena);
    }
    expect(lexer::TokenKind::LParen, "'(' for parameter list");
    const bool is_method = place == FunPlace::Type || !owner.empty();
    auto params = parse_param_list(arena, is_method,
                                   require_body || place == FunPlace::TopLevel);
    expect(lexer::TokenKind::RParen, "')' closing parameter list");
    // With one operand, `-` is another operator.
    if (name == "op -" && params.size() == 1)
        name = "op unary -";
    if (has_owner && owner.empty())
        fail(Code::P0018, "an operator belongs to a type",
             merge_span(start, previous().span),
             kOwner);

    const ast::TypeNode* ret_type = nullptr;
    if (match(lexer::TokenKind::Arrow))
        ret_type = parse_type(arena);

    const ast::BlockStmt* body = nullptr;
    if (require_body)
        body = parse_block(arena);
    else
        expect(lexer::TokenKind::Semicolon, "';' after interface method signature");

    return ast::FunDecl{
        .is_pub = is_pub || is_operator,
        .is_extern = false,
        .extern_abi = {},
        .attrs = {},
        .doc_comment = doc,
        .owner = arena.intern(owner),
        .owner_generics = owner_generics,
        .name = name,
        .name_span = name_span,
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

ast::ConstDecl Parser::parse_const_decl(ast::BumpArena& arena, bool is_pub,
                                        std::string_view doc)
{
    const auto start = advance().span.start; // 'const'
    std::string_view name;
    source::SourceSpan name_span{};
    if (check(lexer::TokenKind::Identifier)) {
        name = arena.intern(advance().lexeme);
        name_span = previous().span;
    } else {
        expect(lexer::TokenKind::Identifier, "constant name");
    }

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
        .name_span = name_span,
        .type = ty,
        .init = init,
        .span = merge_span(start, previous().span),
    };
}

} // namespace slang::parser
