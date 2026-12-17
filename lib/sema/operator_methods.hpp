/// @file
/// @brief Operators that types define, and the comparisons they get for free.

#ifndef SLANG_LIB_SEMA_OPERATOR_METHODS_HPP
#define SLANG_LIB_SEMA_OPERATOR_METHODS_HPP

#include "module_analyzer.hpp"

#include <cstdint>
#include <memory>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace slang::sema {

/// @brief Answers what `==`, `<`, `+` and so on mean for a type.
///
/// Arithmetic becomes a call of the method. A comparison stays an operator in the
/// HIR: the code generator compares part by part, and calls the methods of the
/// parts that have one.
class OperatorMethods {
public:
    /// @brief Works on the module under analysis.
    /// @param analyzer The analysis; outlives this object.
    explicit OperatorMethods(ModuleAnalyzer& analyzer) : sema_(analyzer) {}

    /// @brief Reports an operator method of a wrong form (`S0060`).
    /// @param sig Any method, with its types resolved.
    void check_signature(const FnSig& sig);

    /// @brief Reports `@[derive(Ord)]` on a type with a part that has no order
    ///        (`S0052`).
    /// @param decls Structs or enums that are not generic, by canonical name.
    /// @param types Their types, by canonical name.
    template <typename Decls, typename Types>
    void check_derived(const Decls& decls, const Types& types)
    {
        for (const auto& [name, decl] : decls) {
            const auto mark = derive_mark(decl->attrs);
            if (mark == nullptr || !decl->generics.empty())
                continue;
            if (!is_ordered(types.at(name)))
                report_underived(types.at(name), mark->span);
        }
    }

    /// @brief Returns whether `==` is defined for two values of a type.
    /// @param type Any type.
    /// @return `true` for a type that meets `Eq`.
    [[nodiscard]] bool is_equatable(TypeId type);

    /// @brief Returns whether `<=>` is defined for two values of a type.
    /// @param type Any type.
    /// @return `true` for a type that meets `Ord`.
    [[nodiscard]] bool is_ordered(TypeId type);

    /// @brief Says how to make an operator work for a type that has none.
    /// @param op The operator.
    /// @param type Type of both operands.
    /// @return A hint, or an empty string.
    [[nodiscard]] std::string hint(ast::BinaryOp op, TypeId type);

    /// @brief Lowers an operator that is a method of the type on its left.
    /// @param op The operator.
    /// @param lhs Left operand; taken when there is such a method.
    /// @param rhs Right operand; likewise.
    /// @param span The expression.
    /// @return The call, or null when the operator is not a method.
    std::unique_ptr<HirExpr> lower_binary(ast::BinaryOp op,
                                          std::unique_ptr<HirExpr>& lhs,
                                          std::unique_ptr<HirExpr>& rhs,
                                          source::SourceSpan span);

    /// @brief Lowers `-a` or `~a` where it is a method.
    /// @param op The operator.
    /// @param operand Its operand; taken when there is such a method.
    /// @param span The expression.
    /// @return The call, or null when the operator is not a method.
    std::unique_ptr<HirExpr> lower_unary(ast::UnaryOp op,
                                         std::unique_ptr<HirExpr>& operand,
                                         source::SourceSpan span);

    /// @brief Lowers `a += b` where `op +=` or `op +` is a method.
    /// @param s The statement as written.
    /// @param target Lowered `a`; taken when there is such a method.
    /// @param value Lowered `b`; likewise.
    /// @param span The statement.
    /// @return What to do, or null when the operator is not a method.
    std::unique_ptr<HirStmt> lower_assign(const ast::AssignStmt& s,
                                          std::unique_ptr<HirExpr>& target,
                                          std::unique_ptr<HirExpr>& value,
                                          source::SourceSpan span);

private:
    /// @brief A method of a type for one operator.
    struct Method {
        bool is_declared = false; ///< The type writes one.
        std::string name = {};    ///< Its canonical name; empty when the type
                                  ///< parameters lack what it asks for.
    };

    /// @brief What comparing a type by its parts asks of each of them.
    enum class Need : std::uint8_t { Equal, Order };

    /// @brief Finds the `derive` mark.
    static const ast::Attribute* derive_mark(std::span<const ast::Attribute> attrs);

    /// @brief Reports one wrong `@[derive(Ord)]`.
    void report_underived(TypeId type, source::SourceSpan span);

    /// @brief Looks up an operator of a struct or an enum.
    /// @param type Any type.
    /// @param name Internal name, such as `op ==`.
    /// @return What was found. Its body is compiled from now on.
    Method find(TypeId type, std::string_view name);

    /// @brief Implements is_equatable() and is_ordered().
    /// @param seen Types already looked at, to end in a recursive one.
    bool meets(TypeId type, Need need, std::set<TypeId>& seen);

    /// @brief Returns the types that a value consists of.
    [[nodiscard]] std::vector<TypeId> parts_of(TypeId type) const;

    /// @brief Returns whether comparing the fields would mislead: an address
    ///        stands for a content, or another coroutine changes them.
    [[nodiscard]] bool hides_content(TypeId type) const;

    /// @brief Lends a place, or a value that lives to the end of the statement.
    std::unique_ptr<HirExpr> lend(std::unique_ptr<HirExpr> place, bool is_mut);

    /// @brief Calls an operator method.
    std::unique_ptr<HirExpr> call(const std::string& method,
                                  std::vector<std::unique_ptr<HirExpr>> args,
                                  source::SourceSpan span);

    ModuleAnalyzer& sema_; ///< The analysis.
};

} // namespace slang::sema

#endif // SLANG_LIB_SEMA_OPERATOR_METHODS_HPP
