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
class ModuleAnalyzer : public TypeQueries {
public:
    /// @brief Prepares the analysis of one module.
    /// @param module_name Canonical name of the module.
    /// @param diag Receives the errors.
    /// @param logger Receives trace messages; may be null.
    /// @param target Target architecture and compile-time enabled CPU features.
    ModuleAnalyzer(std::string_view module_name, diag::DiagnosticEngine& diag,
                   support::Logger* logger,
                   support::TargetInfo target =
                       support::default_host_target_info());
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

    /// @brief Dereferences an item value for `check_unique`.
    /// @tparam Item Value item type.
    /// @param item Item reference.
    /// @return Reference to @p item.
    template <typename Item>
    static const Item& deref_item(const Item& item)
    {
        return item;
    }

    /// @brief Dereferences a `FunDecl*` for `check_unique`.
    /// @param item Function declaration pointer.
    /// @return Reference to the declaration.
    static const ast::FunDecl& deref_item(const ast::FunDecl* item)
    {
        return *item;
    }

    // module_analyzer.cpp

    /// @brief `pass2_lower_bodies`.
    void pass2_lower_bodies();

    /// @brief Adds an `extern` function or an intrinsic, which have no body.
    /// @param name Canonical name in `fn_sigs_`.
    void declare_bodyless(const std::string& name);
    /// @brief `lower_function`.
    /// @param canonical_name Input parameter.
    /// @param decl Input parameter.
    /// @param owner_struct Input parameter.
    /// @param type_env Input parameter.
    /// @param is_monomorphized Input parameter.
    void lower_function(const std::string& canonical_name,
                        const ast::FunDecl* decl,
                        const std::string& owner_struct,
                        const std::map<std::string, TypeId>& type_env,
                        bool is_monomorphized);

    /// @brief Reports structs/enums that contain themselves by value (infinite size).
    void check_finite_layouts();

    /// @brief `propagate_call_graph_effects`.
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

    /// @brief `index_program_items`.
    /// @param prog Input parameter.
    /// @param prefix Input parameter.
    void index_program_items(const ast::Program* prog,
                             std::string_view prefix);
    /// @brief `pass1_index_symbols`.
    /// @param programs Input parameter.
    /// @param imports Input parameter.
    void pass1_index_symbols(std::span<const ast::Program* const> programs,
                             std::span<const ImportedModule> imports);
    /// @brief `check_duplicate`.
    /// @param name Input parameter.
    /// @param span Input parameter.
    void check_duplicate(std::string_view name, source::SourceSpan span);

    /// @brief Checks the marks of a function: each must exist (`S0052`), and
    ///        `@[test]` and `@[traps]` must stand where they may (`S0045`).
    /// @param decl Function that may have them.
    /// @param may_test Whether a test is allowed here.
    /// @param is_in_std Whether the module is part of `std`, which has marks of its own.
    void check_function_marks(const ast::FunDecl& decl, bool may_test,
                              bool is_in_std = false);

    /// @brief Checks the type and value parameter names of one function.
    /// @param decl Input parameter.
    void check_signature_names(const ast::FunDecl& decl);

    /// @brief `register_struct_decl`.
    /// @param decl Input parameter.
    /// @param prefix Input parameter.
    void register_struct_decl(const ast::StructDecl* decl,
                              std::string_view prefix = {});
    /// @brief `register_enum_decl`.
    /// @param decl Input parameter.
    /// @param prefix Input parameter.
    void register_enum_decl(const ast::EnumDecl* decl,
                            std::string_view prefix = {});
    /// @brief `register_interface_decl`.
    /// @param decl Input parameter.
    /// @param prefix Input parameter.
    void register_interface_decl(const ast::InterfaceDecl* decl,
                                 std::string_view prefix = {});
    /// @brief `register_alias_decl`.
    /// @param decl Input parameter.
    /// @param prefix Input parameter.
    void register_alias_decl(const ast::TypeAliasDecl* decl,
                             std::string_view prefix = {});
    /// @brief `register_const_decl`.
    /// @param decl Input parameter.
    /// @param prefix Input parameter.
    void register_const_decl(const ast::ConstDecl* decl,
                             std::string_view prefix = {});
    /// @brief `register_fun_decl`.
    /// @param decl Input parameter.
    /// @param prefix Input parameter.
    void register_fun_decl(const ast::FunDecl* decl,
                           std::string_view prefix = {});
    /// @brief `populate_concrete_struct`.
    /// @param canonical_name Input parameter.
    /// @param decl Input parameter.
    /// @param type_env Input parameter.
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

