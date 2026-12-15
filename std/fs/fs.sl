/// @file std/fs/fs.sl
/// @brief File system operations: File, OpenOptions, Permissions, Metadata, and whole-file helpers.

import std.core;
import std.collections;
import std.io;

extern "C" fun slang_rt_utf8_valid(ptr: *u8, len: i64) -> i32;
extern "C" fun slang_rt_os_open(path: *u8, path_len: i64, flags: i32, mode: u32) -> i32;
extern "C" fun slang_rt_os_close(fd: i32) -> i32;
extern "C" fun slang_rt_os_read(fd: i32, buf: *mut u8, len: i64) -> i64;
extern "C" fun slang_rt_os_write(fd: i32, buf: *u8, len: i64) -> i64;
extern "C" fun slang_rt_os_pread(fd: i32, buf: *mut u8, len: i64, offset: i64) -> i64;
extern "C" fun slang_rt_os_pwrite(fd: i32, buf: *u8, len: i64, offset: i64) -> i64;
extern "C" fun slang_rt_os_lseek(fd: i32, offset: i64, whence: i32) -> i64;
extern "C" fun slang_rt_os_ftruncate(fd: i32, length: i64) -> i32;
extern "C" fun slang_rt_os_fsync(fd: i32) -> i32;
extern "C" fun slang_rt_os_rename(old_p: *u8, old_len: i64, new_p: *u8, new_len: i64) -> i32;
extern "C" fun slang_rt_os_unlink(path: *u8, path_len: i64) -> i32;
extern "C" fun slang_rt_os_mkdir(path: *u8, path_len: i64, mode: u32) -> i32;
extern "C" fun slang_rt_os_rmdir(path: *u8, path_len: i64) -> i32;
extern "C" fun slang_rt_os_chmod(path: *u8, path_len: i64, mode: u32) -> i32;
extern "C" fun slang_rt_os_fchmod(fd: i32, mode: u32) -> i32;
extern "C" fun slang_rt_os_stat(path: *u8, path_len: i64, out_size: *mut i64, out_mode: *mut u32, out_kind: *mut i32, out_mtime_ns: *mut i64) -> i32;
extern "C" fun slang_rt_os_fstat(fd: i32, out_size: *mut i64, out_mode: *mut u32, out_kind: *mut i32, out_mtime_ns: *mut i64) -> i32;
extern "C" fun slang_rt_os_getrandom(buf: *mut u8, len: i64) -> i64;

/// Turns a runtime status code (`0` or `-errno`) into a `Result`.
fun status(rc: i32) -> core.Result![(), io.IoError] {
    if rc < 0 {
        return core.Result![(), io.IoError].Err(io.io_error_from_errno(rc));
    }
    return core.Result![(), io.IoError].Ok(());
}

