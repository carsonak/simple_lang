/// @file
/// @brief The analysis of one module, implemented by subject in several files.

#ifndef SLANG_LIB_SEMA_MODULE_ANALYZER_HPP
#define SLANG_LIB_SEMA_MODULE_ANALYZER_HPP

#include "slang/sema/sema.hpp"

#include "type_queries.hpp"
#include "analyzer_types.hpp"
#include "slang/ast/arena.hpp"
#include "slang/support/format.hpp"

#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <unordered_map>
#include <utility>
#include <vector>

namespace slang::sema {

using namespace slang::hir;

/// @brief Internal Pass 1 + Pass 2 semantic analysis context for a single module.
class ModuleAnalyzer : private TypeQueries {
public:
    /// @brief Prepares the analysis of one module.
    /// @param module_name Canonical name of the module.
    /// @param diag Receives the errors.
    /// @param logger Receives trace messages; may be null.
    ModuleAnalyzer(std::string_view module_name, diag::DiagnosticEngine& diag,
                   support::Logger* logger);
    /// @brief Analyzes the module and lowers it to HIR.
    /// @param programs Parsed files of the module.
    /// @param imports Modules it can refer to.
    /// @return The lowered module; only usable when no error was reported.
    HirModule run(std::span<const ast::Program* const> programs,
                  std::span<const ImportedModule> imports = {});

    /// @brief Checks the body of every generic function where it is written,
    ///        with its type parameters standing for unknown types.
    ///
    /// Only what a bound promises may be done with such a value. The analyzer
    /// is used up afterwards: instances made of placeholder types are not code.
    /// @param programs Files of the module.
    /// @param imports Imported modules.
    void check_generics(std::span<const ast::Program* const> programs,
                        std::span<const ImportedModule> imports);

private:
    friend class ConstantTypes;
    friend class IntegerMethods;
    friend class StaticCalls;
    friend class UnusedNames;
    friend class InterfaceValues;
    friend class Lengths;
    friend class LoopItems;
    friend class OperatorMethods;

    /// @brief Reports a duplicate declaration (`S0001`).
    /// @param what Kind of declaration, for the message.
    /// @param name Duplicate identifier.
    /// @param span Source location of the duplicate.
    void report_duplicate(std::string_view what, std::string_view name,
                          source::SourceSpan span);

    /// @brief Reports names that occur twice in @p items (`S0001`).
    /// @param items Declarations with a `name` and a `span`.
    /// @param what Kind of declaration, for the message.
    template <typename Items>
    void check_unique(const Items& items, std::string_view what)
    {
        std::set<std::string_view> seen;
        for (const auto& item : items) {
            const auto& decl = deref_item(item);
            if (decl.name != "_" && !seen.insert(decl.name).second)
                report_duplicate(what, decl.name, decl.span);
        }
    }

    template <typename Item>
    static const Item& deref_item(const Item& item)
    {
        return item;
    }

    static const ast::FunDecl& deref_item(const ast::FunDecl* item)
    {
        return *item;
    }

    // module_analyzer.cpp

    void pass2_lower_bodies();

    /// @brief Adds an `extern` function or an intrinsic, which have no body.
    /// @param name Canonical name in `fn_sigs_`.
    void declare_bodyless(const std::string& name);
    void lower_function(const std::string& canonical_name,
                        const ast::FunDecl* decl,
                        const std::string& owner_struct,
                        const std::map<std::string, TypeId>& type_env,
                        bool is_monomorphized);

    /// @brief Reports structs/enums that contain themselves by value (infinite size).
    void check_finite_layouts();

    void propagate_call_graph_effects();

    /// @brief Records the modules that a file imports.
    ///
    /// They are visible in that file only, so two files can give one module
    /// different names.
    /// @param prog Parsed file; may be null.
    void index_imports(const ast::Program* prog);

    /// @brief Reports fields of packed structs that are not plain bits.
    void check_packed_structs();

    /// @brief Reports a reference to a field of a packed struct.
    /// @param place What the reference is taken of.
    void require_address(const HirExpr& place);

    /// @brief Reports marks on a struct that are unknown or change nothing.
    /// @param decl The struct.
    void check_struct_marks(const ast::StructDecl& decl);

    // declarations.cpp

    void index_program_items(const ast::Program* prog,
                             std::string_view prefix);
    void pass1_index_symbols(std::span<const ast::Program* const> programs,
                             std::span<const ImportedModule> imports);
    void check_duplicate(std::string_view name, source::SourceSpan span);

    /// @brief Checks the marks of a function: each must exist (`S0052`), and
    ///        `@[test]` and `@[traps]` must stand where they may (`S0045`).
    /// @param decl Function that may have them.
    /// @param may_test Whether a test is allowed here.
    void check_function_marks(const ast::FunDecl& decl, bool may_test);

    /// @brief Checks the type and value parameter names of one function.
    void check_signature_names(const ast::FunDecl& decl);

    void register_struct_decl(const ast::StructDecl* decl,
                              std::string_view prefix = {});
    void register_enum_decl(const ast::EnumDecl* decl,
                            std::string_view prefix = {});
    void register_interface_decl(const ast::InterfaceDecl* decl,
                                 std::string_view prefix = {});
    void register_alias_decl(const ast::TypeAliasDecl* decl,
                             std::string_view prefix = {});
    void register_const_decl(const ast::ConstDecl* decl,
                             std::string_view prefix = {});
    void register_fun_decl(const ast::FunDecl* decl,
                           std::string_view prefix = {});
    void populate_concrete_struct(
        const std::string& canonical_name, const ast::StructDecl* decl,
        const std::map<std::string, TypeId>& type_env);