    /// @brief Finds the declaration span of a struct/enum by canonical name.
    /// @param name Canonical or monomorphized type name.
    /// @return Declaration span, or an empty span for synthesized types.
    source::SourceSpan type_decl_span(const std::string& name) const;

    /// @brief `populate_concrete_enum`.
    /// @param canonical_name Input parameter.
    /// @param decl Input parameter.
    /// @param type_env Input parameter.
    void populate_concrete_enum(const std::string& canonical_name,
                                const ast::EnumDecl* decl,
                                const std::map<std::string, TypeId>& type_env);
    /// @brief `populate_interface`.
    /// @param name Input parameter.
    /// @param decl Input parameter.
    void populate_interface(const std::string& name,
                            const ast::InterfaceDecl* decl);
    /// @brief `resolve_fun_signature`.
    /// @param sig Input parameter.
    /// @param type_env Input parameter.
    /// @param self_struct Input parameter.
    void resolve_fun_signature(FnSig& sig,
                               const std::map<std::string, TypeId>& type_env,
                               const std::string& self_struct);

    // type_resolution.cpp

    /// @brief Finds the type that a program writes, and reports unknown names.
    /// @param node What is written; null stands for `()`.
    /// @param type_env Type parameters in reach.
    /// @param self_struct Type that `Self` names; may be empty.
    /// @return The type; the error type when any part of it has an error.
    TypeId resolve_type(const ast::TypeNode* node,
                        const std::map<std::string, TypeId>& type_env,
                        const std::string& self_struct);

    // conversions.cpp

    /// @brief Converts a region-tracked pointer to a plain one.
    /// @param e Expression of any type.
    /// @return @p e itself, or a cast that checks that the region is still alive.
    std::unique_ptr<HirExpr> to_plain_pointer(std::unique_ptr<HirExpr> e);

    /// @brief Gives a method with `self: *Self` what a `*mut` object leads to.
    /// @param self Input parameter.
    /// @param wanted Input parameter.
    /// @return Computed result.
    std::unique_ptr<HirExpr> to_read_only(std::unique_ptr<HirExpr> self,
                                          TypeId wanted);

    /// @brief Views a `String` as a `str`; other values are returned as they are.
    /// @param value Input parameter.
    /// @return Computed result.
    std::unique_ptr<HirExpr> lend_string(std::unique_ptr<HirExpr> value);

    /// @brief Lowers an `as` that lends: to `str`, to bytes, or to a slice.
    /// @param value Operand; replaced when there is such a conversion.
    /// @param to Type after `as`.
    /// @param span Where the conversion is.
    /// @return False when @p value was left as it is.
    bool lend_as(std::unique_ptr<HirExpr>& value, TypeId to,
                 source::SourceSpan span);

    /// @brief `wrap_implicit_conversion`.
    /// @param res Input parameter.
    /// @param expected Input parameter.
    /// @return Computed result.
    std::unique_ptr<HirExpr> wrap_implicit_conversion(
        std::unique_ptr<HirExpr> res, TypeId expected);

    /// @brief Reports a statement that loses a value (`S0037`).
    /// @param value Input parameter.
    void check_used_result(const HirExpr& value);

