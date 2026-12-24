/// Pipes: what is written to one end is read from the other. A coroutine that waits at
/// a pipe lets others run.

extern "C" fun slang_rt_io_pipe(read_end: *mut RawPtr, write_end: *mut RawPtr) -> i32;
extern "C" fun slang_rt_io_share(fd: i32, io: *mut RawPtr) -> i32;
extern "C" fun slang_rt_io_close(io: RawPtr);
extern "C" fun slang_rt_io_try_read(io: RawPtr, buf: RawPtr, len: i64, seen: *mut u32) -> i64;
extern "C" fun slang_rt_io_try_write(io: RawPtr, buf: RawPtr, len: i64, seen: *mut u32) -> i64;
@[suspends]
extern "C" fun slang_rt_io_wait(io: RawPtr, side: i32, seen: u32);

/// What a try gives when it is worth to wait and try again; SLANG_IO_NOT_NOW.
const NOT_NOW: i64 = -9223372036854775807 - 1;
const READ_SIDE: i32 = 0;
const WRITE_SIDE: i32 = 1;

/// The end of a pipe that is read from. Reading gives 0 bytes once every writer is
/// closed and everything was read.
@[coroutines(any)]
pub struct PipeReader {
    handle: RawPtr;

    /// Takes over a handle of the runtime. For `std.process`.
    @[unsafe(call)]
    pub fun of_handle(handle: RawPtr) -> Self { return PipeReader.{ handle: handle }; }

    /// Reads from a stream that this program was started with, and shares with others.
    @[unsafe]
    fun of_stream(fd: i32) -> Result![PipeReader, IoError] {
        var handle = 0 as RawPtr;
        const error = slang_rt_io_share(fd, handle.&mut);
        if error != 0 { return Result![PipeReader, IoError].Err(io_error_from_errno(error)); }
        return Result![PipeReader, IoError].Ok(PipeReader.{ handle: handle });
    }

    /// Waits until there is something, and reads as much of it as fits.
    @[unsafe]
    pub fun read(self: *mut Self, buf: []mut u8) -> Result![usize, IoError] {
        var seen: u32 = 0;
        for {
            const n = slang_rt_io_try_read(self.handle, slice_ptr(buf), buf.len() as i64, seen.&mut);
            if n >= 0 {
                return Result![usize, IoError].Ok(n as usize);
            }
            if n != NOT_NOW {
                return Result![usize, IoError].Err(io_error_from_errno(n as i32));
            }
            slang_rt_io_wait(self.handle, READ_SIDE, seen);
        }
    }

    @[unsafe]
    pub fun drop(self: *mut Self) { slang_rt_io_close(self.handle); }
}

/// The end of a pipe that is written to. Writing fails with `BrokenPipe` once the
/// reader is closed. Dropping it tells the reader that nothing more comes.
@[coroutines(any)]
pub struct PipeWriter {
    handle: RawPtr;

    /// Takes over a handle of the runtime. For `std.process`.
    @[unsafe(call)]
    pub fun of_handle(handle: RawPtr) -> Self { return PipeWriter.{ handle: handle }; }

    /// Waits until there is room, and writes as much as fits. `write_fully` writes all.
    @[unsafe]
    pub fun write(self: *mut Self, buf: []u8) -> Result![usize, IoError] {
        var seen: u32 = 0;
        for {
            const n = slang_rt_io_try_write(self.handle, slice_ptr(buf), buf.len() as i64, seen.&mut);
            if n >= 0 {
                return Result![usize, IoError].Ok(n as usize);
            }
            if n != NOT_NOW {
                return Result![usize, IoError].Err(io_error_from_errno(n as i32));
            }
            slang_rt_io_wait(self.handle, WRITE_SIDE, seen);
        }
    }

    pub fun flush(self: *mut Self) -> Result![(), IoError] {
        return Result![(), IoError].Ok(());
    }

    @[unsafe]
    pub fun drop(self: *mut Self) { slang_rt_io_close(self.handle); }
}

/// Makes a pipe, and gives the end to read from and the end to write to.
@[unsafe]
pub fun pipe() -> Result![(PipeReader, PipeWriter), IoError] {
    var read_end: RawPtr = 0 as RawPtr;
    var write_end: RawPtr = 0 as RawPtr;
    const error = slang_rt_io_pipe(read_end.&mut, write_end.&mut);
    if error != 0 {
        return Result![(PipeReader, PipeWriter), IoError].Err(io_error_from_errno(error));
    }
    return Result![(PipeReader, PipeWriter), IoError].Ok((PipeReader.{ handle: read_end }, PipeWriter.{ handle: write_end }));
}