    /// @brief Reports a `drop`, `fmt` or `repr` that cannot be called the way
    ///        the language calls it.
    /// @param sig Method with its types.
    void check_called_by_language(const FnSig& sig);

    /// @brief Registers the methods of a concrete struct or enum.
    /// @param owner Canonical name of the type.
    /// @param mod_pref Module the type was declared in.
    /// @param decls Method declarations.
    /// @param generics Type parameters as the type names them.
    /// @param type_env Type arguments of the owning instance.
    /// @return Canonical method names in declaration order.
    std::vector<std::string>
    register_methods(const std::string& owner, const std::string& mod_pref,
                     std::span<const ast::FunDecl* const> decls,
                     std::span<const ast::GenericParam> generics,
                     const std::map<std::string, TypeId>& type_env);

    /// @brief Queues the bodies of methods that came up while lowering another
    ///        body; earlier ones are picked up by `pass2_lower_bodies`.
    /// @param owner Canonical name of the owning type.
    /// @param methods Canonical method names.
    void queue_method_bodies(const std::string& owner,
                             const std::vector<std::string>& methods);

    // outside_methods.cpp

    /// @brief Gives the methods that @p prog writes as `fun Type.method(...)`
    ///        to their types (`S0049` when that cannot be).
    /// @param prog One file of the module.
    /// @param prefix Canonical name of the module.
    void attach_outside_methods(const ast::Program* prog,
                                std::string_view prefix);

    /// @brief Lists the methods of a type, wherever they are written.
    /// @param type Canonical name of its declaration.
    /// @param inside Methods in its body.
    [[nodiscard]] std::vector<const ast::FunDecl*>
    methods_of(const std::string& type,
               std::span<const ast::FunDecl* const> inside) const;

    /// @brief Tells whether a method asks more of the type arguments than its
    ///        type does, as in `fun Vec![T: Ord].sort(...)`.
    [[nodiscard]] static bool has_owner_bounds(const ast::FunDecl& method);

    /// @brief Gives a method the type arguments under the names it uses.
    /// @param method Method written outside its type.
    /// @param declared Type parameters as the type names them.
    /// @param type_env Arguments under the type's names.
    [[nodiscard]] static std::map<std::string, TypeId>
    rename_params(const ast::FunDecl& method,
                  std::span<const ast::GenericParam> declared,
                  const std::map<std::string, TypeId>& type_env);

    /// @brief Checks the type arguments against the bounds of a method.
    /// @param method Canonical name of the method.
    /// @param span Where to report a failure (`S0008`), if at all.
    bool meets_owner_bounds(const std::string& method,
                            std::optional<source::SourceSpan> span);

    /// @brief Resolves a method whose bounds are met and queues its body.
    /// @return @p method.
    std::string make_bounded_method(const std::string& method,
                                    source::SourceSpan span);

    /// @brief Adds the bounds of a method to the type parameters they name,
    ///        while the method is checked as written.
    void add_owner_bounds(const ast::FunDecl& method,
                          const std::map<std::string, TypeId>& env);

    /// @brief Finds the declaration span of a struct/enum by canonical name.
    /// @param name Canonical or monomorphized type name.
    /// @return Declaration span, or an empty span for synthesized types.
    source::SourceSpan type_decl_span(const std::string& name) const;

    void populate_concrete_enum(const std::string& canonical_name,
                                const ast::EnumDecl* decl,
                                const std::map<std::string, TypeId>& type_env);
    void populate_interface(const std::string& name,
                            const ast::InterfaceDecl* decl);
    void resolve_fun_signature(FnSig& sig,
                               const std::map<std::string, TypeId>& type_env,
                               const std::string& self_struct);

    // constants.cpp

    void resolve_top_const(const std::string& name, const ast::ConstDecl* decl);

    /// @brief Returns the type a constant has when none is written.
    [[nodiscard]] TypeId const_value_type(const ConstValue& value) const;

    /// @brief Reports an initializer that cannot be evaluated (`S0003`), unless
    ///        it uses a constant that has an error of its own.
    /// @param name Constant being defined.
    /// @param span Initializer.
    void report_not_constant(std::string_view name, source::SourceSpan span);

    /// @brief Reports a folded value that cannot have type @p type.
    /// @param what Names the value in the message.
    void require_const_type(const ConstValue& value, TypeId type,
                            std::string_view what, source::SourceSpan span);

    /// @brief Folds one module constant and records it.
    void define_const(const std::string& name, const ast::ConstDecl* decl);

    /// @brief Folds a constant array, written as a list or `[value; length]`.
    /// @param expected Written type, or `kInvalidTypeId`.
    void define_const_array(const std::string& name,
                            const ast::ConstDecl* decl,
                            const ast::ArrayLitExpr& list, TypeId expected);

    /// @brief Evaluates the length of an array type or `[value; length]`.
    /// @return The length, or nothing after a diagnostic (`S0007`).
    std::optional<std::uint64_t> array_length(const ast::Expr* expr);

