/// @file
/// @brief Chooses between `malloc` and `aligned_alloc`.

#include "aligned_memory.hpp"

#include <algorithm>
#include <cstdlib>
#include <cstring>

namespace slang::rt {

namespace {

/// @brief Tells whether `malloc` aligns a block well enough.
/// @param bytes Size. Some allocators align a block smaller than kMallocAlign only to its size.
/// @param align Alignment that it needs.
bool malloc_suffices(std::size_t bytes, std::size_t align) noexcept {
  return align <= kMallocAlign && align <= bytes;
}

} // namespace

void* allocate_aligned(std::size_t bytes, std::size_t align) noexcept {
  if (align <= 1 || malloc_suffices(bytes, align))
    return std::malloc(bytes);
  if (bytes > SIZE_MAX - align)
    return nullptr;
  return std::aligned_alloc(align, align_up(bytes, align)); // it wants a multiple
}

void* allocate_zeroed(std::size_t bytes, std::size_t align) noexcept {
  // New pages of the system are zero already, which only `calloc` knows.
  if (align <= 1 || malloc_suffices(bytes, align))
    return std::calloc(1, bytes);
  void* const block = allocate_aligned(bytes, align);
  if (block != nullptr)
    std::memset(block, 0, bytes);
  return block;
}

void* reallocate_aligned(void* block, std::size_t old_bytes, std::size_t new_bytes,
                         std::size_t align) noexcept {
  if (align <= 1 || malloc_suffices(new_bytes, align))
    return std::realloc(block, new_bytes);
  void* const fresh = allocate_aligned(new_bytes, align);
  if (fresh == nullptr || block == nullptr)
    return fresh;
  std::memcpy(fresh, block, std::min(old_bytes, new_bytes));
  std::free(block);
  return fresh;
}

} // namespace slang::rt
