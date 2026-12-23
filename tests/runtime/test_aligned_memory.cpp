/// @file
/// @brief Everything that gives out memory for values aligns it as asked for, on any system.
///
/// A block may be aligned by luck. So each test takes several at once, and mixes alignments that
/// `malloc` has with others.

#include "aligned_memory.hpp"
#include "coro/coroutine_memory.hpp"

#include "slang/runtime/rt_coro.h"
#include "slang/runtime/rt_os.h"
#include "slang/runtime/rt_region.h"
#include "slang/runtime/rt_shared.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <span>
#include <vector>

namespace {

using slang::rt::is_aligned;

/// Below, at, and above what `malloc` gives, up to a page.
constexpr std::array<std::size_t, 7> kAligns{1, 8, 16, 32, 64, 256, 4096};

/// Two or more for some size classes of regions, whose blocks are used for each other, and one that
/// is too large for them.
constexpr std::array<std::size_t, 9> kSizes{1, 16, 40, 64, 96, 128, 1500, 2048, 5000};

/// Blocks of one kind at a time.
constexpr int kAtOnce = 6;

/// @brief A block of memory that holds its own number, to notice when another one overlaps it.
struct Block {
  unsigned char* bytes; ///< Where it is.
  std::size_t size;     ///< Its size.
  std::size_t align;    ///< Its alignment.
  unsigned char mark;   ///< What each byte holds.
};

/// @brief Tells whether all bytes have one value.
bool all_are(const unsigned char* bytes, std::size_t size, unsigned char value) {
  return std::ranges::all_of(std::span(bytes, size), [&](unsigned char b) { return b == value; });
}

/// @brief Checks a new block and fills it with a number of its own.
Block marked(void* memory, std::size_t size, std::size_t align, std::size_t number) {
  auto* const bytes = static_cast<unsigned char*>(memory);
  INFO("size " << size << ", alignment " << align);
  REQUIRE(bytes != nullptr);
  CHECK(is_aligned(bytes, align));
  CHECK(all_are(bytes, size, 0));
  const auto mark = static_cast<unsigned char>(number % 255 + 1);
  std::memset(bytes, mark, size);
  return {.bytes = bytes, .size = size, .align = align, .mark = mark};
}

int g_destroyed = 0; ///< values destroyed by count_destroyed()

/// @brief Destructor of a value whose first byte is 7.
void count_destroyed(void* payload) {
  CHECK(*static_cast<unsigned char*>(payload) == 7);
  ++g_destroyed;
}

} // namespace

TEST_CASE("align_up gives the next multiple", "[runtime][memory]") {
  using slang::rt::align_up;
  CHECK(align_up(0, 16) == 0);
  CHECK(align_up(1, 16) == 16);
  CHECK(align_up(16, 16) == 16);
  CHECK(align_up(17, 1) == 17);
}

TEST_CASE("Heap memory is aligned as asked for, also after it grew", "[runtime][memory]") {
  std::vector<void*> blocks;
  for (const std::size_t align : kAligns) {
    for (const std::size_t size : kSizes) {
      for (int i = 0; i < kAtOnce; ++i) {
        const auto bytes = static_cast<std::int64_t>(size);
        const Block block = marked(slang_rt_mem_alloc(bytes, align), size, align, blocks.size());
        auto* const grown =
            static_cast<unsigned char*>(slang_rt_mem_realloc(block.bytes, size, bytes * 3, align));
        CHECK(is_aligned(grown, align));
        CHECK(all_are(grown, size, block.mark));
        auto* const shrunk =
            static_cast<unsigned char*>(slang_rt_mem_realloc(grown, size * 3, 1, align));
        CHECK(is_aligned(shrunk, align));
        CHECK(shrunk[0] == block.mark);
        blocks.push_back(shrunk);
      }
    }
  }
  for (void* const block : blocks)
    slang_rt_mem_free(block);
}

TEST_CASE("Memory that cannot be had is no block", "[runtime][memory]") {
  CHECK(slang::rt::allocate_aligned(SIZE_MAX - 8, 64) == nullptr);
  CHECK(slang::rt::allocate_zeroed(SIZE_MAX - 8, 4096) == nullptr);
}

