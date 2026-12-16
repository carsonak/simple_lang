/// @file
/// @brief Implementation of the shared formatting function.

#include "slang/support/format.hpp"

namespace slang::support {

std::string vformat(std::string_view text, std::format_args args)
{
    return std::vformat(text, args);
}

} // namespace slang::support
