/// Text that grows (`String`) and the buffer that formatting writes to (`FmtBuf`).

extern "C" fun slang_rt_string_grow(text: *mut String, min_cap: u64);

/// Text that owns its bytes and can grow. They are always valid UTF-8.
///
/// `String(text)` copies `text`, `f"..."` makes one, and `s as str` or `s[..]`
/// lends either. It takes no memory while it is empty.
@[coroutines(any)]
@[layout(C)]
pub struct String {
    data: RawPtr;
    length: usize;
    cap: usize;
    arena: Arena;

    @[unsafe]
    pub fun new(cap: usize = 0) -> Self {
        const arena = Arena.current@(region: active_region())();
        return String.{
            data: if cap == 0 { yield 0 as RawPtr; } else { yield arena.alloc(cap, 1); },
            length: 0,
            cap: cap,
            arena: arena,
        };
    }

    /// What `String(text)` calls.
    @[unsafe]
    fun of(text: str) -> Self {
        var s = String@(region: active_region())(cap: text.len());
        s.copy_in(str_ptr(text), text.len());
        return s;
    }

    /// Moves the text out of the region `from`, which is about to end, into `to`.
    @[unsafe]
    fun relocate(self: *mut Self, from: RawPtr, to: RawPtr) {
        if self.arena.uses(from) {
            const dest = Arena.of(to);
            if self.cap > 0 {
                self.data = dest.copy_in(self.data, self.cap, 1);
            }
            self.arena = dest;
        }
    }

    /// Number of bytes.
    pub fun len(self: *Self) -> usize {
        return self.length;
    }

    /// Number of bytes it can hold without taking more memory.
    pub fun cap(self: *Self) -> usize {
        return self.cap;
    }

    pub fun is_empty(self: *Self) -> bool {
        return self.length == 0;
    }

    @[inline]
    @[unsafe]
    fun view(self: *Self) -> str {
        self.arena.check();
        return str_from_raw(self.data, self.length);
    }

    @[inline]
    op borrow(self: *Self) -> str {
        return self.view();
    }

    op [..](self: *Self, from: usize, to: usize) -> str {
        return self.view()[from..to];
    }

    /// Takes memory for `extra` more bytes, if there is no room for them yet.
    pub fun reserve(self: *mut Self, extra: usize) {
        self.arena.check();
        const needed = self.length.checked_add(extra).unwrap_or(-1 as usize);
        if needed > self.cap {
            self.grow(needed);
        }
    }

    @[unsafe]
    fun grow(self: *mut Self, min_cap: usize) {
        slang_rt_string_grow(self, min_cap as u64);
    }

    /// Returns the place for `count` more bytes, and counts them in. The caller
    /// must write them all.
    @[inline]
    @[unsafe]
    fun grow_by(self: *mut Self, count: usize) -> RawPtr {
        self.arena.check();
        const start = self.length;
        if count > self.cap - start {
            self.grow(start.checked_add(count).unwrap_or(-1 as usize));
        }
        self.length = start + count;
        return ptr_offset(self.data, start);
    }

    @[inline]
    @[unsafe]
    fun copy_in(self: *mut Self, bytes: RawPtr, count: usize) {
        if count > 0 {
            slang_rt_mem_copy(self.grow_by(count), bytes, count as i64);
        }
    }

    /// Appends each text in `parts` in order, reserving once.
    @[inline]
    @[unsafe]
    pub fun extend(self: *mut Self, ...parts: str) {
        if parts.len() == 0 {
            return;
        }
        if parts.len() == 1 {
            const p = parts[0];
            self.copy_in(str_ptr(p), p.len());
            return;
        }
        self.arena.check();
        var extra: usize = 0;
        for p <- parts {
            extra = extra.checked_add(p.len()).unwrap_or(-1 as usize);
        }
        if extra == 0 {
            return;
        }
        self.reserve(extra);
        for p <- parts {
            self.copy_in(str_ptr(p), p.len());
        }
    }

    /// Joins `parts` in order into a new `String` in the active region, with one allocation.
    @[unsafe]
    pub fun concat(...parts: str) -> Self {
        var total: usize = 0;
        for p <- parts {
            total = total.checked_add(p.len()).unwrap_or(-1 as usize);
        }
        var out = String@(region: active_region())(cap: total);
        for p <- parts {
            out.copy_in(str_ptr(p), p.len());
        }
        return out;
    }