    /// @brief Returns the value of a constant, which it resolves first.
    /// @param name Full name, with its module.
    /// @return The value, or nothing when there is no such constant, it is an
    ///         array, or it has an error (then `const_failed_` is set).
    std::optional<ConstValue> const_value_of(const std::string& name);

    std::optional<ConstValue> eval_const_expr(const ast::Expr* expr,
                                              TypeId /*expected*/);
    TypeId default_int_type_for_literal(const BigInt& val) const;
    void validate_int_fits_type(const BigInt& val, TypeId target,
                                source::SourceSpan span);

    /// @brief Reports text that is not UTF-8 (`S0040`).
    void require_text(std::string_view text, source::SourceSpan span);

    // type_resolution.cpp

    /// @brief Finds the type that a program writes, and reports unknown names.
    /// @param node What is written; null stands for `()`.
    /// @param type_env Type parameters in reach.
    /// @param self_struct Type that `Self` names; may be empty.
    /// @return The type; the error type when any part of it has an error.
    TypeId resolve_type(const ast::TypeNode* node,
                        const std::map<std::string, TypeId>& type_env,
                        const std::string& self_struct);

    // generics.cpp

    TypeId instantiate_generic_struct(
        const std::string& base_name, const ast::StructDecl* decl,
        std::span<const ast::TypeNode*> ast_args,
        const std::map<std::string, TypeId>& type_env,
        const std::string& self_struct, source::SourceSpan span);

    /// @brief Instantiates generic struct @p base_name with resolved arguments.
    TypeId instantiate_generic_struct(const std::string& base_name,
                                      const ast::StructDecl* decl,
                                      const std::vector<TypeId>& args,
                                      source::SourceSpan span);

    TypeId instantiate_generic_enum(
        const std::string& base_name, const ast::EnumDecl* decl,
        std::span<const ast::TypeNode*> ast_args,
        const std::map<std::string, TypeId>& type_env,
        const std::string& self_struct, source::SourceSpan span);

    /// @brief Instantiates generic enum @p base_name with resolved arguments.
    TypeId instantiate_generic_enum(const std::string& base_name,
                                    const ast::EnumDecl* decl,
                                    const std::vector<TypeId>& args,
                                    source::SourceSpan span);

    std::string instantiate_generic_fun(
        const std::string& base_name, const std::vector<TypeId>& gargs,
        source::SourceSpan span);

    /// @brief Matches a parameter type pattern against an argument type, binding type parameters.
    /// @param pat Declared parameter type.
    /// @param actual Type of the argument.
    /// @param names Type parameters being inferred.
    /// @param out Bindings found so far; the first binding of a name wins.
    void unify_generic(const ast::TypeNode* pat, TypeId actual,
                       const std::set<std::string_view>& names,
                       std::map<std::string_view, TypeId>& out);

    /// @brief Infers type arguments for a generic callee from its call arguments.
    ///
    /// Arguments whose parameter type mentions a type parameter are lowered once
    /// here and kept in `site.lowered`. Bare literals are left for later so they
    /// can still adopt the inferred type; they only decide a parameter (through
    /// their default type) when nothing else does.
    /// @param generics Type parameters to infer.
    /// @param params Declared parameters of the callee.
    /// @param site Call being lowered.
    /// @param what Callee name for diagnostics.
    /// @return Type arguments in declaration order, or `std::nullopt` after a diagnostic.
    std::optional<std::vector<TypeId>>
    infer_generic_args(std::span<const ast::GenericParam> generics,
                       std::span<const ast::Param> params, CallSite& site,
                       std::string_view what);

    // bounds.cpp

    /// @brief Resolves one bound of a type parameter.
    /// @param node Bound as written.
    /// @param env Type parameters the bound may mention.
    /// @return The bound, or nothing after a diagnostic.
    std::optional<Bound> resolve_bound(const ast::TypeNode* node,
                                       const std::map<std::string, TypeId>& env);

    /// @brief Returns whether @p type is or is built from a type parameter.
    [[nodiscard]] bool mentions_param(TypeId type) const;

    /// @brief Replaces the placeholders of an interface method signature.
    /// @param type Type as the interface writes it.
    /// @param self Type that stands for `Self`.
    /// @param iface Interface the signature belongs to.
    /// @param env Its type parameters and their arguments.
    TypeId substitute(TypeId type, TypeId self, TypeId iface,
                      const std::map<TypeId, TypeId>& env);

    /// @brief Maps the type parameters of the interface in @p bound to the
    ///        arguments the bound gives.
    [[nodiscard]] std::map<TypeId, TypeId> interface_env(const Bound& bound);

    /// @brief Spells a method signature for a diagnostic.
    [[nodiscard]] std::string signature_text(std::span<const TypeId> params,
                                             TypeId ret) const;

    /// @brief Gives the type parameters of a method the names and bounds that
    ///        an interface declares for them, so that signatures compare.
    ///        Replaces those bounds in `param_bounds_`.
    /// @param problem Set to why the parameters do not fit, if they do not.
    /// @return The signature in terms of the interface.
    FnSig as_interface_declares(FnSig sig, std::uint32_t iface_id,
                                const std::string& method,
                                std::string& problem);

    /// @brief Lists what @p concrete lacks to satisfy the interface in
    ///        @p bound; empty when nothing.
    std::vector<std::string> interface_problems(TypeId concrete,
                                                const Bound& bound);

