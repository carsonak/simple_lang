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

extern "C" fun slang_rt_utf8_valid(ptr: *u8, len: i64) -> i32;
extern "C" fun slang_rt_panic(code: *u8, message: *u8);
extern "C" fun slang_rt_mem_alloc(size: i64) -> *mut u8;
extern "C" fun slang_rt_mem_realloc(ptr: *mut u8, new_size: i64) -> *mut u8;
extern "C" fun slang_rt_mem_free(ptr: *mut u8);
extern "C" fun slang_rt_mem_copy(dst: *mut u8, src: *u8, n: i64);
extern "C" fun slang_rt_mem_set(dst: *mut u8, val: i32, n: i64);
extern "C" fun slang_rt_fmt_str(buf: *mut FmtBuf, ptr: *u8, len: i64, spec: *u8);

pub struct Vec![T] {
    data: *mut u8;
    length: usize;
    capacity: usize;
    arena: core.Arena;

    @[unsafe]
    pub fun new(cap: usize = 0) -> Self {
        const arena = core.Arena.current@(region: active_region())();
        return Vec![T].{
            data: if cap == 0 { yield 0 as *mut u8; } else { yield arena.alloc(cap * size_of![T]()); },
            length: 0,
            capacity: cap,
            arena: arena,
        };
    }

