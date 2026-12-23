/// @file
/// @brief Reads numbers and strings from the bytes of an object file, never past their end.
#ifndef SLANG_RUNTIME_TRACE_BYTE_READER_HPP
#define SLANG_RUNTIME_TRACE_BYTE_READER_HPP

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string_view>

namespace slang::rt {

/// @brief Reads a value of type @p T at @p p, whatever its alignment.
/// @tparam T Trivially copyable type.
/// @param p Start of the bytes.
/// @return The value.
template <typename T> T load(const unsigned char* p) {
  T value{};
  std::memcpy(&value, p, sizeof(T));
  return value;
}

/// @brief Bounds-checked reader of a section's bytes.
struct ByteReader {
  const unsigned char* begin = nullptr; ///< Start of the section.
  std::size_t size = 0;                 ///< Its length.
  std::size_t pos = 0;                  ///< Next byte to read.
  bool failed = false;                  ///< Set once a read went past the end.

  /// @brief Tells whether @p n more bytes can be read.
  /// @param n Byte count.
  /// @return `true` when they lie inside the section.
  bool has(std::size_t n) {
    if (failed || n > size - pos) {
      failed = true;
      return false;
    }
    return true;
  }

  /// @brief Reads an unsigned value of @p n bytes, little-endian.
  /// @param n 1, 2, 4, or 8.
  /// @return The value, 0 after a failure.
  std::uint64_t fixed(std::size_t n) {
    if (!has(n))
      return 0;
    std::uint64_t value = 0;
    for (std::size_t i = 0; i < n; ++i)
      value |= static_cast<std::uint64_t>(begin[pos + i]) << (8 * i);
    pos += n;
    return value;
  }

  /// @brief Reads an unsigned LEB128 number.
  /// @return The value.
  std::uint64_t uleb() {
    std::uint64_t value = 0;
    unsigned shift = 0;
    while (has(1)) {
      const unsigned char byte = begin[pos++];
      if (shift < 64)
        value |= static_cast<std::uint64_t>(byte & 0x7FU) << shift;
      shift += 7;
      if ((byte & 0x80U) == 0)
        break;
    }
    return value;
  }

  /// @brief Reads a signed LEB128 number.
  /// @return The value.
  std::int64_t sleb() {
    std::int64_t value = 0;
    unsigned shift = 0;
    unsigned char byte = 0;
    while (has(1)) {
      byte = begin[pos++];
      if (shift < 64)
        value |= static_cast<std::int64_t>(byte & 0x7FU) << shift;
      shift += 7;
      if ((byte & 0x80U) == 0)
        break;
    }
    if (shift < 64 && (byte & 0x40U) != 0)
      value |= -(static_cast<std::int64_t>(1) << shift);
    return value;
  }

  /// @brief Reads a string that ends with a zero byte.
  /// @return The string, without the zero.
  std::string_view cstr() {
    const auto* start = reinterpret_cast<const char*>(begin + pos);
    const void* end = std::memchr(start, 0, size - pos);
    if (failed || end == nullptr) {
      failed = true;
      return {};
    }
    const auto len = static_cast<std::size_t>(static_cast<const char*>(end) - start);
    pos += len + 1;
    return {start, len};
  }
};

} // namespace slang::rt

#endif // SLANG_RUNTIME_TRACE_BYTE_READER_HPP
