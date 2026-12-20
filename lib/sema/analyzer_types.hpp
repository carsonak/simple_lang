/// @file
/// @brief What the analyzer remembers about scopes, locals, and signatures.

#ifndef SLANG_LIB_SEMA_ANALYZER_TYPES_HPP
#define SLANG_LIB_SEMA_ANALYZER_TYPES_HPP

#include "slang/ast/declarations.hpp"
#include "slang/ast/expressions.hpp"
#include "slang/hir/expressions.hpp"
#include "slang/hir/items.hpp"

#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace slang::sema {

using namespace slang::hir;

/// @brief What a type argument must support.
struct Bound {
    /// @brief Built-in bounds, and the one that names an interface.
    enum Kind : std::uint8_t {
        Numeric,
        Ord,
        Eq,
        Hash,
        Copy,
        Word,
        Length, ///< `N: usize`, an array length instead of a type.
        Interface
    };
    Kind kind = Interface;          ///< What is required.
    TypeId iface = kInvalidTypeId;  ///< For `Interface`.
    std::vector<TypeId> args = {};  ///< Type arguments of the interface.
};

/// @brief Looks names up in another module until the end of a scope.
class ScopedModulePrefix {
public:
    /// @brief Switches to @p prefix.
    /// @param current Name of the module in use; put back at the end.
    /// @param prefix Name of the module to use.
    ScopedModulePrefix(std::string& current, std::string prefix)
        : current_(current), saved_(std::exchange(current, std::move(prefix)))
    {
    }
    ~ScopedModulePrefix() { current_ = std::move(saved_); }
    ScopedModulePrefix(const ScopedModulePrefix&) = delete;
    ScopedModulePrefix& operator=(const ScopedModulePrefix&) = delete;

private:
    std::string& current_;
    std::string saved_;
};

/// @brief Tells whether only `@[unsafe]` functions may call a function.
/// @param decl Its declaration, or null.
/// @return True for an `extern "C"` function and one marked `@[unsafe(call)]`.
[[nodiscard]] inline bool is_unsafe_to_call(const ast::FunDecl* decl)
{
    if (decl == nullptr)
        return false;
    if (decl->is_extern)
        return true;
    for (const ast::Attribute& mark : decl->attrs)
        if (mark.name == "unsafe" && mark.arg == "call")
            return true;
    return false;
}

/// @brief What the analyzer knows about one variable of the current function.
struct ScopeLocal {
    LocalId id = 0;               ///< Index in `HirFunction::locals`.
    std::string name;             ///< Name in the source.
    TypeId type = kInvalidTypeId; ///< Type of the variable.
    bool is_const = false;        ///< Declared `const`.
    bool moved = false;           ///< The value was moved out.
    bool used = false;            ///< Its name was found after it was declared.
    /// Nesting depth of the region the variable points into, when known.
    std::optional<std::size_t> origin_region_depth;
    /// Variable that names that region, when it has a name.
    std::optional<LocalId> origin_region_local;
    /// Value of a `const` whose initializer could be evaluated.
    std::optional<ConstValue> const_val;
    /// The program sees what the pointer in this variable leads to: in the
    /// function of a default, a parameter of the function it belongs to.
    bool is_lent = false;
    /// For a parameter that a default must not use, why; otherwise empty.
    std::string unusable = {};
};

/// @brief Type that the `yield` statements of one construct agree on.
struct YieldInfo {
    /// Required type, or the type found so far; invalid while unknown.
    TypeId type = kInvalidTypeId;
    /// Literals that chose `type` by their default. They adapt to the first
    /// yielded value that has a type of its own.
    std::vector<HirExpr*> literals = {};
};

/// @brief One open lexical scope.
struct ScopeFrame {
    std::string label = {};  ///< Label, or empty.
    bool is_loop = false;    ///< `break` and `continue` may target it.
    bool is_region = false;  ///< Body of a `region` block.
    /// Variable that names the region, when it has a name.
    std::optional<LocalId> region_local = std::nullopt;
    YieldInfo* yields = nullptr; ///< Null when `yield` cannot target the scope.
    std::vector<LocalId> declared_locals = {}; ///< In order of declaration.
};

/// @brief Signature of a function or method, known before any body is lowered.
struct FnSig {
    std::string name = {};              ///< Canonical name (`module.Type.f`).
    const ast::FunDecl* ast = nullptr;  ///< Declaration.
    std::string owner_struct = {};      ///< Canonical type of a method, or empty.
    std::string module_prefix = {};     ///< Module the declaration is in.
    bool is_generic = false;            ///< Has type parameters of its own.
    std::vector<TypeId> param_types = {}; ///< Parameter types, in order.
    TypeId ret_type = kInvalidTypeId;   ///< Return type.
    bool allocates = false;             ///< Takes the implicit `Region*`.
    bool is_suspending = false;         ///< May suspend its coroutine.
    /// For the function of a default: which parameters are pointers to the
    /// argument that the program sees.
    std::vector<bool> lent_params = {};
    /// For the function of a default: the parameter it belongs to, and those
    /// after that one.
    std::span<const ast::Param> later_params = {};
};

/// @brief Instance of a generic function whose body is still to be lowered.
struct PendingMonoFun {
    std::string canonical_name;        ///< Name of the instance.
    const ast::FunDecl* ast = nullptr; ///< Generic declaration.
    std::string owner_struct;          ///< Canonical type of a method, or empty.
    std::map<std::string, TypeId> type_env; ///< Type parameters to arguments.
    /// Where the program asked for it, through any number of other instances.
    std::optional<source::SourceSpan> requested_at = std::nullopt;
};

/// @brief Source-level pieces of a call shared by every call syntax.
struct CallSite {
    /// Arguments as written; after bind_arguments() one for each parameter but
    /// `self`, null where the default is used.
    std::span<const ast::Expr*> args = {};
    /// Indexes into the bound `args`, in the order written.
    std::vector<std::uint32_t> order = {};
    bool is_bound = false; ///< bind_arguments() was here.
    std::span<const ast::TypeNode*> generic_args = {}; ///< Explicit `![...]` arguments.
    std::span<ast::CallOption> options = {};           ///< `@(...)` call options.
    source::SourceSpan span = {};                      ///< Call span.
    bool is_coro_spawn = false;                        ///< `true` for `cor f(...)`.
    /// The compiler chose the method, so it may be a private one.
    bool is_chosen = false;
    /// Arguments already lowered during inference (`nullptr` = not yet).
    std::vector<std::unique_ptr<HirExpr>> lowered = {};
};

/// @brief What the name of an interface may stand for where a type is written.
enum class InterfaceUse : std::uint8_t {
    None,  ///< Nothing: no value has an interface as its type.
    Bound, ///< What a type parameter has to meet.
    Value, ///< The target of a pointer or an `Owned`.
};

/// @brief Generic declaration and arguments an instantiated type came from.
struct GenericOrigin {
    std::string base;         ///< Canonical name of the generic declaration.
    std::vector<TypeId> args; ///< Type arguments, in order.
};

} // namespace slang::sema

#endif // SLANG_LIB_SEMA_ANALYZER_TYPES_HPP