/// Turns a runtime byte count (`n` or `-errno`) into a `Result`.
fun byte_count(n: i64) -> core.Result![usize, io.IoError] {
    if n < 0 {
        return core.Result![usize, io.IoError].Err(io.io_error_from_errno(n as i32));
    }
    return core.Result![usize, io.IoError].Ok(n as usize);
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
    size: u64;
    /// Permission bits only; the file type is in `is_file` and `is_dir`.
    mode: u32;
    /// Last modification, in nanoseconds since the Unix epoch.
    mtime_ns: i64;
    is_file: bool;
    is_dir: bool;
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
    pub fun open_with(path: str, opts: OpenOptions) -> core.Result![Self, io.IoError] {
        const fd = slang_rt_os_open(str_ptr(path), path.len() as i64, opts.flags, opts.mode_bits);
        if fd < 0 {
            return core.Result![Self, io.IoError].Err(io.io_error_from_errno(fd));
        }
        return core.Result![Self, io.IoError].Ok(File.{ fd: fd });
    }

    pub fun open(path: str) -> core.Result![Self, io.IoError] {
        return File.open_with(path, OpenOptions.read());
    }

    pub fun create(path: str) -> core.Result![Self, io.IoError] {
        return File.open_with(path, OpenOptions.create());
    }

    pub fun open_append(path: str) -> core.Result![Self, io.IoError] {
        return File.open_with(path, OpenOptions.append());
    }

    pub fun open_rw(path: str) -> core.Result![Self, io.IoError] {
        return File.open_with(path, OpenOptions.rw());
    }

    pub fun raw_fd(self: *Self) -> i32 {
        return self.fd;
    }

    /// Reads at most `len` bytes; `Ok(0)` means end of file.
    @[unsafe]
    pub fun read(self: *mut Self, buf: *mut u8, len: usize) -> core.Result![usize, io.IoError] {
        return byte_count(slang_rt_os_read(self.fd, buf, len as i64));
    }

    /// Writes at most `len` bytes and returns how many were written.
    @[unsafe]
    pub fun write(self: *mut Self, buf: *u8, len: usize) -> core.Result![usize, io.IoError] {
        return byte_count(slang_rt_os_write(self.fd, buf, len as i64));
    }

    pub fun write_all(self: *mut Self, data: []u8) -> core.Result![(), io.IoError] {
        return io.write_fully(self, data);
    }

    pub fun write_str(self: *mut Self, s: str) -> core.Result![(), io.IoError] {
        return self.write_all(s.as_bytes());
    }

    /// Appends everything from the current position on to `out`.
    @[unsafe]
    pub fun read_to_end(self: *mut Self, out: *mut collections.ByteBuf) -> core.Result![usize, io.IoError] {
        const before = out.len();
        for {
            out.reserve(4096);
            const n = self.read(ptr_offset(out.data, out.length), 4096)?;
            if n == 0 {
                break;
            }
            out.length += n;
        }
        return core.Result![usize, io.IoError].Ok(out.len() - before);
    }

    /// Reads at `offset` without moving the file position.
    @[unsafe]
    pub fun pread(self: *Self, offset: u64, buf: *mut u8, len: usize) -> core.Result![usize, io.IoError] {
        return byte_count(slang_rt_os_pread(self.fd, buf, len as i64, offset as i64));
    }

    /// Writes at `offset` without moving the file position.
    @[unsafe]
    pub fun pwrite(self: *mut Self, offset: u64, buf: *u8, len: usize) -> core.Result![usize, io.IoError] {
        return byte_count(slang_rt_os_pwrite(self.fd, buf, len as i64, offset as i64));
    }

    @[unsafe]
    pub fun seek(self: *mut Self, pos: io.SeekFrom) -> core.Result![u64, io.IoError] {
        const res = match pos {
            io.SeekFrom.Start(off) => slang_rt_os_lseek(self.fd, off as i64, 0),
            io.SeekFrom.Current(d) => slang_rt_os_lseek(self.fd, d, 1),
            io.SeekFrom.End(d) => slang_rt_os_lseek(self.fd, d, 2),
        };
        if res < 0 {
            return core.Result![u64, io.IoError].Err(io.io_error_from_errno(res as i32));
        }
        return core.Result![u64, io.IoError].Ok(res as u64);
    }

    @[unsafe]
    pub fun truncate(self: *mut Self, length: u64) -> core.Result![(), io.IoError] {
        return status(slang_rt_os_ftruncate(self.fd, length as i64));
    }

    /// Does nothing: `File` is unbuffered. Use `sync` to reach the storage device.
    pub fun flush(self: *mut Self) -> core.Result![(), io.IoError] {
        return core.Result![(), io.IoError].Ok(());
    }

    /// Waits until the data and metadata have reached the storage device.
    @[unsafe]
    pub fun sync(self: *mut Self) -> core.Result![(), io.IoError] {
        return status(slang_rt_os_fsync(self.fd));
    }

    @[unsafe]
    pub fun set_permissions(self: *mut Self, perms: Permissions) -> core.Result![(), io.IoError] {
        return status(slang_rt_os_fchmod(self.fd, perms.mode()));
    }

    @[unsafe]
    pub fun metadata(self: *Self) -> core.Result![Metadata, io.IoError] {
        var size: i64 = 0;
        var mode: u32 = 0;
        var kind: i32 = 0;
        var mtime: i64 = 0;
        status(slang_rt_os_fstat(self.fd, size.&mut, mode.&mut, kind.&mut, mtime.&mut))?;
        return core.Result![Metadata, io.IoError].Ok(make_metadata(size, mode, kind, mtime));
    }

    /// Closes the file now, reporting errors that `drop` has to ignore.
    @[unsafe]
    pub fun close(self: *mut Self) -> core.Result![(), io.IoError] {
        if self.fd < 0 {
            return core.Result![(), io.IoError].Ok(());
        }
        const rc = slang_rt_os_close(self.fd);
        self.fd = -1;
        return status(rc);
    }

    @[unsafe]
    pub fun drop(self: *mut Self) {
        if self.fd >= 0 {
            slang_rt_os_close(self.fd);
            self.fd = -1;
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
pub fun rename(old_path: str, new_path: str) -> core.Result![(), io.IoError] {
    return status(slang_rt_os_rename(str_ptr(old_path), old_path.len() as i64,
                                     str_ptr(new_path), new_path.len() as i64));
}

@[unsafe]
pub fun remove(path: str) -> core.Result![(), io.IoError] {
    return status(slang_rt_os_unlink(str_ptr(path), path.len() as i64));
}

@[unsafe]
pub fun create_dir(path: str, mode: u32 = 0o755) -> core.Result![(), io.IoError] {
    return status(slang_rt_os_mkdir(str_ptr(path), path.len() as i64, mode));
}

/// Removes an empty directory.
@[unsafe]
pub fun remove_dir(path: str) -> core.Result![(), io.IoError] {
    return status(slang_rt_os_rmdir(str_ptr(path), path.len() as i64));
}

@[unsafe]
pub fun set_permissions(path: str, perms: Permissions) -> core.Result![(), io.IoError] {
    return status(slang_rt_os_chmod(str_ptr(path), path.len() as i64, perms.mode()));
}

@[unsafe]
pub fun metadata(path: str) -> core.Result![Metadata, io.IoError] {
    var size: i64 = 0;
    var mode: u32 = 0;
    var kind: i32 = 0;
    var mtime: i64 = 0;
    status(slang_rt_os_stat(str_ptr(path), path.len() as i64, size.&mut, mode.&mut, kind.&mut, mtime.&mut))?;
    return core.Result![Metadata, io.IoError].Ok(make_metadata(size, mode, kind, mtime));
}

/// Reads a whole file.
pub fun read_all(path: str) -> core.Result![collections.ByteBuf, io.IoError] {
    var f = File.open(path)?;
    var out = collections.ByteBuf();
    f.read_to_end(out.&mut)?;
    return core.Result![collections.ByteBuf, io.IoError].Ok(out);
}

/// Reads a whole file as text; fails with `InvalidInput` when it is not UTF-8.
@[unsafe]
pub fun read_text(path: str) -> core.Result![String, io.IoError] {
    const data = read_all(path)?;
    const bytes = data.as_bytes();
    if slang_rt_utf8_valid(slice_ptr(bytes), bytes.len() as i64) == 0 {
        return core.Result![String, io.IoError].Err(io.IoError.InvalidInput);
    }
    return core.Result![String, io.IoError].Ok(String(data.as_str()));
}

/// Replaces the content of a file, creating it when it is missing. Readers can
/// see a partial file; use `edit_atomic` when that matters.
pub fun write_all(path: str, data: []u8) -> core.Result![(), io.IoError] {
    var f = File.create(path)?;
    f.write_all(data)?;
    return f.close();
}

pub fun append_all(path: str, data: []u8) -> core.Result![(), io.IoError] {
    var f = File.open_append(path)?;
    f.write_all(data)?;
    return f.close();
}

/// Writes the replacement file for `edit_atomic` and puts it in place.
fun replace_file(f: File, tmp_path: str, path: str, data: []u8, mode: u32) -> core.Result![(), io.IoError] {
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
pub fun edit_atomic(path: str, editor: fun([]u8) -> core.Result![collections.Vec![u8], io.IoError]) -> core.Result![(), io.IoError] {
    var mode: u32 = 0o644;
    var old = collections.ByteBuf();
    match File.open(path) {
        core.Result.Ok(opened) => {
            var f = move opened;
            mode = f.metadata()?.mode;
            f.read_to_end(old.&mut)?;
        }
        core.Result.Err(e) => {
            const missing = match e { io.IoError.NotFound => true, _ => false, };
            if not missing {
                return core.Result![(), io.IoError].Err(e);
            }
        }
    }
    const fresh = editor(old.as_bytes())?;

    // A random name keeps concurrent edits apart, and `exclusive` refuses to
    // follow a link somebody else planted there.
    var seed: u64 = 0;
    byte_count(slang_rt_os_getrandom(seed.&mut as *mut u8, 8))?;
    var tmp = String(path);
    tmp.push_str(".");
    for var i = 0; i < 16; i += 1 {
        const digit = (seed & 15) as u8;
        tmp.push_char((if digit < 10 { yield 48 + digit; } else { yield 87 + digit; }) as char);
        seed = seed >> 4;
    }
    tmp.push_str(".tmp");

    const out = File.open_with(tmp.as_str(), OpenOptions.create().exclusive().mode(0o600))?;
    const res = replace_file(move out, tmp.as_str(), path, fresh.as_slice(), mode);
    match res {
        core.Result.Ok(_) => {}
        core.Result.Err(_) => { _ = remove(tmp.as_str()); }
    }
    return res;
}
