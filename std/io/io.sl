/// @file std/io/io.sl
/// @brief Core I/O interfaces, errors, standard streams, Cursor, BufReader, and BufWriter.

import std.collections;

extern "C" fun slang_rt_os_read(fd: i32, buf: *mut u8, len: i64) -> i64;
extern "C" fun slang_rt_os_write(fd: i32, buf: *u8, len: i64) -> i64;
extern "C" fun slang_rt_mem_alloc(size: i64) -> *mut u8;
extern "C" fun slang_rt_mem_free(ptr: *mut u8);
extern "C" fun slang_rt_mem_copy(dst: *mut u8, src: *u8, n: i64);
extern "C" fun slang_rt_mem_move(dst: *mut u8, src: *u8, n: i64);
extern "C" fun slang_rt_utf8_valid(ptr: *u8, len: i64) -> i32;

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

pub fun io_error_from_errno(neg_err: i32) -> IoError {
    const e = if neg_err < 0 { yield -neg_err; } else { yield neg_err; };
    if e == 2 { return IoError.NotFound; }
    if e == 13 or e == 1 { return IoError.PermissionDenied; }
    if e == 17 { return IoError.AlreadyExists; }
    if e == 11 { return IoError.WouldBlock; }
    if e == 32 { return IoError.BrokenPipe; }
    if e == 22 { return IoError.InvalidInput; }
    return IoError.OsError(e);
}

pub interface Reader {
    fun read(self: *mut Self, buf: *mut u8, len: usize) -> Result![usize, IoError];
}

pub interface Writer {
    fun write(self: *mut Self, buf: *u8, len: usize) -> Result![usize, IoError];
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

    @[unsafe]
    pub fun read(self: *mut Self, buf: *mut u8, len: usize) -> Result![usize, IoError] {
        const n = slang_rt_os_read(self.fd, buf, len as i64);
        if n < 0 {
            return Result![usize, IoError].Err(io_error_from_errno(n as i32));
        }
        return Result![usize, IoError].Ok(n as usize);
    }
}

pub struct StdOut {
    fd: i32;

    pub fun new() -> Self {
        return StdOut.{ fd: 1 };
    }

    @[unsafe]
    pub fun write(self: *mut Self, buf: *u8, len: usize) -> Result![usize, IoError] {
        const n = slang_rt_os_write(self.fd, buf, len as i64);
        if n < 0 {
            return Result![usize, IoError].Err(io_error_from_errno(n as i32));
        }
        return Result![usize, IoError].Ok(n as usize);
    }

    @[unsafe]
    pub fun write_str(self: *mut Self, s: str) -> Result![usize, IoError] {
        return self.write(str_ptr(s), s.len());
    }

    pub fun flush(self: *mut Self) -> Result![(), IoError] {
        return Result![(), IoError].Ok(());
    }
}

pub struct StdErr {
    fd: i32;

    pub fun new() -> Self {
        return StdErr.{ fd: 2 };
    }

    @[unsafe]
    pub fun write(self: *mut Self, buf: *u8, len: usize) -> Result![usize, IoError] {
        const n = slang_rt_os_write(self.fd, buf, len as i64);
        if n < 0 {
            return Result![usize, IoError].Err(io_error_from_errno(n as i32));
        }
        return Result![usize, IoError].Ok(n as usize);
    }

