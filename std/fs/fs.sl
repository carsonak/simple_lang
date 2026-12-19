/// @file std/fs/fs.sl
/// @brief File system operations: File, OpenOptions, Permissions, Metadata, and whole-file helpers.

import std.collections;
import std.io;

extern "C" fun slang_rt_os_open(path: RawPtr, path_len: i64, flags: i32, mode: u32) -> i32;
extern "C" fun slang_rt_os_close(fd: i32) -> i32;
extern "C" fun slang_rt_os_read(fd: i32, buf: RawPtr, len: i64) -> i64;
extern "C" fun slang_rt_os_write(fd: i32, buf: RawPtr, len: i64) -> i64;
extern "C" fun slang_rt_os_pread(fd: i32, buf: RawPtr, len: i64, offset: i64) -> i64;
extern "C" fun slang_rt_os_pwrite(fd: i32, buf: RawPtr, len: i64, offset: i64) -> i64;
extern "C" fun slang_rt_os_lseek(fd: i32, offset: i64, whence: i32) -> i64;
extern "C" fun slang_rt_os_ftruncate(fd: i32, length: i64) -> i32;
extern "C" fun slang_rt_os_fsync(fd: i32) -> i32;
extern "C" fun slang_rt_os_rename(old_p: RawPtr, old_len: i64, new_p: RawPtr, new_len: i64) -> i32;
extern "C" fun slang_rt_os_unlink(path: RawPtr, path_len: i64) -> i32;
extern "C" fun slang_rt_os_mkdir(path: RawPtr, path_len: i64, mode: u32) -> i32;
extern "C" fun slang_rt_os_rmdir(path: RawPtr, path_len: i64) -> i32;
extern "C" fun slang_rt_os_chmod(path: RawPtr, path_len: i64, mode: u32) -> i32;
extern "C" fun slang_rt_os_fchmod(fd: i32, mode: u32) -> i32;
extern "C" fun slang_rt_os_stat(path: RawPtr, path_len: i64, out_size: *mut i64, out_mode: *mut u32, out_kind: *mut i32, out_mtime_ns: *mut i64) -> i32;
extern "C" fun slang_rt_os_fstat(fd: i32, out_size: *mut i64, out_mode: *mut u32, out_kind: *mut i32, out_mtime_ns: *mut i64) -> i32;
extern "C" fun slang_rt_os_getrandom(buf: RawPtr, len: i64) -> i64;
extern "C" fun slang_rt_os_map(fd: i32, len: i64, out: *mut RawPtr) -> i32;
extern "C" fun slang_rt_os_unmap(at: RawPtr, len: i64) -> i32;

/// Turns a runtime status code (`0` or `-errno`) into a `Result`.
fun status(rc: i32) -> Result![(), io.IoError] {
    if rc < 0 {
        return Result![(), io.IoError].Err(io.io_error_from_errno(rc));
    }
    return Result![(), io.IoError].Ok(());
}

/// Turns a runtime byte count (`n` or `-errno`) into a `Result`.
fun byte_count(n: i64) -> Result![usize, io.IoError] {
    if n < 0 {
        return Result![usize, io.IoError].Err(io.io_error_from_errno(n as i32));
    }
    return Result![usize, io.IoError].Ok(n as usize);
}

pub struct Permissions {
    bits: u32;

    pub fun new(mode: u32) -> Self {
        return Permissions.{ bits: mode };
    }

    pub fun mode(self: *Self) -> u32 {
        return self.bits;
    }
}

pub struct Metadata {
    pub size: u64;
    /// Permission bits only; the file type is in `is_file` and `is_dir`.
    pub mode: u32;
    /// Last modification, in nanoseconds since the Unix epoch.
    pub mtime_ns: i64;
    pub is_file: bool;
    pub is_dir: bool;
}

/// How to open a file. Start from `read`, `create`, `append`, or `rw`, then
/// refine: `OpenOptions.create().exclusive().mode(0o600)`.
pub struct OpenOptions {
    flags: i32;
    mode_bits: u32;

    /// Read an existing file.
    pub fun read() -> Self { return OpenOptions.{ flags: 1, mode_bits: 0o644 }; }

    /// Read and write, creating the file or emptying an existing one.
    pub fun create() -> Self { return OpenOptions.{ flags: 1 | 2 | 4 | 8, mode_bits: 0o644 }; }

