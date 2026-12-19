/// @file
/// @brief `Region` arenas: geometrically scaled slabs from thread-local pools,
///        free lists by size class, reset for reuse, and type-stable 56-bit
///        generational descriptors.

#include "slang/runtime/rt_panic.h"
#include "slang/runtime/rt_profile.h"
#include "slang/runtime/rt_region.h"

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

/// Whether every block comes from `malloc`, so that AddressSanitizer can watch
/// each of them. The build sets it for the runtime of `slangc build --asan`.
#if defined(SLANG_REGION_BLOCKS_ON_HEAP)
constexpr bool kBlocksOnHeap = true;
#else
constexpr bool kBlocksOnHeap = false;
#endif

constexpr uint64_t kFlagTombstone = 1ULL << 0;
constexpr uint64_t kGenShift = 8U;

constexpr size_t kMinSlabBytes = 256;
constexpr size_t kMaxPooledSlabBytes = 256 * 1024;
constexpr size_t kMadviseThreshold = 64 * 1024;
constexpr size_t kNumSizeClasses = 11; // 256, 512, 1K, 2K, 4K, 8K, 16K, 32K, 64K, 128K, 256K
constexpr size_t kPageBytes = 4096;
/// Largest size that a program can ask for; a pointer difference holds it.
constexpr size_t kMaxBytes = PTRDIFF_MAX;

/// Blocks of up to this many bytes are recycled through a free list.
constexpr size_t kMaxListedBlock = size_t{16} << (SLANG_REGION_FREE_LISTS - 1U);
static_assert(kMaxListedBlock == 2048);

/// @brief A freed block, linked into its region's free list.
struct FreeBlock {
    FreeBlock* next;
};

