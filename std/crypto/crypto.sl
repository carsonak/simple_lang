/// @file std/crypto/crypto.sl
/// @brief Unaudited pure-simple_lang cryptography primitives: errors, constant-time
///        helpers, endian slice load/store, and CSPRNG.
///
/// @warning This cryptography implementation is unaudited. Do not rely on it
///          for high-assurance production secrets without an independent audit.

extern "C" fun slang_rt_os_getrandom(buf: RawPtr, len: i64) -> i64;
extern "C" fun slang_rt_mem_copy(dst: RawPtr, src: RawPtr, n: i64);

@[intrinsic("ct_barrier")]
fun __crypto_ct_barrier_u8(x: u8) -> u8;

@[intrinsic("ct_barrier")]
fun __crypto_ct_barrier_u64(x: u64) -> u64;

@[intrinsic("llvm.bswap")]
fun __crypto_bswap_u16(x: u16) -> u16;

@[intrinsic("llvm.bswap")]
fun __crypto_bswap_u32(x: u32) -> u32;

@[intrinsic("llvm.bswap")]
fun __crypto_bswap_u64(x: u64) -> u64;

@[intrinsic("llvm.bswap")]
fun __crypto_bswap_u128(x: u128) -> u128;

/// Errors returned by cryptographic operations.
pub enum CryptoError {
    /// Input key, nonce, tag, or output buffer has an unexpected length.
    InvalidLength,
    /// AEAD tag verification failed or signature is invalid.
    AuthenticationFailed,
    /// Output length requested from a KDF exceeds its maximum.
    OutputTooLong,
    /// Public key or signature encoding is invalid or non-canonical.
    InvalidEncoding,
    /// Operating system CSPRNG failed to supply random bytes.
    RngFailed,
}

/// Compiler optimization barrier for a `u8` value in constant-time code.
@[inline]
@[unsafe]
pub fun ct_barrier_u8(x: u8) -> u8 {
    return __crypto_ct_barrier_u8(x);
}

/// Compiler optimization barrier for a `u64` value in constant-time code.
@[inline]
@[unsafe]
pub fun ct_barrier_u64(x: u64) -> u64 {
    return __crypto_ct_barrier_u64(x);
}

/// Constant-time equality comparison of two byte slices.
/// Returns `false` immediately only when `a.len() != b.len()`.
@[unsafe]
pub fun ct_eq(a: []u8, b: []u8) -> bool {
    if a.len() != b.len() {
        return false;
    }
    var diff: u8 = 0;
    for i <- 0..a.len() {
        diff |= __crypto_ct_barrier_u8(a[i] ^ b[i]);
    }
    return __crypto_ct_barrier_u8(diff) == 0;
}

/// Constant-time selection for `u8`: returns `a` when `choice == 1`, `b` when `choice == 0`.
@[inline]
@[unsafe]
pub fun ct_select_u8(choice: u8, a: u8, b: u8) -> u8 {
    const c = __crypto_ct_barrier_u8(choice & 1);
    const mask = (0 as u8).wrapping_sub(c);
    return (a & mask) | (b & (~mask));
}

/// Constant-time selection for `u64`: returns `a` when `choice == 1`, `b` when `choice == 0`.
@[inline]
@[unsafe]
pub fun ct_select_u64(choice: u64, a: u64, b: u64) -> u64 {
    const c = __crypto_ct_barrier_u64(choice & 1);
    const mask = (0 as u64).wrapping_sub(c);
    return (a & mask) | (b & (~mask));
}

/// Zeroizes `buf` through an optimization barrier so dead-store elimination cannot remove it.
@[unsafe]
pub fun ct_zero(buf: []mut u8) {
    for i <- 0..buf.len() {
        buf[i] = __crypto_ct_barrier_u8(0);
    }
}

/// Byte-swaps a 16-bit unsigned integer.
@[inline]
@[unsafe]
pub fun bswap16(x: u16) -> u16 {
    return __crypto_bswap_u16(x);
}

/// Byte-swaps a 32-bit unsigned integer.
@[inline]
@[unsafe]
pub fun bswap32(x: u32) -> u32 {
    return __crypto_bswap_u32(x);
}

/// Byte-swaps a 64-bit unsigned integer.
@[inline]
@[unsafe]
pub fun bswap64(x: u64) -> u64 {
    return __crypto_bswap_u64(x);
}

/// Byte-swaps a 128-bit unsigned integer.
@[inline]
@[unsafe]
pub fun bswap128(x: u128) -> u128 {
    return __crypto_bswap_u128(x);
}

/// Loads a little-endian `u16` from `s[at..at + 2]`. Traps on out-of-bounds.
@[inline]
pub fun load_le_u16(s: []u8, at: usize) -> u16 {
    return (s[at] as u16) | ((s[at + 1] as u16) << 8);
}

/// Loads a big-endian `u16` from `s[at..at + 2]`. Traps on out-of-bounds.
@[inline]
pub fun load_be_u16(s: []u8, at: usize) -> u16 {
    return ((s[at] as u16) << 8) | (s[at + 1] as u16);
}

