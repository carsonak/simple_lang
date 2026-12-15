/// @file
/// @brief Implementation of slang::parser::Parser (LL(2) + Pratt parser).

#include "slang/parser/parser.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cstdlib>
#include <format>
#include <optional>
#include <string>
#include <utility>

#include "slang/bigint/bigint.hpp"
#include "slang/lexer/lexer.hpp"

namespace slang::parser {

namespace {

/// @brief Merges two source spans into a single span covering [start, end].
/// @param start Beginning location.
/// @param end Ending span.
/// @return Combined SourceSpan.
source::SourceSpan merge_span(source::SourceLocation start,
                              source::SourceSpan end) noexcept
{
    const std::size_t end_off = end.start.offset + end.length;
    const std::size_t len = end_off > start.offset ? (end_off - start.offset) : 1;
    return source::SourceSpan{start, len};
}

/// @brief Decodes the first UTF-8 scalar code point from @p utf8.
/// @param utf8 Valid UTF-8 encoded character bytes.
/// @return Decoded Unicode scalar value.
std::uint32_t decode_utf8_scalar(std::string_view utf8) noexcept
{
    if (utf8.empty())
        return 0;
    const auto b0 = static_cast<unsigned char>(utf8[0]);
    if (b0 < 0x80U || utf8.size() == 1)
        return b0;
    if ((b0 & 0xE0U) == 0xC0U && utf8.size() >= 2) {
        return ((static_cast<std::uint32_t>(b0 & 0x1FU)) << 6U) |
               static_cast<std::uint32_t>(static_cast<unsigned char>(utf8[1]) &
                                          0x3FU);
    }
    if ((b0 & 0xF0U) == 0xE0U && utf8.size() >= 3) {
        return ((static_cast<std::uint32_t>(b0 & 0x0FU)) << 12U) |
               ((static_cast<std::uint32_t>(static_cast<unsigned char>(utf8[1]) &
                                            0x3FU))
                << 6U) |
               static_cast<std::uint32_t>(static_cast<unsigned char>(utf8[2]) &
                                          0x3FU);
    }
    if ((b0 & 0xF8U) == 0xF0U && utf8.size() >= 4) {
        return ((static_cast<std::uint32_t>(b0 & 0x07U)) << 18U) |
               ((static_cast<std::uint32_t>(static_cast<unsigned char>(utf8[1]) &
                                            0x3FU))
                << 12U) |
               ((static_cast<std::uint32_t>(static_cast<unsigned char>(utf8[2]) &
                                            0x3FU))
                << 6U) |
               static_cast<std::uint32_t>(static_cast<unsigned char>(utf8[3]) &
                                          0x3FU);
    }
    return b0;
}

/// @brief Parses a floating-point lexeme (stripping `_` separators) into IEEE-754 double.
/// @param raw Float literal spelling.
/// @return Parsed double value (or `0.0` on fallback).
double parse_float_lexeme(std::string_view raw)
{
    std::string clean;
    clean.reserve(raw.size());
    for (char c : raw) {
        if (c != '_')
            clean.push_back(c);
    }
    double val = 0.0;
    const auto [ptr, ec] =
        std::from_chars(clean.data(), clean.data() + clean.size(), val);
    if (ec == std::errc{} && ptr == clean.data() + clean.size())
        return val;
    return std::strtod(clean.c_str(), nullptr);
}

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

/// @brief Pratt binding powers `{left_bp, right_bp}` and ast::BinaryOp for infix tokens.
struct InfixInfo {
    int left_bp;
    int right_bp;
    ast::BinaryOp op;
};

/// @brief Looks up Pratt infix operator precedence and associativity.
/// @param kind Candidate operator token kind.
/// @return InfixInfo if @p kind is a binary operator, otherwise `std::nullopt`.
std::optional<InfixInfo> lookup_infix(lexer::TokenKind kind) noexcept
{
    using lexer::TokenKind;
    using ast::BinaryOp;
    switch (kind) {
    case TokenKind::KwOr: return InfixInfo{1, 2, BinaryOp::Or};
    case TokenKind::KwAnd: return InfixInfo{3, 4, BinaryOp::And};
    case TokenKind::EqualEqual: return InfixInfo{5, 6, BinaryOp::Eq};
    case TokenKind::BangEqual: return InfixInfo{5, 6, BinaryOp::Ne};
    case TokenKind::Less: return InfixInfo{5, 6, BinaryOp::Lt};
    case TokenKind::LessEqual: return InfixInfo{5, 6, BinaryOp::Le};
    case TokenKind::Greater: return InfixInfo{5, 6, BinaryOp::Gt};
    case TokenKind::GreaterEqual: return InfixInfo{5, 6, BinaryOp::Ge};
    case TokenKind::Pipe: return InfixInfo{7, 8, BinaryOp::BitOr};
    case TokenKind::Caret: return InfixInfo{9, 10, BinaryOp::BitXor};
    case TokenKind::Amp: return InfixInfo{11, 12, BinaryOp::BitAnd};
    case TokenKind::LessLess: return InfixInfo{13, 14, BinaryOp::Shl};
    case TokenKind::GreaterGreater: return InfixInfo{13, 14, BinaryOp::Shr};
    case TokenKind::Plus: return InfixInfo{15, 16, BinaryOp::Add};
    case TokenKind::Minus: return InfixInfo{15, 16, BinaryOp::Sub};
    case TokenKind::Star: return InfixInfo{17, 18, BinaryOp::Mul};
    case TokenKind::Slash: return InfixInfo{17, 18, BinaryOp::Div};
    case TokenKind::Percent: return InfixInfo{17, 18, BinaryOp::Mod};
    // Exponentiation `**` is right-associative: right_bp < left_bp.
    case TokenKind::StarStar: return InfixInfo{20, 19, BinaryOp::Pow};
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

Parser::Parser(const source::SourceBuffer& buffer, diag::DiagnosticEngine& diag,
               support::Logger* logger)
    : diag_(diag), logger_(logger)
{
    lexer::Lexer lex(buffer, diag_, logger_,
                     lexer::LexerOptions{.emit_comments = false,
                                         .emit_doc_comments = true});
    tokens_ = lex.tokenize_all();
}

const lexer::Token& Parser::peek(std::size_t offset) const noexcept
{
    std::size_t idx = pos_;
    std::size_t seen = 0;
    while (idx < tokens_.size()) {
        const auto kind = tokens_[idx].kind;
        if (lexer::is_comment(kind)) {
            ++idx;
            continue;
        }
        if (seen == offset)
            return tokens_[idx];
        ++seen;
        ++idx;
    }
    return tokens_.back();
}

const lexer::Token& Parser::previous() const noexcept
{
    if (pos_ == 0)
        return tokens_.front();
    std::size_t idx = pos_ - 1;
    while (idx > 0 && lexer::is_comment(tokens_[idx].kind))
        --idx;
    return tokens_[idx];
}

void Parser::skip_trivia() noexcept
{
    while (pos_ < tokens_.size() && lexer::is_comment(tokens_[pos_].kind))
        ++pos_;
}

bool Parser::at_eof() const noexcept
{
    return peek().kind == lexer::TokenKind::EndOfFile;
}

bool Parser::check(lexer::TokenKind kind, std::size_t offset) const noexcept
{
    return peek(offset).kind == kind;
}

const lexer::Token& Parser::advance() noexcept
{
    skip_trivia();
    if (pos_ < tokens_.size() &&
        tokens_[pos_].kind != lexer::TokenKind::EndOfFile) {
        return tokens_[pos_++];
    }
    return tokens_.back();
}

bool Parser::match(lexer::TokenKind kind) noexcept
{
    if (check(kind)) {
        advance();
        return true;
    }
    return false;
}

bool Parser::expect(lexer::TokenKind kind, std::string_view expected_desc)
{
    if (check(kind)) {
        advance();
        return true;
    }
    const auto& tok = peek();
    diag_.report_error(
        "P0001",
        std::format("expected {}, found '{}'", expected_desc,
                    lexer::to_string(tok.kind)),
        tok.span);
    return false;
}

std::string_view Parser::take_doc_comments(ast::BumpArena& arena)
{
    std::string combined;
    while (pos_ < tokens_.size() && lexer::is_comment(tokens_[pos_].kind)) {
        if (tokens_[pos_].kind == lexer::TokenKind::DocCommentLine ||
            tokens_[pos_].kind == lexer::TokenKind::DocCommentBlock) {
            if (!combined.empty())
                combined.push_back('\n');
            combined += tokens_[pos_].lexeme;
        }
        ++pos_;
    }
    return arena.intern(combined);
}

void Parser::synchronize_top_item() noexcept
{
    while (!at_eof()) {
        const auto k = peek().kind;
        if (k == lexer::TokenKind::KwPub || k == lexer::TokenKind::KwFun ||
            k == lexer::TokenKind::KwStruct || k == lexer::TokenKind::KwPacked ||
            k == lexer::TokenKind::KwEnum ||
            k == lexer::TokenKind::KwInterface ||
            k == lexer::TokenKind::KwType || k == lexer::TokenKind::KwConst ||
            k == lexer::TokenKind::KwImport) {
            return;
        }
        advance();
    }
}

void Parser::synchronize_stmt() noexcept
{
    while (!at_eof()) {
        if (previous().kind == lexer::TokenKind::Semicolon)
            return;
        const auto k = peek().kind;
        if (k == lexer::TokenKind::RBrace || k == lexer::TokenKind::KwConst ||
            k == lexer::TokenKind::KwVar || k == lexer::TokenKind::KwFor ||
            k == lexer::TokenKind::KwIf || k == lexer::TokenKind::KwMatch ||
            k == lexer::TokenKind::KwRegion ||
            k == lexer::TokenKind::KwReturn || k == lexer::TokenKind::KwBreak ||
            k == lexer::TokenKind::KwContinue ||
            k == lexer::TokenKind::KwYield || k == lexer::TokenKind::KwFun ||
            k == lexer::TokenKind::KwStruct || k == lexer::TokenKind::KwEnum) {
            return;
        }
        advance();
    }
}

ParseResult Parser::parse_program()
{
    support::ScopedPhaseTimer timer(logger_, support::LogCategory::Parser,
                                    "parse_program");
    ParseResult result;
    const auto start = peek().span.start;

    std::vector<ast::ImportDecl> imports;
    std::vector<const ast::Item*> items;

    while (!at_eof()) {
        if (check(lexer::TokenKind::KwImport)) {
            imports.push_back(parse_import(result.arena));
        } else {
            const ast::Item* item = parse_top_item(result.arena);
            if (item != nullptr)
                items.push_back(item);
        }
    }

    result.program.imports = result.arena.alloc_span(imports);
    result.program.items = result.arena.alloc_span(items);
    result.program.span = merge_span(start, peek().span);

    if (logger_ != nullptr) {
        logger_->log_lazy(support::LogLevel::Debug,
                          support::LogCategory::Parser, [&result]() {
                              return std::format(
                                  "parsed {} imports and {} top-level items",
                                  result.program.imports.size(),
                                  result.program.items.size());
                          });
    }
    return result;
}

const ast::Expr* Parser::parse_single_expr(ast::BumpArena& arena)
{
    return parse_expr(arena, 1);
}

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
            synchronize_top_item();
            return nullptr;
        }
        auto fn = parse_fun_decl(arena, is_pub, doc, false);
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
        auto fn = parse_fun_decl(arena, is_pub, doc, !has_intrinsic);
        fn.attrs = attrs;
        return arena.make<ast::Item>(
            ast::Item{.span = merge_span(start, fn.span), .kind = fn});
    }
    if (check(lexer::TokenKind::KwPacked)) {
        advance();
        if (!check(lexer::TokenKind::KwStruct)) {
            expect(lexer::TokenKind::KwStruct, "'struct' after 'packed'");
            synchronize_top_item();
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
    diag_.report_error(
        "P0002",
        std::format("unexpected token '{}' at top level",
                    lexer::to_string(tok.kind)),
        tok.span,
        "expected 'import', 'fun', 'struct', 'enum', 'interface', 'type', or 'const'");
    advance();
    synchronize_top_item();
    return nullptr;
}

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
        args.push_back(parse_type(arena));
        if (!match(lexer::TokenKind::Comma))
            break;
    }
    expect(lexer::TokenKind::RBracket, "']' closing generic argument list");
    return arena.alloc_span(args);
}

std::span<ast::Param> Parser::parse_param_list(ast::BumpArena& arena)
{
    std::vector<ast::Param> params;
    while (!at_eof() && !check(lexer::TokenKind::RParen)) {
        const auto pstart = peek().span.start;
        if (match(lexer::TokenKind::KwSelf)) {
            bool is_ptr = false;
            bool is_mut = false;
            bool is_move = false;
            const ast::TypeNode* explicit_ty = nullptr;

            expect(lexer::TokenKind::Colon, "':' after 'self'");
            if (match(lexer::TokenKind::Star)) {
                is_ptr = true;
                is_mut = match(lexer::TokenKind::KwMut);
                expect(lexer::TokenKind::KwSelfType, "'Self'");
            } else {
                is_move = match(lexer::TokenKind::KwMove);
                if (!match(lexer::TokenKind::KwSelfType))
                    explicit_ty = parse_type(arena);
            }

            params.push_back(ast::Param{
                .is_self = true,
                .is_move = is_move,
                .is_mut_self = is_mut,
                .is_ptr_self = is_ptr,
                .name = arena.intern("self"),
                .type = explicit_ty,
                .span = merge_span(pstart, previous().span),
            });
        } else {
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
            params.push_back(ast::Param{
                .is_self = false,
                .is_move = is_move,
                .is_mut_self = false,
                .is_ptr_self = false,
                .name = name,
                .type = ty,
                .default_value = def_val,
                .span = merge_span(pstart, previous().span),
            });
        }

        if (!match(lexer::TokenKind::Comma))
            break;
    }
    return arena.alloc_span(params);
}

ast::FunDecl Parser::parse_fun_decl(ast::BumpArena& arena, bool is_pub,
                                    std::string_view doc, bool require_body)
{
    const auto start = advance().span.start; // 'fun'
    std::string_view name;
    if (check(lexer::TokenKind::Identifier))
        name = arena.intern(advance().lexeme);
    else
        expect(lexer::TokenKind::Identifier, "function name");

    auto generics = parse_generic_params(arena);
    expect(lexer::TokenKind::LParen, "'(' for parameter list");
    auto params = parse_param_list(arena);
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
            diag_.report_error(
                "P0003",
                std::format("unexpected token '{}' in struct body",
                            lexer::to_string(tok.kind)),
                tok.span, "expected field declaration or 'fun' method");
            advance();
        }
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
                continue;
            }
            auto fn = parse_fun_decl(arena, mpub, vdoc, true);
            fn.attrs = mattrs;
            methods.push_back(arena.make<ast::FunDecl>(fn));
            continue;
        }
        if (!methods.empty()) {
            expect(lexer::TokenKind::RBrace,
                   "'}' closing enum body (variants go before methods)");
            advance();
            continue;
        }
        const auto vstart = peek().span.start;
        if (!check(lexer::TokenKind::Identifier)) {
            expect(lexer::TokenKind::Identifier, "enum variant name");
            advance();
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
            !check(lexer::TokenKind::KwPub) && !check(lexer::TokenKind::KwFun))
            break;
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