    /// @brief Reports that @p type does not meet @p bound, if so (`S0008`).
    /// @param span Where to report it; nothing is reported without one.
    bool check_bound(TypeId type, const Bound& bound,
                     std::optional<source::SourceSpan> span);

    /// @brief Checks type arguments against the bounds of their parameters.
    /// @return Whether they all fit; errors have been reported otherwise.
    bool check_generic_bounds(std::span<const ast::GenericParam> gparams,
                              const std::vector<TypeId>& gargs,
                              const std::string& module_prefix,
                              std::optional<source::SourceSpan> span);

    /// @brief Makes placeholders for @p generics, records their bounds, and
    ///        adds them to @p env.
    /// @return The placeholders in declaration order.
    std::vector<TypeId>
    declare_params(std::span<const ast::GenericParam> generics,
                   std::map<std::string, TypeId>& env);

    /// @brief Lowers one body whose types may be placeholders.
    void check_body(const std::string& name, const ast::FunDecl* decl,
                    const std::string& owner,
                    const std::map<std::string, TypeId>& env);

    /// @brief Checks the generic methods of @p owner, whose own type
    ///        parameters are in @p outer.
    void check_generic_methods(const std::string& owner,
                               std::span<const ast::FunDecl* const> methods,
                               const std::map<std::string, TypeId>& outer);

    /// @brief Instantiates each generic type with its own placeholders and
    ///        checks its methods.
    void check_generic_types();

    /// @brief Checks generic functions and the generic methods of plain types.
    void check_generic_functions();

    /// @brief Checks the defaults of a function, also when no call uses them.
    /// @param name Canonical name in `fn_sigs_`.
    /// @param decl The function.
    /// @param owner Type it is a method of, or empty.
    /// @param env Types of its type parameters.
    void check_defaults(const std::string& name, const ast::FunDecl* decl,
                        const std::string& owner,
                        const std::map<std::string, TypeId>& env);

    /// @brief Checks the defaults of all functions that check_body() has not seen.
    void check_concrete_defaults();

    // conversions.cpp

    /// @brief Converts a region-tracked pointer to a plain one.
    /// @param e Expression of any type.
    /// @return @p e itself, or a cast that checks that the region is still alive.
    std::unique_ptr<HirExpr> to_plain_pointer(std::unique_ptr<HirExpr> e);

    /// @brief Gives a method with `self: *Self` what a `*mut` object leads to.
    std::unique_ptr<HirExpr> to_read_only(std::unique_ptr<HirExpr> self,
                                          TypeId wanted);

    /// @brief Views a `String` as a `str`; other values are returned as they are.
    std::unique_ptr<HirExpr> lend_string(std::unique_ptr<HirExpr> value);

    /// @brief Lowers an `as` that lends: to `str`, to bytes, or to a slice.
    /// @param value Operand; replaced when there is such a conversion.
    /// @param to Type after `as`.
    /// @param span Where the conversion is.
    /// @return False when @p value was left as it is.
    bool lend_as(std::unique_ptr<HirExpr>& value, TypeId to,
                 source::SourceSpan span);

    std::unique_ptr<HirExpr> wrap_implicit_conversion(
        std::unique_ptr<HirExpr> res, TypeId expected);

    /// @brief Reports a statement that loses a value (`S0037`).
    void check_used_result(const HirExpr& value);

    /// @brief Checks that `?` can hand its failure to the current function.
    /// @param source Type of the operand.
    /// @param is_option Whether the operand is an `Option`.
    /// @param span Span of the whole expression.
    void check_try_propagation(TypeId source, bool is_option,
                               source::SourceSpan span);

    // scopes.cpp

    void push_scope(std::string_view label, bool is_loop, bool is_region,
                    std::optional<LocalId> region_local,
                    YieldInfo* yields = nullptr);
    void pop_scope();
    LocalId declare_local(std::string_view name, TypeId type, bool is_const,
                          bool is_param, source::SourceSpan span,
                          std::optional<std::size_t> region_depth,
                          std::optional<LocalId> region_local,
                          std::optional<ConstValue> const_val);
    ScopeLocal* lookup_local(std::string_view name) noexcept;
    std::unique_ptr<HirBlock>
    lower_block(const ast::BlockStmt* blk, std::string_view label, bool is_loop,
                bool is_region, std::optional<LocalId> region_local,
                YieldInfo* yields);

    /// @brief Type of a construct once all its `yield` statements are lowered.
    [[nodiscard]] TypeId result_type(const YieldInfo& yields) const;

    /// @brief Lowers the value of a `yield` and settles the type it agrees on.
    /// @param value Yielded expression; may be null.
    /// @param yields Construct that receives the value.
    /// @return Lowered value.
    std::unique_ptr<HirExpr> lower_yielded(const ast::Expr* value,
                                           YieldInfo& yields);

    std::optional<std::size_t>
    find_target_scope(std::string_view label, bool must_be_loop,
                      source::SourceSpan span, std::string_view kw);

    /// @brief Says why a type has no zero value, or nothing if it has one.
    [[nodiscard]] std::string missing_zero(TypeId ty) const;

    /// @brief Tells whether a zero value is more than zero bytes, because a
    ///        constructor or the runtime makes a part of it.
    [[nodiscard]] bool zero_takes_code(TypeId ty) const;

    /// @brief Builds the zero value of a type that has one.
    std::unique_ptr<HirExpr> build_zero(TypeId ty, source::SourceSpan span);

