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
const void* const kA = &kLocks[0];
const void* const kB = &kLocks[1];
const void* const kC = &kLocks[2];
const void* const kG = &kLocks[3];
constexpr std::array<char, 2> kOwners{};
const void* const kOne = &kOwners[0];
const void* const kTwo = &kOwners[1];

/// @brief A call at an address.
LockOrder::Calls at(std::uintptr_t code) {
  return {{.code = code}};
}

/// @brief Takes locks one after the other and gives them back.
/// @return Whether one of the steps was reported.
template <class... Locks> bool take(LockOrder& order, const void* owner, Locks... locks) {
  bool is_wrong = false;
  ((is_wrong = !order.took(owner, locks, at(1)).empty() || is_wrong), ...);
  (order.gave_back(owner, locks), ...);
  return is_wrong;
}

} // namespace

TEST_CASE("Two locks in opposite orders are reported", "[coro][lock_order]") {
  LockOrder order;
  CHECK_FALSE(take(order, kOne, kA, kB));
  CHECK_FALSE(take(order, kTwo, kA, kB));
  CHECK(take(order, kTwo, kB, kA));
}

TEST_CASE("The report names each step of a longer circle", "[coro][lock_order]") {
  LockOrder order;
  CHECK(order.took(kOne, kA, at(11)).empty());
  CHECK(order.took(kOne, kB, at(12)).empty());
  order.gave_back(kOne, kA);
  order.gave_back(kOne, kB);
  CHECK_FALSE(take(order, kOne, kB, kC));
  CHECK(order.took(kTwo, kC, at(31)).empty());
  const auto steps = order.took(kTwo, kA, at(32));
  REQUIRE(steps.size() == 3);
  CHECK(steps[0].held == kC);
  CHECK(steps[0].taken == kA);
  CHECK(steps[0].held_at.at(0).code == 31);
  CHECK(steps[0].taken_at.at(0).code == 32);
  CHECK(steps[1].held == kA);
  CHECK(steps[1].held_at.at(0).code == 11);
  CHECK(steps[1].taken_at.at(0).code == 12);
  CHECK(steps[2].held == kB);
  CHECK(steps[2].taken == kC);
}

TEST_CASE("Orders that cannot meet are not reported", "[coro][lock_order]") {
  LockOrder order;
  SECTION("one after the other") {
    CHECK_FALSE(take(order, kOne, kA));
    CHECK_FALSE(take(order, kOne, kB));
    CHECK_FALSE(take(order, kTwo, kB));
    CHECK_FALSE(take(order, kTwo, kA));
  }
  SECTION("under a common lock") {
    CHECK_FALSE(take(order, kOne, kG, kA, kB));
    CHECK_FALSE(take(order, kTwo, kG, kB, kA));
    // Without it once is enough.
    CHECK(take(order, kTwo, kB, kA));
  }
  SECTION("reading twice") {
    CHECK_FALSE(take(order, kOne, kA, kA));
  }
  SECTION("without waiting for the second") {
    CHECK_FALSE(take(order, kOne, kA, kB));
    CHECK(order.took(kTwo, kB, at(1)).empty());
    order.took_without_waiting(kTwo, kA);
    // But what comes after it counts.
    CHECK_FALSE(take(order, kTwo, kC));
    order.gave_back(kTwo, kA);
    order.gave_back(kTwo, kB);
    CHECK(take(order, kOne, kC, kA));
  }
  SECTION("a new lock at the address of an old one") {
    CHECK_FALSE(take(order, kOne, kA, kB));
    order.forget(kB);
    CHECK_FALSE(take(order, kTwo, kB, kA));
  }
}