/// Loads a little-endian `u32` from `s[at..at + 4]`. Traps on out-of-bounds.
@[inline]
pub fun load_le_u32(s: []u8, at: usize) -> u32 {
    return (s[at] as u32)
        | ((s[at + 1] as u32) << 8)
        | ((s[at + 2] as u32) << 16)
        | ((s[at + 3] as u32) << 24);
}

/// Loads a big-endian `u32` from `s[at..at + 4]`. Traps on out-of-bounds.
@[inline]
pub fun load_be_u32(s: []u8, at: usize) -> u32 {
    return ((s[at] as u32) << 24)
        | ((s[at + 1] as u32) << 16)
        | ((s[at + 2] as u32) << 8)
        | (s[at + 3] as u32);
}

/// Loads a little-endian `u64` from `s[at..at + 8]`. Traps on out-of-bounds.
@[inline]
pub fun load_le_u64(s: []u8, at: usize) -> u64 {
    return (s[at] as u64)
        | ((s[at + 1] as u64) << 8)
        | ((s[at + 2] as u64) << 16)
        | ((s[at + 3] as u64) << 24)
        | ((s[at + 4] as u64) << 32)
        | ((s[at + 5] as u64) << 40)
        | ((s[at + 6] as u64) << 48)
        | ((s[at + 7] as u64) << 56);
}

/// Loads a big-endian `u64` from `s[at..at + 8]`. Traps on out-of-bounds.
@[inline]
pub fun load_be_u64(s: []u8, at: usize) -> u64 {
    return ((s[at] as u64) << 56)
        | ((s[at + 1] as u64) << 48)
        | ((s[at + 2] as u64) << 40)
        | ((s[at + 3] as u64) << 32)
        | ((s[at + 4] as u64) << 24)
        | ((s[at + 5] as u64) << 16)
        | ((s[at + 6] as u64) << 8)
        | (s[at + 7] as u64);
}

/// Stores a little-endian `u16` into `s[at..at + 2]`. Traps on out-of-bounds.
@[inline]
pub fun store_le_u16(s: []mut u8, at: usize, v: u16) {
    s[at] = v as u8;
    s[at + 1] = (v >> 8) as u8;
}

/// Stores a big-endian `u16` into `s[at..at + 2]`. Traps on out-of-bounds.
@[inline]
pub fun store_be_u16(s: []mut u8, at: usize, v: u16) {
    s[at] = (v >> 8) as u8;
    s[at + 1] = v as u8;
}

/// Stores a little-endian `u32` into `s[at..at + 4]`. Traps on out-of-bounds.
@[inline]
pub fun store_le_u32(s: []mut u8, at: usize, v: u32) {
    s[at] = v as u8;
    s[at + 1] = (v >> 8) as u8;
    s[at + 2] = (v >> 16) as u8;
    s[at + 3] = (v >> 24) as u8;
}

/// Stores a big-endian `u32` into `s[at..at + 4]`. Traps on out-of-bounds.
@[inline]
pub fun store_be_u32(s: []mut u8, at: usize, v: u32) {
    s[at] = (v >> 24) as u8;
    s[at + 1] = (v >> 16) as u8;
    s[at + 2] = (v >> 8) as u8;
    s[at + 3] = v as u8;
}

/// Stores a little-endian `u64` into `s[at..at + 8]`. Traps on out-of-bounds.
@[inline]
pub fun store_le_u64(s: []mut u8, at: usize, v: u64) {
    s[at] = v as u8;
    s[at + 1] = (v >> 8) as u8;
    s[at + 2] = (v >> 16) as u8;
    s[at + 3] = (v >> 24) as u8;
    s[at + 4] = (v >> 32) as u8;
    s[at + 5] = (v >> 40) as u8;
    s[at + 6] = (v >> 48) as u8;
    s[at + 7] = (v >> 56) as u8;
}

/// Stores a big-endian `u64` into `s[at..at + 8]`. Traps on out-of-bounds.
@[inline]
pub fun store_be_u64(s: []mut u8, at: usize, v: u64) {
    s[at] = (v >> 56) as u8;
    s[at + 1] = (v >> 48) as u8;
    s[at + 2] = (v >> 40) as u8;
    s[at + 3] = (v >> 32) as u8;
    s[at + 4] = (v >> 24) as u8;
    s[at + 5] = (v >> 16) as u8;
    s[at + 6] = (v >> 8) as u8;
    s[at + 7] = v as u8;
}

