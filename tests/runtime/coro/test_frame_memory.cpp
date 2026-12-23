/// @file
/// @brief Memory of frames: aligned as asked for, also when blocks are used again.

#include "frame_memory.hpp"
#include "frame_sizes.hpp"

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cstddef>

namespace slang::rt::test {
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
          CHECK(is_aligned(block, kMallocAlign));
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

TEST_CASE("A frame gets the smallest block that holds it", "[coro][memory]") {
  for (std::size_t bytes = 1; bytes <= 20000; ++bytes) {
    const std::size_t size_class = frame_size_class(bytes);
    const std::size_t block = frame_block_bytes(size_class);
    REQUIRE(block >= bytes);
    REQUIRE((size_class == 0 || frame_block_bytes(size_class - 1) < bytes));
    REQUIRE((block == kSmallestFrameBlock || (block - bytes) * 5 < block));
    REQUIRE(block % kMallocAlign == 0);
  }
}

} // namespace slang::rt::test