    /// Write at the end, creating the file when it is missing.
    pub fun append() -> Self { return OpenOptions.{ flags: 2 | 4 | 16, mode_bits: 0o644 }; }

    /// Read and write, creating the file when it is missing and keeping its content.
    pub fun rw() -> Self { return OpenOptions.{ flags: 1 | 2 | 4, mode_bits: 0o644 }; }

    /// Fail with `AlreadyExists` instead of opening an existing file.
    pub fun exclusive(self: *Self) -> Self {
        return OpenOptions.{ flags: self.flags | 4 | 32, mode_bits: self.mode_bits };
    }

    /// Permission bits of a newly created file, before the process umask.
    pub fun mode(self: *Self, bits: u32) -> Self {
        return OpenOptions.{ flags: self.flags, mode_bits: bits };
    }
}

/// An open file, closed when it goes out of scope.
pub struct File {
    fd: i32;

    @[unsafe]
    pub fun open_with(path: str, opts: OpenOptions) -> Result![Self, io.IoError] {
        const fd = slang_rt_os_open(str_ptr(path), path.len() as i64, opts.flags, opts.mode_bits);
        if fd < 0 {
            return Result![Self, io.IoError].Err(io.io_error_from_errno(fd));
        }
        return Result![Self, io.IoError].Ok(File.{ fd: fd });
    }

    pub fun open(path: str) -> Result![Self, io.IoError] {
        return File.open_with(path, OpenOptions.read());
    }

    pub fun create(path: str) -> Result![Self, io.IoError] {
        return File.open_with(path, OpenOptions.create());
    }

    pub fun open_append(path: str) -> Result![Self, io.IoError] {
        return File.open_with(path, OpenOptions.append());
    }

    pub fun open_rw(path: str) -> Result![Self, io.IoError] {
        return File.open_with(path, OpenOptions.rw());
    }

    pub fun raw_fd(self: *Self) -> i32 {
        return self.fd;
    }

    /// Reads at most as many bytes as `buf` has room for; `Ok(0)` means end of file.
    @[unsafe]
    pub fun read(self: *mut Self, buf: []mut u8) -> Result![usize, io.IoError] {
        return byte_count(slang_rt_os_read(self.fd, slice_ptr(buf), buf.len() as i64));
    }

    /// Writes bytes from the start of `buf` and returns how many were written.
    @[unsafe]
    pub fun write(self: *mut Self, buf: []u8) -> Result![usize, io.IoError] {
        return byte_count(slang_rt_os_write(self.fd, slice_ptr(buf), buf.len() as i64));
    }

    pub fun write_all(self: *mut Self, data: []u8) -> Result![(), io.IoError] {
        return io.write_fully(self, data);
    }

    pub fun write_str(self: *mut Self, s: str) -> Result![(), io.IoError] {
        return self.write_all(s as []u8);
    }

    /// Appends everything from the current position on to `out`.
    pub fun read_to_end(self: *mut Self, out: *mut collections.ByteBuf) -> Result![usize, io.IoError] {
        const before = out.len();
        var chunk: [4096]u8;
        for {
            const n = self.read(chunk[..])?;
            if n == 0 {
                break;
            }
            out.push_bytes(chunk[0..n]);
        }
        return Result![usize, io.IoError].Ok(out.len() - before);
    }

    /// Reads at `offset` without moving the file position.
    @[unsafe]
    pub fun pread(self: *Self, offset: u64, buf: []mut u8) -> Result![usize, io.IoError] {
        return byte_count(slang_rt_os_pread(self.fd, slice_ptr(buf), buf.len() as i64, offset as i64));
    }

    /// Writes at `offset` without moving the file position.
    @[unsafe]
    pub fun pwrite(self: *mut Self, offset: u64, buf: []u8) -> Result![usize, io.IoError] {
        return byte_count(slang_rt_os_pwrite(self.fd, slice_ptr(buf), buf.len() as i64, offset as i64));
    }

    @[unsafe]
    pub fun seek(self: *mut Self, pos: io.SeekFrom) -> Result![u64, io.IoError] {
        const res = match pos {
            io.SeekFrom.Start(off) => slang_rt_os_lseek(self.fd, off as i64, 0),
            io.SeekFrom.Current(d) => slang_rt_os_lseek(self.fd, d, 1),
            io.SeekFrom.End(d) => slang_rt_os_lseek(self.fd, d, 2),
        };
        if res < 0 {
            return Result![u64, io.IoError].Err(io.io_error_from_errno(res as i32));
        }
        return Result![u64, io.IoError].Ok(res as u64);
    }

