/// @file
/// @brief Class behind find_broken_rule(). The rules are in `docs/hir.md`.

#pragma once

#include "slang/hir/expressions.hpp"
#include "slang/hir/module.hpp"
#include "slang/support/format.hpp"

#include <cstddef>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <type_traits>
#include <unordered_map>
#include <variant>
#include <vector>

namespace slang::hir {

/// @brief Walks a module and remembers the first broken rule.
class Verifier {
public:
    /// @brief Prepares the check.
    /// @param mod Module to check.
    explicit Verifier(const HirModule& mod) : mod_(mod) {}

    /// @brief Checks the whole module.
    /// @return The first broken rule, or nothing.
    std::optional<std::string> run();

private:
    /// @brief Construct that `yield`, `break` or `continue` may leave.
    struct Frame {
        std::string_view label;
        bool is_loop = false;
        TypeId type = kInvalidTypeId; ///< Of the value that `yield` gives.
        bool is_left = false;         ///< Something jumps to its end.
    };

    /// @brief Remembers a broken rule, if it is the first.
    /// @param rule Its number.
    /// @param what What breaks it.
    /// @param span Where.
    void broken(std::string_view rule, std::string_view what,
                source::SourceSpan span);

    // Types

    template <typename Kind> const Kind* as(TypeId type) const
    {
        return type != kInvalidTypeId
                   ? std::get_if<Kind>(&mod_.types.get(type).kind)
                   : nullptr;
    }

    std::string name(TypeId type) const { return mod_.types.to_string(type); }

    /// @brief Checks rule T1: the type is known and has values while the
    ///        program runs.
    void check_type(TypeId type, source::SourceSpan span);

    /// @brief Returns whether a value of one type can stand where another is
    ///        wanted: rule T2.
    bool fits(TypeId value, TypeId wanted) const;

    /// @brief Checks rule T2 for a value.
    void expect(const HirExpr* value, TypeId wanted, std::string_view what);

    /// @brief Checks rule O1: a value that is handed over is not still owned by
    ///        the place that it came from.
    void expect_owned(const HirExpr* value, std::string_view what);

    bool needs_drop(TypeId type);

    // Functions and their locals

    void check_function(const HirFunction& fn);

    /// @brief Returns whether an expression of this type gives a value.
    bool has_values(TypeId type) const;

    /// @brief Starts the life of a local: rules L1 and L2.
    void define(LocalId id, source::SourceSpan span);

    void end_scope(std::size_t mark);

    // Statements

    void visit_block(const HirBlock* block);

    void visit_stmt(const HirLocalInit& s, source::SourceSpan span);

    void visit_stmt(const HirAssign& s, source::SourceSpan span);

    void visit_stmt(const HirChanSend& s, source::SourceSpan span);

    void check_sent(const HirExpr* channel, const HirExpr* value,
                    source::SourceSpan span);

    void visit_stmt(const HirReturn& s, source::SourceSpan span);

    void visit_stmt(const HirBreak& s, source::SourceSpan span);

    void visit_stmt(const HirContinue& s, source::SourceSpan span);

    void visit_stmt(const HirYield& s, source::SourceSpan span);

    /// @brief Finds what a jump leaves: rule J1.
    Frame* find_frame(std::string_view label, bool to_loop, std::string_view jump,
                      source::SourceSpan span);

    void visit_stmt(const HirExprStmt& s, source::SourceSpan span);

    void visit_stmt(const HirBlock& s, source::SourceSpan) { visit_block(&s); }

    void visit_stmt(const HirFor& f, source::SourceSpan span);

    /// @brief Checks what a `for x <- ...` goes through: rule E2.
    void check_range(const HirFor& f, source::SourceSpan span);

    // Expressions

    /// @brief Checks an expression that must be there.
    void visit(const HirExpr* expr, std::string_view what, source::SourceSpan near);

    void visit_all(const std::vector<std::unique_ptr<HirExpr>>& exprs,
                   std::string_view what, source::SourceSpan near);

    /// @brief Visits blocks of which one runs, and which may give a value.
    /// @param blocks The alternatives.
    /// @param label Label of the construct.
    /// @param expr The construct.
    /// @param may_skip No block may run at all.
    void visit_blocks(const std::vector<const HirBlock*>& blocks,
                      std::string_view label, const HirExpr& expr,
                      bool may_skip = false);