TEST_CASE("Region memory is aligned as asked for and never overlaps", "[runtime][region]") {
  SlangRegion* const region = slang_rt_region_new();
  std::vector<Block> live;
  std::size_t made = 0;
  const auto allocate = [&](std::size_t size, std::size_t align) {
    live.push_back(marked(slang_rt_region_alloc(region, size, align), size, align, made++));
  };
  // Freed blocks of every size and alignment wait for the next round, which must not take one that
  // is too small or stands wrong.
  for (int round = 0; round < 3; ++round) {
    for (const std::size_t align : kAligns) {
      for (const std::size_t size : kSizes) {
        for (int i = 0; i < kAtOnce; ++i)
          allocate(size, align);
      }
    }
    for (const Block& block : live)
      REQUIRE(all_are(block.bytes, block.size, block.mark));
    std::vector<Block> kept;
    for (std::size_t i = 0; i < live.size(); ++i) {
      if (i % 3 == 0)
        kept.push_back(live[i]);
      else
        slang_rt_region_free(region, live[i].bytes, live[i].size);
    }
    live = std::move(kept);
  }
  for (const Block& block : live) {
    auto* const grown = static_cast<unsigned char*>(
        slang_rt_region_realloc(region, block.bytes, block.size, block.size * 3, block.align));
    CHECK(is_aligned(grown, block.align));
    CHECK(all_are(grown, block.size, block.mark));
    CHECK(all_are(grown + block.size, block.size * 2, 0));
  }
  slang_rt_region_drop(region);
}

TEST_CASE("A region uses a freed block with a large alignment again", "[runtime][region]") {
  SlangRegion* const region = slang_rt_region_new();
  void* const first = slang_rt_region_alloc(region, 96, 64);
  slang_rt_region_free(region, first, 96);
  CHECK(slang_rt_region_alloc(region, 128, 64) == first);
  slang_rt_region_drop(region);
}

TEST_CASE("A shared box is aligned, counted, and freed whatever its type", "[runtime][memory]") {
  g_destroyed = 0;
  std::vector<void*> boxes;
  for (const std::size_t align : kAligns) {
    for (int i = 0; i < kAtOnce; ++i) {
      void* const payload =
          slang_rt_shared_new(static_cast<std::int64_t>(align), align, &count_destroyed);
      CHECK(is_aligned(payload, align));
      std::memset(payload, 7, align);
      boxes.push_back(payload);
    }
  }
  // The size of the count has no part in where the block starts.
  for (void* const payload : boxes) {
    for (int i = 0; i < 300; ++i)
      slang_rt_shared_retain(payload);
    for (int i = 0; i < 300; ++i)
      slang_rt_shared_drop(payload);
  }
  CHECK(g_destroyed == 0);
  for (void* const payload : boxes)
    slang_rt_shared_drop(payload);
  CHECK(g_destroyed == static_cast<int>(boxes.size()));
}

TEST_CASE("Values in a channel are aligned as asked for", "[runtime][coro]") {
  // What the channel destroys at the end is where it kept it.
  static std::size_t wanted = 0;
  static int destroyed = 0;
  destroyed = 0;
  int made = 0;
  for (const std::size_t align : kAligns) {
    wanted = align;
    for (int i = 0; i < kAtOnce; ++i) {
      SlangChan* const channel = slang_rt_chan_new(3, align, align, [](void* value) {
        CHECK(is_aligned(value, wanted));
        CHECK(*static_cast<unsigned char*>(value) == 7);
        ++destroyed;
      });
      std::vector<unsigned char> value(align, 7);
      for (int n = 0; n < 3; ++n, ++made)
        slang_rt_chan_send(channel, value.data());
      slang_rt_chan_drop(channel);
    }
  }
  CHECK(destroyed == made);
}

TEST_CASE("The result of a task is aligned as asked for", "[runtime][coro]") {
  using slang::rt::Task;
  g_destroyed = 0;
  std::vector<Task*> tasks;
  for (const std::size_t align : kAligns) {
    for (int i = 0; i < kAtOnce; ++i) {
      Task& task = slang::rt::new_task(align * 2, align, &count_destroyed);
      auto* const result = static_cast<unsigned char*>(task.result());
      CHECK(is_aligned(result, align));
      CHECK(result >= reinterpret_cast<unsigned char*>(&task + 1));
      CHECK(task.result_bytes() == align * 2);
      std::memset(result, 7, align * 2);
      tasks.push_back(&task);
    }
  }
  for (Task* const task : tasks) { // none was started: both references are ours
    task->drop_reference();
    task->drop_reference();
  }
  CHECK(g_destroyed == static_cast<int>(tasks.size()));
}
