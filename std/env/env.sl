/// @file std/env/env.sl
/// @brief Process CLI arguments, environment variables, and working directory.

import std.core;
import std.collections;

extern "C" fun slang_rt_args_count() -> i32;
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

@[unsafe]
pub fun var_into(name: str, out: *mut collections.ByteBuf) -> bool {
    out.clear();
    out.reserve(256);
    const n = slang_rt_os_getenv_buf(str_ptr(name), name.len() as i64, out.data, out.capacity as i64);
    if n < 0 {
        return false;
    }
    if (n as usize) > out.capacity {
        out.reserve((n as usize) + 1);
        slang_rt_os_getenv_buf(str_ptr(name), name.len() as i64, out.data, out.capacity as i64);
    }
    out.length = n as usize;
    return true;
}

@[unsafe]
pub fun cwd_into(out: *mut collections.ByteBuf) -> bool {
    out.clear();
    out.reserve(512);
    const n = slang_rt_os_getcwd(out.data, out.capacity as i64);
    if n < 0 {
        return false;
    }
    out.length = n as usize;
    return true;
}
