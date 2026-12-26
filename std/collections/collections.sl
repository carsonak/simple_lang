/// @file std/collections/collections.sl
/// @brief Pure-simple_lang collections: Vec and List here, the others in files of
/// their own.
///
/// Containers own their elements. Adding takes ownership, `pop`/`remove` hand it
/// back, `get`/`peek` lend a pointer that is valid until the container changes,
/// and whatever is left is destroyed with the container.
///
/// Vec, Deque, and HashMap (and the types built on them) allocate from the region
/// that is active where they are created. Such a container must not outlive the
/// region; using it afterwards traps. ByteBuf uses the heap.

import std.core;

extern "C" fun slang_rt_panic(code: RawPtr, message: RawPtr);
extern "C" fun slang_rt_mem_copy(dst: RawPtr, src: RawPtr, n: i64);

@[coroutines(any)]
pub struct Vec![T] {
    data: RawPtr;
    length: usize;
    cap: usize;
    arena: core.Arena;

    @[unsafe]
    pub fun new(cap: usize = 0) -> Self {
        const arena = core.Arena.current@(region: active_region())();
        return Vec![T].{
            data: if cap == 0 { yield 0 as RawPtr; } else { yield arena.alloc(core.bytes_of![T](cap), align_of![T]()); },
            length: 0,
            cap: cap,
            arena: arena,
        };
    }

    /// Takes over the elements of an array, in their order.
    @[unsafe]
    pub fun from![N: usize](items: [N]T) -> Self {
        const all = core.Items![T].over(items.& as RawPtr, N);
        forget(move items);
        return Vec![T].from_items(move all);
    }

    /// One copy of the memory, whatever the length; so `from` stays small.
    @[unsafe]
    fun from_items(items: core.Items![T]) -> Self {
        var out = Vec![T](cap: items.left);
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

    pub fun cap(self: *Self) -> usize {
        return self.cap;
    }

    pub fun is_empty(self: *Self) -> bool {
        return self.length == 0;
    }

    /// Takes memory for `extra` more elements, if there is no room for them yet.
    @[unsafe]
    pub fun reserve(self: *mut Self, extra: usize) {
        self.arena.check();
        const needed = self.length.checked_add(extra).unwrap_or(-1 as usize);
        if needed > self.cap {
            self.grow(self.length, needed);
        }
    }

    /// Takes more memory, keeping the elements. Inlined into `push`, whose
    /// loop then keeps the length and capacity in registers; a call would
    /// make it store them on every element.
    @[unsafe]
    fun grow(self: *mut Self, used: usize, min_cap: usize) {
        const new_cap = core.grown(self.cap, if min_cap < 8 { yield 8; } else { yield min_cap; });
        const bytes = core.bytes_of![T](new_cap);
        if self.cap == 0 or used == 0 {
            const fresh = self.arena.alloc(bytes, align_of![T]());
            self.arena.free(self.data, self.cap * size_of![T]());
            self.data = fresh;
        } else {
            self.data = self.arena.realloc(self.data, self.cap * size_of![T](), bytes, align_of![T]());
        }
        self.cap = new_cap;
    }

    @[unsafe]
    fun slot(self: *Self, idx: usize) -> RawPtr {
        return ptr_offset(self.data, idx * size_of![T]());
    }

    @[unsafe]
    pub fun push(self: *mut Self, val: T) {
        self.arena.check();
        if self.length >= self.cap {
            // It is full. Counting from `cap`, loops need only one counter.
            self.grow(self.cap, self.cap + 1);
        }
        ptr_write![T](self.slot(self.length), move val);
        self.length += 1;
    }

    @[unsafe]
    pub fun pop(self: *mut Self) -> Option![T] {
        self.arena.check();
        if self.length == 0 {
            return Option![T].None;
        }
        self.length -= 1;
        return Option![T].Some(ptr_read![T](self.slot(self.length)));
    }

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

    /// Like `get`, but the caller guarantees `idx < len()`.
    @[unsafe]
    fun get_unchecked(self: *Self, idx: usize) -> *T {
        return self.slot(idx) as *T;
    }

    /// Whether there is an element `idx`; the program stops when there is none.
    @[unsafe]
    fun has(self: *Self, idx: usize) -> bool {
        if idx >= self.length {
            slang_rt_panic(str_ptr("RT0010"), str_ptr("index past the end of a Vec"));
            return false;
        }
        return true;
    }

    /// Exchanges two elements. The program stops when one is missing (RT0010).
    @[unsafe]
    pub fun swap(self: *mut Self, i: usize, j: usize) {
        self.arena.check();
        if self.has(i) and self.has(j) and i != j {
            const a = ptr_read![T](self.slot(i));
            ptr_write![T](self.slot(i), ptr_read![T](self.slot(j)));
            ptr_write![T](self.slot(j), move a);
        }
    }

    /// Destroys the elements from `new_len` on.
    @[unsafe]
    pub fun truncate(self: *mut Self, new_len: usize) {
        self.arena.check();
        for self.length > new_len {
            self.length -= 1;
            drop_in_place![T](self.slot(self.length));
        }
    }

    pub fun clear(self: *mut Self) {
        self.truncate(0);
    }

    /// Moves every element of `other` onto the end of `self`, consuming `other`.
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
            self.length = src.length;
            self.cap = src.cap;
            src.data = 0 as RawPtr;
            src.length = 0;
            src.cap = 0;
            return;
        }
        const n = src.length;
        self.reserve(n);
        const start = self.length;
        const elem_sz = size_of![T]();
        slang_rt_mem_copy(self.slot(start), src.data, (n * elem_sz) as i64);
        self.length = start + n;
        src.length = 0;
        for var i: usize = 0; i < n; i += 1 {
            self.arena.relocate_from![T](self.slot(start + i), src.arena.&);
        }
    }

    /// Moves the elements from `at` on into a new list of exactly their
    /// number, from the same arena; this one keeps the first `at`. The
    /// program stops when `at` is past the end (RT0010).
    @[unsafe]
    pub fun split_off(self: *mut Self, at: usize) -> Self {
        self.arena.check();
        if at > self.length {
            slang_rt_panic(str_ptr("RT0010"), str_ptr("split_off past the end of a Vec"));
        }
        const n = self.length - at;
        var rest = Vec![T].{ data: self.arena.alloc(core.bytes_of![T](n), align_of![T]()),
                             length: n, cap: n, arena: self.arena };
        if n > 0 {
            slang_rt_mem_copy(rest.data, self.slot(at), (n * size_of![T]()) as i64);
        }
        self.length = at;
        return rest;
    }

    @[unsafe]
    fun whole(self: *Self) -> []T {
        self.arena.check();
        return slice_from_raw![T](self.data, self.length)[..];
    }

    @[unsafe]
    fun whole_mut(self: *mut Self) -> []mut T {
        self.arena.check();
        return slice_from_raw![T](self.data, self.length);
    }

    op borrow(self: *Self) -> []T {
        return self.whole();
    }

    @[unsafe]
    op [](self: *Self, idx: usize) -> *T {
        self.arena.check();
        _ = self.has(idx);
        return self.slot(idx) as *T;
    }

    @[unsafe]
    op []mut(self: *mut Self, idx: usize) -> *mut T {
        self.arena.check();
        _ = self.has(idx);
        return self.slot(idx) as *mut T;
    }

    op [..](self: *Self, from: usize, to: usize) -> []T {
        return self.whole()[from..to];
    }

    op [..]mut(self: *mut Self, from: usize, to: usize) -> []mut T {
        return self.whole_mut()[from..to];
    }

    /// Writes the elements: `[1, 2]`.
    pub fun fmt(self: *Self, buf: *mut FmtBuf) {
        buf.write_str(f"{self.whole()}" as str);
    }

    /// Writes the call that makes an equal one: `collections.Vec![i64].from([1, 2])`.
    pub fun repr(self: *Self, buf: *mut FmtBuf) {
        buf.write_str(f"{type_name![Vec![T]]()}.from({self.whole():r})" as str);
    }

    @[unsafe]
    pub fun drop(self: *mut Self) {
        // Elements of a region that is gone are gone as well.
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
pub fun Vec![T: Copy].get_or(self: *Self, idx: usize, fallback: T) -> T {
    return if idx < self.len() { yield self[idx]; } else { yield fallback; };
}

/// Duplicates every element of each slice in `slices` onto the end of `self`, reserving once.
@[unsafe]
pub fun Vec![T: core.Dup].extend(self: *mut Self, ...slices: []T) {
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
            self.push(s[i].dup());
            self.arena.relocate_from![T](self.slot(idx), active.&);
        }
    }
}

