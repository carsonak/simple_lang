/// @file
/// @brief The memory that regions are cut from: slabs by size class, which each thread keeps for
/// reuse.
#ifndef SLANG_RUNTIME_REGION_SLABS_HPP
#define SLANG_RUNTIME_REGION_SLABS_HPP

#include "aligned_memory.hpp"

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <sys/mman.h>
#include <unistd.h>
#include <utility>

namespace slang::rt {

/// Payload of the smallest slab; each size class doubles it.
inline constexpr size_t kMinSlabBytes = 256;
/// Payload of the largest slab that a thread keeps for reuse.
inline constexpr size_t kMaxPooledSlabBytes = size_t{256} * 1024;
/// Slabs from this size on come from `mmap`, so that their pages can go back to the system.
inline constexpr size_t kMadviseThreshold = size_t{64} * 1024;
/// Size classes of slabs: 256, 512, 1K, 2K, 4K, 8K, 16K, 32K, 64K, 128K, 256K.
inline constexpr size_t kNumSizeClasses = 11;
/// Largest size that a program can ask for; a pointer difference holds it.
inline constexpr size_t kMaxBytes = PTRDIFF_MAX;

/// @brief Size of a page of memory.
///
/// No constant: the same program for 64-bit ARM may meet pages of 4, 16 or 64 KB.
/// @return What the system says, asked once.
inline size_t page_bytes() noexcept {
  static const auto kPageBytes = static_cast<size_t>(::sysconf(_SC_PAGESIZE));
  return kPageBytes;
}

/// @brief A block of memory that regions cut their allocations from.
struct Slab {
  Slab* next = nullptr;  ///< The next slab of a region or of a pool.
  size_t cap = 0;        ///< Bytes of payload.
  size_t size_class = 0; ///< kNumSizeClasses when it is too large for a pool.
  bool is_mmap = false;  ///< Whether it came from `mmap`, not `malloc`.
  /// The memory itself, `cap` bytes. Whoever needs more alignment than this skips some of it.
  alignas(kMallocAlign) unsigned char payload[1];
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
  return {kNumSizeClasses, align_up(bytes, page_bytes())};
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
  Slab* heads[kNumSizeClasses]{};   ///< Kept slabs of each class.
  size_t counts[kNumSizeClasses]{}; ///< How many those are.
  /// Slabs of one class that a thread keeps; more go back to the system.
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

  /// @brief Takes a kept slab, or makes one.
  /// @param min_bytes Bytes of payload that are needed.
  /// @return The slab, or null when there is no memory.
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

  /// @brief Keeps a slab for reuse, or gives it back when there are enough of its class.
  /// @param s The slab, or null.
  void release(Slab* s) noexcept {
    if (s == nullptr)
      return;
    const size_t cls = s->size_class;
    if (cls < kNumSizeClasses && counts[cls] < kMaxCachedPerClass) {
      const size_t page = page_bytes();
      if (s->is_mmap && s->cap > page) {
        // Give the payload pages back; the OS zero-fills them on reuse. The first page holds the
        // header and stays mapped.
        auto* first = reinterpret_cast<unsigned char*>(s);
        const size_t total = offsetof(Slab, payload) + s->cap;
        ::madvise(first + page, total - page, MADV_DONTNEED);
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
