/// @file
/// @brief The sizes that memory for coroutine frames comes in.
///
/// Blocks of the same size can be used again for each other, so there should be few sizes. But what
/// a frame does not fill is wasted, and a program may have a million of them waiting. As in most
/// allocators there are four sizes from one power of two to the next: 128, 160, 192, 224, 256, 320
/// and so on. A frame of more than 128 bytes wastes less than a fifth of its block.
#ifndef SLANG_RUNTIME_CORO_FRAME_SIZES_HPP
#define SLANG_RUNTIME_CORO_FRAME_SIZES_HPP

#include <bit>
#include <cstddef>

namespace slang::rt {

/// @brief Smallest block, which also holds everything smaller.
inline constexpr std::size_t kSmallestFrameBlock = 128;

/// @brief Sizes from one power of two to the next.
inline constexpr std::size_t kSizesPerDoubling = 4;

/// @brief Finds the size of block for a frame.
/// @param bytes Size of the frame.
/// @return Number of the size, counted from 0.
[[nodiscard]] constexpr std::size_t frame_size_class(std::size_t bytes) noexcept {
  if (bytes <= kSmallestFrameBlock)
    return 0;
  // How often the smallest block doubles until just before the frame fits
  const auto doublings =
      static_cast<std::size_t>(std::bit_width(bytes - 1) - std::bit_width(kSmallestFrameBlock));
  const std::size_t start = kSmallestFrameBlock << doublings;
  const std::size_t step = start / kSizesPerDoubling;
  return doublings * kSizesPerDoubling + (bytes - start + step - 1) / step;
}

/// @brief Tells how large the blocks of a size are.
/// @param size_class Number of the size, from frame_size_class().
/// @return Bytes.
[[nodiscard]] constexpr std::size_t frame_block_bytes(std::size_t size_class) noexcept {
  const std::size_t start = kSmallestFrameBlock << (size_class / kSizesPerDoubling);
  return start + size_class % kSizesPerDoubling * (start / kSizesPerDoubling);
}

} // namespace slang::rt

#endif // SLANG_RUNTIME_CORO_FRAME_SIZES_HPP
