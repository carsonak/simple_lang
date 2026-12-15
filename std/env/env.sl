/// @file std/env/env.sl
/// @brief Process CLI arguments, environment variables, and working directory.

import std.core;
import std.collections;
import std.io;

extern "C" fun slang_rt_args_count() -> i32;
extern "C" fun slang_rt_utf8_valid(ptr: *u8, len: i64) -> i32;
extern "C" fun slang_rt_arg_at(idx: i32) -> str;
extern "C" fun slang_rt_os_getenv_buf(name: *u8, name_len: i64, buf: *mut u8, cap: i64) -> i64;
extern "C" fun slang_rt_os_getcwd(buf: *mut u8, cap: i64) -> i64;

@[unsafe]
pub fun args_count() -> usize {
    const n = slang_rt_args_count();
    return if n > 0 { yield n as usize; } else { yield 0; };
}

@[unsafe]
pub fun arg(idx: usize) -> core.Option![str] {
    if idx >= args_count() {
        return core.Option![str].None;
    }
    return core.Option![str].Some(slang_rt_arg_at(idx as i32));
}

/// The environment variable `name`; `None` when it is unset or not UTF-8.
@[unsafe]
pub fun get(name: str) -> core.Option![String] {
    var buf = collections.ByteBuf(256);
    var n = slang_rt_os_getenv_buf(str_ptr(name), name.len() as i64, buf.data, buf.capacity as i64);
    if n >= 0 and (n as usize) > buf.capacity {
        buf.reserve(n as usize);
        n = slang_rt_os_getenv_buf(str_ptr(name), name.len() as i64, buf.data, buf.capacity as i64);
    }
    if n < 0 or slang_rt_utf8_valid(buf.data as *u8, n) == 0 {
        return core.Option![String].None;
    }
    buf.length = n as usize;
    return core.Option![String].Some(String(buf.as_str()));
}

/// The current working directory.
@[unsafe]
pub fun cwd() -> core.Result![String, io.IoError] {
    var buf = collections.ByteBuf(512);
    for {
        const n = slang_rt_os_getcwd(buf.data, buf.capacity as i64);
        if n >= 0 {
            if slang_rt_utf8_valid(buf.data as *u8, n) == 0 {
                break;
            }
            buf.length = n as usize;
            return core.Result![String, io.IoError].Ok(String(buf.as_str()));
        }
        // ERANGE: the path is longer than the buffer.
        if n != -34 {
            return core.Result![String, io.IoError].Err(io.io_error_from_errno(n as i32));
        }
        buf.reserve(buf.capacity * 2);
    }
    return core.Result![String, io.IoError].Err(io.IoError.InvalidInput);
}
