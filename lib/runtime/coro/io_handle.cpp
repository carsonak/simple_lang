/// @file
/// @brief Opening for the poller, and waiting without it.

#include "io_handle.hpp"

#include "race_view.hpp"
#include "scheduler.hpp"
#include "system_io.hpp"
#include "worker.hpp"

#include "slang/runtime/rt_io.h"
#include "slang/runtime/rt_panic.h"

#include <string>
#include <system_error>

namespace slang::rt {

IoHandle::IoHandle(int fd, Use use) noexcept : fd_(fd), use_(use) {
  if (use == Use::Own)
    make_non_blocking(fd);
}

std::int64_t IoHandle::try_read(std::span<std::uint8_t> into) const noexcept {
  // Another program may be faster and take it in between. Then this read waits, as it would have
  // without coroutines.
  if (use_ == Use::Shared && !is_ready(fd_, Side::Read))
    return SLANG_IO_NOT_NOW;
  return read_now(fd_, into);
}

IoHandle::~IoHandle() {
  if (Descriptor* const watched = watched_.load()) {
    const Hidden from_race_detector; // all descriptors are in one table
    Scheduler::current()->events().close(*watched);
  }
  close_descriptor(fd_);
}

Descriptor& IoHandle::watched() {
  if (Descriptor* const descriptor = watched_.load())
    return *descriptor;
  const sync::LockScope scope(opening_);
  if (Descriptor* const descriptor = watched_.load())
    return *descriptor;
  int error = 0;
  Descriptor* descriptor = nullptr;
  {
    const Hidden from_race_detector; // all descriptors are in one table
    descriptor = Scheduler::current()->events().open(fd_, error);
  }
  if (descriptor == nullptr) {
    const std::string reason =
        "the system cannot watch another descriptor: " + std::generic_category().message(error);
    slang_rt_panic("RT0003", reason.c_str());
  }
  watched_.store(descriptor);
  return *descriptor;
}

void IoHandle::wait_in_thread(Side side) const {
  const BlockingScope makes_up_for_this_worker;
  wait_until_ready(fd_, side);
}

} // namespace slang::rt