    /// @brief Builds the value of `Type()` and `var x: Type;`.
    /// @return The value, or an error expression if there is none (`S0020`).
    std::unique_ptr<HirExpr> zero_value(TypeId ty, source::SourceSpan span);

    /// @brief Reports that the active region of a `region` block would leave it.
    void report_active_region(source::SourceSpan span);

    /// @brief Reports @p value if it is the active region of a `region` block
    ///        (`S0039`).
    /// @return Whether it was.
    bool reject_region(const HirExpr& value);

    /// @brief Lowers the region given to a call with `@(region: r)`.
    ///
    /// Only an active region can take allocations: the `r` of a `region`
    /// block, or `active_region()`. A stored `Region` holds no objects; it
    /// is activated with `region r(from: pool.&mut)` first.
    /// @param value Expression after `region:`.
    /// @return Expression for the region pointer.
    std::unique_ptr<HirExpr> lower_region_option(const ast::Expr* value);

    /// @brief Reports @p what outside a function marked `@[unsafe]` (`S0038`).
    /// @return Whether the current function is marked.
    bool require_unsafe(std::string_view what, source::SourceSpan span);

    // statements.cpp

    std::unique_ptr<HirStmt> lower_stmt(const ast::Stmt* stmt);

    /// @brief Lowers `const` and `var` declarations.
    std::unique_ptr<HirStmt> lower_var_decl(const ast::VarDeclStmt& s,
                                            source::SourceSpan span);

    /// @brief Lowers `const (a, b) = pair;`.
    std::unique_ptr<HirStmt> lower_tuple_decl(const ast::VarDeclStmt& s,
                                              source::SourceSpan span);

    /// @brief Lowers plain and compound assignment.
    std::unique_ptr<HirStmt> lower_assign_stmt(const ast::AssignStmt& s,
                                               source::SourceSpan span);

    /// @brief Lowers `channel <- value`.
    std::unique_ptr<HirStmt> lower_send_stmt(const ast::ChannelSendStmt& s,
                                             source::SourceSpan span);

    /// @brief Lowers `return`.
    std::unique_ptr<HirStmt> lower_return_stmt(const ast::ReturnStmt& s,
                                               source::SourceSpan span);

    /// @brief Lowers `break`.
    std::unique_ptr<HirStmt> lower_break_stmt(const ast::BreakStmt& s,
                                              source::SourceSpan span);

    /// @brief Lowers `continue`.
    std::unique_ptr<HirStmt> lower_continue_stmt(const ast::ContinueStmt& s,
                                                 source::SourceSpan span);

    /// @brief Lowers `yield`.
    std::unique_ptr<HirStmt> lower_yield_stmt(const ast::YieldStmt& s,
                                              source::SourceSpan span);

    /// @brief Lowers an expression used as a statement.
    std::unique_ptr<HirStmt> lower_expr_stmt(const ast::ExprStmt& s,
                                             source::SourceSpan span);

    std::unique_ptr<HirStmt> lower_for_stmt(const ast::ForStmt& fs,
                                            source::SourceSpan span);

    // expressions.cpp

    std::unique_ptr<HirExpr> lower_expr(const ast::Expr* expr, TypeId expected);
    std::unique_ptr<HirExpr> lower_expr_inner(const ast::Expr* expr,
                                              TypeId expected);

    /// @brief Lowers `self`.
    std::unique_ptr<HirExpr> lower_self_expr(source::SourceSpan span);

    /// @brief Lowers `value as Type`.
    std::unique_ptr<HirExpr> lower_cast_expr(const ast::CastExpr& e,
                                             source::SourceSpan span);

    /// @brief Returns the place that a pointer leads to.
    /// @param tgt A pointer; other values give a place of the error type.
    /// @return The place, with a check of the region where it needs one.
    std::unique_ptr<HirExpr> deref(std::unique_ptr<HirExpr> tgt);

    /// @brief Lowers `target[index]`.
    std::unique_ptr<HirExpr> lower_index_expr(const ast::IndexExpr& e,
                                              source::SourceSpan span);

    /// @brief Lowers `target[start..end]`.
    std::unique_ptr<HirExpr> lower_slice_expr(const ast::SliceExpr& e,
                                              source::SourceSpan span);

    /// @brief Lowers `pointer.*`.
    std::unique_ptr<HirExpr> lower_deref_expr(const ast::DerefExpr& e,
                                              source::SourceSpan span);

    /// @brief Lowers `place.&` and `place.&mut`.
    std::unique_ptr<HirExpr> lower_addr_of_expr(const ast::AddrOfExpr& e,
                                                source::SourceSpan span);

    /// @brief Lowers `value?`.
    std::unique_ptr<HirExpr> lower_try_expr(const ast::TryExpr& e,
                                            source::SourceSpan span);

    /// @brief Lowers an `if` expression.
    std::unique_ptr<HirExpr> lower_if_expr(const ast::IfExpr& e,
                                           TypeId expected,
                                           source::SourceSpan span);

    /// @brief Lowers a labelled block used as a value.
    std::unique_ptr<HirExpr> lower_block_expr(const ast::BlockExpr& e,
                                              TypeId expected,
                                              source::SourceSpan span);

    /// @brief Lowers a `region` block.
    std::unique_ptr<HirExpr> lower_region_expr(const ast::RegionExpr& e,
                                               TypeId expected,
                                               source::SourceSpan span);