    @[unsafe]
    pub fun truncate(self: *mut Self, length: u64) -> Result![(), io.IoError] {
        return status(slang_rt_os_ftruncate(self.fd, length as i64));
    }

    /// Does nothing: `File` is unbuffered. Use `sync` to reach the storage device.
    pub fun flush(self: *mut Self) -> Result![(), io.IoError] {
        return Result![(), io.IoError].Ok(());
    }

    /// Waits until the data and metadata have reached the storage device.
    @[unsafe]
    pub fun sync(self: *mut Self) -> Result![(), io.IoError] {
        return status(slang_rt_os_fsync(self.fd));
    }

    @[unsafe]
    pub fun set_permissions(self: *mut Self, perms: Permissions) -> Result![(), io.IoError] {
        return status(slang_rt_os_fchmod(self.fd, perms.mode()));
    }

    @[unsafe]
    pub fun metadata(self: *Self) -> Result![Metadata, io.IoError] {
        var size: i64 = 0;
        var mode: u32 = 0;
        var kind: i32 = 0;
        var mtime: i64 = 0;
        status(slang_rt_os_fstat(self.fd, size.&mut, mode.&mut, kind.&mut, mtime.&mut))?;
        return Result![Metadata, io.IoError].Ok(make_metadata(size, mode, kind, mtime));
    }

    /// Closes the file now, reporting errors that `drop` has to ignore.
    @[unsafe]
    pub fun close(self: *mut Self) -> Result![(), io.IoError] {
        if self.fd < 0 {
            return Result![(), io.IoError].Ok(());
        }
        const rc = slang_rt_os_close(self.fd);
        self.fd = -1;
        return status(rc);
    }

    @[unsafe]
    pub fun drop(self: *mut Self) {
        if self.fd >= 0 {
            _ = slang_rt_os_close(self.fd);
            self.fd = -1;
        }
    }
}

/// The bytes of a file, read through the operating system's page cache instead of
/// being copied: fast for large files read in parts or more than once.
///
/// Opening one is `@[unsafe(call)]`: while the mapping lives, another program may change
/// the file, and what `bytes` gives changes with it; if it shortens the file, reading past
/// the new end stops the program (SIGBUS). The caller vouches that neither happens.
pub struct Mapping {
    at: RawPtr;
    length: usize;

    /// Maps the whole file at `path`, read only. An empty file gives no bytes.
    @[unsafe(call)]
    pub fun open(path: str) -> Result![Self, io.IoError] {
        const file = File.open(path)?;
        const size = file.metadata()?.size;
        var at = 0 as RawPtr;
        if size > 0 {
            status(slang_rt_os_map(file.fd, size as i64, at.&mut))?;
        }
        return Result![Self, io.IoError].Ok(Mapping.{ at: at, length: size as usize });
    }

    pub fun len(self: *Self) -> usize {
        return self.length;
    }

    /// The file's bytes, for as long as the mapping lives.
    @[unsafe]
    pub fun bytes(self: *Self) -> []u8 {
        return slice_from_raw![u8](self.at, self.length) as []u8;
    }

    @[unsafe]
    pub fun drop(self: *mut Self) {
        if self.length > 0 {
            _ = slang_rt_os_unmap(self.at, self.length as i64);
            self.length = 0;
        }
    }
}

fun make_metadata(size: i64, mode: u32, kind: i32, mtime_ns: i64) -> Metadata {
    return Metadata.{
        size: size as u64,
        mode: mode,
        mtime_ns: mtime_ns,
        is_file: kind == 2,
        is_dir: kind == 1,
    };
}

/// Moves a file, replacing `new_path` when it exists.
@[unsafe]
pub fun rename(old_path: str, new_path: str) -> Result![(), io.IoError] {
    return status(slang_rt_os_rename(str_ptr(old_path), old_path.len() as i64,
                                     str_ptr(new_path), new_path.len() as i64));
}

@[unsafe]
pub fun remove(path: str) -> Result![(), io.IoError] {
    return status(slang_rt_os_unlink(str_ptr(path), path.len() as i64));
}

@[unsafe]
pub fun create_dir(path: str, mode: u32 = 0o755) -> Result![(), io.IoError] {
    return status(slang_rt_os_mkdir(str_ptr(path), path.len() as i64, mode));
}

