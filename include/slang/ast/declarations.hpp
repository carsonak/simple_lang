/// @file
/// @brief AST top-level declaration and program node definitions.

#ifndef SLANG_AST_DECLARATIONS_HPP
#define SLANG_AST_DECLARATIONS_HPP

#include <cstdint>
#include <span>
#include <string_view>
#include <variant>

#include "slang/ast/fwd.hpp"
#include "slang/source/source_buffer.hpp"

namespace slang::ast {

/// @brief Generic type parameter with optional structural interface bounds (`T: Numeric + Drop`).
struct GenericParam {
    std::string_view name;            ///< Type parameter identifier.
    std::span<const TypeNode*> bounds; ///< Interface bound list.
    source::SourceSpan span;          ///< Source span.
};

/// @brief Module import declaration (`import std.io as io;`).
struct ImportDecl {
    std::span<std::string_view> path; ///< Dot-separated module path segments.
    std::string_view alias;           ///< Optional `as alias` identifier.
    source::SourceSpan span;          ///< Source span.
};

/// @brief Compiler directive attribute (`@[inline]`, `@[intrinsic("name")]`, `@[repr(C)]`).
struct Attribute {
    std::string_view name;   ///< Attribute identifier (`inline`, `noinline`, `intrinsic`, `unsafe`, `no_profile`, `repr`).
    std::string_view arg;    ///< Optional argument string or identifier (`"name"`, `"C"`).
    source::SourceSpan span; ///< Source span covering `@[...]`.
};

/// @brief Function or struct method declaration.
struct FunDecl {
    bool is_pub = false;              ///< `true` when marked `pub`.
    bool is_extern = false;           ///< `true` when declared `extern "ABI" fun ...;`.
    std::string_view extern_abi;      ///< ABI string for `extern` declarations (e.g. `"C"`).
    std::span<Attribute> attrs;       ///< Attached `@[...]` compiler directives.
    std::string_view doc_comment;     ///< Attached leading doc comment, if any.
    /// Type of a method written outside its body (`fun Owner.name`), or empty.
    std::string_view owner;
    std::span<GenericParam> owner_generics; ///< Names and bounds for the owner's parameters.
    std::string_view name;            ///< Function identifier.
    source::SourceSpan name_span{};   ///< Where the name is written.
    std::span<GenericParam> generics; ///< Optional `![...]` generic parameters.
    std::span<Param> params;          ///< Formal parameter list.
    const TypeNode* ret_type = nullptr; ///< Optional return type (`nullptr` = `void`).
    const BlockStmt* body = nullptr;  ///< Function body (`nullptr` for interface/extern signatures).
    source::SourceSpan span;          ///< Source span.
};

/// @brief Field member inside a StructDecl.
struct StructField {
    bool is_pub = false;            ///< `true` when marked `pub`.
    std::string_view doc_comment;   ///< Attached doc comment, if any.
    std::string_view name;          ///< Field identifier.
    const TypeNode* type = nullptr; ///< Field type.
    source::SourceSpan span;        ///< Source span.
};

/// @brief Product-type `struct` (or `packed struct`) declaration.
struct StructDecl {
    bool is_pub = false;              ///< `true` when marked `pub`.
    bool is_packed = false;           ///< `true` when declared `packed struct`.
    std::span<Attribute> attrs;       ///< Attached `@[...]` compiler directives.
    std::string_view doc_comment;     ///< Attached doc comment, if any.
    std::string_view name;            ///< Struct identifier.
    source::SourceSpan name_span{};   ///< Where the name is written.
    std::span<GenericParam> generics; ///< Optional `![...]` generic parameters.
    std::span<StructField> fields;    ///< Ordered data fields.
    std::span<const FunDecl*> methods; ///< Explicit-`self` struct methods.
    source::SourceSpan span;          ///< Source span.
};

/// @brief Single variant inside an EnumDecl (`Some(T)` or `None`).
struct EnumVariant {
    std::string_view doc_comment;      ///< Attached doc comment, if any.
    std::string_view name;             ///< Variant identifier.
    std::span<const TypeNode*> fields; ///< Optional positional payload types.
    source::SourceSpan span;           ///< Source span.
};

/// @brief Algebraic sum-type `enum` declaration.
struct EnumDecl {
    bool is_pub = false;              ///< `true` when marked `pub`.
    std::span<Attribute> attrs;       ///< Marks such as `@[derive(Ord)]`.
    std::string_view doc_comment;     ///< Attached doc comment, if any.
    std::string_view name;            ///< Enum identifier.
    source::SourceSpan name_span{};   ///< Where the name is written.
    std::span<GenericParam> generics; ///< Optional `![...]` generic parameters.
    std::span<EnumVariant> variants;  ///< Ordered enum variants.
    std::span<const FunDecl*> methods; ///< Explicit-`self` enum methods.
    source::SourceSpan span;          ///< Source span.
};

/// @brief Structural `interface` declaration containing method signatures.
struct InterfaceDecl {
    bool is_pub = false;              ///< `true` when marked `pub`.
    std::string_view doc_comment;     ///< Attached doc comment, if any.
    std::string_view name;            ///< Interface identifier.
    source::SourceSpan name_span{};   ///< Where the name is written.
    std::span<GenericParam> generics; ///< Optional `![...]` generic parameters.
    std::span<const FunDecl*> methods; ///< Required method signatures (`body == nullptr`).
    std::span<Attribute> attrs = {};  ///< Marks, as `@[coroutines(any)]`.
    source::SourceSpan span;          ///< Source span.
};

/// @brief Type alias declaration (`type MyMap![V] = Map![str, V];`).
struct TypeAliasDecl {
    bool is_pub = false;              ///< `true` when marked `pub`.
    std::string_view doc_comment;     ///< Attached doc comment, if any.
    std::string_view name;            ///< Alias identifier.
    source::SourceSpan name_span{};   ///< Where the name is written.
    std::span<GenericParam> generics; ///< Optional `![...]` generic parameters.
    const TypeNode* target = nullptr; ///< Aliased target type.
    source::SourceSpan span;          ///< Source span.
};

/// @brief Module-level compile-time constant declaration (`const MAX: usize = 4096;`).
struct ConstDecl {
    bool is_pub = false;            ///< `true` when marked `pub`.
    std::string_view doc_comment;   ///< Attached doc comment, if any.
    std::string_view name;          ///< Constant identifier.
    source::SourceSpan name_span{};   ///< Where the name is written.
    const TypeNode* type = nullptr; ///< Optional explicit type annotation.
    const Expr* init = nullptr;     ///< Compile-time constant initializer expression.
    source::SourceSpan span;        ///< Source span.
};

/// @brief Variant wrapper for top-level module declarations.
struct Item {
    /// @brief Variant type enumerating all top-level declaration kinds.
    using Kind = std::variant<FunDecl, StructDecl, EnumDecl, InterfaceDecl,
                              TypeAliasDecl, ConstDecl>;

