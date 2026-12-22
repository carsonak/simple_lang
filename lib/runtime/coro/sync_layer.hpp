/// @file
/// @brief The only names for atomics, locks, threads, sleeping and time that the
///        concurrency runtime may use.
///
/// Purpose: the same runtime sources are built twice. Programs get the real
/// primitives; tests get simulated ones, where every operation below is a point at
/// which another thread may go on, so that a seed replays an ordering exactly. A
/// primitive used past this layer would be invisible to the simulator, and its bugs
/// with it. A test scans the sources for such uses.
///
/// Both layers provide, in `slang::rt::sync`:
///  - `Atomic<T>`: the operations of `std::atomic<T>` with the same orders. No fences:
///    ThreadSanitizer does not understand them.
///  - `Lock`, 4 bytes, and `LockScope`: mutual exclusion, not recursive, not fair.
///  - `Signal`: one thread sleeps until another wakes it. A wake that comes first is
///    remembered, so there is no order to get wrong between the two.
///  - `Thread`: starts a function on a new thread. Must be joined.
///  - `ThreadSlot<T, Tag>`: one pointer for each thread. In the simulator several
///    threads share an OS thread, which `thread_local` would mix up.
///  - `give_way()`: lets another thread go first. Not a way to wait: use a `Signal`.
///  - `this_thread()`: an address that tells running threads apart.
///  - `now_ns()`: a clock that never goes back, in nanoseconds.
///
/// Rejected: templates over a policy. Every module would live in headers, and one
/// program could mix both kinds. A choice for the whole library cannot be mixed.
#ifndef SLANG_RUNTIME_CORO_SYNC_LAYER_HPP
#define SLANG_RUNTIME_CORO_SYNC_LAYER_HPP

#if defined(SLANG_RT_SIMULATED)
#include "simulated_sync.hpp" // IWYU pragma: export
#else
#include "real_sync.hpp" // IWYU pragma: export
#endif

namespace slang::rt::sync {

/// @brief Holds a Lock from here to the end of the scope.
class SLANG_SCOPED_CAPABILITY LockScope {
public:
    /// @brief Takes @p lock, waiting for whoever holds it.
    /// @param lock Lock that outlives the scope.
    explicit LockScope(Lock& lock) SLANG_ACQUIRE(lock) : lock_(lock)
    {
        lock_.acquire();
    }
    ~LockScope() SLANG_RELEASE() { lock_.release(); }

    LockScope(const LockScope&) = delete;
    LockScope& operator=(const LockScope&) = delete;

private:
    Lock& lock_;
};

} // namespace slang::rt::sync

#endif // SLANG_RUNTIME_CORO_SYNC_LAYER_HPP