/// Removes an empty directory.
@[unsafe]
pub fun remove_dir(path: str) -> Result![(), io.IoError] {
    return status(slang_rt_os_rmdir(str_ptr(path), path.len() as i64));
}

@[unsafe]
pub fun set_permissions(path: str, perms: Permissions) -> Result![(), io.IoError] {
    return status(slang_rt_os_chmod(str_ptr(path), path.len() as i64, perms.mode()));
}

@[unsafe]
pub fun metadata(path: str) -> Result![Metadata, io.IoError] {
    var size: i64 = 0;
    var mode: u32 = 0;
    var kind: i32 = 0;
    var mtime: i64 = 0;
    status(slang_rt_os_stat(str_ptr(path), path.len() as i64, size.&mut, mode.&mut, kind.&mut, mtime.&mut))?;
    return Result![Metadata, io.IoError].Ok(make_metadata(size, mode, kind, mtime));
}

/// Reads a whole file.
pub fun read_all(path: str) -> Result![collections.ByteBuf, io.IoError] {
    var f = File.open(path)?;
    var out = collections.ByteBuf();
    _ = f.read_to_end(out.&mut)?;
    return Result![collections.ByteBuf, io.IoError].Ok(out);
}

/// Reads a whole file as text; fails with `InvalidInput` when it is not UTF-8.
pub fun read_text(path: str) -> Result![String, io.IoError] {
    const data = read_all(path)?;
    return match str.from_utf8(data as []u8) {
        Result.Ok(text) => Result![String, io.IoError].Ok(String(text)),
        Result.Err(_) => Result![String, io.IoError].Err(io.IoError.InvalidInput),
    };
}

/// Replaces the content of a file, creating it when it is missing. Readers can
/// see a partial file; use `edit_atomic` when that matters.
pub fun write_all(path: str, data: []u8) -> Result![(), io.IoError] {
    var f = File.create(path)?;
    f.write_all(data)?;
    return f.close();
}

pub fun append_all(path: str, data: []u8) -> Result![(), io.IoError] {
    var f = File.open_append(path)?;
    f.write_all(data)?;
    return f.close();
}

/// Writes the replacement file for `edit_atomic` and puts it in place.
fun replace_file(f: File, tmp_path: str, path: str, data: []u8, mode: u32) -> Result![(), io.IoError] {
    var out = move f;
    out.write_all(data)?;
    out.set_permissions(Permissions(mode))?;
    // Without this a crash after the rename could leave an empty file behind.
    out.sync()?;
    out.close()?;
    return rename(tmp_path, path);
}

/// Replaces the content of `path` with `editor(old content)` in one step: other
/// processes see either the old file or the new one, never a partial write.
///
/// A missing file is edited as if it were empty. The permission bits are kept.
/// When anything fails, the original is left as it was. The new file is written
/// next to the old one, so the directory must be writable, and a symbolic link
/// at `path` is replaced by a regular file.
@[unsafe]
pub fun edit_atomic(path: str, editor: fun([]u8) -> Result![collections.Vec![u8], io.IoError]) -> Result![(), io.IoError] {
    var mode: u32 = 0o644;
    var old = collections.ByteBuf();
    match File.open(path) {
        Result.Ok(opened) => {
            var f = move opened;
            mode = f.metadata()?.mode;
            _ = f.read_to_end(old.&mut)?;
        }
        Result.Err(e) => {
            const missing = match e { io.IoError.NotFound => true, _ => false, };
            if not missing {
                return Result![(), io.IoError].Err(e);
            }
        }
    }
    const fresh = editor(old as []u8)?;

    // A random name keeps concurrent edits apart, and `exclusive` refuses to
    // follow a link somebody else planted there.
    var seed: u64 = 0;
    _ = byte_count(slang_rt_os_getrandom(seed.&mut as RawPtr, 8))?;
    var tmp = String(path);
    tmp.push_str(".");
    for var i = 0; i < 16; i += 1 {
        const digit = (seed & 15) as u8;
        tmp.push_char((if digit < 10 { yield 48 + digit; } else { yield 87 + digit; }) as char);
        seed = seed >> 4;
    }
    tmp.push_str(".tmp");

    const out = File.open_with(tmp[..], OpenOptions.create().exclusive().mode(0o600))?;
    const res = replace_file(move out, tmp[..], path, fresh[..], mode);
    match res {
        Result.Ok(_) => {}
        Result.Err(_) => { _ = remove(tmp[..]); }
    }
    return res;
}
