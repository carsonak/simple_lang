/// @file std/io/io.sl
/// @brief Core I/O interfaces, errors, standard streams, Cursor, BufReader, and BufWriter.

import std.collections;

extern "C" fun slang_rt_os_error_kind(error: i32) -> i32;
extern "C" fun slang_rt_stdout_flush() -> i32;
extern "C" fun slang_rt_os_write(fd: i32, buf: RawPtr, len: i64) -> i64;
extern "C" fun slang_rt_mem_alloc(size: i64, align: u64) -> RawPtr;
extern "C" fun slang_rt_mem_free(ptr: RawPtr);
extern "C" fun slang_rt_mem_copy(dst: RawPtr, src: RawPtr, n: i64);
extern "C" fun slang_rt_mem_move(dst: RawPtr, src: RawPtr, n: i64);

pub enum SeekFrom {
    Start(u64),
    Current(i64),
    End(i64),
}

pub enum IoError {
    NotFound,
    PermissionDenied,
    AlreadyExists,
    WouldBlock,
    BrokenPipe,
    UnexpectedEof,
    InvalidInput,
    OsError(i32),
}

/// Gives an error of the system its meaning. `code` is the system's number, negated or
/// not, as the functions of the runtime return it.
@[unsafe]
pub fun io_error_from_errno(code: i32) -> IoError {
    const error = if code < 0 { yield -code; } else { yield code; };
    // Numbered as in rt_os.h, since each system has numbers of its own.
    return match slang_rt_os_error_kind(error) {
        1 => IoError.NotFound,
        2 => IoError.PermissionDenied,
        3 => IoError.AlreadyExists,
        4 => IoError.WouldBlock,
        5 => IoError.BrokenPipe,
        6 => IoError.InvalidInput,
        _ => IoError.OsError(error),
    };
}

pub interface Reader {
    fun read(self: *mut Self, buf: []mut u8) -> Result![usize, IoError];
}

pub interface Writer {
    fun write(self: *mut Self, buf: []u8) -> Result![usize, IoError];
    fun flush(self: *mut Self) -> Result![(), IoError];
}

pub interface Seeker {
    fun seek(self: *mut Self, pos: SeekFrom) -> Result![u64, IoError];
}

pub interface Closer {
    fun close(self: *mut Self) -> Result![(), IoError];
}

pub struct StdIn {
    fd: i32;

    pub fun new() -> Self {
        return StdIn.{ fd: 0 };
    }

    /// Waits until there is something, and reads as much of it as fits. What was
    /// printed is shown first, so that a question is seen before its answer is awaited.
    @[unsafe]
    pub fun read(self: *mut Self, buf: []mut u8) -> Result![usize, IoError] {
        _ = slang_rt_stdout_flush();
        var stream = PipeReader.of_stream(self.fd)?;
        return stream.read(buf);
    }
}

pub struct StdOut {
    fd: i32;

    pub fun new() -> Self {
        return StdOut.{ fd: 1 };
    }

    @[unsafe]
    pub fun write(self: *mut Self, buf: []u8) -> Result![usize, IoError] {
        const n = slang_rt_os_write(self.fd, slice_ptr(buf), buf.len() as i64);
        if n < 0 {
            return Result![usize, IoError].Err(io_error_from_errno(n as i32));
        }
        return Result![usize, IoError].Ok(n as usize);
    }

    /// Writes all of `s`.
    pub fun write_str(self: *mut Self, s: str) -> Result![(), IoError] {
        return write_fully(self, s as []u8);
    }

    /// Writes what `print` has collected so far.
    @[unsafe]
    pub fun flush(self: *mut Self) -> Result![(), IoError] {
        const n = slang_rt_stdout_flush();
        if n < 0 {
            return Result![(), IoError].Err(io_error_from_errno(n));
        }
        return Result![(), IoError].Ok(());
    }
}

pub struct StdErr {
    fd: i32;

    pub fun new() -> Self {
        return StdErr.{ fd: 2 };
    }

    @[unsafe]
    pub fun write(self: *mut Self, buf: []u8) -> Result![usize, IoError] {
        const n = slang_rt_os_write(self.fd, slice_ptr(buf), buf.len() as i64);
        if n < 0 {
            return Result![usize, IoError].Err(io_error_from_errno(n as i32));
        }
        return Result![usize, IoError].Ok(n as usize);
    }

    /// Writes all of `s`.
    pub fun write_str(self: *mut Self, s: str) -> Result![(), IoError] {
        return write_fully(self, s as []u8);
    }

    pub fun flush(self: *mut Self) -> Result![(), IoError] {
        return Result![(), IoError].Ok(());
    }
}

pub fun stdin() -> StdIn { return StdIn(); }
pub fun stdout() -> StdOut { return StdOut(); }
pub fun stderr() -> StdErr { return StdErr(); }

pub struct Cursor {
    data: []u8;
    pos: usize;

    pub fun new(data: []u8) -> Self {
        return Cursor.{ data: data, pos: 0 };
    }

