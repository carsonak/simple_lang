/// @file
/// @brief Implementation of Closest and edit_distance.

#include "slang/support/spelling.hpp"

#include <algorithm>
#include <vector>

namespace slang::support {

std::size_t edit_distance(std::string_view a, std::string_view b)
{
    // Three rows of the usual table suffice: a swap looks two rows back.
    std::vector<std::size_t> before(b.size() + 1);
    std::vector<std::size_t> above(b.size() + 1);
    std::vector<std::size_t> row(b.size() + 1);
    for (std::size_t j = 0; j <= b.size(); ++j)
        above[j] = j;
    for (std::size_t i = 1; i <= a.size(); ++i) {
        row[0] = i;
        for (std::size_t j = 1; j <= b.size(); ++j) {
            const std::size_t cost = a[i - 1] == b[j - 1] ? 0 : 1;
            row[j] = std::min({above[j] + 1, row[j - 1] + 1, above[j - 1] + cost});
            if (i > 1 && j > 1 && a[i - 1] == b[j - 2] && a[i - 2] == b[j - 1])
                row[j] = std::min(row[j], before[j - 2] + 1);
        }
        std::swap(before, above);
        std::swap(above, row);
    }
    return above[b.size()];
}

void Closest::offer(std::string_view name)
{
    if (name == word_ || name.empty() || word_.empty())
        return;
    const std::size_t limit = word_.size() <= 3 ? 1 : 2;
    const std::size_t distance = edit_distance(word_, name);
    if (distance > limit)
        return;
    if (!best_.empty()) {
        // A slip rarely hits the first letter: among equally near names, one
        // that starts like the word wins over one that does not.
        const bool starts_alike = name.front() == word_.front();
        const bool best_starts_alike = best_.front() == word_.front();
        if (distance > best_distance_ ||
            (distance == best_distance_ && (best_starts_alike || !starts_alike)))
            return;
    }
    best_ = name;
    best_distance_ = distance;
}

std::string Closest::hint() const
{
    return best_.empty() ? std::string{} : "did you mean '" + best_ + "'?";
}

} // namespace slang::support