    /// @brief Checks that `?` can hand its failure to the current function.
    /// @param source Type of the operand.
    /// @param is_option Whether the operand is an `Option`.
    /// @param span Span of the whole expression.
    void check_try_propagation(TypeId source, bool is_option,
                               source::SourceSpan span);

    // scopes.cpp

    /// @brief `push_scope`.
    /// @param label Input parameter.
    /// @param is_loop Input parameter.
    /// @param is_region Input parameter.
    /// @param region_local Input parameter.
    /// @param yields Input parameter.
    void push_scope(std::string_view label, bool is_loop, bool is_region,
                    std::optional<LocalId> region_local,
                    YieldInfo* yields = nullptr);
    /// @brief `pop_scope`.
    void pop_scope();
    /// @brief `declare_local`.
    /// @param name Input parameter.
    /// @param type Input parameter.
    /// @param is_const Input parameter.
    /// @param is_param Input parameter.
    /// @param span Input parameter.
    /// @param region_depth Input parameter.
    /// @param region_local Input parameter.
    /// @param const_val Input parameter.
    /// @return Computed result.
    LocalId declare_local(std::string_view name, TypeId type, bool is_const,
                          bool is_param, source::SourceSpan span,
                          std::optional<std::size_t> region_depth,
                          std::optional<LocalId> region_local,
                          std::optional<ConstValue> const_val);
    /// @brief `lookup_local`.
    /// @param name Input parameter.
    /// @return Computed result.
    ScopeLocal* lookup_local(std::string_view name) noexcept;
    /// @brief `lower_block`.
    /// @param blk Input parameter.
    /// @param label Input parameter.
    /// @param is_loop Input parameter.
    /// @param is_region Input parameter.
    /// @param region_local Input parameter.
    /// @param yields Input parameter.
    /// @return Computed result.
    std::unique_ptr<HirBlock>
    lower_block(const ast::BlockStmt* blk, std::string_view label, bool is_loop,
                bool is_region, std::optional<LocalId> region_local,
                YieldInfo* yields);

    /// @brief Type of a construct once all its `yield` statements are lowered.
    /// @param yields Input parameter.
    /// @return Computed result.
    [[nodiscard]] TypeId result_type(const YieldInfo& yields) const;

    /// @brief Lowers the value of a `yield` and settles the type it agrees on.
    /// @param value Yielded expression; may be null.
    /// @param yields Construct that receives the value.
    /// @return Lowered value.
    std::unique_ptr<HirExpr> lower_yielded(const ast::Expr* value,
                                           YieldInfo& yields);

    /// @brief `find_target_scope`.
    /// @param label Input parameter.
    /// @param must_be_loop Input parameter.
    /// @param span Input parameter.
    /// @param kw Input parameter.
    /// @return Computed result.
    std::optional<std::size_t>
    find_target_scope(std::string_view label, bool must_be_loop,
                      source::SourceSpan span, std::string_view kw);

    /// @brief Reports that the active region of a `region` block would leave it.
    /// @param span Input parameter.
    void report_active_region(source::SourceSpan span);

    /// @brief Reports @p value if it is the active region of a `region` block
    ///        (`S0039`).
    /// @return Whether it was.
    /// @param value Input parameter.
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
    /// @param what Input parameter.
    /// @param span Input parameter.
    bool require_unsafe(std::string_view what, source::SourceSpan span);

    // statements.cpp

    /// @brief `lower_stmt`.
    /// @param stmt Input parameter.
    /// @return Computed result.
    std::unique_ptr<HirStmt> lower_stmt(const ast::Stmt* stmt);

    /// @brief Lowers `const` and `var` declarations.
    /// @param s Input parameter.
    /// @param span Input parameter.
    /// @return Computed result.
    std::unique_ptr<HirStmt> lower_var_decl(const ast::VarDeclStmt& s,
                                            source::SourceSpan span);

