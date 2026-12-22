/// @file
/// @brief Who holds a lock, to recognise somebody who would wait for himself.
///
/// The running coroutine, also inside a plain function that it calls; on a thread
/// without coroutines, the thread. A guard cannot be given to another coroutine, so
/// whoever took a lock is the one who has it.
#ifndef SLANG_RUNTIME_CORO_LOCK_OWNER_HPP
#define SLANG_RUNTIME_CORO_LOCK_OWNER_HPP

#include "sync_layer.hpp"
#include "worker.hpp"

namespace slang::rt {

/// @brief Tells holders of locks apart. Only ever compared.
using LockOwner = const void*;

/// @brief Who would hold a lock that the caller takes now.
/// @return Never null.
[[nodiscard]] inline LockOwner current_lock_owner() noexcept
{
    const Worker* const worker = Worker::current();
    if (worker != nullptr && worker->running_task() != nullptr)
        return worker->running_task();
    return sync::this_thread();
}

} // namespace slang::rt

#endif // SLANG_RUNTIME_CORO_LOCK_OWNER_HPP
