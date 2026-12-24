/// @file
/// @brief The functions of rt_io.h.

#include "coroutine_abi.hpp"
#include "io_handle.hpp"
#include "system_io.hpp"

#include "slang/runtime/rt_io.h"

#include <array>
#include <cstdint>

namespace {

using namespace slang::rt;

IoHandle* unwrap(SlangIo* io) {
  return reinterpret_cast<IoHandle*>(io);
}

SlangIo* wrap(IoHandle* handle) {
  return reinterpret_cast<SlangIo*>(handle);
}

} // namespace

// Documented in rt_io.h.
/// @cond
extern "C" {

SlangIo* slang_rt_io_adopt(int32_t fd) {
  return wrap(new IoHandle(fd));
}

int32_t slang_rt_io_share(int32_t fd, SlangIo** io) {
  const std::int32_t copy = copy_descriptor(fd); // two tasks may wait for the same one
  if (copy < 0)
    return copy;
  *io = wrap(new IoHandle(copy, IoHandle::Use::Shared));
  return 0;
}

int32_t slang_rt_io_pipe(SlangIo** read_end, SlangIo** write_end) {
  std::array<int, 2> ends{};
  if (const std::int32_t error = make_pipe(ends); error != 0)
    return error;
  *read_end = wrap(new IoHandle(ends[0]));
  *write_end = wrap(new IoHandle(ends[1]));
  return 0;
}

void slang_rt_io_close(SlangIo* io) {
  delete unwrap(io);
}

int64_t slang_rt_io_try_read(SlangIo* io, uint8_t* buf, int64_t len, uint32_t* seen) {
  if (len <= 0)
    return 0;
  *seen = unwrap(io)->changes(Side::Read);
  return unwrap(io)->try_read({buf, static_cast<std::size_t>(len)});
}

int64_t slang_rt_io_try_write(SlangIo* io, const uint8_t* buf, int64_t len, uint32_t* seen) {
  if (len <= 0)
    return 0;
  *seen = unwrap(io)->changes(Side::Write);
  return write_now(unwrap(io)->fd(), {buf, static_cast<std::size_t>(len)});
}

void slang_rt_io_wait(SlangIo* io, int32_t side, uint32_t /*seen*/) {
  unwrap(io)->wait_in_thread(static_cast<Side>(side));
}
SLANG_DEFINE_IN_COROUTINE(slang_rt_io_wait, ReadinessOperation, Nothing,
                          (SlangIo * io, int32_t side, uint32_t seen), &unwrap(io)->watched(),
                          static_cast<Side>(side), seen)

} // extern "C"
/// @endcond
