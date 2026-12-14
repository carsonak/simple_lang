/// @file std/collections/collections.sl
/// @brief Pure-simple_lang collections: Vec, List, Deque, BinaryHeap, HashMap, HashSet, ByteBuf, StringBuilder.

import std.core;

extern "C" fun slang_rt_mem_alloc(size: i64) -> *mut u8;
extern "C" fun slang_rt_mem_realloc(ptr: *mut u8, new_size: i64) -> *mut u8;
extern "C" fun slang_rt_mem_free(ptr: *mut u8);
extern "C" fun slang_rt_mem_copy(dst: *mut u8, src: *u8, n: i64);
extern "C" fun slang_rt_mem_set(dst: *mut u8, val: i32, n: i64);
extern "C" fun slang_rt_mem_cmp(a: *u8, b: *u8, n: i64) -> i32;
extern "C" fun slang_rt_fmt_str(buf: *mut FmtBuf, ptr: *u8, len: i64, spec: *u8);

pub struct Vec![T] {
    data: *mut u8;
    length: usize;
    capacity: usize;

    pub fun new(cap: usize = 0) -> Self {
        if cap == 0 {
            return Vec![T].{ data: 0 as *mut u8, length: 0, capacity: 0 };
        }
        const elem_sz = size_of![T]();
        const bytes = (cap * elem_sz) as i64;
        const mem = slang_rt_mem_alloc(if bytes > 0 { yield bytes; } else { yield 1; });
        return Vec![T].{ data: mem, length: 0, capacity: cap };
    }

    pub fun len(self: *Self) -> usize {
        return self.length;
    }

    pub fun cap(self: *Self) -> usize {
        return self.capacity;
    }

    pub fun is_empty(self: *Self) -> bool {
        return self.length == 0;
    }

    pub fun reserve(self: *mut Self, min_cap: usize) {
        if min_cap <= self.capacity {
            return;
        }
        var new_cap: usize = if self.capacity == 0 { yield 8; } else { yield self.capacity * 2; };
        for new_cap < min_cap {
            new_cap = new_cap * 2;
        }
        const elem_sz = size_of![T]();
        const bytes = (new_cap * elem_sz) as i64;
        self.data = slang_rt_mem_realloc(self.data, if bytes > 0 { yield bytes; } else { yield 1; });
        self.capacity = new_cap;
    }

    pub fun push(self: *mut Self, val: T) {
        if self.length >= self.capacity {
            self.reserve(self.length + 1);
        }
        const elem_sz = size_of![T]();
        const dst = ptr_offset(self.data, self.length * elem_sz);
        ptr_write![T](dst, val);
        self.length += 1;
    }

    pub fun pop(self: *mut Self) -> core.Option![T] {
        if self.length == 0 {
            return core.Option![T].None;
        }
        self.length -= 1;
        const elem_sz = size_of![T]();
        const src = ptr_offset(self.data, self.length * elem_sz);
        return core.Option![T].Some(ptr_read![T](src));
    }

    pub fun get(self: *Self, idx: usize) -> core.Option![T] {
        if idx >= self.length {
            return core.Option![T].None;
        }
        const elem_sz = size_of![T]();
        return core.Option![T].Some(ptr_read![T](ptr_offset(self.data, idx * elem_sz)));
    }

    pub fun get_unchecked(self: *Self, idx: usize) -> T {
        const elem_sz = size_of![T]();
        return ptr_read![T](ptr_offset(self.data, idx * elem_sz));
    }

    pub fun set(self: *mut Self, idx: usize, val: T) {
        if idx >= self.length {
            return;
        }
        const elem_sz = size_of![T]();
        ptr_write![T](ptr_offset(self.data, idx * elem_sz), val);
    }

    pub fun clear(self: *mut Self) {
        self.length = 0;
    }

    pub fun as_slice(self: *Self) -> []T {
        return slice_from_raw![T](self.data as *T, self.length);
    }

    pub fun sort_by(self: *mut Self, cmp: fun(T, T) -> i64) {
        if self.length <= 1 {
            return;
        }
        const elem_sz = size_of![T]();
        for var i: usize = 1; i < self.length; i += 1 {
            const key = ptr_read![T](ptr_offset(self.data, i * elem_sz));
            var j = i;
            for j > 0 {
                const prev = ptr_read![T](ptr_offset(self.data, (j - 1) * elem_sz));
                if cmp(prev, key) <= 0 {
                    break;
                }
                ptr_write![T](ptr_offset(self.data, j * elem_sz), prev);
                j -= 1;
            }
            ptr_write![T](ptr_offset(self.data, j * elem_sz), key);
        }
    }

