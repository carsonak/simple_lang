/// @file
/// @brief Bytes as text: valid UTF-8, order, and hashes.

#include "slang/runtime/rt_os.h"
#include "slang/runtime/rt_panic.h"

#include <string>

// Documented in rt_os.h.
/// @cond
extern "C" {

int64_t slang_rt_utf8_prefix(const uint8_t* ptr, int64_t len) {
  const auto tail = [&](int64_t at) {
    return at < len && (ptr[at] & 0xC0U) == 0x80U;
  };
  for (int64_t i = 0; i < len;) {
    const uint8_t b = ptr[i];
    if (b < 0x80U) {
      i += 1;
    } else if (b >= 0xC2U && b <= 0xDFU) {
      if (!tail(i + 1))
        return i;
      i += 2;
    } else if ((b & 0xF0U) == 0xE0U) {
      // Overlong forms and surrogates are not UTF-8.
      if (!tail(i + 1) || !tail(i + 2) || (b == 0xE0U && ptr[i + 1] < 0xA0U) ||
          (b == 0xEDU && ptr[i + 1] > 0x9FU))
        return i;
      i += 3;
    } else if (b >= 0xF0U && b <= 0xF4U) {
      // Overlong forms and values past U+10FFFF are not UTF-8.
      if (!tail(i + 1) || !tail(i + 2) || !tail(i + 3) || (b == 0xF0U && ptr[i + 1] < 0x90U) ||
          (b == 0xF4U && ptr[i + 1] > 0x8FU))
        return i;
      i += 4;
    } else {
      return i;
    }
  }
  return len;
}

void slang_rt_text_cut(const uint8_t* ptr, int64_t len, int64_t at, const char* place) {
  const auto is_inside = [&](int64_t i) {
    return i < len && (ptr[i] & 0xC0U) == 0x80U;
  };
  int64_t before = at;
  while (before > 0 && is_inside(before))
    --before;
  int64_t after = at;
  while (is_inside(after))
    ++after;
  const std::string message = "byte " + std::to_string(at) +
                              " is inside a character, which goes from " + std::to_string(before) +
                              " to " + std::to_string(after) + place;
  slang_rt_panic("RT0020", message.c_str());
}

uint64_t slang_rt_hash_seed(void) {
  static const uint64_t kSeed = [] {
    uint64_t value = 0;
    // Without random numbers, the time still differs from run to run, though it can be guessed.
    if (slang_rt_os_getrandom(reinterpret_cast<uint8_t*>(&value), sizeof value) != sizeof value)
      value = static_cast<uint64_t>(slang_rt_os_clock_ns());
    return value;
  }();
  return kSeed;
}

uint64_t slang_rt_hash_bytes(uint64_t start, const char* ptr, int64_t len) {
  uint64_t h = start;
  for (int64_t i = 0; i < len; ++i)
    h = (h ^ static_cast<unsigned char>(ptr[i])) * 1099511628211ULL;
  return h;
}

int32_t slang_rt_str_cmp(const char* a, int64_t a_len, const char* b, int64_t b_len) {
  const int32_t head = slang_rt_mem_cmp(a, b, a_len < b_len ? a_len : b_len);
  if (head != 0)
    return head;
  return a_len < b_len ? -1 : (a_len > b_len ? 1 : 0);
}

} // extern "C"
/// @endcond
