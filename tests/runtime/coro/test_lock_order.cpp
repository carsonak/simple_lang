/// @file
/// @brief Which orders of locks are reported.

#include "lock_order.hpp"

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cstdint>

using slang::rt::LockOrder;

namespace {

/// Addresses that stand for locks, and for those who take them.
constexpr std::array<char, 4> kLocks{};
const void* const A = &kLocks[0];
const void* const B = &kLocks[1];
const void* const C = &kLocks[2];
const void* const G = &kLocks[3];
constexpr std::array<char, 2> kOwners{};
const void* const one = &kOwners[0];
const void* const two = &kOwners[1];

/// @brief A call at an address.
LockOrder::Calls at(std::uintptr_t code) { return {{.code = code}}; }

/// @brief Takes locks one after the other and gives them back.
/// @return Whether one of the steps was reported.
template <class... Locks>
bool take(LockOrder& order, const void* owner, Locks... locks)
{
    bool is_wrong = false;
    ((is_wrong = !order.took(owner, locks, at(1)).empty() || is_wrong), ...);
    (order.gave_back(owner, locks), ...);
    return is_wrong;
}

} // namespace

TEST_CASE("Two locks in opposite orders are reported", "[coro][lock_order]")
{
    LockOrder order;
    CHECK_FALSE(take(order, one, A, B));
    CHECK_FALSE(take(order, two, A, B));
    CHECK(take(order, two, B, A));
}

TEST_CASE("The report names each step of a longer circle", "[coro][lock_order]")
{
    LockOrder order;
    CHECK(order.took(one, A, at(11)).empty());
    CHECK(order.took(one, B, at(12)).empty());
    order.gave_back(one, A);
    order.gave_back(one, B);
    CHECK_FALSE(take(order, one, B, C));
    CHECK(order.took(two, C, at(31)).empty());
    const auto steps = order.took(two, A, at(32));
    REQUIRE(steps.size() == 3);
    CHECK(steps[0].held == C);
    CHECK(steps[0].taken == A);
    CHECK(steps[0].held_at.at(0).code == 31);
    CHECK(steps[0].taken_at.at(0).code == 32);
    CHECK(steps[1].held == A);
    CHECK(steps[1].held_at.at(0).code == 11);
    CHECK(steps[1].taken_at.at(0).code == 12);
    CHECK(steps[2].held == B);
    CHECK(steps[2].taken == C);
}

TEST_CASE("Orders that cannot meet are not reported", "[coro][lock_order]")
{
    LockOrder order;
    SECTION("one after the other")
    {
        CHECK_FALSE(take(order, one, A));
        CHECK_FALSE(take(order, one, B));
        CHECK_FALSE(take(order, two, B));
        CHECK_FALSE(take(order, two, A));
    }
    SECTION("under a common lock")
    {
        CHECK_FALSE(take(order, one, G, A, B));
        CHECK_FALSE(take(order, two, G, B, A));
        // Without it once is enough.
        CHECK(take(order, two, B, A));
    }
    SECTION("reading twice")
    {
        CHECK_FALSE(take(order, one, A, A));
    }
    SECTION("without waiting for the second")
    {
        CHECK_FALSE(take(order, one, A, B));
        CHECK(order.took(two, B, at(1)).empty());
        order.took_without_waiting(two, A);
        // But what comes after it counts.
        CHECK_FALSE(take(order, two, C));
        order.gave_back(two, A);
        order.gave_back(two, B);
        CHECK(take(order, one, C, A));
    }
    SECTION("a new lock at the address of an old one")
    {
        CHECK_FALSE(take(order, one, A, B));
        order.forget(B);
        CHECK_FALSE(take(order, two, B, A));
    }
}