    pub fun repr(self: *Self, buf: *mut FmtBuf) {
        const s = f"Vec({self.capacity})";
        slang_rt_fmt_str(buf, str_ptr(s), s.len() as i64, 0 as *u8);
    }

    pub fun drop(self: *mut Self) {
        if (self.data as usize) != 0 {
            slang_rt_mem_free(self.data);
            self.data = 0 as *mut u8;
        }
        self.length = 0;
        self.capacity = 0;
    }
}

pub struct ByteBuf {
    data: *mut u8;
    length: usize;
    capacity: usize;

    pub fun new(cap: usize = 64) -> Self {
        if cap == 0 {
            return ByteBuf.{ data: 0 as *mut u8, length: 0, capacity: 0 };
        }
        return ByteBuf.{ data: slang_rt_mem_alloc(cap as i64), length: 0, capacity: cap };
    }

    pub fun len(self: *Self) -> usize {
        return self.length;
    }

    pub fun is_empty(self: *Self) -> bool {
        return self.length == 0;
    }

    pub fun reserve(self: *mut Self, extra: usize) {
        const needed = self.length + extra;
        if needed <= self.capacity {
            return;
        }
        var new_cap: usize = if self.capacity == 0 { yield 64; } else { yield self.capacity * 2; };
        for new_cap < needed {
            new_cap = new_cap * 2;
        }
        self.data = slang_rt_mem_realloc(self.data, new_cap as i64);
        self.capacity = new_cap;
    }

    pub fun push_byte(self: *mut Self, b: u8) {
        self.reserve(1);
        ptr_write![u8](ptr_offset(self.data, self.length), b);
        self.length += 1;
    }

    pub fun push_bytes(self: *mut Self, bytes: []u8) {
        const n = bytes.len();
        if n == 0 {
            return;
        }
        self.reserve(n);
        slang_rt_mem_copy(ptr_offset(self.data, self.length), slice_ptr(bytes), n as i64);
        self.length += n;
    }

    pub fun push_str(self: *mut Self, s: str) {
        self.push_bytes(s.as_bytes());
    }

    pub fun as_bytes(self: *Self) -> []u8 {
        return slice_from_raw![u8](self.data as *u8, self.length);
    }

    pub fun as_str(self: *Self) -> str {
        return str_from_raw(self.data as *u8, self.length);
    }

    pub fun clear(self: *mut Self) {
        self.length = 0;
    }

    pub fun repr(self: *Self, buf: *mut FmtBuf) {
        const s = f"ByteBuf({self.capacity})";
        slang_rt_fmt_str(buf, str_ptr(s), s.len() as i64, 0 as *u8);
    }

    pub fun drop(self: *mut Self) {
        if (self.data as usize) != 0 {
            slang_rt_mem_free(self.data);
            self.data = 0 as *mut u8;
        }
        self.length = 0;
        self.capacity = 0;
    }
}

pub struct StringBuilder {
    inner: ByteBuf;

    pub fun new(cap: usize = 64) -> Self {
        return StringBuilder.{ inner: ByteBuf(cap) };
    }

    pub fun len(self: *Self) -> usize {
        return self.inner.len();
    }

    pub fun push_str(self: *mut Self, s: str) {
        self.inner.push_str(s);
    }

    pub fun push_byte(self: *mut Self, b: u8) {
        self.inner.push_byte(b);
    }

    pub fun as_str(self: *Self) -> str {
        return self.inner.as_str();
    }

    pub fun clear(self: *mut Self) {
        self.inner.clear();
    }

    pub fun repr(self: *Self, buf: *mut FmtBuf) {
        const s = "StringBuilder()";
        slang_rt_fmt_str(buf, str_ptr(s), s.len() as i64, 0 as *u8);
    }

    pub fun drop(self: *mut Self) {
        self.inner.drop();
    }
}

pub struct List {
    items: Vec![Any];

    pub fun new(cap: usize = 0) -> Self {
        return List.{ items: Vec![Any](cap) };
    }

    pub fun len(self: *Self) -> usize {
        return self.items.len();
    }

    pub fun push(self: *mut Self, val: Any) {
        self.items.push(val);
    }