    @[unsafe]
    pub fun write_str(self: *mut Self, s: str) -> Result![usize, IoError] {
        return self.write(str_ptr(s), s.len());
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
    pub fun read(self: *mut Self, buf: *mut u8, len: usize) -> Result![usize, IoError] {
        const total = self.data.len();
        if self.pos >= total {
            return Result![usize, IoError].Ok(0);
        }
        const avail = total - self.pos;
        const n = if len < avail { yield len; } else { yield avail; };
        slang_rt_mem_copy(buf, ptr_offset(slice_ptr(self.data), self.pos), n as i64);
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
        return MemWriter.{ buf: collections.ByteBuf(cap) };
    }

    @[unsafe]
    pub fun write(self: *mut Self, src: *u8, len: usize) -> Result![usize, IoError] {
        self.buf.push_bytes(slice_from_raw![u8](src, len));
        return Result.Ok(len);
    }

    pub fun flush(self: *mut Self) -> Result![(), IoError] {
        return Result.Ok(());
    }

    pub fun as_bytes(self: *Self) -> []u8 {
        return self.buf.as_bytes();
    }

    pub fun as_str(self: *Self) -> str {
        return self.buf.as_str();
    }
}

/// Buffers reads from another reader, given by value (`BufReader(file)`) or
/// borrowed (`BufReader(file.&mut)`).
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
            buf: slang_rt_mem_alloc(c as i64),
            cap: c,
            pos: 0,
            filled: 0,
        };
    }

    /// Makes unread bytes available when there are none and returns how many
    /// there are; `0` means end of input.
    pub fun fill(self: *mut Self) -> Result![usize, IoError] {
        if self.pos >= self.filled {
            self.pos = 0;
            self.filled = 0;
            self.filled = self.inner.read(self.buf, self.cap)?;
        }
        return Result.Ok(self.filled - self.pos);
    }

    /// Returns the next byte without consuming it, or `-1` at end of input.
    @[unsafe]
    pub fun peek_byte(self: *mut Self) -> Result![i32, IoError] {
        if self.fill()? == 0 {
            return Result.Ok(-1);
        }
        return Result.Ok(ptr_read![u8](ptr_offset(self.buf, self.pos)) as i32);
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
    pub fun read(self: *mut Self, out: *mut u8, len: usize) -> Result![usize, IoError] {
        const avail = self.fill()?;
        const take = if len < avail { yield len; } else { yield avail; };
        slang_rt_mem_copy(out, ptr_offset(self.buf, self.pos), take as i64);
        self.pos += take;
        return Result.Ok(take);
    }

    /// Fills `out` completely, or fails with `UnexpectedEof`.
    @[unsafe]
    pub fun read_exact(self: *mut Self, out: *mut u8, len: usize) -> Result![(), IoError] {
        var off: usize = 0;
        for off < len {
            const n = self.read(ptr_offset(out, off), len - off)?;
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
        if b == 10 and line.len() > 0 and line.as_bytes()[line.len() - 1] == 13 {
            line.length -= 1;
        }
        const bytes = line.as_bytes();
        if slang_rt_utf8_valid(slice_ptr(bytes), bytes.len() as i64) == 0 {
            return Result.Err(IoError.InvalidInput);
        }
        out.push_str(line.as_str());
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
pub struct BufWriter![W: Writer] {
    inner: W;
    buf: RawPtr;
    cap: usize;
    used: usize;

    @[unsafe]
    pub fun new(inner: W, cap: usize = 4096) -> Self {
        const c: usize = if cap == 0 { yield 4096; } else { yield cap; };
        return BufWriter![W].{
            inner: move inner,
            buf: slang_rt_mem_alloc(c as i64),
            cap: c,
            used: 0,
        };
    }

    /// Passes the buffered bytes on. Bytes that were accepted before an error
    /// are not written a second time by a later flush.
    @[unsafe]
    fun drain(self: *mut Self) -> Result![(), IoError] {
        var off: usize = 0;
        var failed: Option![IoError] = Option.None;
        for off < self.used {
            match self.inner.write(ptr_offset(self.buf, off), self.used - off) {
                Result.Ok(n) => {
                    if n == 0 {
                        failed = Option.Some(IoError.UnexpectedEof);
                        break;
                    }
                    off += n;
                }
                Result.Err(e) => {
                    failed = Option.Some(e);
                    break;
                }
            }
        }
        slang_rt_mem_move(self.buf, ptr_offset(self.buf, off), (self.used - off) as i64);
        self.used -= off;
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
    pub fun write(self: *mut Self, src: *u8, len: usize) -> Result![usize, IoError] {
        if self.used + len > self.cap {
            self.drain()?;
        }
        if len >= self.cap {
            return self.inner.write(src, len);
        }
        slang_rt_mem_copy(ptr_offset(self.buf, self.used), src, len as i64);
        self.used += len;
        return Result.Ok(len);
    }

    pub fun write_all(self: *mut Self, data: []u8) -> Result![(), IoError] {
        return write_fully(self, data);
    }

    pub fun write_str(self: *mut Self, s: str) -> Result![(), IoError] {
        return write_fully(self, s.as_bytes());
    }

    @[unsafe]
    pub fun drop(self: *mut Self) {
        _ = self.flush();
        slang_rt_mem_free(self.buf);
    }
}

/// Writes all of `data`, repeating short writes.
@[unsafe]
pub fun write_fully![W: Writer](w: *mut W, data: []u8) -> Result![(), IoError] {
    var off: usize = 0;
    for off < data.len() {
        const n = w.write(ptr_offset(slice_ptr(data), off), data.len() - off)?;
        if n == 0 {
            return Result.Err(IoError.UnexpectedEof);
        }
        off += n;
    }
    return Result.Ok(());
}
