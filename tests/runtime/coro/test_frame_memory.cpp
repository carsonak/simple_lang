/// @file
/// @brief Memory of frames: aligned as asked for, also when blocks are used again.

#include "frame_memory.hpp"

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cstddef>
#include <cstdint>

namespace slang::rt::test {
namespace {

/// @brief Tells whether an address is a multiple of @p align.
bool is_aligned(const void* block, std::size_t align) {
  return reinterpret_cast<std::uintptr_t>(block) % align == 0;
}

} // namespace

TEST_CASE("A frame is aligned as it needs, whatever was freed before", "[coro][memory]") {
  FrameMemory memory;
  constexpr std::array<std::size_t, 4> kAligns{1, 16, 64, 256};
  // One size that is kept for reuse, and one that is too large for it.
  for (const std::size_t bytes : {std::size_t{200}, std::size_t{10000}}) {
    // Several at once: a single one may be aligned by luck.
    std::array<std::array<void*, 8>, kAligns.size()> blocks{};
    for (int round = 0; round < 3; ++round) {
      for (std::size_t kind = 0; kind < kAligns.size(); ++kind) {
        for (void*& block : blocks[kind]) {
          block = memory.allocate(bytes, kAligns[kind]);
          CHECK(is_aligned(block, kAligns[kind]));
          CHECK(is_aligned(block, FrameMemory::kAlign));
        }
      }
      // The next round finds the blocks of every alignment mixed.
      for (auto& same_kind : blocks) {
        for (void* const block : same_kind)
          memory.free(block, bytes);
      }
    }
  }
}

} // namespace slang::rt::test