    source::SourceSpan span; ///< Source span covering this item.
    Kind kind;               ///< Concrete top-level item variant.
};

/// @brief A block that makes a type fit an interface:
///        `fits fmt.Display for Pair![A: fmt.Display] { fun fmt(...) {...} }`.
///        Its methods are also items of the program, as methods written
///        outside their type's body.
struct FitsDecl {
    const TypeNode* iface = nullptr;              ///< The interface.
    std::string_view owner;                       ///< The type, as written.
    std::span<GenericParam> owner_generics = {};  ///< Its parameters and bounds.
    std::span<const FunDecl*> methods = {};       ///< The methods of the block.
    source::SourceSpan span;                      ///< `fits ... for ...`.
};

/// @brief Root AST node representing a single parsed `.sl` source file.
struct Program {
    std::span<ImportDecl> imports;   ///< Top-of-file module imports.
    std::span<const Item*> items;    ///< Top-level declarations.
    std::span<const FitsDecl> fits = {}; ///< `fits` blocks.
    /// Every identifier written outside the imports, sorted, each once.
    std::span<std::string_view> names;
    std::span<std::uint32_t> name_counts; ///< How often each of `names` is written.
    source::SourceSpan span;         ///< Full file span.
    bool is_test_file = false;       ///< `true` for a file named `*_test.sl`.
};

} // namespace slang::ast

#endif // SLANG_AST_DECLARATIONS_HPP
