/// @file
/// @brief Making, entering and leaving fibers.

#include "fiber.hpp"

#include "slang/support/compiler.h"

#include <cstdio>
#include <cstdlib>
#include <pthread.h>
#include <sys/mman.h>

#if SLANG_HAS_ASAN
#include <sanitizer/asan_interface.h>
#include <sanitizer/common_interface_defs.h>
#endif

namespace slang::rt::sim {

namespace {

/// Enough for deep calls without optimization and with a sanitizer.
constexpr std::size_t kStackBytes = std::size_t{256} * 1024;
/// Never accessible, so that a stack that overflows crashes instead of overwriting its neighbour.
/// As large as a page of memory gets on any system.
constexpr std::size_t kGuardBytes = std::size_t{64} * 1024;

/// The fiber that is being entered, for first_entry(), which takes no argument.
Fiber* entered_fiber = nullptr;

[[noreturn]] void give_up(const char* problem) {
  std::perror(problem);
  std::abort();
}

} // namespace

Fiber::Fiber() {
  pthread_attr_t attributes;
  if (::pthread_getattr_np(::pthread_self(), &attributes) != 0 ||
      ::pthread_attr_getstack(&attributes, &stack_bottom_, &stack_bytes_) != 0)
    give_up("simulator: bounds of the program's stack");
  ::pthread_attr_destroy(&attributes);
}

Fiber::Fiber(Entry entry) : stack_bytes_(kStackBytes), entry_(entry) {
  mapping_ = ::mmap(nullptr, kGuardBytes + kStackBytes, PROT_READ | PROT_WRITE,
                    MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
  if (mapping_ == MAP_FAILED || ::mprotect(mapping_, kGuardBytes, PROT_NONE) != 0)
    give_up("simulator: stack of a simulated thread");
  stack_bottom_ = static_cast<char*>(mapping_) + kGuardBytes;
#if defined(SLANG_SIM_USE_UCONTEXT)
  ::getcontext(&context_);
  context_.uc_stack.ss_sp = stack_bottom_;
  context_.uc_stack.ss_size = stack_bytes_;
  ::makecontext(&context_, &Fiber::first_entry, 0);
#else
  stack_pointer_ = prepare_stack(static_cast<char*>(stack_bottom_) + stack_bytes_, &first_entry);
#endif
}

Fiber::~Fiber() {
  if (mapping_ == nullptr)
    return;
#if SLANG_HAS_ASAN
  // Another mapping may get the same addresses
  __asan_unpoison_memory_region(stack_bottom_, stack_bytes_);
#endif
  ::munmap(mapping_, kGuardBytes + kStackBytes);
}

void Fiber::first_entry() {
#if SLANG_HAS_ASAN
  __sanitizer_finish_switch_fiber(nullptr, nullptr, nullptr);
#endif
  entered_fiber->entry_();
  std::abort(); // There is nowhere to return to
}

void Fiber::switch_to(Fiber& from, Fiber& to) {
  entered_fiber = &to;
#if SLANG_HAS_ASAN
  __sanitizer_start_switch_fiber(&from.fake_stack_, to.stack_bottom_, to.stack_bytes_);
#endif
#if defined(SLANG_SIM_USE_UCONTEXT)
  ::swapcontext(&from.context_, &to.context_);
#else
  slang_sim_switch_stack(&from.stack_pointer_, to.stack_pointer_);
#endif
#if SLANG_HAS_ASAN
  __sanitizer_finish_switch_fiber(from.fake_stack_, nullptr, nullptr);
#endif
}

} // namespace slang::rt::sim