/// Loads a little-endian unsigned integer (`u16`, `u32`, `u64`, or `u128`) from `s[at..]`.
@[unsafe]
pub fun load_le![T](s: []u8, at: usize) -> T {
    var out: T = T();
    const n = size_of![T]();
    if n == 2 {
        const v = load_le_u16(s, at);
        slang_rt_mem_copy(out.&mut as RawPtr, v.& as RawPtr, 2);
    } else if n == 4 {
        const v = load_le_u32(s, at);
        slang_rt_mem_copy(out.&mut as RawPtr, v.& as RawPtr, 4);
    } else if n == 8 {
        const v = load_le_u64(s, at);
        slang_rt_mem_copy(out.&mut as RawPtr, v.& as RawPtr, 8);
    } else if n == 16 {
        const lo = load_le_u64(s, at) as u128;
        const hi = load_le_u64(s, at + 8) as u128;
        const v = lo | (hi << 64);
        slang_rt_mem_copy(out.&mut as RawPtr, v.& as RawPtr, 16);
    } else {
        panic("load_le: unsupported integer width");
    }
    return out;
}

/// Loads a big-endian unsigned integer (`u16`, `u32`, `u64`, or `u128`) from `s[at..]`.
@[unsafe]
pub fun load_be![T](s: []u8, at: usize) -> T {
    var out: T = T();
    const n = size_of![T]();
    if n == 2 {
        const v = load_be_u16(s, at);
        slang_rt_mem_copy(out.&mut as RawPtr, v.& as RawPtr, 2);
    } else if n == 4 {
        const v = load_be_u32(s, at);
        slang_rt_mem_copy(out.&mut as RawPtr, v.& as RawPtr, 4);
    } else if n == 8 {
        const v = load_be_u64(s, at);
        slang_rt_mem_copy(out.&mut as RawPtr, v.& as RawPtr, 8);
    } else if n == 16 {
        const hi = load_be_u64(s, at) as u128;
        const lo = load_be_u64(s, at + 8) as u128;
        const v = (hi << 64) | lo;
        slang_rt_mem_copy(out.&mut as RawPtr, v.& as RawPtr, 16);
    } else {
        panic("load_be: unsupported integer width");
    }
    return out;
}

/// Stores a little-endian unsigned integer (`u16`, `u32`, `u64`, or `u128`) into `s[at..]`.
@[unsafe]
pub fun store_le![T](s: []mut u8, at: usize, v: T) {
    const n = size_of![T]();
    if n == 2 {
        var x: u16 = 0;
        slang_rt_mem_copy(x.&mut as RawPtr, v.& as RawPtr, 2);
        store_le_u16(s, at, x);
    } else if n == 4 {
        var x: u32 = 0;
        slang_rt_mem_copy(x.&mut as RawPtr, v.& as RawPtr, 4);
        store_le_u32(s, at, x);
    } else if n == 8 {
        var x: u64 = 0;
        slang_rt_mem_copy(x.&mut as RawPtr, v.& as RawPtr, 8);
        store_le_u64(s, at, x);
    } else if n == 16 {
        var x: u128 = 0;
        slang_rt_mem_copy(x.&mut as RawPtr, v.& as RawPtr, 16);
        store_le_u64(s, at, x as u64);
        store_le_u64(s, at + 8, (x >> 64) as u64);
    } else {
        panic("store_le: unsupported integer width");
    }
}

/// Stores a big-endian unsigned integer (`u16`, `u32`, `u64`, or `u128`) into `s[at..]`.
@[unsafe]
pub fun store_be![T](s: []mut u8, at: usize, v: T) {
    const n = size_of![T]();
    if n == 2 {
        var x: u16 = 0;
        slang_rt_mem_copy(x.&mut as RawPtr, v.& as RawPtr, 2);
        store_be_u16(s, at, x);
    } else if n == 4 {
        var x: u32 = 0;
        slang_rt_mem_copy(x.&mut as RawPtr, v.& as RawPtr, 4);
        store_be_u32(s, at, x);
    } else if n == 8 {
        var x: u64 = 0;
        slang_rt_mem_copy(x.&mut as RawPtr, v.& as RawPtr, 8);
        store_be_u64(s, at, x);
    } else if n == 16 {
        var x: u128 = 0;
        slang_rt_mem_copy(x.&mut as RawPtr, v.& as RawPtr, 16);
        store_be_u64(s, at, (x >> 64) as u64);
        store_be_u64(s, at + 8, x as u64);
    } else {
        panic("store_be: unsupported integer width");
    }
}

/// Fills `out` with cryptographically secure random bytes from the OS CSPRNG.
/// Returns `Result.Err(CryptoError.RngFailed)` if the OS fails to supply all requested bytes.
@[unsafe]
pub fun try_random_bytes(out: []mut u8) -> Result![(), CryptoError] {
    if out.len() == 0 {
        return Result.Ok(());
    }
    const n = out.len() as i64;
    const got = slang_rt_os_getrandom(out[0].&mut as RawPtr, n);
    if got != n {
        return Result.Err(CryptoError.RngFailed);
    }
    return Result.Ok(());
}

/// Fills `out` with cryptographically secure random bytes from the OS CSPRNG.
/// Panics if the OS CSPRNG fails.
@[unsafe]
pub fun random_bytes(out: []mut u8) {
    if out.len() == 0 {
        return;
    }
    const n = out.len() as i64;
    const got = slang_rt_os_getrandom(out[0].&mut as RawPtr, n);
    if got != n {
        panic("crypto.random_bytes: OS CSPRNG failed");
    }
}
