/// @file
/// @brief The pages of `docs/errors`, built into the compiler.

#include <algorithm>
#include <array>
#include <ostream>

#include "slang/diag/codes.hpp"

namespace slang::diag {

namespace {

/// @brief The page of one code.
struct ErrorPage {
    Code code;             ///< What it explains.
    std::string_view text; ///< Markdown, as in `docs/errors`.
};

/// Sorted by the name of the code; generated when the compiler is built.
constexpr std::array kPages{
/// @cond
#include "error_pages.inc"
/// @endcond
};

} // namespace

std::string_view error_page(Code code) noexcept
{
    const auto it = std::ranges::find(kPages, code, &ErrorPage::code);
    return it == kPages.end() ? std::string_view{} : it->text;
}

void explain(Code code, std::ostream& out)
{
    std::string_view rest = error_page(code);
    bool in_block = false;
    while (!rest.empty()) {
        const std::size_t end = std::min(rest.find('\n'), rest.size());
        std::string_view line = rest.substr(0, end);
        rest.remove_prefix(std::min(end + 1, rest.size()));
        if (line.starts_with("```")) {
            in_block = !in_block;
            // The marks of a block are for the tests; say what they mean.
            if (line.contains("reject=") || line.contains("trap="))
                out << "Wrong:\n\n";
            else if (line.starts_with("```slang"))
                out << "Right:\n\n";
            else if (in_block)
                out << "Output:\n\n";
            continue;
        }
        if (!in_block && line.starts_with("# "))
            line.remove_prefix(2);
        if (in_block && !line.empty())
            out << "    ";
        out << line << '\n';
    }
}

} // namespace slang::diag
