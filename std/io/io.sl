/// @file std/io/io.sl
/// @brief Core I/O interfaces, errors, standard streams, Cursor, BufReader, and BufWriter.

import std.core;
import std.collections;

extern "C" fun slang_rt_os_read(fd: i32, buf: *mut u8, len: i64) -> i64;
extern "C" fun slang_rt_os_write(fd: i32, buf: *u8, len: i64) -> i64;
extern "C" fun slang_rt_mem_alloc(size: i64) -> *mut u8;
extern "C" fun slang_rt_mem_free(ptr: *mut u8);
extern "C" fun slang_rt_mem_copy(dst: *mut u8, src: *u8, n: i64);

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
    fun read(self: *mut Self, buf: *mut u8, len: usize) -> core.Result![usize, IoError];
}

pub interface Writer {
    fun write(self: *mut Self, buf: *u8, len: usize) -> core.Result![usize, IoError];
    fun flush(self: *mut Self) -> core.Result![i32, IoError];
}

pub interface Seeker {
    fun seek(self: *mut Self, pos: SeekFrom) -> core.Result![u64, IoError];
}

pub interface Closer {
    fun close(self: *mut Self) -> core.Result![i32, IoError];
}

pub struct StdIn {
    fd: i32;

    pub fun new() -> Self {
        return StdIn.{ fd: 0 };
    }

    pub fun read(self: *mut Self, buf: *mut u8, len: usize) -> core.Result![usize, IoError] {
        const n = slang_rt_os_read(self.fd, buf, len as i64);
        if n < 0 {
            return core.Result![usize, IoError].Err(io_error_from_errno(n as i32));
        }
        return core.Result![usize, IoError].Ok(n as usize);
    }
}

pub struct StdOut {
    fd: i32;

    pub fun new() -> Self {
        return StdOut.{ fd: 1 };
    }

    pub fun write(self: *mut Self, buf: *u8, len: usize) -> core.Result![usize, IoError] {
        const n = slang_rt_os_write(self.fd, buf, len as i64);
        if n < 0 {
            return core.Result![usize, IoError].Err(io_error_from_errno(n as i32));
        }
        return core.Result![usize, IoError].Ok(n as usize);
    }

    pub fun write_str(self: *mut Self, s: str) -> core.Result![usize, IoError] {
        return self.write(str_ptr(s), s.len());
    }

    pub fun flush(self: *mut Self) -> core.Result![i32, IoError] {
        return core.Result![i32, IoError].Ok(0);
    }
}

pub struct StdErr {
    fd: i32;

    pub fun new() -> Self {
        return StdErr.{ fd: 2 };
    }

    pub fun write(self: *mut Self, buf: *u8, len: usize) -> core.Result![usize, IoError] {
        const n = slang_rt_os_write(self.fd, buf, len as i64);
        if n < 0 {
            return core.Result![usize, IoError].Err(io_error_from_errno(n as i32));
        }
        return core.Result![usize, IoError].Ok(n as usize);
    }

    pub fun write_str(self: *mut Self, s: str) -> core.Result![usize, IoError] {
        return self.write(str_ptr(s), s.len());
    }

    pub fun flush(self: *mut Self) -> core.Result![i32, IoError] {
        return core.Result![i32, IoError].Ok(0);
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

    pub fun read(self: *mut Self, buf: *mut u8, len: usize) -> core.Result![usize, IoError] {
        const total = self.data.len();
        if self.pos >= total {
            return core.Result![usize, IoError].Ok(0);
        }
        const avail = total - self.pos;
        const n = if len < avail { yield len; } else { yield avail; };
        slang_rt_mem_copy(buf, ptr_offset(slice_ptr(self.data), self.pos), n as i64);
        self.pos += n;
        return core.Result![usize, IoError].Ok(n);
    }

    pub fun seek(self: *mut Self, sf: SeekFrom) -> core.Result![u64, IoError] {
        const total = self.data.len() as i64;
        var next_pos: i64 = 0;
        match sf {
            SeekFrom.Start(off) => { next_pos = off as i64; }
            SeekFrom.Current(d) => { next_pos = (self.pos as i64) + d; }
            SeekFrom.End(d) => { next_pos = total + d; }
        }
        if next_pos < 0 {
            return core.Result![u64, IoError].Err(IoError.InvalidInput);
        }
        self.pos = next_pos as usize;
        return core.Result![u64, IoError].Ok(self.pos as u64);
    }
}

pub struct BufReader {
    fd: i32;
    buf: *mut u8;
    cap: usize;
    pos: usize;
    filled: usize;

    pub fun new(fd: i32, cap: usize = 4096) -> Self {
        const c = if cap == 0 { yield 4096; } else { yield cap; };
        return BufReader.{
            fd: fd,
            buf: slang_rt_mem_alloc(c as i64),
            cap: c,
            pos: 0,
            filled: 0,
        };
    }

    pub fun read(self: *mut Self, out: *mut u8, len: usize) -> core.Result![usize, IoError] {
        if self.pos >= self.filled {
            const n = slang_rt_os_read(self.fd, self.buf, self.cap as i64);
            if n < 0 {
                return core.Result![usize, IoError].Err(io_error_from_errno(n as i32));
            }
            self.pos = 0;
            self.filled = n as usize;
            if self.filled == 0 {
                return core.Result![usize, IoError].Ok(0);
            }
        }
        const avail = self.filled - self.pos;
        const take = if len < avail { yield len; } else { yield avail; };
        slang_rt_mem_copy(out, ptr_offset(self.buf as *u8, self.pos), take as i64);
        self.pos += take;
        return core.Result![usize, IoError].Ok(take);
    }

    pub fun drop(self: *mut Self) {
        if (self.buf as usize) != 0 {
            slang_rt_mem_free(self.buf);
            self.buf = 0 as *mut u8;
        }
    }
}

pub struct BufWriter {
    fd: i32;
    buf: *mut u8;
    cap: usize;
    used: usize;

    pub fun new(fd: i32, cap: usize = 4096) -> Self {
        const c = if cap == 0 { yield 4096; } else { yield cap; };
        return BufWriter.{
            fd: fd,
            buf: slang_rt_mem_alloc(c as i64),
            cap: c,
            used: 0,
        };
    }

    pub fun flush(self: *mut Self) -> core.Result![i32, IoError] {
        var off: usize = 0;
        for off < self.used {
            const n = slang_rt_os_write(self.fd, ptr_offset(self.buf as *u8, off), (self.used - off) as i64);
            if n <= 0 {
                return core.Result![i32, IoError].Err(io_error_from_errno(n as i32));
            }
            off += n as usize;
        }
        self.used = 0;
        return core.Result![i32, IoError].Ok(0);
    }

    pub fun write(self: *mut Self, src: *u8, len: usize) -> core.Result![usize, IoError] {
        if self.used + len > self.cap {
            self.flush()?;
        }
        if len >= self.cap {
            const n = slang_rt_os_write(self.fd, src, len as i64);
            if n < 0 {
                return core.Result![usize, IoError].Err(io_error_from_errno(n as i32));
            }
            return core.Result![usize, IoError].Ok(n as usize);
        }
        slang_rt_mem_copy(ptr_offset(self.buf, self.used), src, len as i64);
        self.used += len;
        return core.Result![usize, IoError].Ok(len);
    }

    pub fun drop(self: *mut Self) {
        if (self.buf as usize) != 0 {
            self.flush();
            slang_rt_mem_free(self.buf);
            self.buf = 0 as *mut u8;
        }
    }
}
