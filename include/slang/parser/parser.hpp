/// @file
/// @brief Recursive-descent and Pratt expression parser constructing arena ASTs.

#ifndef SLANG_PARSER_PARSER_HPP
#define SLANG_PARSER_PARSER_HPP

#include "slang/ast/arena.hpp"
#include "slang/ast/declarations.hpp"
#include "slang/ast/expressions.hpp"
#include "slang/ast/operators.hpp"
#include "slang/ast/statements.hpp"
#include "slang/diag/diagnostic.hpp"
#include "slang/lexer/token.hpp"
#include "slang/source/source_buffer.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

namespace slang::support {
class Logger;
} // namespace slang::support

/// @brief Syntactic analysis converting token streams into span-preserving ASTs.
namespace slang::parser {

/// @brief Owning result returned by Parser::parse_program(), pairing the root AST with its arena.
struct ParseResult {
  ast::BumpArena arena; ///< Monotonic arena owning all AST nodes, spans, and interned strings.
  ast::Program program; ///< Root program node pointing into `arena`.
};

/// @brief Hand-written LL(2) recursive-descent + 10-level Pratt expression parser with panic-mode
///        error recovery and caret diagnostics.
class Parser {
public:
  /// @brief Constructs a parser scanning @p buffer via slang::lexer::Lexer.
  /// @param buffer Immutable source buffer (must outlive diagnostics rendering).
  /// @param diag Diagnostic engine receiving lexical and syntax errors.
  /// @param logger Optional logger for parser phase timings and trace events.
  Parser(const source::SourceBuffer& buffer, diag::DiagnosticEngine& diag,
         support::Logger* logger = nullptr);

  /// @brief Parses a complete `.sl` source file into an arena-backed AST Program.
  /// @return ParseResult owning both the AST arena and the root Program.
  [[nodiscard]] ParseResult parse_program();

  /// @brief Parses a single standalone expression (used by tests and REPL evaluation).
  /// @param arena Target arena receiving the allocated expression tree.
  /// @return Pointer to the parsed Expr (or ErrorExpr on failure).
  [[nodiscard]] const ast::Expr* parse_single_expr(ast::BumpArena& arena);

private:
  const lexer::Token& peek(std::size_t offset = 0) const noexcept;
  const lexer::Token& previous() const noexcept;
  bool at_eof() const noexcept;
  bool check(lexer::TokenKind kind, std::size_t offset = 0) const noexcept;
  const lexer::Token& advance() noexcept;
  bool match(lexer::TokenKind kind) noexcept;
  bool expect(lexer::TokenKind kind, std::string_view expected_desc);

  /// @brief Finds where the bracket that @p closing would close was opened.
  /// @param closing `)`, `]` or `}`.
  /// @return A hint naming its line when that is not the current one, else empty.
  [[nodiscard]] std::string opened_at(lexer::TokenKind closing) const;
  /// @brief Names the keyword that @p word was probably meant to be.
  /// @param word A token where a keyword could stand.
  /// @return `did you mean 'return'?`, or empty when @p word is no name or no keyword is near it.
  [[nodiscard]] static std::string keyword_hint(const lexer::Token& word);
  /// @brief Tells whether the token before the current one began a statement.
  /// @return `true` when only `;`, `{`, `}` or nothing stands before it.
  [[nodiscard]] bool previous_starts_statement() const noexcept;
  /// @brief Tells whether `(start..end).by(` follows.
  /// @return `true` when a `(` opens a range that is followed by `.by(`.
  [[nodiscard]] bool stepped_range_ahead() const noexcept;

  /// @brief One level of a program that is being read: a block, an expression, a type or a pattern.
  ///
  /// Every pass over the tree calls itself once for each level, so a program that is nested without
  /// end would overflow the compiler's stack.
  class Nesting {
  public:
    /// @brief Goes one level down.
    /// @param parser Reads the level, and outlives this.
    explicit Nesting(Parser& parser);
    ~Nesting();
    Nesting(const Nesting&) = delete;
    Nesting& operator=(const Nesting&) = delete;
    Nesting(Nesting&&) = delete;
    Nesting& operator=(Nesting&&) = delete;

  private:
    Parser& parser_;
    std::size_t beside_; ///< Height of the highest neighbor read before.
  };

  /// @brief Puts what was read on this level below a new node, as `+ c` does with `a + b`.
  void grow_tree();
  /// @brief Reports the program and reads no further when its tree gets too high.
  void check_nesting();

  std::string_view take_doc_comments(ast::BumpArena& arena);
  void skip_trivia() noexcept;

