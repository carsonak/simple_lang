/// @file
/// @brief Getting and freeing the memory of tasks and frames, on any thread.
///
/// Purpose: hides that a worker reuses its own blocks (FrameMemory) and other threads go to the
/// system's allocator. Blocks may be freed on another thread than they came from.
#ifndef SLANG_RUNTIME_CORO_COROUTINE_MEMORY_HPP
#define SLANG_RUNTIME_CORO_COROUTINE_MEMORY_HPP

#include "task.hpp"

#include <cstddef>

namespace slang::rt {

/// @brief Memory for a frame.
/// @param bytes Size.
/// @param align Alignment that it needs, a power of two.
/// @return Block aligned to @p align and at least to kMallocAlign. Stops the program when there is
///         none.
[[nodiscard]] void* allocate_block(std::size_t bytes, std::size_t align);

/// @brief Takes a block back.
/// @param block From allocate_block().
/// @param bytes The size it was asked for with.
void free_block(void* block, std::size_t bytes) noexcept;

/// @brief Makes a task that has no frame yet.
/// @param result_bytes Room for the result of its first function.
/// @param result_align Alignment that the result needs, a power of two.
/// @param destroy_result Destroys a result that nobody takes; null when that needs nothing.
/// @return Task in state `Queued`, in no queue, with two references.
[[nodiscard]] Task& new_task(std::size_t result_bytes, std::size_t result_align,
                             ResultDestructor destroy_result);

} // namespace slang::rt

#endif // SLANG_RUNTIME_CORO_COROUTINE_MEMORY_HPP