    template <typename T> void check(const T&, const HirExpr& expr)
    {
        static_assert(
            std::is_same_v<T, HirIntLit> || std::is_same_v<T, HirFloatLit> ||
            std::is_same_v<T, HirCharLit> || std::is_same_v<T, HirStringLit> ||
            std::is_same_v<T, HirBoolLit>);
        const TypeTable& types = mod_.types;
        bool is_right = false;
        if constexpr (std::is_same_v<T, HirIntLit>)
            is_right = types.is_numeric(expr.type);
        else if constexpr (std::is_same_v<T, HirFloatLit>)
            is_right = types.is_float(expr.type) || expr.type == types.bigrat_ty();
        else if constexpr (std::is_same_v<T, HirCharLit>)
            is_right = expr.type == types.char_ty();
        else if constexpr (std::is_same_v<T, HirStringLit>)
            is_right = expr.type == types.str_ty();
        else
            is_right = expr.type == types.bool_ty();
        if (!is_right)
            broken("E3",
                   support::format("a literal of type '{}'", name(expr.type)),
                   expr.span);
    }

    void check(const HirLocalRef& e, const HirExpr& expr);

    void check(const HirGlobalRef& e, const HirExpr& expr);
    void check(const HirArgumentRef& e, const HirExpr& expr);

    void check(const HirUnary& e, const HirExpr& expr);

    void check(const HirBinary& e, const HirExpr& expr);

    void check(const HirCast& e, const HirExpr& expr);

    void check(const HirCall& e, const HirExpr& expr);

    void check(const HirIndex& e, const HirExpr& expr);

    void expect_integer(const HirExpr* index);

    void check(const HirSlice& e, const HirExpr& expr);

    void check(const HirField& e, const HirExpr& expr);

    void check(const HirDeref& e, const HirExpr& expr);

    void check(const HirAddrOf& e, const HirExpr& expr);

    void check(const HirTry& e, const HirExpr& expr);

    /// @brief Checks rule B2: every part is evaluated once.
    void check_order(const std::vector<std::uint32_t>& order, std::size_t count,
                     const HirExpr& expr);

    /// @brief Checks the parts of a literal: their number and types.
    void check_parts(const std::vector<std::unique_ptr<HirExpr>>& parts,
                     const std::vector<TypeId>& types, const HirExpr& expr);

    void check(const HirStructLit& e, const HirExpr& expr);

    void check(const HirEnumLit& e, const HirExpr& expr);

    void check(const HirArrayLit& e, const HirExpr& expr);

    void check(const HirTupleLit& e, const HirExpr& expr);

    void check(const HirFormatExpr& e, const HirExpr& expr);

    void check(const HirClosure& e, const HirExpr& expr);

    void check(const HirIf& e, const HirExpr& expr);

    void check(const HirMatch& e, const HirExpr& expr);

    /// @brief Checks rule M1: some arm fits every value.
    void check_covered(const HirMatch& e, source::SourceSpan span);

    /// @brief Starts the names of an arm: rule M2.
    void check_bindings(const HirMatchArm& arm, const HirExpr& scrutinee);

    void check(const HirSelect& e, const HirExpr& expr);

    void check(const HirBoxAny& e, const HirExpr& expr);
    void check(const HirInterfaceValue& e, const HirExpr& expr);

    void check(const HirUnionWrap& e, const HirExpr& expr);

    void check(const HirBlockExpr& e, const HirExpr& expr);

    void check(const HirRegionExpr& e, const HirExpr& expr);

    const HirModule& mod_;
    std::optional<std::string> broken_;
    std::unordered_map<std::string_view, const HirFunction*> functions_;
    std::set<std::string_view> constants_;
    std::set<TypeId> checked_types_;
    std::unordered_map<TypeId, bool> needs_drop_;

    const HirFunction* fn_ = nullptr;
    std::vector<bool> is_defined_;  ///< Per local: it is in reach here.
    std::vector<LocalId> declared_; ///< Locals in reach, in order.
    std::vector<Frame> frames_;
    std::vector<const HirCall*> calls_; ///< Those around the expression.
    bool is_reachable_ = true;
};

} // namespace slang::hir
