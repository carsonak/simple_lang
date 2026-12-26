/// ByteBuf: bytes that grow, on the heap.

import std.core;

extern "C" fun slang_rt_panic(code: RawPtr, message: RawPtr);
extern "C" fun slang_rt_mem_alloc(size: i64, align: u64) -> RawPtr;
extern "C" fun slang_rt_mem_realloc(ptr: RawPtr, old_size: u64, new_size: i64, align: u64) -> RawPtr;
extern "C" fun slang_rt_mem_free(ptr: RawPtr);
extern "C" fun slang_rt_mem_copy(dst: RawPtr, src: RawPtr, n: i64);
extern "C" fun slang_rt_mem_set(dst: RawPtr, val: i32, n: i64);

@[coroutines(any)]
pub struct ByteBuf {
    data: RawPtr;
    length: usize;
    cap: usize;

    @[unsafe]
    pub fun new(cap: usize = 64) -> Self {
        if cap == 0 {
            return ByteBuf.{ data: 0 as RawPtr, length: 0, cap: 0 };
        }
        return ByteBuf.{ data: slang_rt_mem_alloc(cap as i64, 1), length: 0, cap: cap };
    }

    /// Copies `bytes`.
    pub fun from(bytes: []u8) -> Self {
        var out = ByteBuf(cap: bytes.len());
        out.extend(bytes);
        return out;
    }

    pub fun len(self: *Self) -> usize {
        return self.length;
    }

    pub fun is_empty(self: *Self) -> bool {
        return self.length == 0;
    }

    /// Takes memory for `extra` more bytes, if there is no room for them yet.
    @[unsafe]
    pub fun reserve(self: *mut Self, extra: usize) {
        const needed = self.length.checked_add(extra).unwrap_or(-1 as usize);
        if needed <= self.cap {
            return;
        }
        self.grow(needed);
    }

    /// Takes more memory, for at least `needed` bytes.
    @[unsafe]
    fun grow(self: *mut Self, needed: usize) {
        const new_cap = core.grown(self.cap, if needed < 64 { yield 64; } else { yield needed; });
        self.data = slang_rt_mem_realloc(self.data, self.cap as u64, new_cap as i64, 1);
        self.cap = new_cap;
    }

    @[unsafe]
    pub fun push_byte(self: *mut Self, b: u8) {
        if self.length >= self.cap {
            self.grow(self.cap + 1);
        }
        ptr_write![u8](ptr_offset(self.data, self.length), b);
        self.length += 1;
    }

    /// Appends each byte slice in `parts` in order, reserving once.
    @[inline]
    @[unsafe]
    pub fun extend(self: *mut Self, ...parts: []u8) {
        if parts.len() == 0 {
            return;
        }
        if parts.len() == 1 {
            const p = parts[0];
            const n = p.len();
            if n > 0 {
                self.reserve(n);
                slang_rt_mem_copy(ptr_offset(self.data, self.length), slice_ptr(p), n as i64);
                self.length += n;
            }
            return;
        }
        var extra: usize = 0;
        for p <- parts {
            extra = extra.checked_add(p.len()).unwrap_or(-1 as usize);
        }
        if extra == 0 {
            return;
        }
        self.reserve(extra);
        for p <- parts {
            const n = p.len();
            if n > 0 {
                slang_rt_mem_copy(ptr_offset(self.data, self.length), slice_ptr(p), n as i64);
                self.length += n;
            }
        }
    }

    /// Joins `parts` in order into a new `ByteBuf` with one allocation.
    @[unsafe]
    pub fun concat(...parts: []u8) -> Self {
        var total: usize = 0;
        for p <- parts {
            total = total.checked_add(p.len()).unwrap_or(-1 as usize);
        }
        var out = ByteBuf(cap: total);
        for p <- parts {
            const n = p.len();
            if n > 0 {
                slang_rt_mem_copy(ptr_offset(out.data, out.length), slice_ptr(p), n as i64);
                out.length += n;
            }
        }
        return out;
    }

    /// Appends the bytes of `other`, consuming it. Steals `other`'s buffer when `self` is empty.
    @[unsafe]
    pub fun append(self: *mut Self, other: Self) {
        if other.length == 0 {
            return;
        }
        var src = move other;
        if self.length == 0 {
            if (self.data as usize) != 0 {
                slang_rt_mem_free(self.data);
            }
            self.data = src.data;
            self.length = src.length;
            self.cap = src.cap;
            src.data = 0 as RawPtr;
            src.length = 0;
            src.cap = 0;
            return;
        }
        self.reserve(src.length);
        slang_rt_mem_copy(ptr_offset(self.data, self.length), src.data, src.length as i64);
        self.length += src.length;
    }

    @[unsafe]
    fun bytes(self: *Self) -> []u8 {
        return slice_from_raw![u8](self.data, self.length)[..];
    }

    op borrow(self: *Self) -> []u8 {
        return self.bytes();
    }

    op [..](self: *Self, from: usize, to: usize) -> []u8 {
        return self.bytes()[from..to];
    }

    /// The bytes as text. Stops the program when they are not UTF-8.
    @[unsafe]
    pub fun as_str(self: *Self) -> str {
        match str.from_utf8(self.bytes()) {
            Result.Ok(text) => { return text; },
            Result.Err(_) => { slang_rt_panic(str_ptr("RT0012"), str_ptr("the bytes are not valid UTF-8")); },
        }
        return "";
    }

    /// The bytes, to be changed in place.
    @[unsafe]
    pub fun as_bytes_mut(self: *mut Self) -> []mut u8 {
        return slice_from_raw![u8](self.data, self.length);
    }

    /// Cuts the buffer to `new_len` bytes, or fills it up with zeros.
    @[unsafe]
    pub fun resize(self: *mut Self, new_len: usize) {
        if new_len > self.length {
            const extra = new_len - self.length;
            self.reserve(extra);
            slang_rt_mem_set(ptr_offset(self.data, self.length), 0, extra as i64);
        }
        self.length = new_len;
    }

    pub fun clear(self: *mut Self) {
        self.length = 0;
    }

    /// Writes the bytes as numbers: `[104, 105]`.
    pub fun fmt(self: *Self, buf: *mut FmtBuf) {
        buf.write_str(f"{self.bytes()}" as str);
    }

    pub fun repr(self: *Self, buf: *mut FmtBuf) {
        buf.write_str(f"{type_name![ByteBuf]()}.from({self.bytes()})" as str);
    }

    @[unsafe]
    pub fun drop(self: *mut Self) {
        if (self.data as usize) != 0 {
            slang_rt_mem_free(self.data);
            self.data = 0 as RawPtr;
        }
        self.length = 0;
        self.cap = 0;
    }
}

fits core.Dup for ByteBuf {
    @[unsafe]
    fun dup(self: *Self) -> Self {
        var out = ByteBuf(cap: self.length);
        if self.length > 0 {
            slang_rt_mem_copy(out.data, self.data, self.length as i64);
            out.length = self.length;
        }
        return out;
    }
}