/// @brief Returns the free list for blocks of @p size bytes.
/// @param size Block size, at most kMaxListedBlock.
/// @return Index `i`; the list holds blocks of `16 << i` bytes.
size_t block_class(size_t size) noexcept
{
    size_t cls = 0;
    while ((size_t{16} << cls) < size)
        ++cls;
    return cls;
}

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
    if (payload_cap > kMaxBytes)
        return nullptr;
    const size_t total = offsetof(Slab, payload) + payload_cap;
    if (payload_cap >= kMadviseThreshold) {
        void* mem =
            ::mmap(nullptr, total, PROT_READ | PROT_WRITE,
                   MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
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
void free_raw_slab(Slab* s) noexcept
{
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
        const size_t cls = s->size_class;
        if (cls < kNumSizeClasses && counts[cls] < kMaxCachedPerClass) {
            if (s->is_mmap && s->cap > kPageBytes) {
                // Give the payload pages back; the OS zero-fills them on reuse.
                // The first page holds the header and stays mapped.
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

    /// @brief Moves up to @p n free descriptors into @p out, making more when none are left.
    /// @param out Receives them.
    /// @param n How many are wanted.
    void take(std::vector<SlangRegionHeader*>& out, size_t n)
    {
        std::lock_guard lock(mu_);
        if (free_list_.empty()) {
            constexpr size_t kSlotsPerPage = 64;
            auto* page = static_cast<SlangRegionHeader*>(
                std::calloc(kSlotsPerPage, sizeof(SlangRegionHeader)));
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
    void give(std::vector<SlangRegionHeader*>& hdrs)
    {
        std::lock_guard lock(mu_);
        free_list_.insert(free_list_.end(), hdrs.begin(), hdrs.end());
        hdrs.clear();
    }

    /// @brief Readies a free descriptor for a new region: the next generation, nothing in it.
    /// @param hdr The descriptor.
    static void prepare(SlangRegionHeader* hdr) noexcept
    {
        const uint64_t next_gen = ((hdr->gen_flags >> kGenShift) + 1ULL);
        const uint64_t safe_gen = next_gen == 0 ? 1ULL : next_gen;
        hdr->gen_flags = (safe_gen << kGenShift);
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
    static void tombstone(SlangRegionHeader* hdr) noexcept
    {
        // Bump generation and set tombstone flag before recycling descriptor slot.
        const uint64_t cur_gen = hdr->gen_flags >> kGenShift;
        const uint64_t bumped = (cur_gen + 1ULL) == 0 ? 1ULL : (cur_gen + 1ULL);
        std::atomic_ref<uint64_t>(hdr->gen_flags)
            .store((bumped << kGenShift) | kFlagTombstone,
                   std::memory_order_release);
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
    // Never destroyed: a thread that ends after `main` returns still gives its
    // descriptors back, and stale fat pointers may still read them.
    // Freeing it when the last thread ends would gain nothing: that is when
    // the process ends, and the system takes back all of its memory at once.
    // LeakSanitizer does not report it, since it stays reachable.
    static DescriptorRegistry& reg = *new DescriptorRegistry;
    return reg;
}

/// @brief Free descriptors one thread keeps, so that making and ending a region
///        takes the registry's lock once per kDescriptorBatch regions, not twice
///        per region.
class ThreadDescriptors {
public:
    /// How many descriptors move to or from the registry at once.
    static constexpr size_t kDescriptorBatch = 32;

    ~ThreadDescriptors()
    {
        if (!free_.empty())
            descriptor_registry().give(free_);
    }

    /// @brief A descriptor for a new region.
    /// @return It, ready, or null when there is no memory.
    SlangRegionHeader* acquire()
    {
        if (free_.empty())
            descriptor_registry().take(free_, kDescriptorBatch);
        if (free_.empty())
            return nullptr;
        SlangRegionHeader* hdr = free_.back();
        free_.pop_back();
        DescriptorRegistry::prepare(hdr);
        return hdr;
    }

    /// @brief Ends a region's descriptor and keeps it for reuse.
    /// @param hdr The descriptor, or null.
    void retire(SlangRegionHeader* hdr)
    {
        if (hdr == nullptr)
            return;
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

thread_local ThreadDescriptors tl_descriptors;

/// @brief Returns every slab in the list starting at @p head to the
///        thread-local pool.
/// @param head First slab, or null.
void release_slabs(void* head) noexcept
{
    auto* cur = static_cast<Slab*>(head);
    while (cur != nullptr) {
        Slab* nxt = cur->next;
        tl_slab_pool.release(cur);
        cur = nxt;
    }
}

/// @brief Returns all slabs owned by @p region to the thread-local LIFO pool in O(k_slabs).
/// @param region Region whose slabs are being reclaimed.
void reclaim_region_slabs(SlangRegion* region) noexcept
{
    release_slabs(region->slab_head);
    release_slabs(region->spare_slabs);
    region->slab_head = nullptr;
    region->spare_slabs = nullptr;
    region->active_slab = nullptr;
    region->bump_used = 0;
    region->bump_cap = 0;
    std::ranges::fill(region->free_lists, nullptr);
}

/// @brief Takes a slab with at least @p min_bytes of payload, preferring the
///        region's own spare slabs over the thread pool.
/// @param region Region that will use the slab.
/// @param min_bytes Payload bytes needed.
/// @return Slab, or null when out of memory.
Slab* take_slab(SlangRegion* region, size_t min_bytes)
{
    auto** link = reinterpret_cast<Slab**>(&region->spare_slabs);
    while (*link != nullptr) {
        Slab* s = *link;
        if (s->cap >= min_bytes) {
            *link = s->next;
            s->next = nullptr;
            return s;
        }
        link = &s->next;
    }
    slang_rt_profile_record_region_slab();
    return tl_slab_pool.acquire(min_bytes);
}

/// @brief Precedes every block where each comes from `malloc` (kBlocksOnHeap).
///
/// For AddressSanitizer, which then knows where each block ends, reports where
/// it was allocated and freed, and keeps freed memory from being reused soon.
struct alignas(16) HeapBlock {
    HeapBlock* next; ///< Block allocated before this one.
    HeapBlock* prev; ///< Block allocated after this one, or null.
    void* base;      ///< What `malloc` returned.
};

/// @brief Allocates a block that belongs to @p region.
/// @param region Region; `slab_head` is the newest block.
/// @param size Byte count.
/// @param align Power of two, at least 8.
/// @return Zeroed memory, or null when there is none.
void* heap_block_alloc(SlangRegion* region, size_t size, size_t align) noexcept
{
    const size_t before = std::max(align, alignof(HeapBlock)) + sizeof(HeapBlock);
    if (size > SIZE_MAX - before)
        return nullptr;
    auto* base = static_cast<unsigned char*>(std::calloc(1, before + size));
    if (base == nullptr)
        return nullptr;
    auto at = reinterpret_cast<uintptr_t>(base) + sizeof(HeapBlock);
    at = (at + align - 1U) & ~(uintptr_t{align} - 1U);
    auto* payload = base + (at - reinterpret_cast<uintptr_t>(base));
    auto* block = reinterpret_cast<HeapBlock*>(payload - sizeof(HeapBlock));
    auto* newest = static_cast<HeapBlock*>(region->slab_head);
    *block = HeapBlock{.next = newest, .prev = nullptr, .base = base};
    if (newest != nullptr)
        newest->prev = block;
    region->slab_head = block;
    return payload;
}

/// @brief Frees one block before its region ends.
/// @param region Region it belongs to.
/// @param ptr Memory from heap_block_alloc().
void heap_block_free(SlangRegion* region, void* ptr) noexcept
{
    auto* block = reinterpret_cast<HeapBlock*>(static_cast<unsigned char*>(ptr) -
                                               sizeof(HeapBlock));
    if (block->prev != nullptr)
        block->prev->next = block->next;
    else
        region->slab_head = block->next;
    if (block->next != nullptr)
        block->next->prev = block->prev;
    std::free(block->base);
}

/// @brief Frees all blocks of a region.
/// @param region Region that is reset or dropped.
void heap_blocks_free(SlangRegion* region) noexcept
{
    auto* block = static_cast<HeapBlock*>(region->slab_head);
    region->slab_head = nullptr;
    while (block != nullptr) {
        HeapBlock* const next = block->next;
        std::free(block->base);
        block = next;
    }
}

/// @brief One entry of a region's destructor list, kept in the region.
struct DeferredDrop {
    DeferredDrop* next;  ///< Older entry.
    void* value;         ///< Value to destroy.
    SlangRegionDtor dtor; ///< Its destructor.
};

/// @brief Destroys the values registered in @p region, newest first.
///
/// A destructor may register more values; they are destroyed as well.
void run_deferred_drops(SlangRegion* region)
{
    while (region->dtors != nullptr) {
        auto* d = static_cast<DeferredDrop*>(region->dtors);
        region->dtors = d->next;
        d->dtor(d->value);
    }
}

} // namespace

/// @cond
extern "C" {

SlangRegion* slang_rt_region_new(void)
{
    return slang_rt_region_with_cap(kMinSlabBytes);
}

SlangRegion* slang_rt_region_with_cap(size_t cap)
{
    SlangRegionHeader* hdr = tl_descriptors.acquire();
    if (hdr == nullptr) {
        slang_rt_panic("RT0003", "out of memory allocating Region descriptor");
        return nullptr;
    }
    if (!kBlocksOnHeap && cap > 0) {
        Slab* slab = tl_slab_pool.acquire(cap);
        slang_rt_profile_record_region_slab();
        if (slab != nullptr) {
            hdr->slab_head = slab;
            hdr->active_slab = slab;
            hdr->bump_used = 0;
            hdr->bump_cap = slab->cap;
        }
    }
    slang_rt_profile_record_region_create();
    return hdr;
}

void* slang_rt_region_alloc(SlangRegion* region, size_t size, size_t align)
{
    if (region == nullptr)
        return nullptr;
    if (size == 0)
        size = 1;
    if (align < 8)
        align = 8;
    if (size > kMaxBytes) {
        slang_rt_panic("RT0003", "out of memory: the size is too large");
        return nullptr;
    }

    if (kBlocksOnHeap) {
        void* const memory = heap_block_alloc(region, size, align);
        if (memory == nullptr)
            slang_rt_panic("RT0003", "out of memory growing Region slab");
        slang_rt_profile_record_alloc(size);
        return memory;
    }

    // A freed block of the same class is reused first. Classes are powers of
    // two from 16 bytes, so every listed block is aligned to 16.
    if (size <= kMaxListedBlock && align <= 16) {
        const size_t cls = block_class(size);
        if (auto* block = static_cast<FreeBlock*>(region->free_lists[cls])) {
            region->free_lists[cls] = block->next;
            std::memset(block, 0, size_t{16} << cls);
            slang_rt_profile_record_alloc(size);
            return block;
        }
        size = size_t{16} << cls;
        align = 16;
    }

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
    Slab* fresh = take_slab(region, req);
    if (fresh == nullptr) {
        slang_rt_panic("RT0003", "out of memory growing Region slab");
        return nullptr;
    }
    fresh->next = static_cast<Slab*>(region->slab_head);
    region->slab_head = fresh;
    region->active_slab = fresh;
    region->bump_used = size;
    region->bump_cap = fresh->cap;
    std::memset(fresh->payload, 0, size);
    slang_rt_profile_record_alloc(size);
    return fresh->payload;
}

void* slang_rt_region_realloc(SlangRegion* region, void* ptr, size_t old_size,
                              size_t new_size)
{
    if (region == nullptr)
        return nullptr;
    // The newest bump allocation grows where it is, while its slab has room:
    // a list that grows in a region then copies nothing. Smaller blocks are
    // rounded to their class and may come from a free list.
    if (!kBlocksOnHeap && ptr != nullptr && old_size > kMaxListedBlock &&
        new_size > old_size && new_size <= kMaxBytes &&
        region->active_slab != nullptr) {
        auto* slab = static_cast<Slab*>(region->active_slab);
        auto* const bytes = static_cast<unsigned char*>(ptr);
        const auto offset = static_cast<size_t>(bytes - slab->payload);
        if (bytes >= slab->payload && offset + old_size == region->bump_used &&
            offset + new_size <= region->bump_cap) {
            std::memset(bytes + old_size, 0, new_size - old_size);
            region->bump_used = offset + new_size;
            slang_rt_profile_record_alloc(new_size - old_size);
            return ptr;
        }
    }
    void* const fresh = slang_rt_region_alloc(region, new_size, 16);
    if (ptr != nullptr && fresh != nullptr)
        std::memcpy(fresh, ptr, std::min(old_size, new_size));
    slang_rt_region_free(region, ptr, old_size);
    return fresh;
}

void slang_rt_region_free(SlangRegion* region, void* ptr, size_t size)
{
    if (region == nullptr || ptr == nullptr || size == 0)
        return;
    if (kBlocksOnHeap) {
        heap_block_free(region, ptr);
        return;
    }
    if (size > kMaxListedBlock)
        return;
    const size_t cls = block_class(size);
    auto* block = static_cast<FreeBlock*>(ptr);
    block->next = static_cast<FreeBlock*>(region->free_lists[cls]);
    region->free_lists[cls] = block;
}

void slang_rt_region_reset(SlangRegion* region)
{
    if (region == nullptr)
        return;
    run_deferred_drops(region);
    slang_rt_profile_record_region_drop(region->bump_used);
    if (kBlocksOnHeap)
        heap_blocks_free(region);
    // Keep the newest slab, which is the largest, as the active one and the
    // others as spares, so the next use allocates nothing from the system.
    auto* head = static_cast<Slab*>(region->slab_head);
    if (head != nullptr) {
        Slab* rest = head->next;
        while (rest != nullptr) {
            Slab* nxt = rest->next;
            rest->next = static_cast<Slab*>(region->spare_slabs);
            region->spare_slabs = rest;
            rest = nxt;
        }
        head->next = nullptr;
        region->bump_cap = head->cap;
    }
    region->active_slab = head;
    region->bump_used = 0;
    std::ranges::fill(region->free_lists, nullptr);
    // Containers made in the last use now trap instead of reading reused memory.
    const uint64_t gen = (region->gen_flags >> kGenShift) + 1ULL;
    std::atomic_ref<uint64_t>(region->gen_flags)
        .store((gen == 0 ? 1ULL : gen) << kGenShift, std::memory_order_release);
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

void slang_rt_region_defer_drop(SlangRegion* region, void* value,
                                SlangRegionDtor dtor)
{
    if (region == nullptr || dtor == nullptr)
        return;
    auto* d = static_cast<DeferredDrop*>(
        slang_rt_region_alloc(region, sizeof(DeferredDrop),
                              alignof(DeferredDrop)));
    if (d == nullptr) {
        slang_rt_panic("RT0003", "out of memory registering a destructor");
        return;
    }
    *d = DeferredDrop{.next = static_cast<DeferredDrop*>(region->dtors),
                      .value = value,
                      .dtor = dtor};
    region->dtors = d;
}

void slang_rt_region_drop(SlangRegion* region)
{
    if (region == nullptr)
        return;
    run_deferred_drops(region);
    slang_rt_profile_record_region_drop(region->bump_used);
    if (kBlocksOnHeap)
        heap_blocks_free(region);
    reclaim_region_slabs(region);
    tl_descriptors.retire(region);
}

} // extern "C"
/// @endcond
