/// @file
/// @brief Top-level AST declaration tables collected during Pass 1.

#ifndef SLANG_LIB_SEMA_STATE_DECLS_HPP
#define SLANG_LIB_SEMA_STATE_DECLS_HPP

#include "slang/ast/arena.hpp"
#include "slang/ast/fwd.hpp"

#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace slang::sema {

/// @brief Declarations as written in source, import aliases, and derived AST arena.
struct DeclState {
  /// Names declared at the top level, to find one declared twice.
  std::set<std::string> top_symbols_;
  std::set<std::uint32_t> test_files_; ///< Files named `*_test.sl`.
  /// Structs as written, by qualified name; generic ones have no type until used.
  std::map<std::string, const ast::StructDecl*> struct_decls_;
  /// Enums as written, by qualified name.
  std::map<std::string, const ast::EnumDecl*> enum_decls_;
  std::set<std::string> declared_contents_; ///< Those whose fields and methods are known.
  bool contents_are_declared_ = false;      ///< All of them are.
  /// Interfaces as written, by qualified name.
  std::map<std::string, const ast::InterfaceDecl*> interface_decls_;
  /// `type` aliases as written, by qualified name; resolved at each use.
  std::map<std::string, const ast::TypeAliasDecl*> alias_decls_;
  /// Constants of the top level as written, by qualified name.
  std::map<std::string, const ast::ConstDecl*> const_decls_;
  /// Methods written outside the body of their type, by that type's name.
  std::map<std::string, std::vector<const ast::FunDecl*>> outside_methods_;
  ast::BumpArena derived_code_; ///< Syntax built by the analyzer itself.
  /// Functions whose defaults check_defaults() has seen.
  std::set<const ast::FunDecl*> checked_defaults_;
  /// Name of the module of the declaration being looked at; empty for none.
  std::string cur_module_prefix_;
  /// Module that each imported name stands for, by file (`SourceLocation::file`).
  std::map<std::uint32_t, std::map<std::string, std::string>> import_aliases_;
};

} // namespace slang::sema

#endif // SLANG_LIB_SEMA_STATE_DECLS_HPP
