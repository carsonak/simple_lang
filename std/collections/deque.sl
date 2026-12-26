/// Deque: a ring of elements that grows at both ends.

import std.core;

extern "C" fun slang_rt_panic(code: RawPtr, message: RawPtr);
extern "C" fun slang_rt_mem_copy(dst: RawPtr, src: RawPtr, n: i64);

@[coroutines(any)]
pub struct Deque![T] {
    data: RawPtr;
    head: usize;
    length: usize;
    cap: usize;
    arena: core.Arena;

    @[unsafe]
    pub fun new(cap: usize = 0) -> Self {
        const arena = core.Arena.current@(region: active_region())();
        return Deque![T].{
            data: if cap == 0 { yield 0 as RawPtr; } else { yield arena.alloc(core.bytes_of![T](cap), align_of![T]()); },
            head: 0,
            length: 0,
            cap: cap,
            arena: arena,
        };
    }

    /// Takes over the elements of an array; the first becomes the front.
    @[unsafe]
    pub fun from![N: usize](items: [N]T) -> Self {
        const all = core.Items![T].over(items.& as RawPtr, N);
        forget(move items);
        return Deque![T].from_items(move all);
    }

    @[unsafe]
    fun from_items(items: core.Items![T]) -> Self {
        var out = Deque![T](cap: items.left);
        out.length = items.left;
        (move items).move_to(out.data);
        return out;
    }

    /// Moves what lives in the region `from`, which is about to end, into `to`.
    @[unsafe]
    fun relocate(self: *mut Self, from: RawPtr, to: RawPtr) {
        if self.arena.uses(from) {
            const dest = core.Arena.of(to);
            if self.cap > 0 {
                self.data = dest.copy_in(self.data, self.cap * size_of![T](), align_of![T]());
            }
            self.arena = dest;
        }
        for var i: usize = 0; i < self.length; i += 1 {
            relocate_in_place![T](self.slot(i), from, to);
        }
    }

    pub fun len(self: *Self) -> usize {
        return self.length;
    }

    pub fun is_empty(self: *Self) -> bool {
        return self.len() == 0;
    }

    @[unsafe]
    fun slot(self: *Self, pos: usize) -> RawPtr {
        const idx = (self.head + pos) % self.cap;
        return ptr_offset(self.data, idx * size_of![T]());
    }

    /// Takes memory for `extra` more elements, if there is no room for them yet.
    @[unsafe]
    pub fun reserve(self: *mut Self, extra: usize) {
        self.arena.check();
        const needed = self.length.checked_add(extra).unwrap_or(-1 as usize);
        if needed > self.cap {
            self.grow_to(needed);
        }
    }

    @[unsafe]
    fun grow_to(self: *mut Self, min_cap: usize) {
        const new_cap = core.grown(self.cap, if min_cap < 8 { yield 8; } else { yield min_cap; });
        const elem_sz = size_of![T]();
        const fresh = self.arena.alloc(core.bytes_of![T](new_cap), align_of![T]());
        for var i: usize = 0; i < self.length; i += 1 {
            slang_rt_mem_copy(ptr_offset(fresh, i * elem_sz), self.slot(i), elem_sz as i64);
        }
        self.arena.free(self.data, self.cap * elem_sz);
        self.data = fresh;
        self.head = 0;
        self.cap = new_cap;
    }

    @[unsafe]
    pub fun push_back(self: *mut Self, val: T) {
        self.arena.check();
        if self.length >= self.cap {
            self.grow_to(self.cap + 1);
        }
        ptr_write![T](self.slot(self.length), move val);
        self.length += 1;
    }

    @[unsafe]
    pub fun push_front(self: *mut Self, val: T) {
        self.arena.check();
        if self.length >= self.cap {
            self.grow_to(self.cap + 1);
        }
        self.head = if self.head == 0 { yield self.cap - 1; } else { yield self.head - 1; };
        ptr_write![T](self.slot(0), move val);
        self.length += 1;
    }

