/// @file
/// @brief What the analyzer remembers about scopes, locals, and signatures.

#ifndef SLANG_LIB_SEMA_ANALYZER_TYPES_HPP
#define SLANG_LIB_SEMA_ANALYZER_TYPES_HPP

#include "slang/ast/ast.hpp"
#include "slang/hir/hir.hpp"

#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace slang::sema {

using namespace slang::hir;

/// @brief What a type argument must support.
struct Bound {
    enum Kind : std::uint8_t { Numeric, Ord, Eq, Hash, Interface };
    Kind kind = Interface;
    TypeId iface = kInvalidTypeId;  ///< For `Interface`.
    std::vector<TypeId> args = {};  ///< Type arguments of the interface.
};

struct ScopeLocal {
    LocalId id = 0;
    std::string name;
    TypeId type = kInvalidTypeId;
    bool is_const = false;
    bool moved = false;
    std::optional<std::size_t> origin_region_depth;
    std::optional<LocalId> origin_region_local;
    std::optional<ConstValue> const_val;
};

/// @brief Type that the `yield` statements of one construct agree on.
struct YieldInfo {
    /// Required type, or the type found so far; invalid while unknown.
    TypeId type = kInvalidTypeId;
    /// Literals that chose `type` by their default. They adapt to the first
    /// yielded value that has a type of its own.
    std::vector<HirExpr*> literals = {};
};

struct ScopeFrame {
    std::string label = {};
    bool is_loop = false;
    bool is_region = false;
    std::optional<LocalId> region_local = std::nullopt;
    YieldInfo* yields = nullptr; ///< Null when `yield` cannot target the scope.
    std::vector<LocalId> declared_locals = {};
};

struct FnSig {
    std::string name = {};
    const ast::FunDecl* ast = nullptr;
    std::string owner_struct = {};
    std::string module_prefix = {};
    bool is_generic = false;
    std::vector<TypeId> param_types = {};
    TypeId ret_type = kInvalidTypeId;
    bool allocates = false;
    bool is_suspending = false;
};

struct PendingMonoFun {
    std::string canonical_name;
    const ast::FunDecl* ast = nullptr;
    std::string owner_struct;
    std::map<std::string, TypeId> type_env;
};

/// @brief Source-level pieces of a call shared by every call syntax.
struct CallSite {
    std::span<const ast::Expr*> args = {};             ///< Argument expressions.
    std::span<const ast::TypeNode*> generic_args = {}; ///< Explicit `![...]` arguments.
    std::span<ast::CallOption> options = {};           ///< `@(...)` call options.
    source::SourceSpan span = {};                      ///< Call span.
    bool is_coro_spawn = false;                        ///< `true` for `cor f(...)`.
    /// Arguments already lowered during inference (`nullptr` = not yet).
    std::vector<std::unique_ptr<HirExpr>> lowered = {};
};

/// @brief Generic declaration and arguments an instantiated type came from.
struct GenericOrigin {
    std::string base;
    std::vector<TypeId> args;
};

} // namespace slang::sema

#endif // SLANG_LIB_SEMA_ANALYZER_TYPES_HPP