    pub fun get(self: *Self, idx: usize) -> core.Option![Any] {
        return self.items.get(idx);
    }

    pub fun clear(self: *mut Self) {
        self.items.clear();
    }

    pub fun repr(self: *Self, buf: *mut FmtBuf) {
        const s = f"List({self.items.cap()})";
        slang_rt_fmt_str(buf, str_ptr(s), s.len() as i64, 0 as *u8);
    }

    pub fun drop(self: *mut Self) {
        self.items.drop();
    }
}

pub struct Deque![T] {
    data: *mut u8;
    head: usize;
    length: usize;
    capacity: usize;

    pub fun new(cap: usize = 8) -> Self {
        if cap == 0 {
            return Deque![T].{ data: 0 as *mut u8, head: 0, length: 0, capacity: 0 };
        }
        const elem_sz = size_of![T]();
        const bytes = (cap * elem_sz) as i64;
        return Deque![T].{
            data: slang_rt_mem_alloc(if bytes > 0 { yield bytes; } else { yield 1; }),
            head: 0,
            length: 0,
            capacity: cap,
        };
    }

    pub fun len(self: *Self) -> usize {
        return self.length;
    }

    pub fun grow(self: *mut Self) {
        const new_cap: usize = if self.capacity == 0 { yield 8; } else { yield self.capacity * 2; };
        const elem_sz = size_of![T]();
        const bytes = (new_cap * elem_sz) as i64;
        const fresh = slang_rt_mem_alloc(if bytes > 0 { yield bytes; } else { yield 1; });
        for var i: usize = 0; i < self.length; i += 1 {
            const idx = (self.head + i) % self.capacity;
            const v = ptr_read![T](ptr_offset(self.data, idx * elem_sz));
            ptr_write![T](ptr_offset(fresh, i * elem_sz), v);
        }
        if (self.data as usize) != 0 {
            slang_rt_mem_free(self.data);
        }
        self.data = fresh;
        self.head = 0;
        self.capacity = new_cap;
    }

    pub fun push_back(self: *mut Self, val: T) {
        if self.length >= self.capacity {
            self.grow();
        }
        const elem_sz = size_of![T]();
        const idx = (self.head + self.length) % self.capacity;
        ptr_write![T](ptr_offset(self.data, idx * elem_sz), val);
        self.length += 1;
    }

    pub fun push_front(self: *mut Self, val: T) {
        if self.length >= self.capacity {
            self.grow();
        }
        const elem_sz = size_of![T]();
        self.head = if self.head == 0 { yield self.capacity - 1; } else { yield self.head - 1; };
        ptr_write![T](ptr_offset(self.data, self.head * elem_sz), val);
        self.length += 1;
    }

    pub fun pop_front(self: *mut Self) -> core.Option![T] {
        if self.length == 0 {
            return core.Option![T].None;
        }
        const elem_sz = size_of![T]();
        const v = ptr_read![T](ptr_offset(self.data, self.head * elem_sz));
        self.head = (self.head + 1) % self.capacity;
        self.length -= 1;
        return core.Option![T].Some(v);
    }

    pub fun pop_back(self: *mut Self) -> core.Option![T] {
        if self.length == 0 {
            return core.Option![T].None;
        }
        self.length -= 1;
        const elem_sz = size_of![T]();
        const idx = (self.head + self.length) % self.capacity;
        return core.Option![T].Some(ptr_read![T](ptr_offset(self.data, idx * elem_sz)));
    }

    pub fun repr(self: *Self, buf: *mut FmtBuf) {
        const s = f"Deque({self.capacity})";
        slang_rt_fmt_str(buf, str_ptr(s), s.len() as i64, 0 as *u8);
    }

    pub fun drop(self: *mut Self) {
        if (self.data as usize) != 0 {
            slang_rt_mem_free(self.data);
            self.data = 0 as *mut u8;
        }
        self.length = 0;
        self.capacity = 0;
    }
}

pub struct BinaryHeap![T] {
    data: Vec![T];

    pub fun new(cap: usize = 0) -> Self {
        return BinaryHeap![T].{ data: Vec![T](cap) };
    }

    pub fun len(self: *Self) -> usize {
        return self.data.len();
    }

    pub fun push(self: *mut Self, val: T) {
        self.data.push(val);
        var idx = self.data.len() - 1;
        for idx > 0 {
            const parent = (idx - 1) / 2;
            const cur_v = self.data.get_unchecked(idx);
            const par_v = self.data.get_unchecked(parent);
            if cur_v <= par_v {
                break;
            }
            self.data.set(idx, par_v);
            self.data.set(parent, cur_v);
            idx = parent;
        }
    }

