/// @file
/// @brief Raw memory for `std.collections` and other code that manages its own.

#include "aligned_memory.hpp"

#include "slang/runtime/rt_os.h"
#include "slang/runtime/rt_panic.h"
#include "slang/runtime/rt_profile.h"

#include <cstdlib>
#include <cstring>

namespace {

/// @brief Turns a size that a program computed into one for `malloc`.
/// @param size Bytes; negative when the program asked for more than there can be.
/// @return At least 1. The program stops when @p size is negative.
size_t byte_count(int64_t size) {
  if (size < 0)
    slang_rt_panic("RT0003", "out of memory: the size is too large");
  return size > 0 ? static_cast<size_t>(size) : 1U;
}

} // namespace

// Documented in rt_os.h.
/// @cond
extern "C" {

void* slang_rt_mem_alloc(int64_t size, uint64_t align) {
  const size_t sz = byte_count(size);
  slang_rt_profile_record_alloc(sz);
  void* const out = slang::rt::allocate_zeroed(sz, align);
  if (out == nullptr)
    slang_rt_panic("RT0003", "out of memory");
  return out;
}

void* slang_rt_mem_realloc(void* ptr, uint64_t old_size, int64_t new_size, uint64_t align) {
  const size_t sz = byte_count(new_size);
  slang_rt_profile_record_alloc(sz);
  void* const out = slang::rt::reallocate_aligned(ptr, old_size, sz, align);
  if (out == nullptr)
    slang_rt_panic("RT0003", "out of memory");
  return out;
}

void slang_rt_mem_free(void* ptr) {
  std::free(ptr);
}

void slang_rt_mem_copy(void* dst, const void* src, int64_t n) {
  if (n > 0 && dst != nullptr && src != nullptr)
    std::memcpy(dst, src, static_cast<size_t>(n));
}

void slang_rt_mem_move(void* dst, const void* src, int64_t n) {
  if (n > 0 && dst != nullptr && src != nullptr)
    std::memmove(dst, src, static_cast<size_t>(n));
}

void slang_rt_mem_set(void* dst, int32_t val, int64_t n) {
  if (n > 0 && dst != nullptr)
    std::memset(dst, val, static_cast<size_t>(n));
}

int32_t slang_rt_mem_cmp(const void* a, const void* b, int64_t n) {
  if (n <= 0)
    return 0;
  return std::memcmp(a, b, static_cast<size_t>(n));
}

} // extern "C"
/// @endcond