    std::unique_ptr<HirExpr> lower_closure(const ast::ClosureExpr& cl,
                                           source::SourceSpan span);

    /// @brief Builds a placeholder for an expression that failed to lower.
    std::unique_ptr<HirExpr> error_expr(source::SourceSpan span);

    // literals.cpp

    /// @brief Lowers an integer literal, which takes the expected number type.
    std::unique_ptr<HirExpr> lower_int_lit(const ast::IntLitExpr& e,
                                           TypeId expected,
                                           source::SourceSpan span);

    /// @brief Lowers a float literal, which takes the expected float type.
    std::unique_ptr<HirExpr> lower_float_lit(const ast::FloatLitExpr& e,
                                             TypeId expected,
                                             source::SourceSpan span);

    /// @brief Lowers a text or byte string literal.
    std::unique_ptr<HirExpr> lower_string_lit(const ast::StringLitExpr& e,
                                              source::SourceSpan span);

    /// @brief Checks that values of a type can be shown as a specifier says
    ///        (`S0058`).
    /// @param spec Specifier.
    /// @param type Type of the value.
    void check_format_spec(const ast::FormatSpec& spec, TypeId type);

    /// @brief Lowers `f"..."`, which builds a `String`.
    std::unique_ptr<HirExpr> lower_format_string(const ast::FormatStringExpr& e,
                                                 source::SourceSpan span);

    /// @brief Lowers `[a, b]` and `[value; length]`.
    std::unique_ptr<HirExpr> lower_array_lit(const ast::ArrayLitExpr& e,
                                             TypeId expected,
                                             source::SourceSpan span);

    /// @brief Lowers `(a, b)`.
    std::unique_ptr<HirExpr> lower_tuple_lit(const ast::TupleLitExpr& e,
                                             TypeId expected,
                                             source::SourceSpan span);

    std::unique_ptr<HirExpr> lower_struct_lit(const ast::StructLitExpr& sl,
                                              TypeId expected,
                                              source::SourceSpan span);

    // names.cpp

    /// @brief Lowers a function named without being called, as a function value.
    /// @param name Canonical function name present in `fn_sigs_`.
    /// @param generic_args Explicit type arguments (`![T]`), possibly empty.
    /// @param span Source span of the reference.
    /// @return Reference to the function, or an error expression when a generic
    ///         function is missing its type arguments (`S0022`).
    template <typename TypeNodes>
    std::unique_ptr<HirExpr> lower_function_ref(const std::string& name,
                                                const TypeNodes& generic_args,
                                                source::SourceSpan span);

    /// @brief Lowers a name in front of `.` or `(`, where types, modules, and
    ///        built-in functions may stand as well as values.
    std::unique_ptr<HirExpr> lower_name_or_value(const ast::Expr* expr);

    std::unique_ptr<HirExpr> lower_ident_expr(const ast::IdentExpr& id,
                                              source::SourceSpan span);

    /// @brief Resolves the `Enum` in `Enum.Variant`, including `mod.Enum![T]`
    ///        and type aliases.
    /// @param target Expression before the variant name.
    /// @param expected Type the context asks for, see `resolve_enum_name`.
    /// @param span Source span for diagnostics.
    /// @return Enum type, the error type after reporting, or nothing when
    ///         @p target does not name an enum.
    std::optional<TypeId> resolve_enum_target_type(const ast::Expr* target,
                                                   TypeId expected,
                                                   source::SourceSpan span);

    /// @brief Resolves a canonical enum or type alias name to an enum type.
    /// @param name Canonical name.
    /// @param generic_args Explicit type arguments, possibly empty.
    /// @param expected Type the context asks for, used to infer missing type
    ///        arguments (`const r: Result![i64, E] = Result.Ok(1);`).
    /// @param span Source span for diagnostics.
    /// @return Enum type; the error type when type arguments are missing and
    ///         cannot be inferred (`S0022`); nothing when @p name is no enum.
    template <typename TypeNodes>
    std::optional<TypeId> resolve_enum_name(const std::string& name,
                                            const TypeNodes& generic_args,
                                            TypeId expected,
                                            source::SourceSpan span);

    std::unique_ptr<HirExpr> lower_field_expr(const ast::FieldExpr& f,
                                              TypeId expected,
                                              source::SourceSpan span);

    /// @brief Lowers `.name` of a value.
    /// @param tgt The value, or a pointer to it.
    /// @param f Expression as written.
    /// @param span Whole expression.
    /// @return The field as a place.
    std::unique_ptr<HirExpr> lower_member(std::unique_ptr<HirExpr> tgt,
                                          const ast::FieldExpr& f,
                                          source::SourceSpan span);

    /// @brief Resolves `Type` or `mod.Type` used as the target of a static call.
    /// @return Canonical struct or enum name plus its explicit type arguments.
    std::optional<std::pair<std::string, std::span<const ast::TypeNode*>>>
    resolve_static_owner(const ast::Expr* target);

    // operators.cpp

    std::unique_ptr<HirExpr> lower_unary_expr(const ast::UnaryExpr& u,
                                              TypeId expected,
                                              source::SourceSpan span);

