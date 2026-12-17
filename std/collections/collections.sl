/// @file std/collections/collections.sl
/// @brief Pure-simple_lang collections: Vec, List, Deque, BinaryHeap, HashMap, HashSet, ByteBuf.
///
/// Containers own their elements. Adding takes ownership, `pop`/`remove` hand it
/// back, `get`/`peek` lend a pointer that is valid until the container changes,
/// and whatever is left is destroyed with the container.
///
/// Vec, Deque, and HashMap (and the types built on them) allocate from the region
/// that is active where they are created. Such a container must not outlive the
/// region; using it afterwards traps. ByteBuf uses the heap.

import std.core;

extern "C" fun slang_rt_utf8_valid(ptr: RawPtr, len: i64) -> i32;
extern "C" fun slang_rt_panic(code: RawPtr, message: RawPtr);
extern "C" fun slang_rt_mem_alloc(size: i64) -> RawPtr;
extern "C" fun slang_rt_mem_realloc(ptr: RawPtr, new_size: i64) -> RawPtr;
extern "C" fun slang_rt_mem_free(ptr: RawPtr);
extern "C" fun slang_rt_mem_copy(dst: RawPtr, src: RawPtr, n: i64);
extern "C" fun slang_rt_mem_set(dst: RawPtr, val: i32, n: i64);
extern "C" fun slang_rt_hash_seed() -> u64;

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

    /// Takes more memory, and moves the first `used` elements there.
    @[unsafe]
    fun grow(self: *mut Self, used: usize, min_cap: usize) {
        const new_cap = core.grown(self.cap, if min_cap < 8 { yield 8; } else { yield min_cap; });
        const fresh = self.arena.alloc(core.bytes_of![T](new_cap));
        if used > 0 {
            slang_rt_mem_copy(fresh, self.data, (used * size_of![T]()) as i64);
        }
        self.arena.free(self.data, self.cap * size_of![T]());
        self.data = fresh;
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

    @[unsafe]
    pub fun as_slice(self: *Self) -> []T {
        self.arena.check();
        return slice_from_raw![T](self.data, self.length);
    }

    @[unsafe]
    pub fun as_slice_mut(self: *mut Self) -> []mut T {
        self.arena.check();
        return slice_from_raw![T](self.data, self.length);
    }

    op borrow(self: *Self) -> []T {
        return self.as_slice();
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
        return self.as_slice()[from..to];
    }

    op [..]mut(self: *mut Self, from: usize, to: usize) -> []mut T {
        return self.as_slice_mut()[from..to];
    }

    /// Sorts in ascending order of `cmp`, keeping equal elements in place.
    @[unsafe]
    pub fun sort_by(self: *mut Self, cmp: fun(*T, *T) -> Ordering) {
        self.arena.check();
        const elem_sz = size_of![T]() as i64;
        for var i: usize = 1; i < self.length; i += 1 {
            const key = ptr_read![T](self.slot(i));
            var j = i;
            for j > 0 {
                const in_order = match cmp(self.get_unchecked(j - 1), key.&) {
                    Ordering.Greater => false,
                    _ => true,
                };
                if in_order {
                    break;
                }
                slang_rt_mem_copy(self.slot(j), self.slot(j - 1), elem_sz);
                j -= 1;
            }
            ptr_write![T](self.slot(j), move key);
        }
    }

    @[unsafe]
    pub fun repr(self: *Self, buf: *mut FmtBuf) {
        buf.write_str(f"{type_name![Vec![T]]()}(cap: {self.cap})");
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

/// Sorts `v` with the built-in comparison operators.
pub fun sort![T: Ord](v: *mut Vec![T]) {
    v.sort_by(core.compare![T]);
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
        self.push_bytes(s.as_bytes());
    }

    @[unsafe]
    pub fun as_bytes(self: *Self) -> []u8 {
        return slice_from_raw![u8](self.data, self.length);
    }

    op borrow(self: *Self) -> []u8 {
        return self.as_bytes();
    }

    /// The bytes as text. Stops the program when they are not UTF-8.
    @[unsafe]
    pub fun as_str(self: *Self) -> str {
        if slang_rt_utf8_valid(self.data, self.length as i64) == 0 {
            slang_rt_panic(str_ptr("RT0012"), str_ptr("the bytes are not valid UTF-8"));
        }
        return str_from_raw(self.data, self.length);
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
        buf.write_str(f"{type_name![ByteBuf]()}(cap: {self.cap})");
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

    pub fun clear(self: *mut Self) {
        self.items.clear();
    }

    @[unsafe]
    pub fun repr(self: *Self, buf: *mut FmtBuf) {
        buf.write_str(f"{type_name![List]()}(cap: {self.items.cap()})");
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
    pub fun new(cap: usize = 8) -> Self {
        const arena = core.Arena.current@(region: active_region())();
        return Deque![T].{
            data: if cap == 0 { yield 0 as RawPtr; } else { yield arena.alloc(core.bytes_of![T](cap)); },
            head: 0,
            length: 0,
            cap: cap,
            arena: arena,
        };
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
        buf.write_str(f"{type_name![Deque![T]]()}(cap: {self.cap})");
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
        buf.write_str(f"{type_name![BinaryHeap![T]]()}(cap: {self.data.cap()})");
    }
}

/// A lookup only looks at its key, so `map.get("a")` works with `String` keys too; see
/// `core.Lent`. The iteration order is unspecified, and differs between runs.
@[coroutines(any)]
pub struct HashMap![K: Eq + Hash, V] {
    states: RawPtr;
    keys: RawPtr;
    vals: RawPtr;
    length: usize;
    tombstones: usize;
    cap: usize;
    seed: u64;
    arena: core.Arena;

    @[unsafe]
    pub fun new(cap: usize = 16) -> Self {
        const init_cap: usize = if cap < 8 { yield 8; } else { yield cap; };
        const arena = core.Arena.current@(region: active_region())();
        const states = arena.alloc(init_cap);
        slang_rt_mem_set(states, 0, init_cap as i64);
        return HashMap![K, V].{
            states: states,
            keys: arena.alloc(core.bytes_of![K](init_cap)),
            vals: arena.alloc(core.bytes_of![V](init_cap)),
            length: 0,
            tombstones: 0,
            cap: init_cap,
            seed: slang_rt_hash_seed(),
            arena: arena,
        };
    }

    /// Moves what lives in the region `from`, which is about to end, into `to`.
    @[unsafe]
    fun relocate(self: *mut Self, from: RawPtr, to: RawPtr) {
        if self.arena.uses(from) {
            const dest = core.Arena.of(to);
            self.states = dest.copy_in(self.states, self.cap);
            self.keys = dest.copy_in(self.keys, self.cap * size_of![K]());
            self.vals = dest.copy_in(self.vals, self.cap * size_of![V]());
            self.arena = dest;
        }
        for var i: usize = 0; i < self.cap; i += 1 {
            if self.state(i) == 1 {
                relocate_in_place![K](ptr_offset(self.keys, i * size_of![K]()), from, to);
                relocate_in_place![V](ptr_offset(self.vals, i * size_of![V]()), from, to);
            }
        }
    }

    pub fun len(self: *Self) -> usize {
        return self.length;
    }

    /// Number of slots.
    pub fun cap(self: *Self) -> usize {
        return self.cap;
    }

    pub fun is_empty(self: *Self) -> bool {
        return self.len() == 0;
    }

    @[unsafe]
    fun state(self: *Self, idx: usize) -> u8 {
        return ptr_read![u8](ptr_offset(self.states, idx));
    }

    @[unsafe]
    fun key_slot(self: *Self, idx: usize) -> RawPtr {
        return ptr_offset(self.keys, idx * size_of![K]());
    }

    @[unsafe]
    fun val_slot(self: *Self, idx: usize) -> RawPtr {
        return ptr_offset(self.vals, idx * size_of![V]());
    }

    /// Returns the slot holding `key`, or `cap` when it is absent.
    @[unsafe]
    fun find![Q](self: *Self, key: *Q) -> usize {
        self.arena.check();
        var idx = (core.hash_of_key(key, self.seed) as usize) % self.cap;
        for var step: usize = 0; step < self.cap; step += 1 {
            const st = self.state(idx);
            if st == 0 {
                break;
            }
            if st == 1 and core.is_same_key(self.key_slot(idx) as *K, key) {
                return idx;
            }
            idx = (idx + 1) % self.cap;
        }
        return self.cap;
    }

    @[unsafe]
    fun rehash(self: *mut Self, new_cap: usize) {
        const ksz = size_of![K]();
        const vsz = size_of![V]();
        const old_states = self.states;
        const old_keys = self.keys;
        const old_vals = self.vals;
        const old_cap = self.cap;

        self.states = self.arena.alloc(new_cap);
        slang_rt_mem_set(self.states, 0, new_cap as i64);
        self.keys = self.arena.alloc(core.bytes_of![K](new_cap));
        self.vals = self.arena.alloc(core.bytes_of![V](new_cap));
        self.cap = new_cap;
        self.length = 0;
        self.tombstones = 0;

        for var i: usize = 0; i < old_cap; i += 1 {
            if ptr_read![u8](ptr_offset(old_states, i)) == 1 {
                _ = self.insert(ptr_read![K](ptr_offset(old_keys, i * ksz)), ptr_read![V](ptr_offset(old_vals, i * vsz)));
            }
        }
        self.arena.free(old_states, old_cap);
        self.arena.free(old_keys, old_cap * ksz);
        self.arena.free(old_vals, old_cap * vsz);
    }

    /// Adds or replaces the value of `key` and returns the replaced value.
    @[unsafe]
    pub fun insert(self: *mut Self, key: K, val: V) -> Option![V] {
        const found = self.find(key.&);
        if found < self.cap {
            const old = ptr_read![V](self.val_slot(found));
            ptr_write![V](self.val_slot(found), move val);
            return Option![V].Some(old);
        }
        // Tombstones count too: lookups only stop at a never-used slot.
        if (self.length + self.tombstones + 1) * 10 >= self.cap * 7 {
            self.rehash(if self.length * 2 >= self.cap { yield self.cap * 2; } else { yield self.cap; });
        }
        var idx = (core.hash_of_key(key.&, self.seed) as usize) % self.cap;
        for self.state(idx) == 1 {
            idx = (idx + 1) % self.cap;
        }
        if self.state(idx) == 2 {
            self.tombstones -= 1;
        }
        ptr_write![u8](ptr_offset(self.states, idx), 1);
        ptr_write![K](self.key_slot(idx), move key);
        ptr_write![V](self.val_slot(idx), move val);
        self.length += 1;
        return Option![V].None;
    }

    @[unsafe]
    pub fun get(self: *Self, key: core.Lent![K]) -> Option![*V] {
        const idx = self.find(key.&);
        if idx == self.cap {
            return Option![*V].None;
        }
        return Option![*V].Some(self.val_slot(idx) as *V);
    }

    @[unsafe]
    pub fun get_mut(self: *mut Self, key: core.Lent![K]) -> Option![*mut V] {
        const idx = self.find(key.&);
        if idx == self.cap {
            return Option![*mut V].None;
        }
        return Option![*mut V].Some(self.val_slot(idx) as *mut V);
    }

    /// The address of the value of `key`; the program stops when there is none.
    @[unsafe]
    fun checked_slot(self: *Self, key: core.Lent![K]) -> RawPtr {
        const idx = self.find(key.&);
        if idx == self.cap {
            slang_rt_panic(str_ptr("RT0019"), str_ptr("the HashMap has no such key"));
        }
        return self.val_slot(idx);
    }

    @[unsafe]
    op [](self: *Self, key: core.Lent![K]) -> *V {
        return self.checked_slot(key) as *V;
    }

    /// Only replaces a value that is there; `insert` adds one.
    @[unsafe]
    op []mut(self: *mut Self, key: core.Lent![K]) -> *mut V {
        return self.checked_slot(key) as *mut V;
    }

    pub fun contains(self: *Self, key: core.Lent![K]) -> bool {
        return self.find(key.&) < self.cap;
    }

    /// Removes `key` and returns its value.
    @[unsafe]
    pub fun remove(self: *mut Self, key: core.Lent![K]) -> Option![V] {
        const idx = self.find(key.&);
        if idx == self.cap {
            return Option![V].None;
        }
        ptr_write![u8](ptr_offset(self.states, idx), 2);
        self.length -= 1;
        self.tombstones += 1;
        drop_in_place![K](self.key_slot(idx));
        return Option![V].Some(ptr_read![V](self.val_slot(idx)));
    }

    /// The first entry at slot `from` or after it, as `(slot, key, value)`;
    /// `None` when there is none left. Start at 0, then go on from `slot + 1`.
    @[unsafe]
    pub fun entry_from(self: *Self, from: usize) -> Option![(usize, *K, *V)] {
        self.arena.check();
        for var i = from; i < self.cap; i += 1 {
            if self.state(i) == 1 {
                return Option![(usize, *K, *V)].Some((i, self.key_slot(i) as *K, self.val_slot(i) as *V));
            }
        }
        return Option![(usize, *K, *V)].None;
    }

    @[unsafe]
    pub fun clear(self: *mut Self) {
        self.arena.check();
        for var i: usize = 0; i < self.cap; i += 1 {
            if self.state(i) == 1 {
                drop_in_place![K](self.key_slot(i));
                drop_in_place![V](self.val_slot(i));
            }
        }
        slang_rt_mem_set(self.states, 0, self.cap as i64);
        self.length = 0;
        self.tombstones = 0;
    }

    @[unsafe]
    pub fun repr(self: *Self, buf: *mut FmtBuf) {
        buf.write_str(f"{type_name![HashMap![K, V]]()}(cap: {self.cap})");
    }

    @[unsafe]
    pub fun drop(self: *mut Self) {
        if self.cap != 0 and self.arena.is_live() {
            self.clear();
            self.arena.free(self.states, self.cap);
            self.arena.free(self.keys, self.cap * size_of![K]());
            self.arena.free(self.vals, self.cap * size_of![V]());
        }
        self.length = 0;
        self.cap = 0;
    }
}

/// A copy of the value of `key`, or `fallback` when there is none.
pub fun HashMap![K: Eq + Hash, V: Copy].get_or(self: *Self, key: core.Lent![K], fallback: V) -> V {
    return match self.get(key) {
        Some(value) => value.*,
        None => fallback,
    };
}

/// Whether both have the same keys with equal values.
@[unsafe]
op HashMap![K: Eq + Hash, V: Eq].==(self: *Self, other: *Self) -> bool {
    self.arena.check();
    if self.length != other.length {
        return false;
    }
    for var i: usize = 0; i < self.cap; i += 1 {
        if self.state(i) == 1 and not other.holds(self.key_slot(i) as *K, self.val_slot(i) as *V) {
            return false;
        }
    }
    return true;
}

@[unsafe]
fun HashMap![K: Eq + Hash, V: Eq].holds(self: *Self, key: *K, value: *V) -> bool {
    const idx = self.find(key);
    return idx < self.cap and (self.val_slot(idx) as *V).* == value.*;
}

pub struct HashSet![T: Eq + Hash] {
    inner: HashMap![T, u8];

    pub fun new(cap: usize = 16) -> Self {
        return HashSet![T].{ inner: HashMap![T, u8](cap: cap) };
    }

    pub fun len(self: *Self) -> usize {
        return self.inner.len();
    }

    pub fun is_empty(self: *Self) -> bool {
        return self.len() == 0;
    }

    pub fun insert(self: *mut Self, val: T) -> bool {
        return match self.inner.insert(move val, 1) {
            Option.Some(_) => false,
            Option.None => true,
        };
    }

    pub fun contains(self: *Self, val: core.Lent![T]) -> bool {
        return self.inner.contains(val);
    }

    pub fun remove(self: *mut Self, val: core.Lent![T]) -> bool {
        return match self.inner.remove(val) {
            Option.Some(_) => true,
            Option.None => false,
        };
    }

    @[unsafe]
    pub fun repr(self: *Self, buf: *mut FmtBuf) {
        buf.write_str(f"{type_name![HashSet![T]]()}(cap: {self.inner.cap})");
    }
}
