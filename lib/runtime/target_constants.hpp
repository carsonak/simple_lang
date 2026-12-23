/// @file
/// @brief What differs between the systems that the runtime is compiled for.
///
/// Purpose: the runtime is compiled once for each system, so all of this is known while compiling,
/// and supporting another processor starts with a look at this file. Nothing else in the runtime
/// may write such a number itself.
///
/// A build can set each constant that has a macro, for example `-DSLANG_CACHE_LINE_BYTES=128`: to
/// tune for one processor, or to try here what another system would do.
///
/// The compiler does not use this file. One compiler makes code for every system, so it asks LLVM's
/// data layout of the target that a program is compiled for.
#ifndef SLANG_RUNTIME_TARGET_CONSTANTS_HPP
#define SLANG_RUNTIME_TARGET_CONSTANTS_HPP

#include <cstddef>

#ifndef SLANG_MALLOC_ALIGN
/// Alignment of every block that `malloc` gives: 16 on x86-64, 8 on 32-bit ARM. A build may only
/// lower it.
#define SLANG_MALLOC_ALIGN alignof(std::max_align_t)
#endif

#ifndef SLANG_CACHE_LINE_BYTES
/// Bytes that two processor cores pass between them at once. The values are those that Go pads for
/// (`internal/cpu`); too large wastes memory, too small wastes time.
#if defined(__aarch64__) || defined(__powerpc64__)
#define SLANG_CACHE_LINE_BYTES 128
#elif defined(__s390x__)
#define SLANG_CACHE_LINE_BYTES 256
#elif defined(__arm__) || defined(__mips__)
#define SLANG_CACHE_LINE_BYTES 32
#else
#define SLANG_CACHE_LINE_BYTES 64
#endif
#endif

namespace slang::rt {

/// What SLANG_MALLOC_ALIGN says.
inline constexpr std::size_t kMallocAlign = SLANG_MALLOC_ALIGN;
static_assert(kMallocAlign >= 8 && kMallocAlign <= alignof(std::max_align_t));
static_assert((kMallocAlign & (kMallocAlign - 1)) == 0, "alignments are powers of two");

/// What SLANG_CACHE_LINE_BYTES says. Things that different threads change often lie this far apart.
inline constexpr std::size_t kCacheLineBytes = SLANG_CACHE_LINE_BYTES;
static_assert((kCacheLineBytes & (kCacheLineBytes - 1)) == 0, "alignments are powers of two");

/// Whether addresses can run out before memory does, as on 32-bit systems.
inline constexpr bool kHasSmallAddressSpace = sizeof(void*) == 4;

/// @brief Tells the processor that this thread waits for another one in a short loop.
///
/// It then leaves more to the other thread of its core and saves power. On processors that are not
/// named here nothing happens, which is only slower.
inline void pause_in_spin_loop() noexcept {
#if defined(__x86_64__) || defined(__i386__)
  __builtin_ia32_pause();
#elif defined(__aarch64__)
  __asm__ volatile("isb"); // `yield` does nothing on most of them
#elif defined(__arm__) && __ARM_ARCH >= 7
  __asm__ volatile("yield");
#elif defined(__riscv)
  __asm__ volatile(".insn i 0x0F, 0, x0, x0, 0x010"); // `pause`, which older ones ignore
#endif
}

} // namespace slang::rt

#endif // SLANG_RUNTIME_TARGET_CONSTANTS_HPP
