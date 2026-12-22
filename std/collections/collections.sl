/// @file std/collections/collections.sl
/// @brief Pure-simple_lang collections: Vec, List, Deque, BinaryHeap, ByteBuf. HashMap
/// and HashSet are in map.sl.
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
extern "C" fun slang_rt_mem_alloc(size: i64) -> RawPtr;
extern "C" fun slang_rt_mem_realloc(ptr: RawPtr, new_size: i64) -> RawPtr;
extern "C" fun slang_rt_mem_free(ptr: RawPtr);
extern "C" fun slang_rt_mem_copy(dst: RawPtr, src: RawPtr, n: i64);
extern "C" fun slang_rt_mem_set(dst: RawPtr, val: i32, n: i64);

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
            data: if cap == 0 { yield 0 as RawPtr; } else { yield arena.alloc(core.bytes_of![T](cap)); },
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
                self.data = dest.copy_in(self.data, self.cap * size_of![T]());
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

    @[unsafe]
    pub fun reserve(self: *mut Self, min_cap: usize) {
        if min_cap > self.cap {
            self.grow(self.length, min_cap);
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
            const fresh = self.arena.alloc(bytes);
            self.arena.free(self.data, self.cap * size_of![T]());
            self.data = fresh;
        } else {
            self.data = self.arena.realloc(self.data, self.cap * size_of![T](), bytes);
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
        var rest = Vec![T].{ data: self.arena.alloc(core.bytes_of![T](n)), length: n,
                             cap: n, arena: self.arena };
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

    @[unsafe]
    pub fun repr(self: *Self, buf: *mut FmtBuf) {
        buf.write_str(f"{type_name![Vec![T]]()}(cap: {self.cap})" as str);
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
        return ByteBuf.{ data: slang_rt_mem_alloc(cap as i64), length: 0, cap: cap };
    }

    pub fun len(self: *Self) -> usize {
        return self.length;
    }

    pub fun is_empty(self: *Self) -> bool {
        return self.length == 0;
    }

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
        self.data = slang_rt_mem_realloc(self.data, new_cap as i64);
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

    @[unsafe]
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
        self.push_bytes(s as []u8);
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

    @[unsafe]
    pub fun repr(self: *Self, buf: *mut FmtBuf) {
        buf.write_str(f"{type_name![ByteBuf]()}(cap: {self.cap})" as str);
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

pub struct List {
    items: Vec![Any];

    pub fun new(cap: usize = 0) -> Self {
        return List.{ items: Vec![Any](cap: cap) };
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

    @[unsafe]
    pub fun repr(self: *Self, buf: *mut FmtBuf) {
        buf.write_str(f"{type_name![List]()}(cap: {self.items.cap()})" as str);
    }
}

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
            data: if cap == 0 { yield 0 as RawPtr; } else { yield arena.alloc(core.bytes_of![T](cap)); },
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
                self.data = dest.copy_in(self.data, self.cap * size_of![T]());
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

    @[unsafe]
    fun grow(self: *mut Self) {
        const new_cap = core.grown(self.cap, 8);
        const elem_sz = size_of![T]();
        const fresh = self.arena.alloc(core.bytes_of![T](new_cap));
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
            self.grow();
        }
        ptr_write![T](self.slot(self.length), move val);
        self.length += 1;
    }

    @[unsafe]
    pub fun push_front(self: *mut Self, val: T) {
        self.arena.check();
        if self.length >= self.cap {
            self.grow();
        }
        self.head = if self.head == 0 { yield self.cap - 1; } else { yield self.head - 1; };
        ptr_write![T](self.slot(0), move val);
        self.length += 1;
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

    @[unsafe]
    pub fun repr(self: *Self, buf: *mut FmtBuf) {
        buf.write_str(f"{type_name![Deque![T]]()}(cap: {self.cap})" as str);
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

pub struct BinaryHeap![T: Ord] {
    data: Vec![T];

    pub fun new(cap: usize = 0) -> Self {
        return BinaryHeap![T].{ data: Vec![T](cap: cap) };
    }

    /// Takes over the elements of an array.
    @[unsafe]
    pub fun from![N: usize](items: [N]T) -> Self {
        const all = core.Items![T].over(items.& as RawPtr, N);
        forget(move items);
        return BinaryHeap![T].from_items(move all);
    }

    fun from_items(items: core.Items![T]) -> Self {
        var out = BinaryHeap![T](cap: items.left);
        for item <- move items {
            out.push(move item);
        }
        return out;
    }

    pub fun len(self: *Self) -> usize {
        return self.data.len();
    }

    pub fun is_empty(self: *Self) -> bool {
        return self.len() == 0;
    }

    pub fun push(self: *mut Self, val: T) {
        self.data.push(move val);
        var idx = self.data.len() - 1;
        for idx > 0 {
            const parent = (idx - 1) / 2;
            if self.data.get_unchecked(idx).* <= self.data.get_unchecked(parent).* {
                break;
            }
            self.data.swap(idx, parent);
            idx = parent;
        }
    }

    pub fun peek(self: *Self) -> Option![*T] {
        return self.data.get(0);
    }

    pub fun pop(self: *mut Self) -> Option![T] {
        const n = self.data.len();
        if n == 0 {
            return Option![T].None;
        }
        self.data.swap(0, n - 1);
        const top = self.data.pop();
        const m = n - 1;
        var idx: usize = 0;
        for {
            var best = idx * 2 + 1;
            if best >= m {
                break;
            }
            const right = best + 1;
            if right < m and self.data.get_unchecked(right).* > self.data.get_unchecked(best).* {
                best = right;
            }
            if self.data.get_unchecked(idx).* >= self.data.get_unchecked(best).* {
                break;
            }
            self.data.swap(idx, best);
            idx = best;
        }
        return top;
    }

    @[unsafe]
    pub fun repr(self: *Self, buf: *mut FmtBuf) {
        buf.write_str(f"{type_name![BinaryHeap![T]]()}(cap: {self.data.cap()})" as str);
    }
}

fits core.Dup for Vec![T: core.Dup] {
    @[unsafe]
    pub fun dup(self: *Self) -> Self {
        self.arena.check();
        var out = Vec![T](cap: self.length);
        for var i: usize = 0; i < self.length; i += 1 {
            out.push((self.slot(i) as *T).dup());
        }
        return out;
    }
}

fits core.Dup for ByteBuf {
    @[unsafe]
    pub fun dup(self: *Self) -> Self {
        var out = ByteBuf(cap: self.length);
        if self.length > 0 {
            slang_rt_mem_copy(out.data, self.data, self.length as i64);
            out.length = self.length;
        }
        return out;
    }
}

fits core.Dup for Deque![T: core.Dup] {
    @[unsafe]
    pub fun dup(self: *Self) -> Self {
        self.arena.check();
        var out = Deque![T](cap: self.length);
        for var i: usize = 0; i < self.length; i += 1 {
            out.push_back((self.slot(i) as *T).dup());
        }
        return out;
    }
}