  /// @brief Where parsing can go on after an error.
  enum class Boundary : std::uint8_t {
    Item,      ///< A declaration at the top of the file.
    Body,      ///< The body of a function whose signature is wrong.
    Member,    ///< A field, method, or signature.
    Statement, ///< A statement in a block.
    Element,   ///< An arm, a variant, or a field of a literal.
  };
  /// @brief Reports an error of syntax, unless it follows from an earlier one.
  ///
  /// After an error nothing is reported until recover(), so that one mistake gives one error. A
  /// token that the lexer rejected has been reported.
  /// @param code Diagnostic code.
  /// @param message What is wrong.
  /// @param span Where.
  /// @param hint Optional suggestion.
  void fail(diag::Code code, std::string message, source::SourceSpan span, std::string hint = {});
  /// @brief After an error, skips to a place where parsing can go on.
  /// @param boundary What to look for.
  /// @return `false` when there is none before the end of what encloses it.
  bool recover(Boundary boundary) noexcept;
  /// @brief Tells whether the next token is the first on its line.
  /// @return `true` at the start of a line.
  bool starts_line() const noexcept;

  ast::ImportDecl parse_import(ast::BumpArena& arena);
  const ast::Item* parse_top_item(ast::BumpArena& arena);
  /// @brief Parses `fits I for T![...] { methods }`.
  /// @param arena Owns what is parsed.
  /// @param items Receives each method, as a method written outside its type.
  /// @return The block.
  ast::FitsDecl parse_fits(ast::BumpArena& arena, std::vector<const ast::Item*>& items);
  /// @brief Where a function stands, which decides what it may look like.
  enum class FunPlace : std::uint8_t {
    Type,     ///< In a struct, enum, or interface: may take `self`.
    TopLevel, ///< May be `fun Type.method(...)`, which may take `self`.
    Extern,   ///< Declares a C function.
  };

  /// @brief Reads the symbol after `op`.
  /// @return Name of the method, such as `op ==`, which no program can spell.
  std::string_view parse_operator();

  /// @brief Parses a function from `fun` on.
  /// @param require_body `false` for a signature that ends in `;`.
  ast::FunDecl parse_fun_decl(ast::BumpArena& arena, bool is_pub, std::string_view doc,
                              bool require_body, FunPlace place = FunPlace::Type);
  ast::StructDecl parse_struct_decl(ast::BumpArena& arena, bool is_pub, bool is_packed,
                                    std::string_view doc);
  ast::EnumDecl parse_enum_decl(ast::BumpArena& arena, bool is_pub, std::string_view doc);
  ast::InterfaceDecl parse_interface_decl(ast::BumpArena& arena, bool is_pub, std::string_view doc);
  ast::TypeAliasDecl parse_type_alias(ast::BumpArena& arena, bool is_pub, std::string_view doc);
  ast::ConstDecl parse_const_decl(ast::BumpArena& arena, bool is_pub, std::string_view doc);

  std::span<ast::Attribute> parse_attributes(ast::BumpArena& arena);
  std::span<ast::GenericParam> parse_generic_params(ast::BumpArena& arena);
  std::span<const ast::TypeNode*> parse_generic_args(ast::BumpArena& arena);

  /// @brief What stands between the parentheses of a function.
  struct ParamList {
    std::vector<ast::Param> params; ///< The parameters.
    bool is_variadic = false;       ///< Whether `...` follows them.
  };

  /// @brief Parses what stands between the parentheses of a function.
  /// @param is_method Whether the first parameter may be `self`.
  /// @param is_called_by_name Whether calls see the declaration, so that parameters may have
  ///        defaults.
  /// @param is_extern Whether a C function is declared, whose parameters may end in `...`.
  ParamList parse_param_list(ast::BumpArena& arena, bool is_method, bool is_called_by_name,
                             bool is_extern = false);
  /// @brief Reads a `...` that stands alone at the end of the parameters.
  /// @param dots The `...`, which was read.
  /// @param list The parameters before it. Notes that a C function takes more arguments.
  /// @param is_extern Whether a C function is declared.
  /// @return `false` when a name follows, so that the `...` belongs to a parameter.
  bool parse_lone_dots(source::SourceSpan dots, ParamList& list, bool is_extern);
  /// @brief Reports a `...` with a parameter.
  /// @param dots The `...`.
  /// @param is_extern Whether a C function is declared.
  void reject_named_dots(source::SourceSpan dots, bool is_extern);
  const ast::TypeNode* parse_type(ast::BumpArena& arena);

  const ast::BlockStmt* parse_block(ast::BumpArena& arena, std::string_view label = {});
  const ast::Stmt* parse_stmt(ast::BumpArena& arena);
  const ast::Stmt* parse_var_decl(ast::BumpArena& arena, bool require_semicolon = true);
  /// @brief Parses `fun name(...) { ... }` inside a function: a constant that holds a closure.
  const ast::Stmt* parse_local_function(ast::BumpArena& arena);
  /// @brief Parses `:label` and the loop, block, `if`, `match` or `region` that has it.
  const ast::Stmt* parse_labeled_stmt(ast::BumpArena& arena);
  /// @brief Parses a `:label` if one stands here.
  /// @return Its name, or nothing.
  std::string_view parse_label(ast::BumpArena& arena);
  const ast::Stmt* parse_return(ast::BumpArena& arena);
  /// @brief Parses `break`, `continue` or `yield`.
  const ast::Stmt* parse_jump(ast::BumpArena& arena);
  /// @brief Parses a statement that begins with an expression: a call, an assignment, or a send.
  const ast::Stmt* parse_expr_stmt(ast::BumpArena& arena);

