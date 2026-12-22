/// @file
/// @brief Who holds a lock, to recognise somebody who would wait for himself.
///
/// The running coroutine, also inside a plain function that it calls; on a thread
/// without coroutines, the thread. A guard cannot be given to another coroutine, so
/// whoever took a lock is the one who has it.
#ifndef SLANG_RUNTIME_CORO_LOCK_OWNER_HPP
#define SLANG_RUNTIME_CORO_LOCK_OWNER_HPP

#include "sync_layer.hpp"
#include "task.hpp"
#include "worker.hpp"

#include <cstdint>

namespace slang::rt {

/// @brief Tells holders of locks apart: the address of a thread, or that of a Task plus 1.
using LockOwner = const void*;

/// @brief Who would hold a lock that the caller takes now.
/// @return Never null.
[[nodiscard]] inline LockOwner current_lock_owner() noexcept
{
    const Worker* const worker = Worker::current();
    if (worker != nullptr && worker->running_task() != nullptr)
        return reinterpret_cast<const char*>(worker->running_task()) + 1;
    return sync::this_thread();
}

/// @brief The coroutine that holds a lock. Call it under the lock's own lock: the holder
///        has to take that before it can end.
/// @param owner What current_lock_owner() gave, or null.
/// @return A reference to no task when nobody holds it, or a thread does.
[[nodiscard]] inline TaskReference task_of(LockOwner owner) noexcept
{
    if ((reinterpret_cast<std::uintptr_t>(owner) & 1U) == 0)
        return {};
    auto* const task = const_cast<char*>(static_cast<const char*>(owner)) - 1;
    return TaskReference(*reinterpret_cast<Task*>(task));
}

} // namespace slang::rt

#endif // SLANG_RUNTIME_CORO_LOCK_OWNER_HPP