    pub fun peek(self: *Self) -> core.Option![T] {
        return self.data.get(0);
    }

    pub fun pop(self: *mut Self) -> core.Option![T] {
        const n = self.data.len();
        if n == 0 {
            return core.Option![T].None;
        }
        const top = self.data.get_unchecked(0);
        const last = match self.data.pop() {
            core.Option.Some(v) => v,
            core.Option.None => top,
        };
        if self.data.len() > 0 {
            self.data.set(0, last);
            var idx: usize = 0;
            const m = self.data.len();
            for {
                const left = idx * 2 + 1;
                if left >= m {
                    break;
                }
                var best = left;
                const right = left + 1;
                if right < m and self.data.get_unchecked(right) > self.data.get_unchecked(left) {
                    best = right;
                }
                const cur_v = self.data.get_unchecked(idx);
                const best_v = self.data.get_unchecked(best);
                if cur_v >= best_v {
                    break;
                }
                self.data.set(idx, best_v);
                self.data.set(best, cur_v);
                idx = best;
            }
        }
        return core.Option![T].Some(top);
    }

    pub fun repr(self: *Self, buf: *mut FmtBuf) {
        const s = f"BinaryHeap({self.data.cap()})";
        slang_rt_fmt_str(buf, str_ptr(s), s.len() as i64, 0 as *u8);
    }

    pub fun drop(self: *mut Self) {
        self.data.drop();
    }
}

fun hash_any_key(a: Any) -> u64 {
    if const s: str = a {
        return core.fnv1a_str(s);
    }
    if const x: i64 = a {
        return (x as u64) * 11400714819323198485;
    }
    if const u: u64 = a {
        return u * 11400714819323198485;
    }
    if const i: i32 = a {
        return (i as u64) * 11400714819323198485;
    }
    return 0;
}

fun eq_any_key(a: Any, b: Any) -> bool {
    if const sa: str = a {
        if const sb: str = b {
            if sa.len() != sb.len() {
                return false;
            }
            if sa.len() == 0 {
                return true;
            }
            return slang_rt_mem_cmp(str_ptr(sa), str_ptr(sb), sa.len() as i64) == 0;
        }
        return false;
    }
    if const xa: i64 = a {
        if const xb: i64 = b {
            return xa == xb;
        }
        return false;
    }
    if const ua: u64 = a {
        if const ub: u64 = b {
            return ua == ub;
        }
        return false;
    }
    if const ia: i32 = a {
        if const ib: i32 = b {
            return ia == ib;
        }
        return false;
    }
    return false;
}

pub struct HashMap![K, V] {
    states: *mut u8;
    keys: *mut u8;
    vals: *mut u8;
    length: usize;
    capacity: usize;

    pub fun new(cap: usize = 16) -> Self {
        const init_cap: usize = if cap < 8 { yield 8; } else { yield cap; };
        const ksz = size_of![K]();
        const vsz = size_of![V]();
        return HashMap![K, V].{
            states: slang_rt_mem_alloc(init_cap as i64),
            keys: slang_rt_mem_alloc((init_cap * ksz) as i64),
            vals: slang_rt_mem_alloc((init_cap * vsz) as i64),
            length: 0,
            capacity: init_cap,
        };
    }

    pub fun len(self: *Self) -> usize {
        return self.length;
    }

    pub fun rehash(self: *mut Self, new_cap: usize) {
        const ksz = size_of![K]();
        const vsz = size_of![V]();
        const old_states = self.states;
        const old_keys = self.keys;
        const old_vals = self.vals;
        const old_cap = self.capacity;

        self.states = slang_rt_mem_alloc(new_cap as i64);
        self.keys = slang_rt_mem_alloc((new_cap * ksz) as i64);
        self.vals = slang_rt_mem_alloc((new_cap * vsz) as i64);
        self.capacity = new_cap;
        self.length = 0;

        for var i: usize = 0; i < old_cap; i += 1 {
            if ptr_read![u8](ptr_offset(old_states, i)) == 1 {
                const k = ptr_read![K](ptr_offset(old_keys, i * ksz));
                const v = ptr_read![V](ptr_offset(old_vals, i * vsz));
                self.insert(k, v);
            }
        }
        slang_rt_mem_free(old_states);
        slang_rt_mem_free(old_keys);
        slang_rt_mem_free(old_vals);
    }