  const ast::Stmt* parse_for_stmt(ast::BumpArena& arena, std::string_view label = {});
  /// @brief Parses what stands between `for` and the body.
  ast::ForStmt::Clause parse_loop_clause(ast::BumpArena& arena);
  /// @brief Parses `item <- items`, `i, item <- items`, or `i <- 0..n` with or without a step.
  ast::ForRange parse_loop_over(ast::BumpArena& arena);
  /// @brief Parses the rest of `for init; condition; step`.
  /// @param init What runs before the loop, which was read with its `;`.
  ast::ForThreeClause parse_loop_condition_and_step(ast::BumpArena& arena, const ast::Stmt* init);
  /// @brief Parses an expression or an assignment without a `;`.
  const ast::Stmt* parse_loop_step(ast::BumpArena& arena);

  const ast::Expr* parse_region_expr(ast::BumpArena& arena, std::string_view label = {});
  const ast::Expr* parse_if_expr(ast::BumpArena& arena, std::string_view label = {});
  const ast::Expr* parse_match_expr(ast::BumpArena& arena, std::string_view label = {});
  const ast::Expr* parse_select_expr(ast::BumpArena& arena);
  /// The rest of `const v, ok <- ch { ... }`, which begins at @p start.
  ast::SelectArm parse_receive_arm(ast::BumpArena& arena, source::SourceLocation start);
  const ast::Pattern* parse_pattern(ast::BumpArena& arena);

  const ast::Expr* parse_expr(ast::BumpArena& arena, int min_bp = 1);
  /// @brief Parses an operand with the operators in front of it.
  const ast::Expr* parse_prefix(ast::BumpArena& arena);
  /// @brief Parses a number, a character, a text, a format string, or a truth value.
  /// @return Null when the next token begins none of them; nothing is read then.
  const ast::Expr* parse_literal(ast::BumpArena& arena);
  /// @brief Parses `[a, b]` or `[value; count]`.
  const ast::Expr* parse_array_literal(ast::BumpArena& arena);
  /// @brief Parses `(a)`, which is just `a`, or a tuple such as `(a, b)` and `(a,)`.
  const ast::Expr* parse_parenthesized(ast::BumpArena& arena);
  /// @brief Parses `:label` and the `if`, `match`, `region` or block that has it.
  const ast::Expr* parse_labeled_expr(ast::BumpArena& arena);
  /// @brief Parses a name with its type arguments, or the struct literal that it begins.
  const ast::Expr* parse_name(ast::BumpArena& arena);
  /// @brief Parses the arguments of a call and the `)` after them.
  std::span<const ast::Expr*> parse_call_args(ast::BumpArena& arena);
  /// @brief Parses what follows a value: calls, indexes, fields, and `?`.
  /// @param takes_try `false` leaves a `?` to the caller.
  const ast::Expr* parse_postfix(ast::BumpArena& arena, const ast::Expr* lhs,
                                 bool takes_try = true);
  const ast::Expr* parse_fstring(ast::BumpArena& arena);
  const ast::Expr* parse_closure(ast::BumpArena& arena, source::SourceLocation start);
  const ast::Expr* parse_struct_literal_tail(ast::BumpArena& arena, const ast::TypeNode* type,
                                             source::SourceLocation start);
  std::optional<ast::FormatSpec> parse_format_spec(ast::BumpArena& arena,
                                                   const lexer::Token& spec_tok);

  std::vector<lexer::Token> tokens_;
  std::size_t pos_ = 0;
  std::size_t depth_ = 0;                        ///< Levels around the current token.
  std::size_t height_ = 0;                       ///< Levels below the current one.
  bool failed_ = false;                          ///< An error was found since the last recover().
  std::size_t failed_at_ = 0;                    ///< Token with that error.
  std::optional<std::size_t> recovered_at_ = {}; ///< Where the last recover() ended.
  diag::DiagnosticEngine& diag_;
  support::Logger* logger_;
  /// Receives the names in the default that is being read; null elsewhere.
  std::vector<std::string_view>* default_names_ = nullptr;
  /// Where struct literals name the fields they set: writing a field is no use of it.
  std::vector<std::size_t> field_inits_;
  bool is_test_file_ = false; ///< The file is named `*_test.sl`.
};

} // namespace slang::parser

#endif // SLANG_PARSER_PARSER_HPP