    pub fun position(self: *Self) -> usize {
        return self.pos;
    }

    @[unsafe]
    pub fun read(self: *mut Self, buf: []mut u8) -> Result![usize, IoError] {
        const total = self.data.len();
        if self.pos >= total {
            return Result![usize, IoError].Ok(0);
        }
        const avail = total - self.pos;
        const n = if buf.len() < avail { yield buf.len(); } else { yield avail; };
        slang_rt_mem_copy(slice_ptr(buf), ptr_offset(slice_ptr(self.data), self.pos), n as i64);
        self.pos += n;
        return Result![usize, IoError].Ok(n);
    }

    pub fun seek(self: *mut Self, sf: SeekFrom) -> Result![u64, IoError] {
        const total = self.data.len() as i64;
        var next_pos: i64 = 0;
        match sf {
            SeekFrom.Start(off) => { next_pos = off as i64; }
            SeekFrom.Current(d) => { next_pos = (self.pos as i64) + d; }
            SeekFrom.End(d) => { next_pos = total + d; }
        }
        if next_pos < 0 {
            return Result![u64, IoError].Err(IoError.InvalidInput);
        }
        self.pos = next_pos as usize;
        return Result![u64, IoError].Ok(self.pos as u64);
    }
}

/// In-memory `Writer` that collects everything written to it.
pub struct MemWriter {
    buf: collections.ByteBuf;

    pub fun new(cap: usize = 64) -> Self {
        return MemWriter.{ buf: collections.ByteBuf(cap: cap) };
    }

    pub fun write(self: *mut Self, src: []u8) -> Result![usize, IoError] {
        self.buf.push_bytes(src);
        return Result.Ok(src.len());
    }

    pub fun flush(self: *mut Self) -> Result![(), IoError] {
        return Result.Ok(());
    }

    pub fun as_bytes(self: *Self) -> []u8 {
        return self.buf as []u8;
    }

    pub fun as_str(self: *Self) -> str {
        return self.buf.as_str();
    }
}

/// Buffers reads from another reader, given by value (`BufReader(file)`) or
/// borrowed (`BufReader(file.&mut)`).
@[coroutines(any)]
pub struct BufReader![R: Reader] {
    inner: R;
    buf: RawPtr;
    cap: usize;
    pos: usize;
    filled: usize;

    @[unsafe]
    pub fun new(inner: R, cap: usize = 4096) -> Self {
        const c: usize = if cap == 0 { yield 4096; } else { yield cap; };
        return BufReader![R].{
            inner: move inner,
            buf: slang_rt_mem_alloc(c as i64, 1),
            cap: c,
            pos: 0,
            filled: 0,
        };
    }

    /// Makes unread bytes available when there are none and returns how many
    /// there are; `0` means end of input.
    pub fun fill(self: *mut Self) -> Result![usize, IoError] {
        if self.pos >= self.filled {
            self.refill()?;
        }
        return Result.Ok(self.filled - self.pos);
    }

    /// Apart from `fill`, so that reading single bytes stays small and inline.
    @[noinline]
    @[unsafe]
    fun refill(self: *mut Self) -> Result![(), IoError] {
        self.pos = 0;
        self.filled = 0;
        const n = self.inner.read(slice_from_raw![u8](self.buf, self.cap))?;
        // A reader of the program's own may claim more than there is room for.
        if n > self.cap {
            return Result.Err(IoError.InvalidInput);
        }
        self.filled = n;
        return Result.Ok(());
    }

    /// The bytes read ahead and not yet consumed; empty until `fill` finds some.
    @[unsafe]
    pub fun buffered(self: *Self) -> []u8 {
        return slice_from_raw![u8](ptr_offset(self.buf, self.pos), self.filled - self.pos) as []u8;
    }

    /// Consumes the first `n` of the `buffered` bytes (at most all of them).
    pub fun consume(self: *mut Self, n: usize) {
        const left = self.filled - self.pos;
        self.pos += if n < left { yield n; } else { yield left; };
    }

    /// Returns the next byte without consuming it, or `-1` at end of input.
    @[unsafe]
    pub fun peek_byte(self: *mut Self) -> Result![i32, IoError] {
        if self.fill()? == 0 {
            return Result.Ok(-1);
        }
        return Result.Ok(ptr_read![u8](ptr_offset(self.buf, self.pos)) as i32);
    }

    /// Passes over the byte that `peek_byte` has just returned.
    pub fun skip_byte(self: *mut Self) {
        if self.pos < self.filled {
            self.pos += 1;
        }
    }

    /// Consumes and returns the next byte, or returns `-1` at end of input.
    pub fun read_byte(self: *mut Self) -> Result![i32, IoError] {
        const b = self.peek_byte()?;
        if b >= 0 {
            self.pos += 1;
        }
        return Result.Ok(b);
    }

