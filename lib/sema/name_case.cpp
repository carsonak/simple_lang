/// @file
/// @brief Implementation of the checks of name cases.

#include "name_case.hpp"

#include <cctype>
#include <span>
#include <variant>
#include <vector>
#include "slang/ast/declarations.hpp"

namespace slang::sema {

namespace {

/// @brief Tells whether a character is an upper-case ASCII letter.
/// @param c The character.
/// @return `true` for `A` to `Z`.
bool upper(char c) { return c >= 'A' && c <= 'Z'; }

/// @brief Tells whether a character is a lower-case ASCII letter or a digit.
/// @param c The character.
/// @return `true` for `a` to `z` and `0` to `9`.
bool lower_or_digit(char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'); }

/// @brief Splits a name into lower-case words.
/// @param name The name without leading underscores.
/// @return Its words.
std::vector<std::string> words_of(std::string_view name)
{
    std::vector<std::string> words;
    std::string word;
    for (std::size_t i = 0; i < name.size(); ++i) {
        const char c = name[i];
        if (c == '_') {
            if (!word.empty())
                words.push_back(std::move(word));
            word.clear();
            continue;
        }
        const bool starts = upper(c) && !word.empty() &&
                            (lower_or_digit(name[i - 1]) ||
                             (i + 1 < name.size() && name[i + 1] >= 'a' &&
                              name[i + 1] <= 'z'));
        if (starts) {
            words.push_back(std::move(word));
            word.clear();
        }
        word += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    if (!word.empty())
        words.push_back(std::move(word));
    return words;
}

/// @brief Tells whether a name is an identifier, as opposed to one the
///        compiler makes or an operator.
/// @param name The name.
/// @return `true` when it has only letters, digits and `_`.
bool is_identifier(std::string_view name)
{
    if (name.empty())
        return false;
    for (const char c : name)
        if (!upper(c) && !lower_or_digit(c) && c != '_')
            return false;
    return true;
}

/// @brief Checks one name.
/// @param name The name.
/// @param wanted Its case.
/// @param span Where it is declared.
/// @param report Receives a name in the wrong case.
void check(std::string_view name, NameCase wanted, source::SourceSpan span,
           const CaseReport& report)
{
    if (is_identifier(name) && respell(name, wanted) != name)
        report(name, wanted, span);
}

/// @brief Checks type parameters.
/// @param generics The parameters.
/// @param report Receives a name in the wrong case.
void check_generics(std::span<const ast::GenericParam> generics,
                    const CaseReport& report)
{
    for (const auto& g : generics)
        check(g.name, NameCase::Pascal, g.span, report);
}

/// @brief Checks a function or method and its type parameters.
/// @param fn The declaration.
/// @param report Receives a name in the wrong case.
void check_function(const ast::FunDecl& fn, const CaseReport& report)
{
    if (fn.is_extern)
        return;
    check(fn.name, NameCase::Snake, fn.span, report);
    check_generics(fn.generics, report);
}

} // namespace

std::string respell(std::string_view name, NameCase wanted)
{
    // Underscores around a name say something of their own: `_unused`,
    // `type_` beside a keyword.
    std::string out;
    std::string trailing;
    while (!name.empty() && name.front() == '_') {
        out += '_';
        name.remove_prefix(1);
    }
    while (!name.empty() && name.back() == '_') {
        trailing += '_';
        name.remove_suffix(1);
    }
    const auto words = words_of(name);
    for (std::size_t i = 0; i < words.size(); ++i) {
        std::string word = words[i];
        if (wanted == NameCase::Pascal) {
            word[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(word[0])));
        } else {
            if (i > 0)
                out += '_';
            if (wanted == NameCase::UpperSnake)
                for (auto& c : word)
                    c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
        }
        out += word;
    }
    return out + trailing;
}

std::string_view to_string(NameCase c) noexcept
{
    switch (c) {
    case NameCase::Pascal: return "PascalCase";
    case NameCase::Snake: return "snake_case";
    case NameCase::UpperSnake: return "UPPER_SNAKE_CASE";
    }
    return "snake_case";
}

void check_name_cases(const ast::Program& program, const CaseReport& report)
{
    for (const ast::Item* item : program.items) {
        std::visit(
            [&report](const auto& decl) {
                using D = std::decay_t<decltype(decl)>;
                if constexpr (std::is_same_v<D, ast::FunDecl>) {
                    check_function(decl, report);
                } else if constexpr (std::is_same_v<D, ast::ConstDecl>) {
                    check(decl.name, NameCase::UpperSnake, decl.span, report);
                } else {
                    check(decl.name, NameCase::Pascal, decl.span, report);
                    check_generics(decl.generics, report);
                    if constexpr (std::is_same_v<D, ast::StructDecl>) {
                        for (const auto& f : decl.fields)
                            check(f.name, NameCase::Snake, f.span, report);
                    }
                    if constexpr (std::is_same_v<D, ast::EnumDecl>) {
                        for (const auto& v : decl.variants)
                            check(v.name, NameCase::Pascal, v.span, report);
                    }
                    if constexpr (!std::is_same_v<D, ast::TypeAliasDecl>) {
                        for (const ast::FunDecl* m : decl.methods)
                            check_function(*m, report);
                    }
                }
            },
            item->kind);
    }
}

} // namespace slang::sema
