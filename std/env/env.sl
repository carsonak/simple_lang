/// @file std/env/env.sl
/// @brief Process CLI arguments, environment variables, and working directory.

import std.collections;
import std.io;

extern "C" fun slang_rt_args_count() -> i64;
extern "C" fun slang_rt_utf8_valid(ptr: RawPtr, len: i64) -> i32;
extern "C" fun slang_rt_arg_at(idx: i64) -> str;
extern "C" fun slang_rt_os_getenv_buf(name: RawPtr, name_len: i64, buf: RawPtr, cap: i64) -> i64;
extern "C" fun slang_rt_os_getcwd(buf: RawPtr, cap: i64) -> i64;

@[unsafe]
pub fun args_count() -> usize {
    const n = slang_rt_args_count();
    return if n > 0 { yield n as usize; } else { yield 0; };
}

@[unsafe]
pub fun arg(idx: usize) -> Option![str] {
    if idx >= args_count() {
        return Option![str].None;
    }
    return Option![str].Some(slang_rt_arg_at(idx as i64));
}

/// The environment variable `name`; `None` when it is unset or not UTF-8.
@[unsafe]
pub fun get(name: str) -> Option![String] {
    var buf = collections.ByteBuf();
    buf.resize(256);
    var n = slang_rt_os_getenv_buf(str_ptr(name), name.len() as i64, slice_ptr(buf.as_bytes()), buf.len() as i64);
    if n >= 0 and (n as usize) > buf.len() {
        buf.resize(n as usize);
        n = slang_rt_os_getenv_buf(str_ptr(name), name.len() as i64, slice_ptr(buf.as_bytes()), buf.len() as i64);
    }
    // Another thread may have made the value longer in between.
    if n < 0 or (n as usize) > buf.len() or slang_rt_utf8_valid(slice_ptr(buf.as_bytes()), n) == 0 {
        return Option![String].None;
    }
    buf.resize(n as usize);
    return Option![String].Some(String(buf.as_str()));
}

/// The current working directory.
@[unsafe]
pub fun cwd() -> Result![String, io.IoError] {
    var buf = collections.ByteBuf();
    buf.resize(512);
    for {
        const n = slang_rt_os_getcwd(slice_ptr(buf.as_bytes()), buf.len() as i64);
        if n >= 0 {
            if slang_rt_utf8_valid(slice_ptr(buf.as_bytes()), n) == 0 {
                break;
            }
            buf.resize(n as usize);
            return Result![String, io.IoError].Ok(String(buf.as_str()));
        }
        // ERANGE: the path is longer than the buffer.
        if n != -34 {
            return Result![String, io.IoError].Err(io.io_error_from_errno(n as i32));
        }
        buf.resize(buf.len() * 2);
    }
    return Result![String, io.IoError].Err(io.IoError.InvalidInput);
}
