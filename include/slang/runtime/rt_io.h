/// @file
/// @brief Reading from and writing to pipes and sockets without blocking a thread.
///
/// A read consists of trying, waiting for a change, and trying again:
///
///     uint32_t seen;
///     int64_t n;
///     while ((n = slang_rt_io_try_read(io, buf, len, &seen)) == SLANG_IO_NOT_NOW)
///         slang_rt_io_wait(io, SLANG_IO_READ, seen);
///
/// `seen` makes sure that a change between the two calls is not missed. After a cancelled wait
/// nothing has been read, and the buffer is not touched any more.
#ifndef SLANG_RUNTIME_RT_IO_H
#define SLANG_RUNTIME_RT_IO_H

#include "slang/runtime/rt_coro.h"
#include "slang/runtime/rt_types.h"

#ifdef __cplusplus
extern "C" {
#endif

/// A pipe's end, a socket, or another descriptor that can be waited for.
typedef struct SlangIo SlangIo;

/// Result of a try when there is nothing to read, or no room to write, at the moment.
#define SLANG_IO_NOT_NOW INT64_MIN

/// @name Sides, for slang_rt_io_wait()
/// @{
#define SLANG_IO_READ 0  ///< To read.
#define SLANG_IO_WRITE 1 ///< To write.
/// @}

/// @brief Takes over a descriptor of the system, and makes it not block.
/// @param fd Descriptor; slang_rt_io_close() closes it.
/// @return Handle.
SlangIo* slang_rt_io_adopt(int32_t fd);
/// @brief Opens a descriptor that other programs use too, such as stdin, and leaves it as it is.
/// @param fd Descriptor, which stays open.
/// @param io Set to a handle for reading; slang_rt_io_close() frees it.
/// @return 0, or `-errno`.
int32_t slang_rt_io_share(int32_t fd, SlangIo** io);
/// @brief Makes a pipe. What is written to one end is read from the other.
/// @param read_end Set to the end to read from.
/// @param write_end Set to the end to write to.
/// @return 0, or `-errno`.
int32_t slang_rt_io_pipe(SlangIo** read_end, SlangIo** write_end);
/// @brief Closes the descriptor and frees the handle. Nobody may wait for it.
/// @param io Handle.
void slang_rt_io_close(SlangIo* io);
/// @brief Reads what is there.
/// @param io Handle.
/// @param buf Where to.
/// @param len Room in @p buf.
/// @param seen Set to what slang_rt_io_wait() needs.
/// @return Bytes read, 0 at the end, SLANG_IO_NOT_NOW, or `-errno`.
int64_t slang_rt_io_try_read(SlangIo* io, uint8_t* buf, int64_t len, uint32_t* seen)
    SLANG_ACCESS(write_only, 2, 3);
/// @brief Writes as much as there is room for.
/// @param io Handle.
/// @param buf Bytes.
/// @param len How many.
/// @param seen Set to what slang_rt_io_wait() needs.
/// @return Bytes written, SLANG_IO_NOT_NOW, or `-errno`.
int64_t slang_rt_io_try_write(SlangIo* io, const uint8_t* buf, int64_t len, uint32_t* seen)
    SLANG_ACCESS(read_only, 2, 3);
/// @brief Waits until it is worth trying again: a side has changed since the last try.
/// @param io Handle.
/// @param side SLANG_IO_READ or SLANG_IO_WRITE.
/// @param seen What the last try set.
SLANG_WAIT_OPERATION(void, slang_rt_io_wait, SlangIo* io, int32_t side, uint32_t seen);

#ifdef __cplusplus
} // extern "C"
#endif

#endif // SLANG_RUNTIME_RT_IO_H
