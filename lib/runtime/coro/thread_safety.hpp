/// @file
/// @brief Names for Clang's thread safety annotations, empty for other compilers.
///
/// They make "this member is only touched under that lock" a compile error instead of a comment.
/// `-Wthread-safety` checks them; it sees one function at a time and knows nothing about the order
/// of locks, so the simulator still has to.
#ifndef SLANG_RUNTIME_CORO_THREAD_SAFETY_HPP
#define SLANG_RUNTIME_CORO_THREAD_SAFETY_HPP

// Used only by the macros below.
/// @cond
#if defined(__clang__)
#define SLANG_THREAD_ATTRIBUTE(x) __attribute__((x))
#else
#define SLANG_THREAD_ATTRIBUTE(x)
#endif
/// @endcond

/// A type that can be held, such as a lock.
#define SLANG_CAPABILITY(name) SLANG_THREAD_ATTRIBUTE(capability(name))
/// A type that holds a capability from its construction to its destruction.
#define SLANG_SCOPED_CAPABILITY SLANG_THREAD_ATTRIBUTE(scoped_lockable)
/// A member that is only touched while the lock is held.
#define SLANG_GUARDED_BY(lock) SLANG_THREAD_ATTRIBUTE(guarded_by(lock))
/// A function that its caller must enter with the lock held.
#define SLANG_REQUIRES(...) SLANG_THREAD_ATTRIBUTE(requires_capability(__VA_ARGS__))
/// A function that its caller must enter without the lock, because it takes it.
#define SLANG_EXCLUDES(...) SLANG_THREAD_ATTRIBUTE(locks_excluded(__VA_ARGS__))
/// A function that takes the lock and returns with it held.
#define SLANG_ACQUIRE(...) SLANG_THREAD_ATTRIBUTE(acquire_capability(__VA_ARGS__))
/// A function that takes the lock when it returns the given value.
#define SLANG_TRY_ACQUIRE(...) SLANG_THREAD_ATTRIBUTE(try_acquire_capability(__VA_ARGS__))
/// A function that gives the lock back.
#define SLANG_RELEASE(...) SLANG_THREAD_ATTRIBUTE(release_capability(__VA_ARGS__))
/// A function that returns the lock itself, under another name.
#define SLANG_RETURNS(...) SLANG_THREAD_ATTRIBUTE(lock_returned(__VA_ARGS__))
/// Turns the check off for a function that it cannot follow. Say why beside it.
#define SLANG_UNCHECKED_LOCKING SLANG_THREAD_ATTRIBUTE(no_thread_safety_analysis)

#endif // SLANG_RUNTIME_CORO_THREAD_SAFETY_HPP
