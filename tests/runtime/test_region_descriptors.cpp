/// @file
/// @brief Region descriptors are reused with a new generation, on any thread.

#include <catch2/catch_test_macros.hpp>

#include "slang/runtime/rt_region.h"

#include <atomic>
#include <cstdint>
#include <map>
#include <thread>
#include <vector>

namespace {

/// @brief Makes and ends @p n regions, checking that a reused descriptor
///        never carries a generation it had before.
/// @param n How many regions.
/// @return How many reuses had a stale generation; 0 when all is well.
int churn(int n)
{
    std::map<const SlangRegion*, std::uint64_t> last;
    int stale = 0;
    for (int i = 0; i < n; ++i) {
        SlangRegion* r = slang_rt_region_new();
        const std::uint64_t gen = slang_rt_region_gen(r);
        if (auto it = last.find(r); it != last.end() && gen <= it->second)
            ++stale;
        last[r] = gen;
        // The first allocation is what makes a region take memory.
        (void)slang_rt_region_alloc(r, 16, 8);
        slang_rt_region_drop(r);
    }
    return stale;
}

} // namespace

TEST_CASE("region descriptors come back with a newer generation", "[runtime][region]")
{
    CHECK(churn(1000) == 0);
}

TEST_CASE("region descriptors move between threads without going stale",
          "[runtime][region]")
{
    // More than a thread keeps, so descriptors go back to the shared list and
    // other threads take them.
    std::atomic<int> stale{0};
    std::vector<std::thread> threads;
    for (int t = 0; t < 4; ++t)
        threads.emplace_back([&stale] { stale += churn(500); });
    for (auto& th : threads)
        th.join();
    CHECK(stale == 0);
    CHECK(churn(500) == 0);
}