    /// Moves what lives in the region `from`, which is about to end, into `to`.
    @[unsafe]
    pub fun relocate(self: *mut Self, from: *mut u8, to: *mut u8) {
        if self.arena.reg == from {
            const dest = core.Arena.of(to);
            if self.capacity > 0 {
                self.data = dest.copy_in(self.data, self.capacity * size_of![T]());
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
        return self.capacity;
    }

    pub fun is_empty(self: *Self) -> bool {
        return self.length == 0;
    }

    @[unsafe]
    pub fun reserve(self: *mut Self, min_cap: usize) {
        if min_cap <= self.capacity {
            return;
        }
        var new_cap: usize = if self.capacity == 0 { yield 8; } else { yield self.capacity * 2; };
        for new_cap < min_cap {
            new_cap = new_cap * 2;
        }
        const fresh = self.arena.alloc(new_cap * size_of![T]());
        if self.length > 0 {
            slang_rt_mem_copy(fresh, self.data, (self.length * size_of![T]()) as i64);
        }
        self.arena.free(self.data, self.capacity * size_of![T]());
        self.data = fresh;
        self.capacity = new_cap;
    }

    @[unsafe]
    fun slot(self: *Self, idx: usize) -> *mut u8 {
        return ptr_offset(self.data, idx * size_of![T]());
    }

    @[unsafe]
    pub fun push(self: *mut Self, val: T) {
        self.arena.check();
        if self.length >= self.capacity {
            self.reserve(self.length + 1);
        }
        ptr_write![T](self.slot(self.length), move val);
        self.length += 1;
    }

    @[unsafe]
    pub fun pop(self: *mut Self) -> core.Option![T] {
        self.arena.check();
        if self.length == 0 {
            return core.Option![T].None;
        }
        self.length -= 1;
        return core.Option![T].Some(ptr_read![T](self.slot(self.length)));
    }

    @[unsafe]
    pub fun get(self: *Self, idx: usize) -> core.Option![*T] {
        self.arena.check();
        if idx >= self.length {
            return core.Option![*T].None;
        }
        return core.Option![*T].Some(self.slot(idx) as *T);
    }

    @[unsafe]
    pub fun get_mut(self: *mut Self, idx: usize) -> core.Option![*mut T] {
        self.arena.check();
        if idx >= self.length {
            return core.Option![*mut T].None;
        }
        return core.Option![*mut T].Some(self.slot(idx) as *mut T);
    }

    /// Like `get`, but the caller guarantees `idx < len()`.
    @[unsafe]
    pub fun get_unchecked(self: *Self, idx: usize) -> *T {
        return self.slot(idx) as *T;
    }

    /// Replaces element `idx`; does nothing when it is out of range.
    @[unsafe]
    pub fun set(self: *mut Self, idx: usize, val: T) {
        self.arena.check();
        if idx >= self.length {
            return;
        }
        drop_in_place![T](self.slot(idx));
        ptr_write![T](self.slot(idx), move val);
    }

    @[unsafe]
    pub fun swap(self: *mut Self, i: usize, j: usize) {
        self.arena.check();
        if i == j or i >= self.length or j >= self.length {
            return;
        }
        const a = ptr_read![T](self.slot(i));
        ptr_write![T](self.slot(i), ptr_read![T](self.slot(j)));
        ptr_write![T](self.slot(j), move a);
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
        return slice_from_raw![T](self.data as *T, self.length);
    }

    @[unsafe]
    pub fun as_mut_slice(self: *mut Self) -> []mut T {
        self.arena.check();
        return slice_from_raw![T](self.data as *mut T, self.length);
    }

    /// Sorts in ascending order of `cmp`, keeping equal elements in place.
    @[unsafe]
    pub fun sort_by(self: *mut Self, cmp: fun(*T, *T) -> core.Ordering) {
        self.arena.check();
        const elem_sz = size_of![T]() as i64;
        for var i: usize = 1; i < self.length; i += 1 {
            const key = ptr_read![T](self.slot(i));
            var j = i;
            for j > 0 {
                const in_order = match cmp(self.get_unchecked(j - 1), key.&) {
                    core.Ordering.Greater => false,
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
        const s = f"Vec({self.capacity})";
        slang_rt_fmt_str(buf, str_ptr(s), s.len() as i64, 0 as *u8);
    }

    @[unsafe]
    pub fun drop(self: *mut Self) {
        // Elements of a region that is gone are gone as well.
        if self.arena.is_live() {
            self.clear();
            self.arena.free(self.data, self.capacity * size_of![T]());
        }
        self.data = 0 as *mut u8;
        self.length = 0;
        self.capacity = 0;
    }
}

/// Sorts `v` with the built-in comparison operators.
pub fun sort![T: Ord](v: *mut Vec![T]) {
    v.sort_by(core.compare![T]);
}

pub struct ByteBuf {
    data: *mut u8;
    length: usize;
    capacity: usize;

    @[unsafe]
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

    @[unsafe]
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

    @[unsafe]
    pub fun push_byte(self: *mut Self, b: u8) {
        self.reserve(1);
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
        return slice_from_raw![u8](self.data as *u8, self.length);
    }

    /// The bytes as text. Stops the program when they are not UTF-8.
    @[unsafe]
    pub fun as_str(self: *Self) -> str {
        if slang_rt_utf8_valid(self.data as *u8, self.length as i64) == 0 {
            slang_rt_panic(str_ptr("RT0012"), str_ptr("the bytes are not valid UTF-8"));
        }
        return str_from_raw(self.data as *u8, self.length);
    }

    pub fun clear(self: *mut Self) {
        self.length = 0;
    }

    @[unsafe]
    pub fun repr(self: *Self, buf: *mut FmtBuf) {
        const s = f"ByteBuf({self.capacity})";
        slang_rt_fmt_str(buf, str_ptr(s), s.len() as i64, 0 as *u8);
    }

    @[unsafe]
    pub fun drop(self: *mut Self) {
        if (self.data as usize) != 0 {
            slang_rt_mem_free(self.data);
            self.data = 0 as *mut u8;
        }
        self.length = 0;
        self.capacity = 0;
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
        return match self.items.get(idx) {
            core.Option.Some(item) => core.Option![Any].Some(item.*),
            core.Option.None => core.Option![Any].None,
        };
    }

    pub fun clear(self: *mut Self) {
        self.items.clear();
    }

    @[unsafe]
    pub fun repr(self: *Self, buf: *mut FmtBuf) {
        const s = f"List({self.items.cap()})";
        slang_rt_fmt_str(buf, str_ptr(s), s.len() as i64, 0 as *u8);
    }
}

pub struct Deque![T] {
    data: *mut u8;
    head: usize;
    length: usize;
    capacity: usize;
    arena: core.Arena;

    @[unsafe]
    pub fun new(cap: usize = 8) -> Self {
        const arena = core.Arena.current@(region: active_region())();
        return Deque![T].{
            data: if cap == 0 { yield 0 as *mut u8; } else { yield arena.alloc(cap * size_of![T]()); },
            head: 0,
            length: 0,
            capacity: cap,
            arena: arena,
        };
    }

    /// Moves what lives in the region `from`, which is about to end, into `to`.
    @[unsafe]
    pub fun relocate(self: *mut Self, from: *mut u8, to: *mut u8) {
        if self.arena.reg == from {
            const dest = core.Arena.of(to);
            if self.capacity > 0 {
                self.data = dest.copy_in(self.data, self.capacity * size_of![T]());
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

    @[unsafe]
    fun slot(self: *Self, pos: usize) -> *mut u8 {
        const idx = (self.head + pos) % self.capacity;
        return ptr_offset(self.data, idx * size_of![T]());
    }

    @[unsafe]
    fun grow(self: *mut Self) {
        const new_cap: usize = if self.capacity == 0 { yield 8; } else { yield self.capacity * 2; };
        const elem_sz = size_of![T]();
        const fresh = self.arena.alloc(new_cap * elem_sz);
        for var i: usize = 0; i < self.length; i += 1 {
            slang_rt_mem_copy(ptr_offset(fresh, i * elem_sz), self.slot(i), elem_sz as i64);
        }
        self.arena.free(self.data, self.capacity * elem_sz);
        self.data = fresh;
        self.head = 0;
        self.capacity = new_cap;
    }

    @[unsafe]
    pub fun push_back(self: *mut Self, val: T) {
        self.arena.check();
        if self.length >= self.capacity {
            self.grow();
        }
        ptr_write![T](self.slot(self.length), move val);
        self.length += 1;
    }

    @[unsafe]
    pub fun push_front(self: *mut Self, val: T) {
        self.arena.check();
        if self.length >= self.capacity {
            self.grow();
        }
        self.head = if self.head == 0 { yield self.capacity - 1; } else { yield self.head - 1; };
        ptr_write![T](self.slot(0), move val);
        self.length += 1;
    }

    @[unsafe]
    pub fun pop_front(self: *mut Self) -> core.Option![T] {
        self.arena.check();
        if self.length == 0 {
            return core.Option![T].None;
        }
        const v = ptr_read![T](self.slot(0));
        self.head = (self.head + 1) % self.capacity;
        self.length -= 1;
        return core.Option![T].Some(v);
    }

    @[unsafe]
    pub fun pop_back(self: *mut Self) -> core.Option![T] {
        self.arena.check();
        if self.length == 0 {
            return core.Option![T].None;
        }
        self.length -= 1;
        return core.Option![T].Some(ptr_read![T](self.slot(self.length)));
    }

    /// Lends the element at distance `idx` from the front.
    @[unsafe]
    pub fun get(self: *Self, idx: usize) -> core.Option![*T] {
        self.arena.check();
        if idx >= self.length {
            return core.Option![*T].None;
        }
        return core.Option![*T].Some(self.slot(idx) as *T);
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
        const s = f"Deque({self.capacity})";
        slang_rt_fmt_str(buf, str_ptr(s), s.len() as i64, 0 as *u8);
    }

    @[unsafe]
    pub fun drop(self: *mut Self) {
        if self.arena.is_live() {
            self.clear();
            self.arena.free(self.data, self.capacity * size_of![T]());
        }
        self.data = 0 as *mut u8;
        self.length = 0;
        self.capacity = 0;
    }
}

pub struct BinaryHeap![T: Ord] {
    data: Vec![T];

    pub fun new(cap: usize = 0) -> Self {
        return BinaryHeap![T].{ data: Vec![T](cap) };
    }

    pub fun len(self: *Self) -> usize {
        return self.data.len();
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

    pub fun peek(self: *Self) -> core.Option![*T] {
        return self.data.get(0);
    }

    pub fun pop(self: *mut Self) -> core.Option![T] {
        const n = self.data.len();
        if n == 0 {
            return core.Option![T].None;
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
        const s = f"BinaryHeap({self.data.cap()})";
        slang_rt_fmt_str(buf, str_ptr(s), s.len() as i64, 0 as *u8);
    }
}

/// Keys are `str`, `bool`, or fixed-width integers. The iteration order is unspecified.
pub struct HashMap![K: Eq + Hash, V] {
    states: *mut u8;
    keys: *mut u8;
    vals: *mut u8;
    length: usize;
    tombstones: usize;
    capacity: usize;
    arena: core.Arena;

    @[unsafe]
    pub fun new(cap: usize = 16) -> Self {
        const init_cap: usize = if cap < 8 { yield 8; } else { yield cap; };
        const arena = core.Arena.current@(region: active_region())();
        const states = arena.alloc(init_cap);
        slang_rt_mem_set(states, 0, init_cap as i64);
        return HashMap![K, V].{
            states: states,
            keys: arena.alloc(init_cap * size_of![K]()),
            vals: arena.alloc(init_cap * size_of![V]()),
            length: 0,
            tombstones: 0,
            capacity: init_cap,
            arena: arena,
        };
    }

    /// Moves what lives in the region `from`, which is about to end, into `to`.
    @[unsafe]
    pub fun relocate(self: *mut Self, from: *mut u8, to: *mut u8) {
        if self.arena.reg == from {
            const dest = core.Arena.of(to);
            self.states = dest.copy_in(self.states, self.capacity);
            self.keys = dest.copy_in(self.keys, self.capacity * size_of![K]());
            self.vals = dest.copy_in(self.vals, self.capacity * size_of![V]());
            self.arena = dest;
        }
        for var i: usize = 0; i < self.capacity; i += 1 {
            if self.state(i) == 1 {
                relocate_in_place![K](ptr_offset(self.keys, i * size_of![K]()), from, to);
                relocate_in_place![V](ptr_offset(self.vals, i * size_of![V]()), from, to);
            }
        }
    }

    pub fun len(self: *Self) -> usize {
        return self.length;
    }

    @[unsafe]
    fun state(self: *Self, idx: usize) -> u8 {
        return ptr_read![u8](ptr_offset(self.states, idx));
    }

    @[unsafe]
    fun key_slot(self: *Self, idx: usize) -> *mut u8 {
        return ptr_offset(self.keys, idx * size_of![K]());
    }

    @[unsafe]
    fun val_slot(self: *Self, idx: usize) -> *mut u8 {
        return ptr_offset(self.vals, idx * size_of![V]());
    }

    /// Returns the slot holding `key`, or `capacity` when it is absent.
    @[unsafe]
    fun find(self: *Self, key: *K) -> usize {
        self.arena.check();
        var idx = (hash_value(key.*) as usize) % self.capacity;
        for var step: usize = 0; step < self.capacity; step += 1 {
            const st = self.state(idx);
            if st == 0 {
                break;
            }
            if st == 1 and (self.key_slot(idx) as *K).* == key.* {
                return idx;
            }
            idx = (idx + 1) % self.capacity;
        }
        return self.capacity;
    }

    @[unsafe]
    fun rehash(self: *mut Self, new_cap: usize) {
        const ksz = size_of![K]();
        const vsz = size_of![V]();
        const old_states = self.states;
        const old_keys = self.keys;
        const old_vals = self.vals;
        const old_cap = self.capacity;

        self.states = self.arena.alloc(new_cap);
        slang_rt_mem_set(self.states, 0, new_cap as i64);
        self.keys = self.arena.alloc(new_cap * ksz);
        self.vals = self.arena.alloc(new_cap * vsz);
        self.capacity = new_cap;
        self.length = 0;
        self.tombstones = 0;

        for var i: usize = 0; i < old_cap; i += 1 {
            if ptr_read![u8](ptr_offset(old_states, i)) == 1 {
                self.insert(ptr_read![K](ptr_offset(old_keys, i * ksz)), ptr_read![V](ptr_offset(old_vals, i * vsz)));
            }
        }
        self.arena.free(old_states, old_cap);
        self.arena.free(old_keys, old_cap * ksz);
        self.arena.free(old_vals, old_cap * vsz);
    }

    /// Adds or replaces the value of `key` and returns the replaced value.
    @[unsafe]
    pub fun insert(self: *mut Self, key: K, val: V) -> core.Option![V] {
        const found = self.find(key.&);
        if found < self.capacity {
            const old = ptr_read![V](self.val_slot(found));
            ptr_write![V](self.val_slot(found), move val);
            return core.Option![V].Some(old);
        }
        // Tombstones count too: lookups only stop at a never-used slot.
        if (self.length + self.tombstones + 1) * 10 >= self.capacity * 7 {
            self.rehash(if self.length * 2 >= self.capacity { yield self.capacity * 2; } else { yield self.capacity; });
        }
        var idx = (hash_value(key) as usize) % self.capacity;
        for self.state(idx) == 1 {
            idx = (idx + 1) % self.capacity;
        }
        if self.state(idx) == 2 {
            self.tombstones -= 1;
        }
        ptr_write![u8](ptr_offset(self.states, idx), 1);
        ptr_write![K](self.key_slot(idx), move key);
        ptr_write![V](self.val_slot(idx), move val);
        self.length += 1;
        return core.Option![V].None;
    }

    @[unsafe]
    pub fun get(self: *Self, key: K) -> core.Option![*V] {
        const idx = self.find(key.&);
        if idx == self.capacity {
            return core.Option![*V].None;
        }
        return core.Option![*V].Some(self.val_slot(idx) as *V);
    }

    @[unsafe]
    pub fun get_mut(self: *mut Self, key: K) -> core.Option![*mut V] {
        const idx = self.find(key.&);
        if idx == self.capacity {
            return core.Option![*mut V].None;
        }
        return core.Option![*mut V].Some(self.val_slot(idx) as *mut V);
    }

    pub fun contains(self: *Self, key: K) -> bool {
        return self.find(key.&) < self.capacity;
    }

    /// Removes `key` and returns its value.
    @[unsafe]
    pub fun remove(self: *mut Self, key: K) -> core.Option![V] {
        const idx = self.find(key.&);
        if idx == self.capacity {
            return core.Option![V].None;
        }
        ptr_write![u8](ptr_offset(self.states, idx), 2);
        self.length -= 1;
        self.tombstones += 1;
        drop_in_place![K](self.key_slot(idx));
        return core.Option![V].Some(ptr_read![V](self.val_slot(idx)));
    }

    /// Returns the first occupied slot at or after `from`, or `capacity` when
    /// there is none. Walks the map together with `key_at` and `val_at`:
    /// `for var i = m.next_slot(0); i < m.capacity; i = m.next_slot(i + 1) { .. }`
    pub fun next_slot(self: *Self, from: usize) -> usize {
        self.arena.check();
        var i = from;
        for i < self.capacity and self.state(i) != 1 {
            i += 1;
        }
        return if i < self.capacity { yield i; } else { yield self.capacity; };
    }

    @[unsafe]
    pub fun key_at(self: *Self, slot: usize) -> *K {
        return self.key_slot(slot) as *K;
    }

    @[unsafe]
    pub fun val_at(self: *Self, slot: usize) -> *V {
        return self.val_slot(slot) as *V;
    }

    @[unsafe]
    pub fun clear(self: *mut Self) {
        self.arena.check();
        for var i: usize = 0; i < self.capacity; i += 1 {
            if self.state(i) == 1 {
                drop_in_place![K](self.key_slot(i));
                drop_in_place![V](self.val_slot(i));
            }
        }
        slang_rt_mem_set(self.states, 0, self.capacity as i64);
        self.length = 0;
        self.tombstones = 0;
    }

    @[unsafe]
    pub fun repr(self: *Self, buf: *mut FmtBuf) {
        const s = f"HashMap({self.capacity})";
        slang_rt_fmt_str(buf, str_ptr(s), s.len() as i64, 0 as *u8);
    }

    pub fun drop(self: *mut Self) {
        if self.capacity != 0 and self.arena.is_live() {
            self.clear();
            self.arena.free(self.states, self.capacity);
            self.arena.free(self.keys, self.capacity * size_of![K]());
            self.arena.free(self.vals, self.capacity * size_of![V]());
        }
        self.length = 0;
        self.capacity = 0;
    }
}

pub struct HashSet![T: Eq + Hash] {
    inner: HashMap![T, u8];

    pub fun new(cap: usize = 16) -> Self {
        return HashSet![T].{ inner: HashMap![T, u8](cap) };
    }

    pub fun len(self: *Self) -> usize {
        return self.inner.len();
    }

    pub fun insert(self: *mut Self, val: T) -> bool {
        return match self.inner.insert(move val, 1) {
            core.Option.Some(_) => false,
            core.Option.None => true,
        };
    }

    pub fun contains(self: *Self, val: T) -> bool {
        return self.inner.contains(move val);
    }

    pub fun remove(self: *mut Self, val: T) -> bool {
        return match self.inner.remove(move val) {
            core.Option.Some(_) => true,
            core.Option.None => false,
        };
    }

    @[unsafe]
    pub fun repr(self: *Self, buf: *mut FmtBuf) {
        const s = "HashSet()";
        slang_rt_fmt_str(buf, str_ptr(s), s.len() as i64, 0 as *u8);
    }
}
