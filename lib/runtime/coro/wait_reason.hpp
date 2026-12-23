/// @file
/// @brief What a task waits for, noted for reports and to find circles of waits.
#ifndef SLANG_RUNTIME_CORO_WAIT_REASON_HPP
#define SLANG_RUNTIME_CORO_WAIT_REASON_HPP

#include <cstdint>

namespace slang::rt {

/// @brief Kinds of waits. Each class derived from WaitOperation names its own.
enum class WaitKind : std::uint8_t {
    Task,          ///< a Task, until it ends
    TaskForAWhile, ///< a Task, but not longer than a time
    AnyTask,       ///< the first of several tasks
    Send,
    Receive,
    Select,
    Mutex,  ///< a slang::rt::Mutex
    RwLock, ///< a slang::rt::RwLock
    Semaphore,
    WaitGroup,
    Time,
    Descriptor,
};

/// @brief One wait, as start_in_coroutine() notes it before it begins.
struct WaitReason {
    const void* thing = nullptr; ///< of the type that the kind says; null when unknown
    std::uintptr_t place = 0;    ///< code address of the wait
    WaitKind kind = WaitKind::Task; ///< what sort of thing it is
};

} // namespace slang::rt

#endif // SLANG_RUNTIME_CORO_WAIT_REASON_HPP
