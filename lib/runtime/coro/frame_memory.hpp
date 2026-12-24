/// @file
/// @brief Memory of coroutine frames, reused by the worker that freed it.
///
/// Purpose: a coroutine is often started and ended within a microsecond, and `malloc` would be a
/// good part of that. Each worker keeps a few blocks of each size (frame_sizes.hpp).
///
/// What always holds: a FrameMemory is used by its own thread only, so it needs no lock. A block
/// may be freed on another worker than it came from; it then stays there.
///
/// With AddressSanitizer nothing is kept, or it would miss the use of a freed frame. Nor with
/// ThreadSanitizer: a task that gets the frame of another would seem to race with it.
#ifndef SLANG_RUNTIME_CORO_FRAME_MEMORY_HPP
#define SLANG_RUNTIME_CORO_FRAME_MEMORY_HPP

#include "../aligned_memory.hpp"
#include "frame_sizes.hpp"

#include <array>
#include <cstddef>

namespace slang::rt {

/// @brief One worker's free frames. See the head of this file.
class FrameMemory {
public:
  FrameMemory() = default;
  ~FrameMemory();
  FrameMemory(const FrameMemory&) = delete;
  FrameMemory& operator=(const FrameMemory&) = delete;

  /// @brief A block for a frame.
  /// @param bytes Size.
  /// @param align Alignment that it needs, a power of two. Few frames need more than kMallocAlign;
  ///        those never get reused memory.
  /// @return Memory aligned to @p align and at least to kMallocAlign. Stops the program when there
  ///         is none.
  [[nodiscard]] void* allocate(std::size_t bytes, std::size_t align);

  /// @brief Takes a block back.
  /// @param block From allocate() of any FrameMemory, or allocate_unpooled().
  /// @param bytes The size it was asked for with.
  void free(void* block, std::size_t bytes) noexcept;

  /// @brief A block for a thread that is no worker.
  /// @param bytes Size.
  /// @param align As allocate().
  /// @return As allocate().
  [[nodiscard]] static void* allocate_unpooled(std::size_t bytes, std::size_t align);
  /// @brief Takes a block back on a thread that is no worker.
  /// @param block As free().
  static void free_unpooled(void* block) noexcept;

private:
  struct FreeBlock {
    FreeBlock* next;
  };

  struct SizeClass {
    FreeBlock* first = nullptr;
    std::size_t count = 0;
  };

  static constexpr std::size_t kLargestKept = 4096;
  static constexpr std::size_t kClasses = frame_size_class(kLargestKept) + 1;
  /// Most memory that waits in each class to be used again.
  static constexpr std::size_t kMostKeptBytes = std::size_t{16} * 1024;

  std::array<SizeClass, kClasses> classes_{};
};

} // namespace slang::rt

#endif // SLANG_RUNTIME_CORO_FRAME_MEMORY_HPP
