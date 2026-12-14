/// @file
/// @brief Geometrically scaled slab arenas, thread-local LIFO pools, `MADV_DONTNEED`,
///        and type-stable 56-bit generational descriptors (`Region`, `RcRegion`, `ArcRegion`).

#include "slang/runtime/runtime_abi.h"

#include <sys/mman.h>

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <vector>

namespace {

constexpr uint64_t kFlagTombstone = 1ULL << 0;
constexpr uint64_t kFlagFrozen = 1ULL << 1;
constexpr uint64_t kGenShift = 8U;

constexpr size_t kMinSlabBytes = 256;
constexpr size_t kMaxPooledSlabBytes = 256 * 1024;
constexpr size_t kMadviseThreshold = 64 * 1024;
constexpr size_t kNumSizeClasses = 11; // 256, 512, 1K, 2K, 4K, 8K, 16K, 32K, 64K, 128K, 256K

struct Slab {
    Slab* next = nullptr;
    size_t capacity = 0;
    size_t size_class = 0;
    bool is_mmap = false;
    alignas(16) unsigned char payload[1];
};

/// @brief Computes size-class index `[0, kNumSizeClasses)` for a requested slab capacity.
/// @param bytes Minimum payload capacity.
/// @return Pair `{class_index, rounded_capacity}` (`class_index == kNumSizeClasses` for oversized mmap).
std::pair<size_t, size_t> classify_slab(size_t bytes) noexcept
{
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
Slab* alloc_raw_slab(size_t cls, size_t payload_cap)
{
    const size_t total = offsetof(Slab, payload) + payload_cap;
    if (payload_cap >= kMadviseThreshold) {
        void* mem =
            ::mmap(nullptr, total, PROT_READ | PROT_WRITE,
                   MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (mem == MAP_FAILED)
            return nullptr;
        auto* s = static_cast<Slab*>(mem);
        s->next = nullptr;
        s->capacity = payload_cap;
        s->size_class = cls;
        s->is_mmap = true;
        return s;
    }
    auto* s = static_cast<Slab*>(std::malloc(total));
    if (s == nullptr)
        return nullptr;
    s->next = nullptr;
    s->capacity = payload_cap;
    s->size_class = cls;
    s->is_mmap = false;
    return s;
}

/// @brief Permanently releases a Slab back to the OS or heap.
/// @param s Slab to release.
void free_raw_slab(Slab* s) noexcept
{
    if (s == nullptr)
        return;
    if (s->is_mmap) {
        const size_t total = offsetof(Slab, payload) + s->capacity;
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

    ~ThreadSlabPool()
    {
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

    Slab* acquire(size_t min_bytes)
    {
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

    void release(Slab* s) noexcept
    {
        if (s == nullptr)
            return;
        if (s->size_class < kNumSizeClasses &&
            counts[s->size_class] < kMaxCachedPerClass) {
            if (s->is_mmap) {
                // Return unused physical pages lazily so OS zero-fills on reuse.
                const size_t total = offsetof(Slab, payload) + s->capacity;
                ::madvise(s, total, MADV_DONTNEED);
                s->capacity = kMinSlabBytes << s->size_class;
                s->is_mmap = true;
            }
            s->next = heads[s->size_class];
            heads[s->size_class] = s;
            ++counts[s->size_class];
            return;
        }
        free_raw_slab(s);
    }
};

thread_local ThreadSlabPool tl_slab_pool;

/// @brief Type-stable descriptor slab allocator keeping SlangRegionHeader memory valid
///        across reuse so stale fat pointers always read a valid, incremented generation.
class DescriptorRegistry {
public:
    ~DescriptorRegistry()
    {
        std::lock_guard lock(mu_);
        for (SlangRegionHeader* page : pages_)
            std::free(page);
    }

    SlangRegionHeader* acquire()
    {
        std::lock_guard lock(mu_);
        if (free_list_.empty()) {
            constexpr size_t kSlotsPerPage = 64;
            auto* page = static_cast<SlangRegionHeader*>(
                std::calloc(kSlotsPerPage, sizeof(SlangRegionHeader)));
            if (page == nullptr)
                return nullptr;
            pages_.push_back(page);
            for (size_t i = 0; i < kSlotsPerPage; ++i) {
                // Initial generation = 1 (0 is permanently reserved as tombstone).
                page[i].gen_flags = (1ULL << kGenShift) | kFlagTombstone;
                free_list_.push_back(&page[i]);
            }
        }
        SlangRegionHeader* hdr = free_list_.back();
        free_list_.pop_back();
        const uint64_t next_gen = ((hdr->gen_flags >> kGenShift) + 1ULL);
        const uint64_t safe_gen = next_gen == 0 ? 1ULL : next_gen;
        hdr->gen_flags = (safe_gen << kGenShift);
        hdr->strong_rc = 1;
        hdr->weak_rc = 0;
        hdr->slab_head = nullptr;
        hdr->active_slab = nullptr;
        hdr->bump_used = 0;
        hdr->bump_cap = 0;
        return hdr;
    }

    void retire(SlangRegionHeader* hdr)
    {
        if (hdr == nullptr)
            return;
        // Bump generation and set tombstone flag before recycling descriptor slot.
        const uint64_t cur_gen = hdr->gen_flags >> kGenShift;
        const uint64_t bumped = (cur_gen + 1ULL) == 0 ? 1ULL : (cur_gen + 1ULL);
        std::atomic_ref<uint64_t>(hdr->gen_flags)
            .store((bumped << kGenShift) | kFlagTombstone,
                   std::memory_order_release);
        hdr->slab_head = nullptr;
        hdr->active_slab = nullptr;
        hdr->bump_used = 0;
        hdr->bump_cap = 0;
        std::lock_guard lock(mu_);
        free_list_.push_back(hdr);
    }

private:
    std::mutex mu_;
    std::vector<SlangRegionHeader*> pages_;
    std::vector<SlangRegionHeader*> free_list_;
};

/// @brief Accesses the process-wide type-stable descriptor registry.
/// @return Reference to DescriptorRegistry singleton.
DescriptorRegistry& descriptor_registry()
{
    static DescriptorRegistry reg;
    return reg;
}

/// @brief Returns all slabs owned by @p region to the thread-local LIFO pool in O(k_slabs).
/// @param region Region whose slabs are being reclaimed.
void reclaim_region_slabs(SlangRegion* region) noexcept
{
    auto* cur = static_cast<Slab*>(region->slab_head);
    while (cur != nullptr) {
        Slab* nxt = cur->next;
        tl_slab_pool.release(cur);
        cur = nxt;
    }
    region->slab_head = nullptr;
    region->active_slab = nullptr;
    region->bump_used = 0;
    region->bump_cap = 0;
}

} // namespace

/// @cond
extern "C" {

SlangRegion* slang_rt_region_new(void)
{
    return slang_rt_region_with_capacity(kMinSlabBytes);
}

SlangRegion* slang_rt_region_with_capacity(size_t capacity)
{
    SlangRegionHeader* hdr = descriptor_registry().acquire();
    if (hdr == nullptr) {
        slang_rt_panic("RT0003", "out of memory allocating Region descriptor");
        return nullptr;
    }
    if (capacity > 0) {
        Slab* slab = tl_slab_pool.acquire(capacity);
        if (slab != nullptr) {
            hdr->slab_head = slab;
            hdr->active_slab = slab;
            hdr->bump_used = 0;
            hdr->bump_cap = slab->capacity;
        }
    }
    slang_rt_profile_record_region_create();
    return hdr;
}

void* slang_rt_region_alloc(SlangRegion* region, size_t size, size_t align)
{
    if (region == nullptr)
        return nullptr;
    if ((region->gen_flags & kFlagFrozen) != 0ULL) {
        slang_rt_panic("RT0006", "cannot allocate into a frozen ArcRegion");
        return nullptr;
    }
    if (size == 0)
        size = 1;
    if (align < 8)
        align = 8;

    const size_t aligned_off = (region->bump_used + (align - 1U)) & ~(align - 1U);
    if (region->active_slab != nullptr && aligned_off + size <= region->bump_cap) {
        auto* slab = static_cast<Slab*>(region->active_slab);
        unsigned char* ptr = slab->payload + aligned_off;
        region->bump_used = aligned_off + size;
        std::memset(ptr, 0, size);
        slang_rt_profile_record_alloc(size);
        return ptr;
    }

    // Grow geometrically up to kMaxPooledSlabBytes.
    const size_t grown =
        std::min(kMaxPooledSlabBytes,
                 std::max(region->bump_cap * 2U, kMinSlabBytes));
    const size_t req = std::max(grown, size + align);
    Slab* fresh = tl_slab_pool.acquire(req);
    if (fresh == nullptr) {
        slang_rt_panic("RT0003", "out of memory growing Region slab");
        return nullptr;
    }
    fresh->next = static_cast<Slab*>(region->slab_head);
    region->slab_head = fresh;
    region->active_slab = fresh;
    region->bump_used = size;
    region->bump_cap = fresh->capacity;
    std::memset(fresh->payload, 0, size);
    slang_rt_profile_record_alloc(size);
    return fresh->payload;
}

uint64_t slang_rt_region_gen(const SlangRegion* region)
{
    if (region == nullptr)
        return 0;
    return std::atomic_ref<const uint64_t>(region->gen_flags)
               .load(std::memory_order_acquire) >>
           kGenShift;
}

void slang_rt_check_gen(const SlangRegion* region, uint64_t expected_gen)
{
    const uint64_t actual = slang_rt_region_gen(region);
    if (actual != expected_gen || expected_gen == 0)
        slang_rt_trap_stale_ref(expected_gen, actual);
}

void slang_rt_region_absorb(SlangRegion* parent, SlangRegion* child)
{
    if (parent == nullptr || child == nullptr || parent == child)
        return;
    // O(1) zero-copy slab splice: find tail of child's slab list? Even better,
    // prepend child's slab chain directly onto parent's slab_head.
    auto* c_head = static_cast<Slab*>(child->slab_head);
    if (c_head != nullptr) {
        Slab* tail = c_head;
        while (tail->next != nullptr)
            tail = tail->next;
        tail->next = static_cast<Slab*>(parent->slab_head);
        parent->slab_head = c_head;
        child->slab_head = nullptr;
        child->active_slab = nullptr;
        child->bump_used = 0;
        child->bump_cap = 0;
    }
    descriptor_registry().retire(child);
}

void slang_rt_region_drop(SlangRegion* region)
{
    if (region == nullptr)
        return;
    slang_rt_profile_record_region_drop(region->bump_used);
    reclaim_region_slabs(region);
    descriptor_registry().retire(region);
}

void slang_rt_rcregion_retain(SlangRegion* region)
{
    if (region != nullptr)
        ++region->strong_rc;
}

void slang_rt_rcregion_drop(SlangRegion* region)
{
    if (region == nullptr)
        return;
    if (--region->strong_rc == 0) {
        reclaim_region_slabs(region);
        descriptor_registry().retire(region);
    }
}

SlangRegion* slang_rt_region_freeze(SlangRegion* region)
{
    if (region != nullptr) {
        std::atomic_ref<uint64_t>(region->gen_flags)
            .fetch_or(kFlagFrozen, std::memory_order_acq_rel);
    }
    return region;
}

void slang_rt_arcregion_retain(SlangRegion* region)
{
    if (region != nullptr) {
        std::atomic_ref<uint64_t>(region->strong_rc)
            .fetch_add(1, std::memory_order_relaxed);
    }
}

void slang_rt_arcregion_drop(SlangRegion* region)
{
    if (region == nullptr)
        return;
    if (std::atomic_ref<uint64_t>(region->strong_rc)
            .fetch_sub(1, std::memory_order_acq_rel) == 1) {
        reclaim_region_slabs(region);
        descriptor_registry().retire(region);
    }
}

} // extern "C"
/// @endcond