    /// @brief Lowers `const (a, b) = pair;`.
    /// @param s Input parameter.
    /// @param span Input parameter.
    /// @return Computed result.
    std::unique_ptr<HirStmt> lower_tuple_decl(const ast::VarDeclStmt& s,
                                              source::SourceSpan span);

    /// @brief Lowers plain and compound assignment.
    /// @param s Input parameter.
    /// @param span Input parameter.
    /// @return Computed result.
    std::unique_ptr<HirStmt> lower_assign_stmt(const ast::AssignStmt& s,
                                               source::SourceSpan span);

    /// @brief Lowers `channel <- value`.
    /// @param s Input parameter.
    /// @param span Input parameter.
    /// @return Computed result.
    std::unique_ptr<HirStmt> lower_send_stmt(const ast::ChannelSendStmt& s,
                                             source::SourceSpan span);

    /// @brief Lowers `return`.
    /// @param s Input parameter.
    /// @param span Input parameter.
    /// @return Computed result.
    std::unique_ptr<HirStmt> lower_return_stmt(const ast::ReturnStmt& s,
                                               source::SourceSpan span);

    /// @brief Lowers `break`.
    /// @param s Input parameter.
    /// @param span Input parameter.
    /// @return Computed result.
    std::unique_ptr<HirStmt> lower_break_stmt(const ast::BreakStmt& s,
                                              source::SourceSpan span);

    /// @brief Lowers `continue`.
    /// @param s Input parameter.
    /// @param span Input parameter.
    /// @return Computed result.
    std::unique_ptr<HirStmt> lower_continue_stmt(const ast::ContinueStmt& s,
                                                 source::SourceSpan span);

    /// @brief Lowers `yield`.
    /// @param s Input parameter.
    /// @param span Input parameter.
    /// @return Computed result.
    std::unique_ptr<HirStmt> lower_yield_stmt(const ast::YieldStmt& s,
                                              source::SourceSpan span);

    /// @brief Lowers an expression used as a statement.
    /// @param s Input parameter.
    /// @param span Input parameter.
    /// @return Computed result.
    std::unique_ptr<HirStmt> lower_expr_stmt(const ast::ExprStmt& s,
                                             source::SourceSpan span);

    /// @brief `lower_for_stmt`.
    /// @param fs Input parameter.
    /// @param span Input parameter.
    /// @return Computed result.
    std::unique_ptr<HirStmt> lower_for_stmt(const ast::ForStmt& fs,
                                            source::SourceSpan span);

    // expressions.cpp

    /// @brief `lower_expr`.
    /// @param expr Input parameter.
    /// @param expected Input parameter.
    /// @return Computed result.
    std::unique_ptr<HirExpr> lower_expr(const ast::Expr* expr, TypeId expected);
    /// @brief `lower_expr_inner`.
    /// @param expr Input parameter.
    /// @param expected Input parameter.
    /// @return Computed result.
    std::unique_ptr<HirExpr> lower_expr_inner(const ast::Expr* expr,
                                              TypeId expected);

    /// @brief Lowers `self`.
    /// @param span Input parameter.
    /// @return Computed result.
    std::unique_ptr<HirExpr> lower_self_expr(source::SourceSpan span);

    /// @brief Lowers `value as Type`.
    /// @param e Input parameter.
    /// @param span Input parameter.
    /// @return Computed result.
    std::unique_ptr<HirExpr> lower_cast_expr(const ast::CastExpr& e,
                                             source::SourceSpan span);

    /// @brief Returns the place that a pointer leads to.
    /// @param tgt A pointer; other values give a place of the error type.
    /// @return The place, with a check of the region where it needs one.
    std::unique_ptr<HirExpr> deref(std::unique_ptr<HirExpr> tgt);

    /// @brief Lowers `target[index]`.
    /// @param e Input parameter.
    /// @param span Input parameter.
    /// @return Computed result.
    std::unique_ptr<HirExpr> lower_index_expr(const ast::IndexExpr& e,
                                              source::SourceSpan span);

