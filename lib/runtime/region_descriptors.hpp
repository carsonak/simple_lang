/// @file
/// @brief Descriptors of regions, whose memory stays readable so that stale references are noticed.
#ifndef SLANG_RUNTIME_REGION_DESCRIPTORS_HPP
#define SLANG_RUNTIME_REGION_DESCRIPTORS_HPP

#include "coro/race_view.hpp"

#include "slang/runtime/rt_region.h"

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <mutex>
#include <vector>

namespace slang::rt {

/// Bit of `gen_flags` that says that the region has ended.
inline constexpr uint64_t kFlagTombstone = 1ULL << 0;
/// Where the generation starts in `gen_flags`, above the flags.
inline constexpr uint64_t kGenShift = 8U;

/// @brief Type-stable descriptor slab allocator keeping SlangRegionHeader memory valid across reuse
///        so stale fat pointers always read a valid, incremented generation.
class DescriptorRegistry {
public:
  DescriptorRegistry() = default;
  DescriptorRegistry(const DescriptorRegistry&) = delete;
  DescriptorRegistry& operator=(const DescriptorRegistry&) = delete;

  ~DescriptorRegistry() {
    std::scoped_lock lock(mu_);
    for (SlangRegionHeader* page : pages_)
      std::free(page);
  }

  /// @brief Moves up to @p n free descriptors into @p out, making more when none are left.
  /// @param out Receives them.
  /// @param n How many are wanted.
  void take(std::vector<SlangRegionHeader*>& out, size_t n) {
    std::scoped_lock lock(mu_);
    if (free_list_.empty()) {
      constexpr size_t kSlotsPerPage = 64;
      auto* page =
          static_cast<SlangRegionHeader*>(std::calloc(kSlotsPerPage, sizeof(SlangRegionHeader)));
      if (page == nullptr)
        return;
      pages_.push_back(page);
      for (size_t i = 0; i < kSlotsPerPage; ++i) {
        // Initial generation = 1 (0 is permanently reserved as tombstone).
        page[i].gen_flags = (1ULL << kGenShift) | kFlagTombstone;
        free_list_.push_back(&page[i]);
      }
    }
    while (n-- > 0 && !free_list_.empty()) {
      out.push_back(free_list_.back());
      free_list_.pop_back();
    }
  }

  /// @brief Takes back descriptors that a thread kept for reuse.
  /// @param hdrs Retired descriptors; emptied.
  void give(std::vector<SlangRegionHeader*>& hdrs) {
    std::scoped_lock lock(mu_);
    free_list_.insert(free_list_.end(), hdrs.begin(), hdrs.end());
    hdrs.clear();
  }

  /// @brief Readies a free descriptor for a new region: the next generation, nothing in it.
  /// @param hdr The descriptor.
  static void prepare(SlangRegionHeader* hdr) noexcept {
    const uint64_t next_gen = ((hdr->gen_flags >> kGenShift) + 1ULL);
    const uint64_t safe_gen = next_gen == 0 ? 1ULL : next_gen;
    // Whoever still has a stale pointer may read this at the same time. It hands nothing over: any
    // generation but its own tells the reader enough.
    std::atomic_ref<uint64_t>(hdr->gen_flags)
        .store(safe_gen << kGenShift, std::memory_order_relaxed);
    hdr->spare_slabs = nullptr;
    hdr->dtors = nullptr;
    std::ranges::fill(hdr->free_lists, nullptr);
    hdr->slab_head = nullptr;
    hdr->active_slab = nullptr;
    hdr->bump_used = 0;
    hdr->bump_cap = 0;
  }

  /// @brief Marks @p hdr dead: every fat pointer into it now fails its check.
  /// @param hdr The descriptor; it may be reused afterwards.
  static void tombstone(SlangRegionHeader* hdr) noexcept {
    // Bump generation and set tombstone flag before recycling descriptor slot.
    const uint64_t cur_gen = hdr->gen_flags >> kGenShift;
    const uint64_t bumped = (cur_gen + 1ULL) == 0 ? 1ULL : (cur_gen + 1ULL);
    std::atomic_ref<uint64_t>(hdr->gen_flags)
        .store((bumped << kGenShift) | kFlagTombstone, std::memory_order_release);
  }

private:
  std::mutex mu_;
  std::vector<SlangRegionHeader*> pages_;
  std::vector<SlangRegionHeader*> free_list_;
};

/// @brief Accesses the process-wide type-stable descriptor registry.
/// @return Reference to DescriptorRegistry singleton.
inline DescriptorRegistry& descriptor_registry() {
  // Never destroyed: a thread that ends after `main` returns still gives its descriptors back, and
  // stale fat pointers may still read them. Freeing it when the last thread ends would gain
  // nothing: that is when the process ends, and the system takes back all of its memory at once.
  // LeakSanitizer does not report it, since it stays reachable.
  static DescriptorRegistry& reg = *new DescriptorRegistry;
  return reg;
}

/// @brief Free descriptors one thread keeps, so that making and ending a region takes the
///        registry's lock once per kDescriptorBatch regions, not twice per region.
class ThreadDescriptors {
public:
  /// How many descriptors move to or from the registry at once.
  static constexpr size_t kDescriptorBatch = 32;

  ThreadDescriptors() = default;
  ThreadDescriptors(const ThreadDescriptors&) = delete;
  ThreadDescriptors& operator=(const ThreadDescriptors&) = delete;

  ~ThreadDescriptors() {
    if (!free_.empty())
      descriptor_registry().give(free_);
  }

  /// @brief A descriptor for a new region.
  /// @return It, ready, or null when there is no memory.
  SlangRegionHeader* acquire() {
    SlangRegionHeader* hdr = nullptr;
    {
      const Hidden from_race_detector; // the list is the thread's, not the task's
      if (free_.empty())
        descriptor_registry().take(free_, kDescriptorBatch);
      if (free_.empty())
        return nullptr;
      hdr = free_.back();
      free_.pop_back();
      DescriptorRegistry::prepare(hdr);
    }
    comes_after(hdr); // whoever had it before
    return hdr;
  }

  /// @brief Ends a region's descriptor and keeps it for reuse.
  /// @param hdr The descriptor, or null.
  void retire(SlangRegionHeader* hdr) {
    if (hdr == nullptr)
      return;
    comes_before(hdr);
    const Hidden from_race_detector;
    DescriptorRegistry::tombstone(hdr);
    free_.push_back(hdr);
    if (free_.size() >= 2 * kDescriptorBatch) {
      std::vector<SlangRegionHeader*> back(free_.end() - kDescriptorBatch, free_.end());
      free_.resize(free_.size() - kDescriptorBatch);
      descriptor_registry().give(back);
    }
  }

private:
  std::vector<SlangRegionHeader*> free_;
};

} // namespace slang::rt

#endif // SLANG_RUNTIME_REGION_DESCRIPTORS_HPP
