/// @file
/// @brief Memory from the system's allocator with the alignment that its user names.
///
/// Purpose: how much alignment `malloc` gives depends on the system (16 bytes on x86-64, 8 on
/// 32-bit ARM), and how much a value needs depends on its type. So everything in the runtime that
/// gives out memory for values of a program takes both a size and an alignment, and gets its
/// memory here. Nothing else may assume a number.
///
/// All blocks are freed with std::free(). A system whose aligned blocks need another function for
/// that has to be handled in this file, and only here.
#ifndef SLANG_RUNTIME_ALIGNED_MEMORY_HPP
#define SLANG_RUNTIME_ALIGNED_MEMORY_HPP

#include "target_constants.hpp"

#include <cstddef>
#include <cstdint>
#include <cstdlib>

namespace slang::rt {

/// @brief Rounds up to a multiple of @p align.
/// @param value Size or address.
/// @param align A power of two.
/// @return The next multiple, or @p value if it is one.
[[nodiscard]] constexpr std::uintptr_t align_up(std::uintptr_t value, std::size_t align) noexcept {
  return (value + align - 1) & ~(std::uintptr_t{align} - 1);
}

/// @brief Tells whether an address is a multiple of @p align.
/// @param block Address.
/// @param align A power of two.
/// @return True for a null pointer too.
[[nodiscard]] inline bool is_aligned(const void* block, std::size_t align) noexcept {
  return (reinterpret_cast<std::uintptr_t>(block) & (align - 1)) == 0;
}

/// @brief Tells whether `malloc` aligns a block well enough.
///
/// It nearly always does, so the functions below leave only the rest to calls: in line, a small
/// block takes 14 instructions less.
/// @param bytes Size. Some allocators align a block smaller than kMallocAlign only to its size.
/// @param align Alignment that it needs, a power of two.
/// @return False when it takes one of the `_overaligned` functions.
[[nodiscard]] constexpr bool malloc_suffices(std::size_t bytes, std::size_t align) noexcept {
  return align <= 1 || (align <= kMallocAlign && align <= bytes);
}

/// @brief allocate_aligned() where malloc_suffices() says no.
/// @param bytes Size.
/// @param align A power of two.
/// @return Block, or null when there is no memory left.
[[nodiscard]] void* allocate_overaligned(std::size_t bytes, std::size_t align) noexcept;

/// @brief allocate_zeroed() where malloc_suffices() says no.
/// @param bytes Size.
/// @param align A power of two.
/// @return Block, or null when there is no memory left.
[[nodiscard]] void* allocate_zeroed_overaligned(std::size_t bytes, std::size_t align) noexcept;

/// @brief reallocate_aligned() where malloc_suffices() says no.
/// @param block As there.
/// @param old_bytes As there.
/// @param new_bytes As there.
/// @param align As there.
/// @return As there.
[[nodiscard]] void* reallocate_overaligned(void* block, std::size_t old_bytes,
                                           std::size_t new_bytes, std::size_t align) noexcept;

/// @brief Allocates without clearing.
/// @param bytes Size.
/// @param align A power of two.
/// @return Block, or null when there is no memory left.
[[nodiscard]] inline void* allocate_aligned(std::size_t bytes, std::size_t align) noexcept {
  return malloc_suffices(bytes, align) ? std::malloc(bytes) : allocate_overaligned(bytes, align);
}

/// @brief Allocates memory that is all zero.
/// @param bytes Size.
/// @param align A power of two.
/// @return Block, or null when there is no memory left.
[[nodiscard]] inline void* allocate_zeroed(std::size_t bytes, std::size_t align) noexcept {
  // New pages of the system are zero already, which only `calloc` knows.
  return malloc_suffices(bytes, align) ? std::calloc(1, bytes)
                                       : allocate_zeroed_overaligned(bytes, align);
}

/// @brief Gives a block another size, keeping what fits.
///
/// The system can grow a large block without copying it, but only one that needs no more than
/// kMallocAlign: it knows nothing of a larger alignment.
/// @param block From this file, with the same @p align; or null.
/// @param old_bytes Size it was allocated with.
/// @param new_bytes Size wanted.
/// @param align A power of two.
/// @return Block, or null when there is no memory left; @p block is still valid then.
[[nodiscard]] inline void* reallocate_aligned(void* block, std::size_t old_bytes,
                                              std::size_t new_bytes, std::size_t align) noexcept {
  return malloc_suffices(new_bytes, align)
             ? std::realloc(block, new_bytes)
             : reallocate_overaligned(block, old_bytes, new_bytes, align);
}

} // namespace slang::rt

#endif // SLANG_RUNTIME_ALIGNED_MEMORY_HPP