    /// @brief Reports operand types that have no built-in operators (`S0028`).
    /// @param op Operator.
    /// @param lhs Type of the left operand.
    /// @param rhs Type of the right operand.
    /// @param span Source span of the whole expression.
    /// @return `false` when they have none.
    bool check_operands(ast::BinaryOp op, TypeId lhs, TypeId rhs,
                        source::SourceSpan span);

    std::unique_ptr<HirExpr> lower_binary_expr(const ast::BinaryExpr& b,
                                               TypeId expected,
                                               source::SourceSpan span);

    // calls.cpp

    /// @brief The active region, as the region argument of a constructor call.
    ///
    /// Only constructors receive a region without asking. The caller takes one of
    /// its own only if @p ctor turns out to allocate.
    /// @param ctor Constructor being called.
    /// @param span Source span of the call.
    /// @return Expression reading the active region.
    std::unique_ptr<HirExpr> region_of_construction(const std::string& ctor,
                                                    source::SourceSpan span);

    /// @brief Returns whether a result can only hold references that the arguments
    ///        held before, see `HirCall::returns_held`.
    [[nodiscard]] bool returns_held(const FnSig& sig) const;

    /// @brief Lowers the default value of a parameter for a call that leaves it
    ///        out, with the names that its function sees, not its caller.
    /// @param callee Signature of the function.
    /// @param index The parameter.
    std::unique_ptr<HirExpr> lower_default(const FnSig& callee,
                                           std::size_t index);

    /// @brief Declares the function that computes a default from the parameters
    ///        before it, once, and plans its body.
    /// @param function Canonical name of the function with the default.
    /// @param index The parameter.
    /// @return Name of the new function.
    std::string declare_default(const std::string& function, std::size_t index);

    /// @brief Reads a variable, or a parameter in the function of a default.
    std::unique_ptr<HirExpr> read_local(const ScopeLocal& local,
                                        source::SourceSpan span);

    /// @brief Lowers a call to the known function, method, or constructor @p target.
    ///        Every direct call syntax ends here, so all behave the same.
    /// @param target Canonical callee name in `fn_sigs_`.
    /// @param recv Lowered `self` argument, or `nullptr`.
    /// @param site Call being lowered.
    /// @return Typed call expression.
    std::unique_ptr<HirExpr> build_direct_call(std::string target,
                                               std::unique_ptr<HirExpr> recv,
                                               CallSite site);

    /// @brief Adapts a method receiver: takes its address when `self` is a pointer.
    std::unique_ptr<HirExpr> pass_receiver(std::unique_ptr<HirExpr> recv,
                                           const FnSig& sig);

    /// @brief Lowers `Type(args...)`: a call of `Type.new`, inferring type
    ///        arguments if omitted, or the zero value of a type without one.
    /// @param base Canonical struct name in `struct_decls_`.
    /// @param site Call being lowered; `generic_args` applies to the struct.
    std::unique_ptr<HirExpr> lower_constructor_call(const std::string& base,
                                                    CallSite site);

    /// @brief Tells whether @p expr, such as `Vec` or `col.Vec![i64]`, names a type.
    [[nodiscard]] bool names_type(const ast::Expr* expr);

    /// @brief Tells whether a name without a module in front names a type.
    /// @param written Name as written.
    /// @param qualified Name with the module it is declared in.
    [[nodiscard]] bool names_type(std::string_view written,
                                  const std::string& qualified) const;

    /// @brief Lowers `Type(args...)` for a name that `names_type` accepts.
    /// @param path Name as written, after the module's if there is one.
    /// @param qualified Name with the module it is declared in.
    std::unique_ptr<HirExpr> lower_type_call(std::span<std::string_view> path,
                                             const std::string& qualified,
                                             CallSite site);

    /// @brief Calls `new` of @p type, or gives the zero value if there is none.
    std::unique_ptr<HirExpr> construct(TypeId type, CallSite site);

    /// @brief Says why @p callee cannot be called, or nothing if it can.
    [[nodiscard]] std::string not_callable(const HirExpr& callee) const;

    /// @brief Lowers `Enum.Variant(args...)`.
    /// @return Enum literal, or `nullptr` when @p variant does not exist.
    std::unique_ptr<HirExpr> lower_variant_call(TypeId ety,
                                                std::string_view variant,
                                                std::span<const ast::Expr*> args,
                                                source::SourceSpan span);

    std::unique_ptr<HirExpr> lower_call_expr(const ast::CallExpr& call,
                                             TypeId expected,
                                             source::SourceSpan span,
                                             bool is_coro_spawn);

    /// @brief Lowers `Type(args...)`, `Type![T](args...)`, and `function(args...)`.
    /// @return Null when @p id names neither a type nor a function.
    std::unique_ptr<HirExpr> lower_named_call(const ast::IdentExpr& id,
                                              const ast::CallExpr& call,
                                              source::SourceSpan span,
                                              bool is_coro_spawn);

    /// @brief Infers the type arguments of `Type` in `Type.method(args...)`.
    /// @return Canonical name of the type, or nothing after an error.
    std::optional<std::string> infer_owner(const std::string& owner,
                                           std::string_view method,
                                           CallSite& site);

    /// @brief Lowers `target.name(args...)`: a static method, an enum variant, a
    ///        function of a module, or a method of a value.
    /// @return Null when nothing of that name can be called.
    std::unique_ptr<HirExpr> lower_field_call(const ast::FieldExpr& fld,
                                              const ast::CallExpr& call,
                                              TypeId expected,
                                              source::SourceSpan span,
                                              bool is_coro_spawn);