/// Joins `slices` in order into a new `Vec` in the active region, with one allocation.
@[unsafe]
pub fun Vec![T: core.Dup].concat(...slices: []T) -> Self {
    var total: usize = 0;
    for s <- slices {
        total = total.checked_add(s.len()).unwrap_or(-1 as usize);
    }
    var out = Vec![T]@(region: active_region())(cap: total);
    for s <- slices {
        for var i: usize = 0; i < s.len(); i += 1 {
            out.push(s[i].dup());
        }
    }
    return out;
}

pub struct List {
    items: Vec![Any];

    pub fun new(cap: usize = 0) -> Self {
        return List.{ items: Vec![Any](cap: cap) };
    }

    /// Takes over the elements of an array, in their order.
    pub fun from![N: usize](items: [N]Any) -> Self {
        return List.{ items: Vec![Any].from(move items) };
    }

    pub fun len(self: *Self) -> usize {
        return self.items.len();
    }

    pub fun is_empty(self: *Self) -> bool {
        return self.len() == 0;
    }

    pub fun push(self: *mut Self, val: Any) {
        self.items.push(val);
    }

    pub fun get(self: *Self, idx: usize) -> Option![Any] {
        return match self.items.get(idx) {
            Option.Some(item) => Option![Any].Some(item.*),
            Option.None => Option![Any].None,
        };
    }

    op [..](self: *Self, from: usize, to: usize) -> []Any {
        return self.items[from..to];
    }

    pub fun clear(self: *mut Self) {
        self.items.clear();
    }

    /// Writes the elements: `[1, "a"]`.
    pub fun fmt(self: *Self, buf: *mut FmtBuf) {
        self.items.fmt(buf);
    }

    pub fun repr(self: *Self, buf: *mut FmtBuf) {
        buf.write_str(f"{type_name![List]()}.from({self[..]:r})" as str);
    }
}

fits core.Dup for Vec![T: core.Dup] {
    @[unsafe]
    fun dup(self: *Self) -> Self {
        self.arena.check();
        var out = Vec![T](cap: self.length);
        for var i: usize = 0; i < self.length; i += 1 {
            out.push((self.slot(i) as *T).dup());
        }
        return out;
    }
}