    @[unsafe]
    pub fun read(self: *mut Self, out: []mut u8) -> Result![usize, IoError] {
        const avail = self.fill()?;
        const take = if out.len() < avail { yield out.len(); } else { yield avail; };
        slang_rt_mem_copy(slice_ptr(out), ptr_offset(self.buf, self.pos), take as i64);
        self.pos += take;
        return Result.Ok(take);
    }

    /// Fills `out` completely, or fails with `UnexpectedEof`.
    pub fun read_exact(self: *mut Self, out: []mut u8) -> Result![(), IoError] {
        var off: usize = 0;
        for off < out.len() {
            const n = self.read(out[off..])?;
            if n == 0 {
                return Result.Err(IoError.UnexpectedEof);
            }
            off += n;
        }
        return Result.Ok(());
    }

    /// Appends the next line to `out`, without its line ending (`\n` or `\r\n`).
    /// Returns false when the input was already at its end, and fails with
    /// `InvalidInput` when the line is not UTF-8.
    @[unsafe]
    pub fun read_line(self: *mut Self, out: *mut String) -> Result![bool, IoError] {
        var line = collections.ByteBuf();
        var b = self.read_byte()?;
        if b < 0 {
            return Result.Ok(false);
        }
        for b >= 0 and b != 10 {
            line.push_byte(b as u8);
            b = self.read_byte()?;
        }
        if b == 10 and line.len() > 0 and (line as []u8)[line.len() - 1] == 13 {
            line.resize(line.len() - 1);
        }
        match str.from_utf8(line as []u8) {
            Result.Ok(text) => { out.push_str(text); },
            Result.Err(_) => { return Result.Err(IoError.InvalidInput); },
        }
        return Result.Ok(true);
    }

    @[unsafe]
    pub fun drop(self: *mut Self) {
        slang_rt_mem_free(self.buf);
    }
}

/// Buffers writes to another writer, given by value or borrowed.
///
/// Dropping flushes but has to ignore errors, so call `flush` to see them.
@[coroutines(any)]
pub struct BufWriter![W: Writer] {
    inner: W;
    buf: RawPtr;
    cap: usize;
    /// Where the bytes start that were not passed on yet. It is only above 0 in `drain`, and
    /// after a task was cancelled there: the destructor then goes on from that point.
    start: usize;
    used: usize;

    @[unsafe]
    pub fun new(inner: W, cap: usize = 4096) -> Self {
        const c: usize = if cap == 0 { yield 4096; } else { yield cap; };
        return BufWriter![W].{
            inner: move inner,
            buf: slang_rt_mem_alloc(c as i64, 1),
            cap: c,
            start: 0,
            used: 0,
        };
    }

    /// Passes the buffered bytes on. Bytes that were accepted before an error
    /// are not written a second time by a later flush.
    @[unsafe]
    fun drain(self: *mut Self) -> Result![(), IoError] {
        var failed: Option![IoError] = Option.None;
        for self.start < self.used {
            const left = self.used - self.start;
            match self.inner.write(slice_from_raw![u8](ptr_offset(self.buf, self.start), left)[..]) {
                Result.Ok(n) => {
                    if n == 0 {
                        failed = Option.Some(IoError.UnexpectedEof);
                        break;
                    }
                    if n > left {
                        failed = Option.Some(IoError.InvalidInput);
                        break;
                    }
                    self.start += n;
                }
                Result.Err(e) => {
                    failed = Option.Some(e);
                    break;
                }
            }
        }
        self.used -= self.start;
        slang_rt_mem_move(self.buf, ptr_offset(self.buf, self.start), self.used as i64);
        self.start = 0;
        return match failed {
            Option.Some(e) => Result![(), IoError].Err(e),
            Option.None => Result![(), IoError].Ok(()),
        };
    }

    pub fun flush(self: *mut Self) -> Result![(), IoError] {
        self.drain()?;
        return self.inner.flush();
    }

    @[unsafe]
    pub fun write(self: *mut Self, src: []u8) -> Result![usize, IoError] {
        if self.used + src.len() > self.cap {
            self.drain()?;
        }
        if src.len() >= self.cap {
            return self.inner.write(src);
        }
        slang_rt_mem_copy(ptr_offset(self.buf, self.used), slice_ptr(src), src.len() as i64);
        self.used += src.len();
        return Result.Ok(src.len());
    }

    pub fun write_all(self: *mut Self, data: []u8) -> Result![(), IoError] {
        return write_fully(self, data);
    }

    pub fun write_str(self: *mut Self, s: str) -> Result![(), IoError] {
        return write_fully(self, s as []u8);
    }

    @[unsafe]
    pub fun drop(self: *mut Self) {
        _ = self.flush();
        slang_rt_mem_free(self.buf);
    }
}

/// Writes all of `data`, repeating short writes.
pub fun write_fully![W: Writer](w: *mut W, data: []u8) -> Result![(), IoError] {
    var off: usize = 0;
    for off < data.len() {
        const n = w.write(data[off..])?;
        if n == 0 {
            return Result.Err(IoError.UnexpectedEof);
        }
        off += n;
    }
    return Result.Ok(());
}