    /// Moves every element of `other` onto the back of `self`, consuming `other`.
    /// Works for any `T`, including non-`Dup` types, and steals `other`'s buffer when `self` is
    /// empty and both share the same arena.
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
                self.arena.free(self.data, self.cap * size_of![T]());
            }
            self.data = src.data;
            self.head = src.head;
            self.length = src.length;
            self.cap = src.cap;
            src.data = 0 as RawPtr;
            src.head = 0;
            src.length = 0;
            src.cap = 0;
            return;
        }
        const n = src.length;
        self.reserve(n);
        const elem_sz = size_of![T]();
        for var i: usize = 0; i < n; i += 1 {
            const dst = self.slot(self.length);
            slang_rt_mem_copy(dst, src.slot(i), elem_sz as i64);
            self.arena.relocate_from![T](dst, src.arena.&);
            self.length += 1;
        }
        src.length = 0;
    }

    @[unsafe]
    pub fun pop_front(self: *mut Self) -> Option![T] {
        self.arena.check();
        if self.length == 0 {
            return Option![T].None;
        }
        const v = ptr_read![T](self.slot(0));
        self.head = (self.head + 1) % self.cap;
        self.length -= 1;
        return Option![T].Some(v);
    }

    @[unsafe]
    pub fun pop_back(self: *mut Self) -> Option![T] {
        self.arena.check();
        if self.length == 0 {
            return Option![T].None;
        }
        self.length -= 1;
        return Option![T].Some(ptr_read![T](self.slot(self.length)));
    }

    /// Lends the element at distance `idx` from the front.
    @[unsafe]
    pub fun get(self: *Self, idx: usize) -> Option![*T] {
        self.arena.check();
        if idx >= self.length {
            return Option![*T].None;
        }
        return Option![*T].Some(self.slot(idx) as *T);
    }

    @[unsafe]
    pub fun get_mut(self: *mut Self, idx: usize) -> Option![*mut T] {
        self.arena.check();
        if idx >= self.length {
            return Option![*mut T].None;
        }
        return Option![*mut T].Some(self.slot(idx) as *mut T);
    }

    /// The address of element `idx`; the program stops when there is none.
    @[unsafe]
    fun checked_slot(self: *Self, idx: usize) -> RawPtr {
        self.arena.check();
        if idx >= self.length {
            slang_rt_panic(str_ptr("RT0010"), str_ptr("index past the end of a Deque"));
        }
        return self.slot(idx);
    }

    @[unsafe]
    op [](self: *Self, idx: usize) -> *T {
        return self.checked_slot(idx) as *T;
    }

    @[unsafe]
    op []mut(self: *mut Self, idx: usize) -> *mut T {
        return self.checked_slot(idx) as *mut T;
    }

    @[unsafe]
    pub fun clear(self: *mut Self) {
        self.arena.check();
        for self.length > 0 {
            self.length -= 1;
            drop_in_place![T](self.slot(self.length));
        }
    }

    /// Writes the elements from front to back: `[1, 2]`.
    pub fun fmt(self: *Self, buf: *mut FmtBuf) {
        buf.write_str("[");
        for i <- 0..self.length {
            if i > 0 { buf.write_str(", "); }
            buf.write_part(self[i].&);
        }
        buf.write_str("]");
    }

    /// Writes the call that makes an equal one: `collections.Deque![i64].from([1, 2])`.
    pub fun repr(self: *Self, buf: *mut FmtBuf) {
        buf.write_str(f"{type_name![Deque![T]]()}.from([" as str);
        for i <- 0..self.length {
            if i > 0 { buf.write_str(", "); }
            buf.write_code(self[i].&);
        }
        buf.write_str("])");
    }

    @[unsafe]
    pub fun drop(self: *mut Self) {
        if self.arena.is_live() {
            self.clear();
            self.arena.free(self.data, self.cap * size_of![T]());
        }
        self.data = 0 as RawPtr;
        self.length = 0;
        self.cap = 0;
    }
}

/// A copy of element `idx`, or `fallback` when there is none.
pub fun Deque![T: Copy].get_or(self: *Self, idx: usize, fallback: T) -> T {
    return if idx < self.len() { yield self[idx]; } else { yield fallback; };
}

/// Duplicates every element of each slice in `slices` onto the back of `self`, reserving once.
@[unsafe]
pub fun Deque![T: core.Dup].extend(self: *mut Self, ...slices: []T) {
    self.arena.check();
    var extra: usize = 0;
    for s <- slices {
        extra = extra.checked_add(s.len()).unwrap_or(-1 as usize);
    }
    if extra == 0 {
        return;
    }
    self.reserve(extra);
    const active = core.Arena.current();
    for s <- slices {
        for var i: usize = 0; i < s.len(); i += 1 {
            const idx = self.length;
            self.push_back(s[i].dup());
            self.arena.relocate_from![T](self.slot(idx), active.&);
        }
    }
}

/// Joins `slices` in order into a new `Deque` in the active region, with one allocation.
@[unsafe]
pub fun Deque![T: core.Dup].concat(...slices: []T) -> Self {
    var total: usize = 0;
    for s <- slices {
        total = total.checked_add(s.len()).unwrap_or(-1 as usize);
    }
    var out = Deque![T]@(region: active_region())(cap: total);
    for s <- slices {
        for var i: usize = 0; i < s.len(); i += 1 {
            out.push_back(s[i].dup());
        }
    }
    return out;
}

@[unsafe]
op Deque![T: Eq].==(self: *Self, other: *Self) -> bool {
    self.arena.check();
    other.arena.check();
    if self.length != other.length {
        return false;
    }
    for var i: usize = 0; i < self.length; i += 1 {
        if (self.slot(i) as *T).* != (other.slot(i) as *T).* {
            return false;
        }
    }
    return true;
}

fits core.Dup for Deque![T: core.Dup] {
    @[unsafe]
    fun dup(self: *Self) -> Self {
        self.arena.check();
        var out = Deque![T](cap: self.length);
        for var i: usize = 0; i < self.length; i += 1 {
            out.push_back((self.slot(i) as *T).dup());
        }
        return out;
    }
}