    /// @brief Lowers a call of any other expression, such as a closure in a variable.
    std::unique_ptr<HirExpr> lower_value_call(const ast::CallExpr& call,
                                              source::SourceSpan span,
                                              bool is_coro_spawn);

    // builtins.cpp

    /// @brief Lowers `panic(message)`, `assert(condition)`, and `check(condition)`.
    /// @param name Which of them.
    /// @param call Call as written.
    /// @param span Span of the call.
    std::unique_ptr<HirExpr> lower_stop_call(std::string_view name,
                                             const ast::CallExpr& call,
                                             source::SourceSpan span);

    /// @brief Lowers the calls that the compiler provides to every module.
    /// @return Null when @p id is not one of them.
    std::unique_ptr<HirExpr> lower_builtin_call(const ast::IdentExpr& id,
                                                const ast::CallExpr& call,
                                                source::SourceSpan span);

    /// @brief Lowers the raw memory builtins, which only `@[unsafe]` code may use.
    /// @return Null when @p id is not one of them.
    std::unique_ptr<HirExpr> lower_raw_memory_call(const ast::IdentExpr& id,
                                                   const ast::CallExpr& call,
                                                   source::SourceSpan span);

    /// @brief Lowers `drop(move value)`, whose type must have a destructor.
    std::unique_ptr<HirExpr> lower_drop_call(const ast::CallExpr& call,
                                             source::SourceSpan span);

    /// @brief Lowers the static functions of built-in types, such as `bigrat.from_i64(a, b)`.
    /// @return Null when @p id and @p method name none.
    std::unique_ptr<HirExpr> lower_static_builtin_call(
        const ast::IdentExpr& id, std::string_view method,
        const ast::CallExpr& call, source::SourceSpan span);

    /// @brief Lowers the methods of built-in types, such as `.len()` on a slice.
    /// @param recv Lowered receiver; taken only when a method is found.
    /// @param recv_ty Type of the receiver, behind a pointer if it is one.
    /// @return Null when the type has no built-in method of that name.
    std::unique_ptr<HirExpr> lower_builtin_method(
        std::unique_ptr<HirExpr>& recv, TypeId recv_ty, std::string_view method,
        const ast::CallExpr& call, source::SourceSpan span);

    /// @brief Lends a `String` as a `str`, or as its bytes.
    /// @param target The `String`, or a pointer to it.
    /// @param as_bytes Whether the bytes are wanted.
    /// @param span Call in the source.
    /// @return View that lasts as long as the `String`.
    std::unique_ptr<HirExpr> view_string(std::unique_ptr<HirExpr> target,
                                         bool as_bytes,
                                         source::SourceSpan span);

    /// @brief Lowers `r.alloc(value)`: moves @p value into the active region
    ///        @p recv and returns a `*T` valid until the region ends.
    ///
    /// The value is destroyed with the region, newest first. A value with a
    /// destructor that also holds references is refused (`S0044`): its
    /// destructor might reach a value destroyed before it.
    std::unique_ptr<HirExpr> lower_region_alloc(std::unique_ptr<HirExpr> recv,
                                                const ast::Expr* arg,
                                                source::SourceSpan span);

    /// @brief Lowers `derive_to_json(writer, value)`, the body of
    ///        `JsonWriter.write`, for the type @p call sees in this instance.
    /// @param call Call with the writer and the value as plain names.
    /// @param span Span of the call.
    /// @return Block that writes the value and leaves the function on errors.
    std::unique_ptr<HirExpr> lower_derive_to_json(const ast::CallExpr& call,
                                                  source::SourceSpan span);

    // patterns.cpp

    void bind_match_pattern(const ast::Pattern* pat, bool is_const,
                            TypeId scrut_ty, HirMatchArm& ha,
                            source::SourceSpan span);

    /// @brief Lowers an `if` chain with at least one `if const pattern = value`.
    /// @param ie Whole chain.
    /// @param idx First branch to lower; the ones before it did not match.
    /// @param yields Receives the type of the chain.
    /// @param span Span of the chain.
    /// @return Nested `match` and `if` expressions.
    std::unique_ptr<HirExpr> lower_pattern_if_expr(const ast::IfExpr& ie,
                                                   std::size_t idx,
                                                   YieldInfo& yields,
                                                   source::SourceSpan span);

    std::unique_ptr<HirExpr> lower_select_expr(const ast::SelectExpr& se,
                                               TypeId expected,
                                               source::SourceSpan span);

    /// @brief Reports values that no arm of @p hm handles (`S0033`).
    /// @param hm Lowered match.
    /// @param span Span of the match.
    void check_match_arms(const HirMatch& hm, source::SourceSpan span);

    /// @brief Lowers a `match` expression or statement.
    /// @param me Source expression.
    /// @param expected Type required by the context, if known.
    /// @param span Span of the expression.
    /// @param discarded `true` for a statement; arms written as `=> value` may
    ///        then have unrelated types.
    /// @return Lowered expression.
    std::unique_ptr<HirExpr> lower_match_expr(const ast::MatchExpr& me,
                                              TypeId expected,
                                              source::SourceSpan span,
                                              bool discarded = false);
};

} // namespace slang::sema

#endif // SLANG_LIB_SEMA_MODULE_ANALYZER_HPP
