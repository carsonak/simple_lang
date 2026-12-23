/// @file
/// @brief What ThreadSanitizer gets to see of the scheduler, in programs built with `--race`.
///
/// Purpose: to ThreadSanitizer, two threads that take the same lock one after the other are
/// in an order. All tasks pass through the queues of the scheduler and their locks, so any
/// two would seem to be in an order, and it would miss that they change the same variable.
/// So the scheduler hides what it does, and says itself where one task really comes after
/// another: a task goes on after whoever started or woke it, and after its own last turn.
///
/// What programs wait for (channels, locks, tasks) stays visible: its order is real.
///
/// Two tasks that ran on the same thread still seem ordered. `--race` therefore uses at
/// least kFewestWorkers of them, also on a small machine.
///
/// Hidden mistakes of the scheduler itself would stay hidden: with `SLANG_RACE_RUNTIME=1`
/// nothing is hidden, to look for those.
///
/// Rejected: a fiber of ThreadSanitizer for each task, which would also tell apart tasks on
/// one thread. They share the thread's stack, where each would seem to overwrite what the
/// other has left; making it forget the stack at every turn costs more than the turn.
#ifndef SLANG_RUNTIME_CORO_RACE_VIEW_HPP
#define SLANG_RUNTIME_CORO_RACE_VIEW_HPP

#include <cstdint>

#ifdef SLANG_RT_RACE_DETECTOR
extern "C" { // of ThreadSanitizer
void AnnotateIgnoreSyncBegin(const char* file, int line);
void AnnotateIgnoreSyncEnd(const char* file, int line);
void AnnotateIgnoreReadsBegin(const char* file, int line);
void AnnotateIgnoreReadsEnd(const char* file, int line);
void AnnotateIgnoreWritesBegin(const char* file, int line);
void AnnotateIgnoreWritesEnd(const char* file, int line);
void __tsan_acquire(void* address);
void __tsan_release(void* address);
}
#endif

namespace slang::rt {

/// Without `SLANG_WORKERS`, for `--race`.
inline constexpr std::uint32_t kFewestWorkers = 4;

#ifdef SLANG_RT_RACE_DETECTOR

/// @brief Whether `SLANG_RACE_RUNTIME` asks to check the scheduler too.
/// @return The same during the whole run.
[[nodiscard]] bool is_runtime_checked() noexcept;

/// @brief Whether this runtime is one for `--race`.
inline constexpr bool kHasRaceDetector = true;

namespace race_view {
inline void hide() noexcept
{
    AnnotateIgnoreSyncBegin(__FILE__, __LINE__);
    AnnotateIgnoreReadsBegin(__FILE__, __LINE__);
    AnnotateIgnoreWritesBegin(__FILE__, __LINE__);
}
inline void show() noexcept
{
    AnnotateIgnoreWritesEnd(__FILE__, __LINE__);
    AnnotateIgnoreReadsEnd(__FILE__, __LINE__);
    AnnotateIgnoreSyncEnd(__FILE__, __LINE__);
}
} // namespace race_view

/// @brief Says that what the calling thread has done comes before whoever calls
///        comes_after() for the same address from now on. Without effect while hidden.
/// @param address Any address.
inline void comes_before(void* address) noexcept { __tsan_release(address); }
/// @brief The other half of comes_before().
/// @param address The same address.
inline void comes_after(void* address) noexcept { __tsan_acquire(address); }

#else

/// @cond
inline constexpr bool kHasRaceDetector = false;
[[nodiscard]] constexpr bool is_runtime_checked() noexcept { return true; }
namespace race_view {
inline void hide() noexcept {}
inline void show() noexcept {}
} // namespace race_view
inline void comes_before(void* /*address*/) noexcept {}
inline void comes_after(void* /*address*/) noexcept {}
/// @endcond

#endif

/// @brief While it lives, ThreadSanitizer does not see what the thread does.
class Hidden {
public:
    Hidden() noexcept : hides_(!is_runtime_checked())
    {
        if (hides_)
            race_view::hide();
    }
    ~Hidden()
    {
        if (hides_)
            race_view::show();
    }
    Hidden(const Hidden&) = delete;
    Hidden& operator=(const Hidden&) = delete;

private:
    const bool hides_;
};

/// @brief The reverse, inside exactly one Hidden: for the turn of a task in the loop of its
///        worker.
class Shown {
public:
    Shown() noexcept : shows_(!is_runtime_checked())
    {
        if (shows_)
            race_view::show();
    }
    ~Shown()
    {
        if (shows_)
            race_view::hide();
    }
    Shown(const Shown&) = delete;
    Shown& operator=(const Shown&) = delete;

private:
    const bool shows_;
};

} // namespace slang::rt

#endif // SLANG_RUNTIME_CORO_RACE_VIEW_HPP