    /// @brief Lowers `target[start..end]`.
    /// @param e Input parameter.
    /// @param span Input parameter.
    /// @return Computed result.
    std::unique_ptr<HirExpr> lower_slice_expr(const ast::SliceExpr& e,
                                              source::SourceSpan span);

    /// @brief Lowers `pointer.*`.
    /// @param e Input parameter.
    /// @param span Input parameter.
    /// @return Computed result.
    std::unique_ptr<HirExpr> lower_deref_expr(const ast::DerefExpr& e,
                                              source::SourceSpan span);

    /// @brief Lowers `place.&` and `place.&mut`.
    /// @param e Input parameter.
    /// @param span Input parameter.
    /// @return Computed result.
    std::unique_ptr<HirExpr> lower_addr_of_expr(const ast::AddrOfExpr& e,
                                                source::SourceSpan span);

    /// @brief Lowers `value?`.
    /// @param e Input parameter.
    /// @param span Input parameter.
    /// @return Computed result.
    std::unique_ptr<HirExpr> lower_try_expr(const ast::TryExpr& e,
                                            source::SourceSpan span);

    /// @brief Lowers an `if` expression.
    /// @param e Input parameter.
    /// @param expected Input parameter.
    /// @param span Input parameter.
    /// @return Computed result.
    std::unique_ptr<HirExpr> lower_if_expr(const ast::IfExpr& e,
                                           TypeId expected,
                                           source::SourceSpan span);

    /// @brief Lowers a labelled block used as a value.
    /// @param e Input parameter.
    /// @param expected Input parameter.
    /// @param span Input parameter.
    /// @return Computed result.
    std::unique_ptr<HirExpr> lower_block_expr(const ast::BlockExpr& e,
                                              TypeId expected,
                                              source::SourceSpan span);

    /// @brief Lowers a `region` block.
    /// @param e Input parameter.
    /// @param expected Input parameter.
    /// @param span Input parameter.
    /// @return Computed result.
    std::unique_ptr<HirExpr> lower_region_expr(const ast::RegionExpr& e,
                                               TypeId expected,
                                               source::SourceSpan span);

    /// @brief `lower_closure`.
    /// @param cl Input parameter.
    /// @param span Input parameter.
    /// @return Computed result.
    std::unique_ptr<HirExpr> lower_closure(const ast::ClosureExpr& cl,
                                           source::SourceSpan span);

    /// @brief Builds a placeholder for an expression that failed to lower.
    /// @param span Input parameter.
    /// @return Computed result.
    std::unique_ptr<HirExpr> error_expr(source::SourceSpan span);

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
    /// @param expr Input parameter.
    /// @return Computed result.
    std::unique_ptr<HirExpr> lower_name_or_value(const ast::Expr* expr);

    /// @brief `lower_ident_expr`.
    /// @param id Input parameter.
    /// @param span Input parameter.
    /// @return Computed result.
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

    /// @brief `lower_field_expr`.
    /// @param f Input parameter.
    /// @param expected Input parameter.
    /// @param span Input parameter.
    /// @return Computed result.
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
    /// @param target Input parameter.
    std::optional<std::pair<std::string, std::span<const ast::TypeNode*>>>
    resolve_static_owner(const ast::Expr* target);

    // operators.cpp

    /// @brief `lower_unary_expr`.
    /// @param u Input parameter.
    /// @param expected Input parameter.
    /// @param span Input parameter.
    /// @return Computed result.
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

    /// @brief `lower_binary_expr`.
    /// @param b Input parameter.
    /// @param expected Input parameter.
    /// @param span Input parameter.
    /// @return Computed result.
    std::unique_ptr<HirExpr> lower_binary_expr(const ast::BinaryExpr& b,
                                               TypeId expected,
                                               source::SourceSpan span);

};

} // namespace slang::sema

#endif // SLANG_LIB_SEMA_MODULE_ANALYZER_HPP
