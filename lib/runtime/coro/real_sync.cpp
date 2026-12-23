/// @file
/// @brief Starting and joining threads for programs.

#include "real_sync.hpp"

#include <algorithm>
#include <memory>

namespace slang::rt::sync {

namespace {

/// Less than this and the first call into the C library may already overflow.
constexpr std::size_t kSmallestStack = std::size_t{64} * 1024;

struct StartArguments {
  Thread::Entry entry;
  void* argument;
};

void* run_thread(void* raw) {
  const std::unique_ptr<StartArguments> start(static_cast<StartArguments*>(raw));
  start->entry(start->argument);
  return nullptr;
}

} // namespace

bool Thread::start(Entry entry, void* argument, std::size_t stack_bytes) {
  auto start = std::make_unique<StartArguments>(entry, argument);
  pthread_attr_t attributes;
  if (::pthread_attr_init(&attributes) != 0)
    return false;
  if (stack_bytes > 0)
    ::pthread_attr_setstacksize(&attributes, std::max(stack_bytes, kSmallestStack));
  const bool started = ::pthread_create(&handle_, &attributes, &run_thread, start.get()) == 0;
  ::pthread_attr_destroy(&attributes);
  if (started)
    (void)start.release(); // run_thread() frees it
  return started;
}

std::size_t Thread::default_stack_bytes() noexcept {
  std::size_t bytes = 0;
  pthread_attr_t attributes;
  if (::pthread_attr_init(&attributes) != 0)
    return 0;
  (void)::pthread_attr_getstacksize(&attributes, &bytes);
  ::pthread_attr_destroy(&attributes);
  return bytes;
}

void Thread::join() {
  ::pthread_join(handle_, nullptr);
}

} // namespace slang::rt::sync
