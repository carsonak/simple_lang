/// @file
/// @brief Memory of tasks and frames.

#include "coroutine_memory.hpp"

#include "frame_memory.hpp"
#include "turn_hooks.hpp"
#include "worker.hpp"

#include <algorithm>
#include <new>

namespace slang::rt {

void* allocate_block(std::size_t bytes, std::size_t align) {
  Worker* const worker = Worker::current();
  return worker != nullptr ? worker->frame_memory.allocate(bytes, align)
                           : FrameMemory::allocate_unpooled(bytes, align);
}

void free_block(void* block, std::size_t bytes) noexcept {
  if (Worker* const worker = Worker::current())
    worker->frame_memory.free(block, bytes);
  else
    FrameMemory::free_unpooled(block);
}

Task& new_task(std::size_t result_bytes, std::size_t result_align,
               ResultDestructor destroy_result) {
  const std::size_t result_offset = align_up(sizeof(Task), result_align);
  const std::size_t bytes = result_offset + result_bytes;
  Task& task = *new (allocate_block(bytes, std::max(alignof(Task), result_align))) Task;
  task.private_.block_bytes = bytes;
  task.private_.result_offset = result_offset;
  task.private_.destroy_result = destroy_result;
  return task;
}

void destroy_task(Task& task) noexcept {
  if (task.private_.has_result && task.private_.destroy_result != nullptr)
    task.private_.destroy_result(task.result());
  on_task_destroyed(task);
  const std::size_t bytes = task.private_.block_bytes;
  task.~Task();
  free_block(&task, bytes);
}

} // namespace slang::rt
