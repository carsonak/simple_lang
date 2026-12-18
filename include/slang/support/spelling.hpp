/// @file
/// @brief Finds the name that a misspelled one was probably meant to be.

#ifndef SLANG_SUPPORT_SPELLING_HPP
#define SLANG_SUPPORT_SPELLING_HPP

#include <cstddef>
#include <string>
#include <string_view>

namespace slang::support {

/// @brief Collects names and keeps the one nearest to a misspelled word.
///
/// Distance counts inserted, removed, replaced and swapped neighbouring
/// characters. A name is offered only when it is near enough to be a slip:
/// one step for words of up to three characters, two for longer ones.
class Closest {
public:
    /// @brief Starts looking for names near @p word.
    /// @param word The name as written, which names nothing.
    explicit Closest(std::string_view word) : word_(word) {}

    /// @brief Considers @p name; of equally near names the first stays, unless
    ///        only a later one starts with the word's first letter.
    /// @param name A name that exists where @p word was written.
    void offer(std::string_view name);

    /// @brief Gives the nearest name offered.
    /// @return The name, or an empty string when none is near enough.
    [[nodiscard]] const std::string& best() const noexcept { return best_; }

    /// @brief Gives a hint that names the nearest name.
    /// @return `did you mean 'name'?`, or an empty string.
    [[nodiscard]] std::string hint() const;

private:
    std::string word_;          ///< The misspelled name.
    std::string best_;          ///< Nearest name so far.
    std::size_t best_distance_ = 0; ///< Its distance, once a name is kept.
};

/// @brief Counts the edits that turn @p a into @p b.
/// @param a First word.
/// @param b Second word.
/// @return Insertions, removals, replacements and swaps of neighbours.
[[nodiscard]] std::size_t edit_distance(std::string_view a, std::string_view b);

} // namespace slang::support

#endif // SLANG_SUPPORT_SPELLING_HPP
