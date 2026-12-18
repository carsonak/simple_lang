/// @file
/// @brief What a written name stands for, and who may use it.

#ifndef SLANG_LIB_SEMA_NAME_LOOKUP_HPP
#define SLANG_LIB_SEMA_NAME_LOOKUP_HPP

#include "analyzer_state.hpp"

#include <cstdint>
#include <string>
#include <string_view>

namespace slang::sema {

using diag::Code;

/// @brief Finds names and checks that the current module may use them.
///
/// A module sees all of its own names, whichever file they are in. Of another
/// module it sees what is marked `pub`.
struct NameLookup : AnalyzerState {
    using AnalyzerState::AnalyzerState;

    /// @brief What a program does with a field.
    enum class FieldUse : std::uint8_t {
        Access,  ///< `value.field`.
        Literal, ///< `Type.{ field: ... }`.
    };

    /// @brief Puts a module before a name.
    /// @param prefix Full module name; empty for the program itself.
    /// @param name Name as written.
    /// @return The qualified name.
    [[nodiscard]] std::string qualify_name(std::string_view prefix,
                                           std::string_view name) const;

    /// @brief Finds what a name without a module stands for.
    /// @param name Name as written.
    /// @return Qualified name of the item, or `name` when there is none.
    [[nodiscard]] std::string
    resolve_local_or_qualified(std::string_view name) const;

    /// @brief Finds the module that a name stands for.
    /// @param name Name as written.
    /// @param span Where it is written, which decides whose imports count.
    /// @return Full module name, or null when the file imports no such name.
    [[nodiscard]] const std::string* find_import(std::string_view name,
                                                 source::SourceSpan span) const;

    /// @brief Names an item of an imported module; an error when it is private.
    /// @param module Full module name.
    /// @param name Item as written after the module.
    /// @param span Where it is written.
    /// @return Its qualified name, whether or not there is such an item.
    std::string imported_item(const std::string& module, std::string_view name,
                              source::SourceSpan span);

    /// @brief Reports a call of another module's private method.
    /// @param method Signature of the function called.
    /// @param span Where it is called.
    void require_visible_method(const FnSig& method, source::SourceSpan span);

    /// @brief Reports a use of another module's private field.
    /// @param owner Struct with the field.
    /// @param field The field.
    /// @param span Where it is used.
    /// @param use What is done with it, for the hint.
    void require_visible_field(const HirStruct& owner,
                               const HirStructField& field,
                               source::SourceSpan span, FieldUse use);

    /// @brief Reports an error once, however often a generic body is lowered.
    /// @param code Error code.
    /// @param message What is wrong.
    /// @param span Where.
    /// @param hint What to do about it; may be empty.
    void report_once(Code code, std::string message, source::SourceSpan span,
                     std::string hint = {});

    /// @brief Finds a name in reach that an unknown one was perhaps meant to be.
    /// @param name The name as written, which names nothing.
    /// @param span Where it is written, which decides whose imports count.
    /// @return A hint such as `did you mean 'count'?`, or an empty string.
    [[nodiscard]] std::string near_name(std::string_view name,
                                        source::SourceSpan span) const;

    /// @brief Finds a field or method of a type near a misspelled one.
    /// @param owner Type whose member was asked for; a pointer is looked through.
    /// @param member The member as written.
    /// @return A hint such as `did you mean 'push'?`, or an empty string.
    [[nodiscard]] std::string near_member(TypeId owner,
                                          std::string_view member) const;

    /// @brief Finds an item of a module or a type near a misspelled one.
    /// @param owner Qualified name of the module or type, such as `std.json`.
    /// @param member The item as written after the dot.
    /// @return A hint such as `did you mean 'parse'?`, or an empty string.
    [[nodiscard]] std::string near_item(const std::string& owner,
                                        std::string_view member) const;

    /// @brief Finds a type in reach near a misspelled type name.
    /// @param name The type as written, which names nothing.
    /// @param span Where it is written, which decides whose imports count.
    /// @return A hint such as `did you mean 'Point'?`, or an empty string.
    [[nodiscard]] std::string near_type(std::string_view name,
                                        source::SourceSpan span) const;

private:
    /// @brief Tells whether an item is declared without `pub`.
    /// @param name Its qualified name.
    [[nodiscard]] bool is_private_item(const std::string& name) const;
};

} // namespace slang::sema

#endif // SLANG_LIB_SEMA_NAME_LOOKUP_HPP
