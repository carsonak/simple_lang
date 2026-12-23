/// @file
/// @brief Free lists by size, and destroying tasks.

#include "frame_memory.hpp"

#include "slang/runtime/rt_panic.h"

#include <bit>
#include <cstddef>
#include <cstdlib>

// Used only below, and defined once for each kind of compiler.
/// @cond
#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__)
#define SLANG_KEEP_FRAMES 0
#elif defined(__has_feature)
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer)
#define SLANG_KEEP_FRAMES 0
#endif
#endif
#ifndef SLANG_KEEP_FRAMES
#define SLANG_KEEP_FRAMES 1
#endif
/// @endcond

namespace slang::rt {

std::size_t FrameMemory::class_of(std::size_t bytes) noexcept {
  const std::size_t rounded = std::bit_ceil(bytes < kSmallest ? kSmallest : bytes);
  return static_cast<std::size_t>(std::countr_zero(rounded) - std::countr_zero(kSmallest));
}

FrameMemory::~FrameMemory() {
  for (SizeClass& size_class : classes_) {
    while (size_class.first != nullptr) {
      FreeBlock* const block = size_class.first;
      size_class.first = block->next;
      std::free(block);
    }
  }
}

void* FrameMemory::allocate_unpooled(std::size_t bytes, std::size_t align) {
  // Rounded up like the pooled ones, so that any FrameMemory can keep it later.
  const std::size_t index = class_of(bytes);
  const std::size_t room = index < kClasses ? kSmallest << index : bytes;
  void* const block = allocate_aligned(room, align);
  if (block == nullptr)
    slang_rt_panic("RT0003", "out of memory for a coroutine");
  return block;
}

void FrameMemory::free_unpooled(void* block) noexcept {
  std::free(block);
}

void* FrameMemory::allocate(std::size_t bytes, std::size_t align) {
  const std::size_t index = class_of(bytes);
  if (align <= kMallocAlign && index < kClasses && classes_[index].first != nullptr) {
    SizeClass& size_class = classes_[index];
    FreeBlock* const block = size_class.first;
    size_class.first = block->next;
    --size_class.count;
    return block;
  }
  return allocate_unpooled(bytes, align);
}

void FrameMemory::free(void* block, [[maybe_unused]] std::size_t bytes) noexcept {
#if SLANG_KEEP_FRAMES
  const std::size_t index = class_of(bytes);
  if (index < kClasses && classes_[index].count < kMostKept) {
    SizeClass& size_class = classes_[index];
    size_class.first = new (block) FreeBlock{.next = size_class.first};
    ++size_class.count;
    return;
  }
#endif
  std::free(block);
}

} // namespace slang::rt
