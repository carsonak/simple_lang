/// @file
/// @brief Reference-counted heap boxes behind closure environments and `Any`.

#include "slang/runtime/rt_shared.h"

#include "aligned_memory.hpp"

#include "slang/runtime/rt_panic.h"

#include <algorithm>
#include <atomic>
#include <bit>
#include <cstddef>
#include <cstdlib>
#include <new>

namespace {

/// @brief Bookkeeping stored right before the payload of a box.
///
/// A payload with a large alignment starts further behind the start of the block than the header is
/// long. Who drops the box may not know its type, so the header tells how far.
struct alignas(slang::rt::kMallocAlign) SharedHeader {
  /// `[log2 of the payload's offset:8 | owners:56]`. A new owner needs no order, since there is one
  /// already. Giving up releases, and the last one acquires: all others are done with the payload
  /// before it is destroyed.
  std::atomic<std::uint64_t> state;
  void (*destroy)(void*); ///< Destructor of the payload, or null.
};

/// How far the offset is shifted in SharedHeader::state.
constexpr unsigned kOwnerBits = 56;
/// The owners in SharedHeader::state.
constexpr std::uint64_t kOwners = (std::uint64_t{1} << kOwnerBits) - 1;

/// @brief Returns the header of a box.
SharedHeader* header_of(void* payload) {
  return static_cast<SharedHeader*>(payload) - 1;
}

} // namespace

// Documented in rt_shared.h.
/// @cond
extern "C" {

void* slang_rt_shared_new(int64_t size, uint64_t align, void (*destroy)(void*)) {
  const auto value_align = static_cast<std::size_t>(align);
  const std::size_t offset = std::max(std::bit_ceil(sizeof(SharedHeader)), value_align);
  void* const block = slang::rt::allocate_aligned(offset + static_cast<std::size_t>(size),
                                                  std::max(value_align, alignof(SharedHeader)));
  if (block == nullptr) {
    slang_rt_panic("RT0003", "out of memory allocating a shared value");
    std::abort();
  }
  void* const payload = static_cast<std::byte*>(block) + offset;
  const auto log2_offset = static_cast<std::uint64_t>(std::countr_zero(offset));
  new (header_of(payload))
      SharedHeader{.state = (log2_offset << kOwnerBits) | 1, .destroy = destroy};
  return payload;
}

void slang_rt_shared_retain(void* payload) {
  if (payload != nullptr)
    header_of(payload)->state.fetch_add(1, std::memory_order_relaxed);
}

void slang_rt_shared_drop(void* payload) {
  if (payload == nullptr)
    return;
  SharedHeader* header = header_of(payload);
  const std::uint64_t before = header->state.fetch_sub(1, std::memory_order_acq_rel);
  if ((before & kOwners) != 1)
    return;
  if (header->destroy != nullptr)
    header->destroy(payload);
  header->~SharedHeader();
  std::free(static_cast<std::byte*>(payload) - (std::size_t{1} << (before >> kOwnerBits)));
}

void slang_rt_any_retain(const SlangTypeDesc* desc, void* data) {
  if (desc != nullptr && desc->is_boxed != 0)
    slang_rt_shared_retain(data);
}

void slang_rt_any_drop(const SlangTypeDesc* desc, void* data) {
  if (desc != nullptr && desc->is_boxed != 0)
    slang_rt_shared_drop(data);
}

uint64_t slang_rt_object_size(const SlangObjectTable* table) {
  return static_cast<uint64_t>(table->size);
}

uint64_t slang_rt_object_align(const SlangObjectTable* table) {
  return static_cast<uint64_t>(table->align);
}

void slang_rt_object_drop(const SlangObjectTable* table, void* value) {
  if (table->drop != nullptr)
    table->drop(value);
}

void slang_rt_object_relocate(const SlangObjectTable* table, void* value, void* from, void* to) {
  if (table->relocate != nullptr)
    table->relocate(value, from, to);
}

} // extern "C"
/// @endcond
