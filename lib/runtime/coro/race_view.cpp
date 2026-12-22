/// @file
/// @brief The switch of race_view.hpp.

#include "race_view.hpp"

#ifdef SLANG_RT_RACE_DETECTOR
#include <cstdlib>

namespace slang::rt {

namespace {
// Read before `main`, so that no thread comes first and seems to be in an order with all.
const bool g_is_runtime_checked = std::getenv("SLANG_RACE_RUNTIME") != nullptr;
} // namespace

bool is_runtime_checked() noexcept { return g_is_runtime_checked; }

} // namespace slang::rt
#endif
