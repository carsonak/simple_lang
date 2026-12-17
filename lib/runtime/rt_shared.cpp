/// @file
/// @brief Reference-counted heap boxes behind closure environments and `Any`.

#include "slang/runtime/rt_panic.h"
#include "slang/runtime/rt_shared.h"

#include <atomic>
#include <cstddef>
#include <cstdlib>
#include <new>

namespace {

/// @brief Bookkeeping stored right before the payload of a box.
/// @invariant Its size keeps the payload aligned for every type.
struct alignas(std::max_align_t) SharedHeader {
    std::atomic<int64_t> owners{1};
    void (*destroy)(void*) = nullptr;
};

/// @brief Returns the header of a box.
SharedHeader* header_of(void* payload)
{
    return static_cast<SharedHeader*>(payload) - 1;
}

} // namespace

/// @cond
extern "C" {

void* slang_rt_shared_new(int64_t size, void (*destroy)(void*))
{
    void* raw =
        std::malloc(sizeof(SharedHeader) + static_cast<std::size_t>(size));
    if (raw == nullptr) {
        slang_rt_panic("RT0003", "out of memory allocating a shared value");
        std::abort();
    }
    auto* header = new (raw) SharedHeader{};
    header->destroy = destroy;
    return header + 1;
}

void slang_rt_shared_retain(void* payload)
{
    if (payload != nullptr)
        header_of(payload)->owners.fetch_add(1, std::memory_order_relaxed);
}

void slang_rt_shared_drop(void* payload)
{
    if (payload == nullptr)
        return;
    SharedHeader* header = header_of(payload);
    if (header->owners.fetch_sub(1, std::memory_order_acq_rel) != 1)
        return;
    if (header->destroy != nullptr)
        header->destroy(payload);
    header->~SharedHeader();
    std::free(header);
}

void slang_rt_any_retain(const SlangTypeDesc* desc, void* data)
{
    if (desc != nullptr && desc->is_boxed != 0)
        slang_rt_shared_retain(data);
}

void slang_rt_any_drop(const SlangTypeDesc* desc, void* data)
{
    if (desc != nullptr && desc->is_boxed != 0)
        slang_rt_shared_drop(data);
}

uint64_t slang_rt_object_size(const SlangObjectTable* table)
{
    return static_cast<uint64_t>(table->size);
}

void slang_rt_object_drop(const SlangObjectTable* table, void* value)
{
    if (table->drop != nullptr)
        table->drop(value);
}

void slang_rt_object_relocate(const SlangObjectTable* table, void* value,
                              void* from, void* to)
{
    if (table->relocate != nullptr)
        table->relocate(value, from, to);
}

} // extern "C"
/// @endcond