const ast::TypeNode* Parser::parse_type(ast::BumpArena& arena)
{
    const auto start = peek().span.start;

    if (match(lexer::TokenKind::Star)) {
        const bool is_mut = match(lexer::TokenKind::KwMut);
        const ast::TypeNode* pointee = parse_type(arena);
        return arena.make<ast::TypeNode>(ast::TypeNode{
            .span = merge_span(start, pointee->span),
            .kind = ast::PointerType{.is_mut = is_mut, .pointee = pointee},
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
    diag_.report_error(
        "P0004",
        std::format("expected type, found '{}'", lexer::to_string(tok.kind)),
        tok.span);
    return arena.make<ast::TypeNode>(
        ast::TypeNode{.span = tok.span, .kind = ast::ErrorType{}});
}

const ast::BlockStmt* Parser::parse_block(ast::BumpArena& arena,
                                          std::string_view label)
{
    const auto start = peek().span.start;
    expect(lexer::TokenKind::LBrace, "'{' starting block");

    std::vector<const ast::Stmt*> stmts;
    while (!at_eof() && !check(lexer::TokenKind::RBrace)) {
        const std::size_t before = pos_;
        stmts.push_back(parse_stmt(arena));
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
        diag_.report_error(
            "P0005", "expected 'for', 'if', 'match', 'region', or '{' after label",
            peek().span);
        synchronize_stmt();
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
        const ast::Expr* val = parse_expr(arena);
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
    } else if (!expect(lexer::TokenKind::Semicolon, "';' after expression")) {
        synchronize_stmt();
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
    if (require_semicolon &&
        !expect(lexer::TokenKind::Semicolon, "';' after variable declaration")) {
        synchronize_stmt();
    }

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
        const std::string_view item = arena.intern(advance().lexeme);
        advance(); // '<-'
        const ast::Expr* iter = parse_expr(arena);
        const ast::Expr* end = nullptr;
        if (match(lexer::TokenKind::DotDot))
            end = parse_expr(arena);
        clause = ast::ForRange{
            .index_var = {}, .item_var = item, .iterable = iter, .end = end};
    } else if (check(lexer::TokenKind::Identifier) &&
               check(lexer::TokenKind::Comma, 1) &&
               check(lexer::TokenKind::Identifier, 2) &&
               check(lexer::TokenKind::LeftArrow, 3)) {
        const std::string_view idx = arena.intern(advance().lexeme);
        advance(); // ','
        const std::string_view item = arena.intern(advance().lexeme);
        advance(); // '<-'
        const ast::Expr* iter = parse_expr(arena);
        clause = ast::ForRange{.index_var = idx, .item_var = item, .iterable = iter};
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

const ast::Expr* Parser::parse_region_expr(ast::BumpArena& arena,
                                           std::string_view label)
{
    const auto start = advance().span.start; // 'region'
    std::string_view name;
    const ast::Expr* capacity = nullptr;
    const ast::Expr* from = nullptr;

    if (check(lexer::TokenKind::Identifier)) {
        name = arena.intern(advance().lexeme);
        if (match(lexer::TokenKind::LParen)) {
            const bool is_from =
                check(lexer::TokenKind::Identifier) && peek().lexeme == "from";
            if (is_from || (check(lexer::TokenKind::Identifier) &&
                            peek().lexeme == "capacity")) {
                advance();
            } else {
                diag_.report_error(
                    "P0006", "expected 'capacity' or 'from' in region header",
                    peek().span);
            }
            expect(lexer::TokenKind::Colon, "':' after the region option");
            (is_from ? from : capacity) = parse_expr(arena);
            expect(lexer::TokenKind::RParen, "')' closing region options");
        } else if (match(lexer::TokenKind::LBracket)) {
            capacity = parse_expr(arena);
            expect(lexer::TokenKind::RBracket, "']' closing region capacity");
        }
    } else if (match(lexer::TokenKind::LBracket)) {
        capacity = parse_expr(arena);
        expect(lexer::TokenKind::RBracket, "']' closing region capacity");
    }

    const ast::BlockStmt* body = parse_block(arena);
    return arena.make<ast::Expr>(ast::Expr{
        .span = merge_span(start, body->span),
        .kind = ast::RegionExpr{
            .label = label,
            .name = name,
            .capacity = capacity,
            .from = from,
            .body = body},
    });
}

const ast::Expr* Parser::parse_if_expr(ast::BumpArena& arena,
                                       std::string_view label)
{
    const auto start = advance().span.start; // 'if'
    std::vector<ast::IfBranch> branches;

    auto parse_branch = [&](source::SourceLocation bstart) -> ast::IfBranch {
        if (check(lexer::TokenKind::KwConst) ||
            check(lexer::TokenKind::KwVar)) {
            const bool is_mut = match(lexer::TokenKind::KwVar);
            if (!is_mut)
                advance(); // 'const'
            const ast::Pattern* pat = parse_pattern(arena);
            expect(lexer::TokenKind::Equal, "'=' after pattern in if binding");
            const ast::Expr* scrut = parse_expr(arena);
            const ast::BlockStmt* body = parse_block(arena);
            return ast::IfBranch{
                .is_pattern_branch = true,
                .is_mut = is_mut,
                .pattern = pat,
                .scrutinee = scrut,
                .body = body,
                .span = merge_span(bstart, body->span),
            };
        }
        const ast::Expr* cond = parse_expr(arena);
        const ast::BlockStmt* body = parse_block(arena);
        return ast::IfBranch{
            .condition = cond,
            .body = body,
            .span = merge_span(bstart, body->span),
        };
    };

    branches.push_back(parse_branch(start));

    while (match(lexer::TokenKind::KwElif)) {
        const auto bstart = previous().span.start;
        branches.push_back(parse_branch(bstart));
    }

    const ast::BlockStmt* else_blk = nullptr;
    if (match(lexer::TokenKind::KwElse))
        else_blk = parse_block(arena);

    return arena.make<ast::Expr>(ast::Expr{
        .span = merge_span(start, previous().span),
        .kind = ast::IfExpr{.label = label,
                            .branches = arena.alloc_span(branches),
                            .else_block = else_blk},
    });
}

const ast::Expr* Parser::parse_match_expr(ast::BumpArena& arena,
                                          std::string_view label)
{
    const auto start = advance().span.start; // 'match'
    const ast::Expr* scrutinee = parse_expr(arena);
    expect(lexer::TokenKind::LBrace, "'{' starting match arms");

    std::vector<ast::MatchArm> arms;
    while (!at_eof() && !check(lexer::TokenKind::RBrace)) {
        const auto astart = peek().span.start;
        const ast::Pattern* pat = parse_pattern(arena);
        expect(lexer::TokenKind::FatArrow, "'=>' in match arm");

        const ast::BlockStmt* blk = nullptr;
        const ast::Expr* expr = nullptr;
        if (check(lexer::TokenKind::LBrace)) {
            blk = parse_block(arena);
            match(lexer::TokenKind::Comma);
        } else {
            expr = parse_expr(arena);
            if (!check(lexer::TokenKind::RBrace))
                expect(lexer::TokenKind::Comma, "',' after match arm expression");
            else
                match(lexer::TokenKind::Comma);
        }

        arms.push_back(ast::MatchArm{
            .pattern = pat,
            .block_body = blk,
            .expr_body = expr,
            .span = merge_span(astart, previous().span),
        });
    }

    expect(lexer::TokenKind::RBrace, "'}' closing match expression");
    return arena.make<ast::Expr>(ast::Expr{
        .span = merge_span(start, previous().span),
        .kind = ast::MatchExpr{.label = label,
                               .scrutinee = scrutinee,
                               .arms = arena.alloc_span(arms)},
    });
}

const ast::Expr* Parser::parse_select_expr(ast::BumpArena& arena)
{
    const auto start = advance().span.start; // 'select'
    expect(lexer::TokenKind::LBrace, "'{' starting select arms");

    std::vector<ast::SelectArm> arms;
    while (!at_eof() && !check(lexer::TokenKind::RBrace)) {
        const auto astart = peek().span.start;
        if (check(lexer::TokenKind::Identifier) && peek().lexeme == "_" &&
            check(lexer::TokenKind::LBrace, 1)) {
            advance(); // '_'
            const ast::BlockStmt* body = parse_block(arena);
            arms.push_back(ast::SelectArm{
                .kind = ast::SelectArmKind::Default,
                .body = body,
                .span = merge_span(astart, body->span),
            });
        } else if (check(lexer::TokenKind::Identifier) &&
                   check(lexer::TokenKind::Comma, 1) &&
                   check(lexer::TokenKind::Identifier, 2) &&
                   check(lexer::TokenKind::LeftArrow, 3)) {
            const std::string_view rname = arena.intern(advance().lexeme);
            advance(); // ','
            const std::string_view okname = arena.intern(advance().lexeme);
            advance(); // '<-'
            const ast::Expr* ch = parse_expr(arena);
            const ast::BlockStmt* body = parse_block(arena);
            arms.push_back(ast::SelectArm{
                .kind = ast::SelectArmKind::Recv,
                .recv_name = rname,
                .ok_name = okname,
                .chan = ch,
                .body = body,
                .span = merge_span(astart, body->span),
            });
        } else {
            const ast::Expr* lhs = parse_expr(arena);
            expect(lexer::TokenKind::LeftArrow, "'<-' in select arm");
            const ast::Expr* rhs = parse_expr(arena);
            const ast::BlockStmt* body = parse_block(arena);
            std::string_view maybe_recv;
            if (const auto* id = std::get_if<ast::IdentExpr>(&lhs->kind))
                maybe_recv = id->name;
            arms.push_back(ast::SelectArm{
                .kind = ast::SelectArmKind::Send,
                .recv_name = maybe_recv,
                .chan = lhs,
                .send_val = rhs,
                .body = body,
                .span = merge_span(astart, body->span),
            });
        }
        match(lexer::TokenKind::Comma);
    }

    expect(lexer::TokenKind::RBrace, "'}' closing select expression");
    return arena.make<ast::Expr>(ast::Expr{
        .span = merge_span(start, previous().span),
        .kind = ast::SelectExpr{.arms = arena.alloc_span(arms)},
    });
}

const ast::Pattern* Parser::parse_pattern(ast::BumpArena& arena)
{
    const auto& tok = peek();
    if (tok.kind == lexer::TokenKind::Identifier && tok.lexeme == "_") {
        advance();
        return arena.make<ast::Pattern>(
            ast::Pattern{.span = tok.span, .kind = ast::WildcardPattern{}});
    }
    const bool is_negative = tok.kind == lexer::TokenKind::Minus &&
                             check(lexer::TokenKind::Integer, 1);
    if (is_negative || tok.kind == lexer::TokenKind::Integer) {
        const auto start = tok.span.start;
        if (is_negative)
            advance();
        const auto& number = advance();
        BigInt value = BigInt::parse(number.lexeme).value_or(BigInt{});
        return arena.make<ast::Pattern>(ast::Pattern{
            .span = merge_span(start, number.span),
            .kind = ast::IntPattern{
                .raw = arena.intern(
                    std::format("{}{}", is_negative ? "-" : "", number.lexeme)),
                .value = is_negative ? -value : std::move(value)},
        });
    }
    if (tok.kind == lexer::TokenKind::Char) {
        advance();
        return arena.make<ast::Pattern>(ast::Pattern{
            .span = tok.span,
            .kind = ast::CharPattern{.codepoint = decode_utf8_scalar(tok.lexeme),
                                     .utf8 = arena.intern(tok.lexeme)},
        });
    }
    if (tok.kind == lexer::TokenKind::String) {
        advance();
        return arena.make<ast::Pattern>(ast::Pattern{
            .span = tok.span,
            .kind = ast::StringPattern{.value = arena.intern(tok.lexeme)},
        });
    }
    if (tok.kind == lexer::TokenKind::KwTrue ||
        tok.kind == lexer::TokenKind::KwFalse) {
        const bool val = (tok.kind == lexer::TokenKind::KwTrue);
        advance();
        return arena.make<ast::Pattern>(ast::Pattern{
            .span = tok.span, .kind = ast::BoolPattern{.value = val}});
    }
    if (tok.kind == lexer::TokenKind::Identifier) {
        const auto start = tok.span.start;
        if (check(lexer::TokenKind::Colon, 1)) {
            const std::string_view binding = arena.intern(advance().lexeme);
            advance(); // ':'
            const ast::TypeNode* ty = parse_type(arena);
            return arena.make<ast::Pattern>(ast::Pattern{
                .span = merge_span(start, previous().span),
                .kind = ast::TypePattern{.binding = binding, .type = ty},
            });
        }
        std::vector<std::string_view> path;
        path.push_back(arena.intern(advance().lexeme));
        while (match(lexer::TokenKind::Dot)) {
            if (check(lexer::TokenKind::Identifier))
                path.push_back(arena.intern(advance().lexeme));
            else
                expect(lexer::TokenKind::Identifier, "enum variant name");
        }
        std::vector<const ast::Pattern*> subs;
        bool has_parens = false;
        if (match(lexer::TokenKind::LParen)) {
            has_parens = true;
            while (!at_eof() && !check(lexer::TokenKind::RParen)) {
                subs.push_back(parse_pattern(arena));
                if (!match(lexer::TokenKind::Comma))
                    break;
            }
            expect(lexer::TokenKind::RParen, "')' closing pattern arguments");
        }
        return arena.make<ast::Pattern>(ast::Pattern{
            .span = merge_span(start, previous().span),
            .kind = ast::PathPattern{.path = arena.alloc_span(path),
                                     .subpatterns = arena.alloc_span(subs),
                                     .has_parens = has_parens},
        });
    }

    diag_.report_error(
        "P0007",
        std::format("expected pattern, found '{}'", lexer::to_string(tok.kind)),
        tok.span);
    advance();
    return arena.make<ast::Pattern>(
        ast::Pattern{.span = tok.span, .kind = ast::WildcardPattern{}});
}

const ast::Expr* Parser::parse_expr(ast::BumpArena& arena, int min_bp)
{
    const ast::Expr* lhs = parse_prefix(arena);
    lhs = parse_postfix(arena, lhs);

    while (true) {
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

        const auto info = lookup_infix(peek().kind);
        if (!info.has_value() || info->left_bp < min_bp)
            break;

        advance();
        const ast::Expr* rhs = parse_expr(arena, info->right_bp);
        lhs = arena.make<ast::Expr>(ast::Expr{
            .span = merge_span(lhs->span.start, rhs->span),
            .kind = ast::BinaryExpr{.op = info->op, .lhs = lhs, .rhs = rhs},
        });
    }

    return lhs;
}

const ast::Expr* Parser::parse_prefix(ast::BumpArena& arena)
{
    const auto& tok = peek();
    const auto start = tok.span.start;

    // Prefix unary operators (binding power 22).
    std::optional<ast::UnaryOp> uop;
    switch (tok.kind) {
    case lexer::TokenKind::Minus: uop = ast::UnaryOp::Neg; break;
    case lexer::TokenKind::Plus: uop = ast::UnaryOp::Pos; break;
    case lexer::TokenKind::Tilde: uop = ast::UnaryOp::BitNot; break;
    case lexer::TokenKind::KwNot: uop = ast::UnaryOp::Not; break;
    case lexer::TokenKind::KwCor: uop = ast::UnaryOp::Cor; break;
    case lexer::TokenKind::KwWait: uop = ast::UnaryOp::Wait; break;
    case lexer::TokenKind::KwMove: uop = ast::UnaryOp::Move; break;
    case lexer::TokenKind::LeftArrow: uop = ast::UnaryOp::ChanRecv; break;
    default: break;
    }
    if (uop.has_value()) {
        advance();
        const ast::Expr* operand = parse_expr(arena, 22);
        return arena.make<ast::Expr>(ast::Expr{
            .span = merge_span(start, operand->span),
            .kind = ast::UnaryExpr{.op = *uop, .operand = operand},
        });
    }

    if (tok.kind == lexer::TokenKind::Integer) {
        advance();
        auto parsed = BigInt::parse(tok.lexeme);
        return arena.make<ast::Expr>(ast::Expr{
            .span = tok.span,
            .kind = ast::IntLitExpr{.raw = arena.intern(tok.lexeme),
                                    .value = parsed ? std::move(*parsed)
                                                    : BigInt{}},
        });
    }

    if (tok.kind == lexer::TokenKind::Float) {
        advance();
        return arena.make<ast::Expr>(ast::Expr{
            .span = tok.span,
            .kind = ast::FloatLitExpr{.raw = arena.intern(tok.lexeme),
                                      .value = parse_float_lexeme(tok.lexeme)},
        });
    }

    if (tok.kind == lexer::TokenKind::Char) {
        advance();
        return arena.make<ast::Expr>(ast::Expr{
            .span = tok.span,
            .kind = ast::CharLitExpr{
                .codepoint = decode_utf8_scalar(tok.lexeme),
                .utf8 = arena.intern(tok.lexeme)},
        });
    }

    if (tok.kind == lexer::TokenKind::String ||
        tok.kind == lexer::TokenKind::ByteString) {
        advance();
        return arena.make<ast::Expr>(ast::Expr{
            .span = tok.span,
            .kind = ast::StringLitExpr{
                .value = arena.intern(tok.lexeme),
                .is_bytes = tok.kind == lexer::TokenKind::ByteString},
        });
    }

    if (tok.kind == lexer::TokenKind::FStringStart)
        return parse_fstring(arena);

    if (tok.kind == lexer::TokenKind::KwTrue ||
        tok.kind == lexer::TokenKind::KwFalse) {
        const bool val = (tok.kind == lexer::TokenKind::KwTrue);
        advance();
        return arena.make<ast::Expr>(ast::Expr{
            .span = tok.span, .kind = ast::BoolLitExpr{.value = val}});
    }

    if (tok.kind == lexer::TokenKind::KwSelf ||
        tok.kind == lexer::TokenKind::KwSelfType) {
        const bool is_type = (tok.kind == lexer::TokenKind::KwSelfType);
        advance();
        return arena.make<ast::Expr>(ast::Expr{
            .span = tok.span, .kind = ast::SelfExpr{.is_type = is_type}});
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

    // Labeled expression (`:lbl if ...`, `:lbl match ...`, `:lbl region ...`, `:lbl { ... }`).
    if (tok.kind == lexer::TokenKind::Colon &&
        check(lexer::TokenKind::Identifier, 1)) {
        advance();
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
                .span = merge_span(start, blk->span),
                .kind = ast::BlockExpr{.label = label, .block = blk},
            });
        }
        diag_.report_error(
            "P0008", "expected 'if', 'match', 'region', or '{' after expression label",
            peek().span);
        return arena.make<ast::Expr>(
            ast::Expr{.span = tok.span, .kind = ast::ErrorExpr{}});
    }

    if (tok.kind == lexer::TokenKind::DotLBrace)
        return parse_struct_literal_tail(arena, nullptr, start);

    if (match(lexer::TokenKind::LBracket)) {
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
            .kind = ast::ArrayLitExpr{.elements = arena.alloc_span(elems),
                                      .repeat = repeat},
        });
    }

    if (match(lexer::TokenKind::LParen)) {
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

    if (tok.kind == lexer::TokenKind::Identifier) {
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
        return arena.make<ast::Expr>(ast::Expr{
            .span = merge_span(start, previous().span),
            .kind = ast::IdentExpr{.name = name, .generic_args = gargs},
        });
    }

    diag_.report_error(
        "P0009",
        std::format("expected expression, found '{}'",
                    lexer::to_string(tok.kind)),
        tok.span);
    if (!at_eof() && tok.kind != lexer::TokenKind::Semicolon &&
        tok.kind != lexer::TokenKind::RBrace &&
        tok.kind != lexer::TokenKind::RParen) {
        advance();
    }
    return arena.make<ast::Expr>(
        ast::Expr{.span = tok.span, .kind = ast::ErrorExpr{}});
}

const ast::Expr* Parser::parse_postfix(ast::BumpArena& arena,
                                       const ast::Expr* lhs)
{
    while (true) {
        if (match(lexer::TokenKind::LParen)) {
            std::vector<const ast::Expr*> args;
            while (!at_eof() && !check(lexer::TokenKind::RParen)) {
                args.push_back(parse_expr(arena));
                if (!match(lexer::TokenKind::Comma))
                    break;
            }
            expect(lexer::TokenKind::RParen, "')' closing call arguments");
            lhs = arena.make<ast::Expr>(ast::Expr{
                .span = merge_span(lhs->span.start, previous().span),
                .kind = ast::CallExpr{
                    .callee = lhs,
                    .options = {},
                    .args = arena.alloc_span(args),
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
                if (check(lexer::TokenKind::Identifier) ||
                    check(lexer::TokenKind::KwRegion)) {
                    const auto& otok = advance();
                    oname = otok.kind == lexer::TokenKind::KwRegion
                                ? arena.intern("region")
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
            std::vector<const ast::Expr*> args;
            while (!at_eof() && !check(lexer::TokenKind::RParen)) {
                args.push_back(parse_expr(arena));
                if (!match(lexer::TokenKind::Comma))
                    break;
            }
            expect(lexer::TokenKind::RParen, "')' closing call arguments");
            lhs = arena.make<ast::Expr>(ast::Expr{
                .span = merge_span(lhs->span.start, previous().span),
                .kind = ast::CallExpr{
                    .callee = lhs,
                    .options = arena.alloc_span(opts),
                    .args = arena.alloc_span(args),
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
                   is_slice ? "']' closing slice range"
                            : "']' closing index expression");
            if (is_slice) {
                lhs = arena.make<ast::Expr>(ast::Expr{
                    .span = merge_span(lhs->span.start, previous().span),
                    .kind = ast::SliceExpr{.target = lhs,
                                           .start = start_expr,
                                           .end = end_expr},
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
            if (check(lexer::TokenKind::Identifier) ||
                check(lexer::TokenKind::KwWait) ||
                check(lexer::TokenKind::Integer)) {
                const auto& ftok = advance();
                const std::string_view fname =
                    ftok.kind == lexer::TokenKind::KwWait
                        ? arena.intern("wait")
                        : arena.intern(ftok.lexeme);
                auto gargs = parse_generic_args(arena);
                lhs = arena.make<ast::Expr>(ast::Expr{
                    .span = merge_span(lhs->span.start, previous().span),
                    .kind = ast::FieldExpr{
                        .target = lhs, .field = fname, .generic_args = gargs},
                });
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
                std::reverse(path.begin(), path.end());
                const auto* ty = arena.make<ast::TypeNode>(ast::TypeNode{
                    .span = lhs->span,
                    .kind = ast::NamedType{.path = arena.alloc_span(path),
                                           .generic_args = gargs},
                });
                lhs = parse_struct_literal_tail(arena, ty, lhs->span.start);
                continue;
            }
        }

        if (match(lexer::TokenKind::Question)) {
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
        // Recover cleanly from lexer Invalid tokens inside malformed f-strings.
        advance();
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
            diag_.report_error("P0012",
                               std::format("invalid precision in format spec ':{}'",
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
            diag_.report_error(
                "P0012",
                std::format("unknown format type '{}' in ':{}'", t, raw),
                spec_tok.span,
                "supported format types: d, x, X, b, o, z, f, e, E, s, r");
            return out;
        }
    }

    if (i != raw.size()) {
        diag_.report_error(
            "P0012",
            std::format("unexpected trailing characters in format spec ':{}'",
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
    auto params = parse_param_list(arena);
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
            break;
        }
        expect(lexer::TokenKind::Colon, "':' after field name in struct literal");
        const ast::Expr* val = parse_expr(arena);
        fields.push_back(ast::FieldInit{
            .name = fname,
            .value = val,
            .span = merge_span(fstart, previous().span),
        });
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