    pub fun insert(self: *mut Self, key: K, val: V) -> bool {
        if (self.length + 1) * 10 >= self.capacity * 7 {
            self.rehash(self.capacity * 2);
        }
        const ksz = size_of![K]();
        const vsz = size_of![V]();
        const h = hash_any_key(key);
        var idx = (h as usize) % self.capacity;
        for var step: usize = 0; step < self.capacity; step += 1 {
            const st = ptr_read![u8](ptr_offset(self.states, idx));
            if st != 1 {
                ptr_write![u8](ptr_offset(self.states, idx), 1);
                ptr_write![K](ptr_offset(self.keys, idx * ksz), key);
                ptr_write![V](ptr_offset(self.vals, idx * vsz), val);
                self.length += 1;
                return true;
            }
            const cur_k = ptr_read![K](ptr_offset(self.keys, idx * ksz));
            if eq_any_key(cur_k, key) {
                ptr_write![V](ptr_offset(self.vals, idx * vsz), val);
                return false;
            }
            idx = (idx + 1) % self.capacity;
        }
        return false;
    }

    pub fun get(self: *Self, key: K) -> core.Option![V] {
        const ksz = size_of![K]();
        const vsz = size_of![V]();
        const h = hash_any_key(key);
        var idx = (h as usize) % self.capacity;
        for var step: usize = 0; step < self.capacity; step += 1 {
            const st = ptr_read![u8](ptr_offset(self.states, idx));
            if st == 0 {
                return core.Option![V].None;
            }
            if st == 1 {
                const cur_k = ptr_read![K](ptr_offset(self.keys, idx * ksz));
                if eq_any_key(cur_k, key) {
                    return core.Option![V].Some(ptr_read![V](ptr_offset(self.vals, idx * vsz)));
                }
            }
            idx = (idx + 1) % self.capacity;
        }
        return core.Option![V].None;
    }

    pub fun contains(self: *Self, key: K) -> bool {
        return match self.get(key) {
            core.Option.Some(_) => true,
            core.Option.None => false,
        };
    }

    pub fun remove(self: *mut Self, key: K) -> bool {
        const ksz = size_of![K]();
        const h = hash_any_key(key);
        var idx = (h as usize) % self.capacity;
        for var step: usize = 0; step < self.capacity; step += 1 {
            const st = ptr_read![u8](ptr_offset(self.states, idx));
            if st == 0 {
                return false;
            }
            if st == 1 {
                const cur_k = ptr_read![K](ptr_offset(self.keys, idx * ksz));
                if eq_any_key(cur_k, key) {
                    ptr_write![u8](ptr_offset(self.states, idx), 2);
                    self.length -= 1;
                    return true;
                }
            }
            idx = (idx + 1) % self.capacity;
        }
        return false;
    }

    pub fun repr(self: *Self, buf: *mut FmtBuf) {
        const s = f"HashMap({self.capacity})";
        slang_rt_fmt_str(buf, str_ptr(s), s.len() as i64, 0 as *u8);
    }

    pub fun drop(self: *mut Self) {
        if (self.states as usize) != 0 {
            slang_rt_mem_free(self.states);
            slang_rt_mem_free(self.keys);
            slang_rt_mem_free(self.vals);
            self.states = 0 as *mut u8;
            self.keys = 0 as *mut u8;
            self.vals = 0 as *mut u8;
        }
        self.length = 0;
        self.capacity = 0;
    }
}

pub struct HashSet![T] {
    inner: HashMap![T, u8];

    pub fun new(cap: usize = 16) -> Self {
        return HashSet![T].{ inner: HashMap![T, u8](cap) };
    }

    pub fun len(self: *Self) -> usize {
        return self.inner.len();
    }

    pub fun insert(self: *mut Self, val: T) -> bool {
        return self.inner.insert(val, 1);
    }

    pub fun contains(self: *Self, val: T) -> bool {
        return self.inner.contains(val);
    }

    pub fun remove(self: *mut Self, val: T) -> bool {
        return self.inner.remove(val);
    }

    pub fun repr(self: *Self, buf: *mut FmtBuf) {
        const s = "HashSet()";
        slang_rt_fmt_str(buf, str_ptr(s), s.len() as i64, 0 as *u8);
    }

    pub fun drop(self: *mut Self) {
        self.inner.drop();
    }
}
