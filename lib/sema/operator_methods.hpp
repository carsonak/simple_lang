/// @file
/// @brief Operators that types define, and the comparisons they get for free.

#ifndef SLANG_LIB_SEMA_OPERATOR_METHODS_HPP
#define SLANG_LIB_SEMA_OPERATOR_METHODS_HPP

#include "module_analyzer.hpp"

#include <cstdint>
#include <memory>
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
    ///        (`S0052`), and comparisons of a type that has `op borrow`
    ///        (`S0061`).
    /// @param decls Structs or enums, by canonical name.
    /// @param types Types of those that are not generic, by canonical name.
    template <typename Decls, typename Types>
    void check_declared(const Decls& decls, const Types& types)
    {
        for (const auto& [name, decl] : decls) {
            check_borrowed(name, decl->methods);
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

    /// @brief Returns whether values of a type can be keys of a hash map.
    /// @param type Any type.
    /// @return `true` for a type that meets `Hash`.
    [[nodiscard]] bool is_hashable(TypeId type);

    /// @brief Returns the type that stands for another one in comparisons.
    /// @param type Any type.
    /// @return What its `op borrow` returns, or @p type itself.
    [[nodiscard]] TypeId borrowed_type(TypeId type);

    /// @brief Turns a value into its borrowed_type().
    /// @param value Any value.
    /// @return A call of `op borrow`, or @p value itself.
    std::unique_ptr<HirExpr> borrowed(std::unique_ptr<HirExpr> value);

    /// @brief Returns what `core.Lent![K]` is: how a key is given to a lookup.
    /// @param key Type of the key.
    /// @return @p key when it can be copied, else its borrowed type, else a
    ///         pointer to it.
    [[nodiscard]] TypeId lent_type(TypeId key);

    /// @brief Returns what the `next` of a type hands out.
    /// @param type Any type.
    /// @param is_offered An `op iter` returns the type, so it does not matter
    ///        whether `next` is `pub`.
    /// @return The `T` of `next(self: *mut Self) -> Option![T]`, or the invalid
    ///         type when there is no such method.
    [[nodiscard]] TypeId item_of(TypeId type, bool is_offered);

    /// @brief Says why a type does not meet `Hash`.
    /// @param type The type.
    /// @return A hint.
    [[nodiscard]] std::string hash_hint(TypeId type);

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

    /// @brief Lowers the part of `target[...]` before the brackets.
    ///
    /// Like fields and methods, the brackets look through one pointer, and inside
    /// a type with `op deref`.
    /// @param expr Expression as written.
    /// @param brackets Operator that is looked for, `op []` or `op [..]`.
    /// @return The container as a place.
    std::unique_ptr<HirExpr> lower_container(const ast::Expr* expr,
                                             std::string_view brackets);

    /// @brief Follows `op deref` once, for a member that the type itself lacks.
    /// @param value Such as a guard; taken only when the result is not null.
    /// @param member Field or method that is looked for.
    /// @param span Span of @p value.
    /// @return What @p value leads to; null when its type has that member, or no
    ///         `op deref`.
    std::unique_ptr<HirExpr> look_inside(std::unique_ptr<HirExpr>& value,
                                         std::string_view member,
                                         source::SourceSpan span);

    /// @brief Lowers `target[index]` for a type with `op []`.
    /// @param target The container, taken only when there is such an operator.
    /// @param index Index or key as written.
    /// @param span Whole expression.
    /// @return The element as a place to read, or null without the operator.
    std::unique_ptr<HirExpr> lower_index(std::unique_ptr<HirExpr>& target,
                                         const ast::Expr* index,
                                         source::SourceSpan span);

    /// @brief Tells whether `target[..]` gives elements of a slice type.
    /// @param target Type of the container.
    /// @param slice Slice type; whether it allows changes does not matter.
    /// @return False also when @p target has no such operator.
    [[nodiscard]] bool gives_slice(TypeId target, TypeId slice);

    /// @brief Lowers `target[from..to]` for a type with `op [..]`.
    /// @param target The container, taken only when there is such an operator.
    /// @param range Expression as written; an open end is 0 or `target.len()`.
    /// @param span Whole expression.
    /// @return The slice for reading, or null without the operator.
    std::unique_ptr<HirExpr> lower_slice(std::unique_ptr<HirExpr>& target,
                                         const ast::SliceExpr& range,
                                         source::SourceSpan span);

    /// @brief Lowers what `target` leads to for a type with `op deref`.
    /// @param target Such as a guard, taken only when there is such an operator.
    /// @param span Whole expression.
    /// @return The value as a place to read, or null without the operator.
    std::unique_ptr<HirExpr> lower_deref(std::unique_ptr<HirExpr>& target,
                                         source::SourceSpan span);

    /// @brief Makes an expression that will be changed use the operators that
    ///        allow it: `op []mut`, `op [..]mut` and `op deref_mut`.
    ///
    /// Without such an operator it stays as it is, and the type check rejects it.
    /// @param place Place that is assigned to or lent with `.&mut`, or a slice
    ///        that has to be a `[]mut`.
    void make_writable(HirExpr& place);

    /// @brief Returns whether finding a place calls an operator of a type.
    /// @param place Place or slice.
    /// @return `true` for `v[0].name` with a `Vec`.
    [[nodiscard]] static bool calls_operator(const HirExpr& place);

    /// @brief Returns which reading operator of a pair a call uses.
    /// @param call Any call.
    /// @return `op []`, `op [..]`, `op deref`, or nothing.
    [[nodiscard]] static std::string_view reading_operator(const HirCall& call);

    /// @brief Returns the operator that allows changes beside one that reads.
    /// @param reads Such as `op []`.
    /// @return Such as `op []mut`; nothing for other names.
    [[nodiscard]] static std::string_view writing_operator(std::string_view reads);

    /// @brief Returns the operator that reads beside one that allows changes.
    /// @param writes Such as `op []mut`.
    /// @return Such as `op []`; nothing for other names.
    [[nodiscard]] static std::string_view read_by(std::string_view writes);

    /// @brief A method of a type for one operator.
    struct Method {
        bool is_declared = false; ///< The type writes one.
        std::string name = {};    ///< Its canonical name; empty when the type
                                  ///< parameters lack what it asks for.
    };

    /// @brief Looks up an operator of a struct or an enum.
    /// @param type Any type.
    /// @param name Internal name, such as `op ==`.
    /// @return What was found. Its body is compiled from now on.
    Method find(TypeId type, std::string_view name);

    /// @brief Lends a place, or a value that lives to the end of the statement.
    /// @param place Place expression to borrow.
    /// @param is_mut `true` for a mutable borrow.
    /// @return Borrowed pointer expression.
    std::unique_ptr<HirExpr> lend(std::unique_ptr<HirExpr> place, bool is_mut);

    /// @brief Calls an operator method.
    /// @param method Canonical method name.
    /// @param args Lowered call arguments.
    /// @param span Source span of the call.
    /// @return Lowered call expression.
    std::unique_ptr<HirExpr> call(const std::string& method,
                                  std::vector<std::unique_ptr<HirExpr>> args,
                                  source::SourceSpan span);

private:

    /// @brief What comparing a type by its parts asks of each of them.
    enum class Need : std::uint8_t { Equal, Order, Hash };

    /// @brief Finds the `derive` mark.
    static const ast::Attribute* derive_mark(std::span<const ast::Attribute> attrs);

    /// @brief Reports one wrong `@[derive(Ord)]`.
    void report_underived(TypeId type, source::SourceSpan span);

    /// @brief Reports `op ==` and its like on a type with `op borrow`.
    void check_borrowed(const std::string& type,
                        std::span<const ast::FunDecl* const> methods);

    /// @brief Returns the type of a method's result, if the type has the method.
    TypeId result_of(const Method& method) const;

    /// @brief Implements is_equatable(), is_ordered(), and is_hashable().
    bool meets(TypeId type, Need need);

    /// @brief Implements meets() for a type that has parts or operators.
    bool meets_by_parts(TypeId type, Need need);

    /// @brief Says why a type lacks something.
    std::string why_not(TypeId type, Need need);

    /// @brief Returns the types that a value consists of.
    [[nodiscard]] std::vector<TypeId> parts_of(TypeId type) const;

    /// @brief Returns whether comparing the fields would mislead: an address
    ///        stands for a content, or another coroutine changes them.
    [[nodiscard]] bool hides_content(TypeId type) const;

    /// @brief Returns what a pointer leads to, as a place.
    /// @param value Result of an operator.
    /// @return The place; @p value itself when its declaration is wrong.
    std::unique_ptr<HirExpr> pointed_at(std::unique_ptr<HirExpr> value);

    /// @brief Lowers an index, as for an array of any integer type.
    /// @param index Index or key as written.
    /// @param wanted Type that the operator takes.
    /// @return The value, of type @p wanted if it can be.
    std::unique_ptr<HirExpr> lower_position(const ast::Expr* index, TypeId wanted);

    ModuleAnalyzer& sema_; ///< The analysis.
};

} // namespace slang::sema

#endif // SLANG_LIB_SEMA_OPERATOR_METHODS_HPP
