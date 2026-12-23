/// @file
/// @brief The memory that regions are cut from: slabs by size class, which each thread keeps for
/// reuse.
#ifndef SLANG_RUNTIME_REGION_SLABS_HPP
#define SLANG_RUNTIME_REGION_SLABS_HPP

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <sys/mman.h>
#include <utility>

namespace slang::rt {

inline constexpr size_t kMinSlabBytes = 256;
inline constexpr size_t kMaxPooledSlabBytes = size_t{256} * 1024;
inline constexpr size_t kMadviseThreshold = size_t{64} * 1024;
inline constexpr size_t kNumSizeClasses = 11; // 256, 512, 1K, 2K, 4K, 8K, 16K, 32K, 64K, 128K, 256K
inline constexpr size_t kPageBytes = 4096;
/// Largest size that a program can ask for; a pointer difference holds it.
inline constexpr size_t kMaxBytes = PTRDIFF_MAX;

/// @brief A block of memory that regions cut their allocations from.
struct Slab {
  Slab* next = nullptr;
  size_t cap = 0;
  size_t size_class = 0;
  bool is_mmap = false;
  alignas(16) unsigned char payload[1];
};

/// @brief Computes size-class index `[0, kNumSizeClasses)` for a requested slab capacity.
/// @param bytes Minimum payload capacity.
/// @return Pair `{class_index, rounded_cap}` (`class_index == kNumSizeClasses` for oversized mmap).
inline std::pair<size_t, size_t> classify_slab(size_t bytes) noexcept {
  size_t cap = kMinSlabBytes;
  for (size_t cls = 0; cls < kNumSizeClasses; ++cls) {
    if (bytes <= cap)
      return {cls, cap};
    cap <<= 1U;
  }
  // Round oversized allocations to 4096-byte page boundary.
  const size_t rounded = (bytes + 4095U) & ~size_t{4095U};
  return {kNumSizeClasses, rounded};
}

/// @brief Allocates a fresh backing Slab from the OS or heap.
/// @param cls Size class index.
/// @param payload_cap Payload byte capacity.
/// @return Newly allocated Slab header.
inline Slab* alloc_raw_slab(size_t cls, size_t payload_cap) {
  if (payload_cap > kMaxBytes)
    return nullptr;
  const size_t total = offsetof(Slab, payload) + payload_cap;
  if (payload_cap >= kMadviseThreshold) {
    void* mem = ::mmap(nullptr, total, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (mem == MAP_FAILED)
      return nullptr;
    auto* s = static_cast<Slab*>(mem);
    s->next = nullptr;
    s->cap = payload_cap;
    s->size_class = cls;
    s->is_mmap = true;
    return s;
  }
  auto* s = static_cast<Slab*>(std::malloc(total));
  if (s == nullptr)
    return nullptr;
  s->next = nullptr;
  s->cap = payload_cap;
  s->size_class = cls;
  s->is_mmap = false;
  return s;
}

/// @brief Permanently releases a Slab back to the OS or heap.
/// @param s Slab to release.
inline void free_raw_slab(Slab* s) noexcept {
  if (s == nullptr)
    return;
  if (s->is_mmap) {
    const size_t total = offsetof(Slab, payload) + s->cap;
    ::munmap(s, total);
  } else {
    std::free(s);
  }
}

/// @brief Worker-thread LIFO slab cache returning pooled slabs cleanly at thread exit.
struct ThreadSlabPool {
  Slab* heads[kNumSizeClasses]{};
  size_t counts[kNumSizeClasses]{};
  static constexpr size_t kMaxCachedPerClass = 16;

  ThreadSlabPool() = default;
  ThreadSlabPool(const ThreadSlabPool&) = delete;
  ThreadSlabPool& operator=(const ThreadSlabPool&) = delete;

  ~ThreadSlabPool() {
    for (size_t cls = 0; cls < kNumSizeClasses; ++cls) {
      Slab* cur = heads[cls];
      while (cur != nullptr) {
        Slab* nxt = cur->next;
        free_raw_slab(cur);
        cur = nxt;
      }
      heads[cls] = nullptr;
      counts[cls] = 0;
    }
  }

  Slab* acquire(size_t min_bytes) {
    auto [cls, cap] = classify_slab(min_bytes);
    if (cls < kNumSizeClasses && heads[cls] != nullptr) {
      Slab* s = heads[cls];
      heads[cls] = s->next;
      s->next = nullptr;
      --counts[cls];
      return s;
    }
    return alloc_raw_slab(cls, cap);
  }

  void release(Slab* s) noexcept {
    if (s == nullptr)
      return;
    const size_t cls = s->size_class;
    if (cls < kNumSizeClasses && counts[cls] < kMaxCachedPerClass) {
      if (s->is_mmap && s->cap > kPageBytes) {
        // Give the payload pages back; the OS zero-fills them on reuse. The first page holds the
        // header and stays mapped.
        auto* first = reinterpret_cast<unsigned char*>(s);
        const size_t total = offsetof(Slab, payload) + s->cap;
        const size_t keep = kPageBytes;
        if (total > keep)
          ::madvise(first + keep, total - keep, MADV_DONTNEED);
      }
      s->next = heads[cls];
      heads[cls] = s;
      ++counts[cls];
      return;
    }
    free_raw_slab(s);
  }
};

} // namespace slang::rt

#endif // SLANG_RUNTIME_REGION_SLABS_HPP