    /// Appends the bytes of `other`, consuming it. Steals `other`'s buffer when `self` is empty
    /// and both share the same arena.
    @[unsafe]
    pub fun append(self: *mut Self, other: Self) {
        self.arena.check();
        other.arena.check();
        if other.length == 0 {
            return;
        }
        var src = move other;
        if self.length == 0 and self.arena.same_as(src.arena.&) {
            if self.cap > 0 {
                self.arena.free(self.data, self.cap);
            }
            self.data = src.data;
            self.length = src.length;
            self.cap = src.cap;
            src.data = 0 as RawPtr;
            src.length = 0;
            src.cap = 0;
            return;
        }
        self.copy_in(src.data, src.length);
    }

    @[unsafe]
    pub fun push_char(self: *mut Self, c: char) {
        const code = c as u32;
        if code < 0x80 {
            ptr_write![u8](self.grow_by(1), code as u8);
            return;
        }
        // The first byte tells how many follow; those hold 6 bits each.
        var follow: usize = 1;
        if code >= 0x800 { follow += 1; }
        if code >= 0x10000 { follow += 1; }
        const mark = (0xFF00 as u32 >> (follow + 1) as u32) & 0xFF;
        const start = self.grow_by(follow + 1);
        ptr_write![u8](start, (mark | (code >> (6 * follow as u32))) as u8);
        for var i: usize = 1; i <= follow; i += 1 {
            const bits = (code >> (6 * (follow - i) as u32)) & 0x3F;
            ptr_write![u8](ptr_offset(start, i), (0x80 | bits) as u8);
        }
    }

    /// Empties it, and keeps the memory.
    pub fun clear(self: *mut Self) {
        self.length = 0;
    }

    @[unsafe]
    pub fun drop(self: *mut Self) {
        if not self.arena.is_region() {
            slang_rt_mem_free(self.data);
        }
    }
}

fits Dup for String {
    @[unsafe]
    fun dup(self: *Self) -> Self {
        return String.of(self.view());
    }
}

/// Where `fmt` and `repr` write a value.
pub struct FmtBuf {
    // The runtime takes the buffer for this field, so it stays the only one.
    text: String;

    @[inline]
    @[unsafe]
    pub fun write_str(self: *mut Self, text: str) {
        self.text.copy_in(str_ptr(text), text.len());
    }

    pub fun write_char(self: *mut Self, c: char) {
        self.text.push_char(c);
    }

    /// Writes a value that is part of another one, for the `fmt` of a container: text has quotes,
    /// `"a"`, and a pointer that may lead back to where printing began shows its address.
    @[unsafe]
    pub fun write_part![T](self: *mut Self, part: *T) {
        fmt_in_place![T](self as RawPtr, part as RawPtr);
    }

    /// Writes a value as `{x:r}` does, for the `repr` of a container.
    pub fun write_code![T](self: *mut Self, value: *T) {
        self.write_str(f"{value.*:r}" as str);
    }

    pub fun write_i64(self: *mut Self, value: i64) {
        if value < 0 {
            self.text.push_char('-');
            // The distance from zero, which an `i64` cannot always hold.
            self.write_u64((0 as u64).wrapping_sub(value as u64));
        } else {
            self.write_u64(value as u64);
        }
    }

    @[unsafe]
    fun write_u64(self: *mut Self, value: u64) {
        var digits: usize = 1;
        var rest = value;
        for rest >= 10000 {
            rest /= 10000;
            digits += 4;
        }
        for rest >= 10 {
            rest /= 10;
            digits += 1;
        }
        const start = self.text.grow_by(digits);
        rest = value;
        // Two at a time, from the last one on.
        for digits > 2 {
            digits -= 2;
            const pair = rest % 100;
            rest /= 100;
            ptr_write![u8](ptr_offset(start, digits), (48 + pair / 10) as u8);
            ptr_write![u8](ptr_offset(start, digits + 1), (48 + pair % 10) as u8);
        }
        if digits == 2 {
            ptr_write![u8](start, (48 + rest / 10) as u8);
        }
        ptr_write![u8](ptr_offset(start, digits - 1), (48 + rest % 10) as u8);
    }
}
