/// @file
/// @brief Forward declarations of AST node types.

#ifndef SLANG_AST_FWD_HPP
#define SLANG_AST_FWD_HPP

namespace slang::ast {

struct TypeNode;
struct Expr;
struct Stmt;
struct BlockStmt;
struct VarDeclStmt;
struct AssignStmt;
struct ChannelSendStmt;
struct ForCondition;
struct ForRange;
struct ForThreeClause;
struct ForStmt;
struct ReturnStmt;
struct BreakStmt;
struct ContinueStmt;
struct YieldStmt;
struct ExprStmt;
struct Pattern;
struct Param;
struct GenericParam;
struct Attribute; // NOLINT(bugprone-forward-declaration-namespace): LLVM has one too
struct FunDecl;
struct StructDecl;
struct EnumDecl;
struct InterfaceDecl;
struct TypeAliasDecl;
struct ConstDecl;
struct FitsDecl;
struct Item;
struct Program;

} // namespace slang::ast

#endif // SLANG_AST_FWD_HPP
