/// @file
/// @brief Finds locks that are taken in different orders, in programs built with `--race`.
///
/// One coroutine takes A and then B, another B and then A: they wait for each other only
/// when both hold their first lock at the same moment, which may never happen in a test.
/// So this remembers for each lock which ones were held when it was taken, and complains
/// about the order itself, whether or not anybody had to wait.
///
/// Two orders are fine when both only happen under one more lock that is the same. A lock
/// taken with `try_lock` never waits; it counts as held, but not as taken after another.
///
/// Why not ThreadSanitizer's own check: it ties held locks to threads, and a coroutine
/// may give a lock back on another thread than the one it took it on.
///
/// Kept out of ordinary builds and of the simulator, where kChecksLockOrder is false: it
/// is one table behind one lock.
#ifndef SLANG_RUNTIME_CORO_LOCK_ORDER_HPP
#define SLANG_RUNTIME_CORO_LOCK_ORDER_HPP

#include "call_places.hpp"
#include "lock_owner.hpp"
#include "sync_layer.hpp"

#include <cstdint>
#include <map>
#include <vector>

namespace slang::rt {

/// @brief Whether locks tell program_lock_order() what happens to them.
#ifdef SLANG_RT_RACE_DETECTOR
inline constexpr bool kChecksLockOrder = true;
#else
inline constexpr bool kChecksLockOrder = false;
#endif

/// @brief Which locks were taken while which others were held.
class LockOrder {
public:
    /// @brief The calls that led to a lock, innermost first. The lock itself is taken in
    ///        the standard library, which alone would tell nobody where.
    using Calls = std::vector<CallPlace>;
    /// @brief One lock taken while another was held.
    struct Step {
        const void* held = nullptr;  ///< the lock that the owner had
        const void* taken = nullptr; ///< the one that it took then
        Calls held_at;  ///< where `held` was taken; empty: unknown
        Calls taken_at; ///< the same for `taken`
    };

    /// @brief Notes that somebody has taken a lock which he had to wait for if necessary.
    /// @param owner Who has it.
    /// @param lock The lock.
    /// @param place Where.
    /// @return Empty when the order is as before. Else the new step, and those seen
    ///         earlier that lead from `lock` back to a lock that the owner holds.
    [[nodiscard]] std::vector<Step> took(LockOwner owner, const void* lock,
                                         const Calls& place) SLANG_EXCLUDES(lock_);
    /// @brief Notes a lock that was free and taken without waiting.
    /// @param owner Who has it.
    /// @param lock The lock.
    void took_without_waiting(LockOwner owner, const void* lock) SLANG_EXCLUDES(lock_);
    /// @brief Notes that a lock was given back.
    /// @param owner Who had it.
    /// @param lock The lock.
    void gave_back(LockOwner owner, const void* lock) SLANG_EXCLUDES(lock_);
    /// @brief Forgets a lock that is destroyed; another may get its address.
    /// @param lock The lock.
    void forget(const void* lock) SLANG_EXCLUDES(lock_);

private:
    using Locks = std::vector<const void*>;
    struct Held {
        const void* lock;
        Calls place;
    };
    /// What is known about taking one lock while another one was held.
    struct Edge {
        Calls held_at;
        Calls taken_at;
        Locks guards; ///< held as well every time
    };

    [[nodiscard]] bool find_way(const void* from, const void* to, const Locks& guards,
                                Locks& visited, std::vector<Step>& way) const
        SLANG_REQUIRES(lock_);

    sync::Lock lock_;
    std::map<LockOwner, std::vector<Held>> held_ SLANG_GUARDED_BY(lock_);
    /// By the lock that was held, then by the one that was taken.
    std::map<const void*, std::map<const void*, Edge>> edges_ SLANG_GUARDED_BY(lock_);
};

/// @brief The one that all locks of the program report to.
/// @return Alive until the process ends.
[[nodiscard]] LockOrder& program_lock_order();

/// @brief Notes a taken lock, and stops the program when the order is wrong.
/// @param lock The lock; the caller has it.
/// @param place Code address of the call, or 0.
void check_lock_order(const void* lock, std::uintptr_t place);

} // namespace slang::rt

#endif // SLANG_RUNTIME_CORO_LOCK_ORDER_HPP
