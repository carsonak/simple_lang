/// @file std/env/env.sl
/// @brief Process CLI arguments, environment variables, and working directory.

import std.collections;
import std.io;

extern "C" fun slang_rt_args_count() -> i64;
extern "C" fun slang_rt_arg_at(idx: i64, out: *mut str);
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
    var text = "";
    slang_rt_arg_at(idx as i64, text.&mut);
    return Option![str].Some(text);
}

/// Every argument, the program's name first, each as its own `String`.
pub fun args() -> collections.Vec![String] {
    const n = args_count();
    var out = collections.Vec![String](cap: n);
    for i <- 0..n {
        out.push(String(arg(i).unwrap_or("")));
    }
    return out;
}

/// The environment variable `name`; `None` when it is unset or not UTF-8.
@[unsafe]
pub fun get(name: str) -> Option![String] {
    var buf = collections.ByteBuf();
    buf.resize(256);
    var n = slang_rt_os_getenv_buf(str_ptr(name), name.len() as i64, slice_ptr(buf as []u8), buf.len() as i64);
    if n >= 0 and (n as usize) > buf.len() {
        buf.resize(n as usize);
        n = slang_rt_os_getenv_buf(str_ptr(name), name.len() as i64, slice_ptr(buf as []u8), buf.len() as i64);
    }
    // Another thread may have made the value longer in between.
    if n < 0 or (n as usize) > buf.len() {
        return Option![String].None;
    }
    return match str.from_utf8((buf as []u8)[..n]) {
        Result.Ok(text) => Option![String].Some(String(text)),
        Result.Err(_) => Option![String].None,
    };
}

/// The current working directory.
@[unsafe]
pub fun cwd() -> Result![String, io.IoError] {
    var buf = collections.ByteBuf();
    buf.resize(512);
    for {
        const n = slang_rt_os_getcwd(slice_ptr(buf as []u8), buf.len() as i64);
        if n >= 0 {
            match str.from_utf8((buf as []u8)[..n]) {
                Result.Ok(text) => { return Result![String, io.IoError].Ok(String(text)); },
                Result.Err(_) => { break; },
            }
        }
        // ERANGE: the path is longer than the buffer.
        if n != -34 {
            return Result![String, io.IoError].Err(io.io_error_from_errno(n as i32));
        }
        buf.resize(buf.len() * 2);
    }
    return Result![String, io.IoError].Err(io.IoError.InvalidInput);
}
