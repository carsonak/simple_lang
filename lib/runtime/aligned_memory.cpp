/// @file
/// @brief Blocks that need a stricter alignment than `malloc` gives.

#include "aligned_memory.hpp"

#include <algorithm>
#include <cstdlib>
#include <cstring>

namespace slang::rt {

void* allocate_overaligned(std::size_t bytes, std::size_t align) noexcept {
  if (bytes > SIZE_MAX - align)
    return nullptr;
  return std::aligned_alloc(align, align_up(bytes, align)); // it wants a multiple
}

void* allocate_zeroed_overaligned(std::size_t bytes, std::size_t align) noexcept {
  void* const block = allocate_overaligned(bytes, align);
  if (block != nullptr)
    std::memset(block, 0, bytes);
  return block;
}

void* reallocate_overaligned(void* block, std::size_t old_bytes, std::size_t new_bytes,
                             std::size_t align) noexcept {
  void* const fresh = allocate_overaligned(new_bytes, align);
  if (fresh == nullptr || block == nullptr)
    return fresh;
  std::memcpy(fresh, block, std::min(old_bytes, new_bytes));
  std::free(block);
  return fresh;
}

} // namespace slang::rt
