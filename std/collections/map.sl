/// HashMap and HashSet.

import std.core;

extern "C" fun slang_rt_panic(code: RawPtr, message: RawPtr);
extern "C" fun slang_rt_mem_copy(dst: RawPtr, src: RawPtr, n: i64);
extern "C" fun slang_rt_mem_set(dst: RawPtr, val: i32, n: i64);
extern "C" fun slang_rt_hash_seed() -> u64;

// A Swiss table: slots come in groups of 8, and each slot has a control byte, the 7
// high bits of its key's hash when it holds one. A lookup compares the 8 control
// bytes of a group at once, as one u64, and compares keys only where they match.

/// Slots of the smallest table; one group.
const LEAST_SLOTS: usize = 8;
/// Control byte of a slot that was never used; lookups stop at a group with one.
const EMPTY: u8 = 0x80;
/// Control byte of a slot whose entry was removed.
const DELETED: u8 = 0xFE;
/// The lowest bit of each byte of a group.
const LOW_BITS: u64 = 0x0101010101010101;
/// The highest bit of each byte of a group.
const HIGH_BITS: u64 = 0x8080808080808080;

/// The largest power of two. A table with so many slots does not fit in memory.
fun most_slots() -> usize {
    return (1 as usize) << (size_of![usize]() * 8 - 1);
}

/// Slots for `entries` entries, of which at most seven in eight are used: a power of
/// two, so that a group is found with a mask.
fun slots_for(entries: usize) -> usize {
    // No memory is found for that many, see `block_layout`.
    if entries > most_slots() / 2 {
        return most_slots();
    }
    var slots = LEAST_SLOTS;
    for slots - slots / 8 < entries {
        slots *= 2;
    }
    return slots;
}

/// `at` rounded up to a multiple of `align`, a power of two.
fun align_up(at: usize, align: usize) -> usize {
    return (at + align - 1) & ~(align - 1);
}

/// The bytes of `group` that equal `byte`, as their high bits. May also mark a byte
/// just above a match, which the caller checks like any other.
fun matching(group: u64, byte: u8) -> u64 {
    const x = group ^ LOW_BITS.wrapping_mul(byte as u64);
    return x.wrapping_sub(LOW_BITS) & ~x & HIGH_BITS;
}

/// The bytes of `group` that are EMPTY, as their high bits: the high bit set and the
/// second lowest clear, which tells EMPTY from DELETED.
fun empties(group: u64) -> u64 {
    return group & ~(group << 6) & HIGH_BITS;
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
    slots: usize;
    seed: u64;
    arena: core.Arena;

    /// Has room for `cap` entries before it takes more memory; none at first.
    @[unsafe]
    pub fun new(cap: usize = 0) -> Self {
        const arena = core.Arena.current@(region: active_region())();
        var out = HashMap![K, V].{
            states: 0 as RawPtr,
            keys: 0 as RawPtr,
            vals: 0 as RawPtr,
            length: 0,
            tombstones: 0,
            slots: 0,
            seed: slang_rt_hash_seed(),
            arena: arena,
        };
        if cap > 0 {
            out.take_slots(slots_for(cap));
        }
        return out;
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

    @[unsafe]
    pub fun drop(self: *mut Self) {
        if self.slots != 0 and self.arena.is_live() {
            self.clear();
            self.free_table(self.states, self.slots);
        }
        self.length = 0;
        self.slots = 0;
    }

    /// Moves what lives in the region `from`, which is about to end, into `to`.
    @[unsafe]
    fun relocate(self: *mut Self, from: RawPtr, to: RawPtr) {
        if self.slots == 0 {
            if self.arena.uses(from) {
                self.arena = core.Arena.of(to);
            }
            return;
        }
        if self.arena.uses(from) {
            const dest = core.Arena.of(to);
            const (keys_at, vals_at, total) = HashMap![K, V].block_layout(self.slots);
            self.states = dest.copy_in(self.states, total, HashMap![K, V].block_align());
            self.keys = ptr_offset(self.states, keys_at);
            self.vals = ptr_offset(self.states, vals_at);
            self.arena = dest;
        }
        for var i: usize = 0; i < self.slots; i += 1 {
            if self.state(i) == 1 {
                relocate_in_place![K](ptr_offset(self.keys, i * size_of![K]()), from, to);
                relocate_in_place![V](ptr_offset(self.vals, i * size_of![V]()), from, to);
            }
        }
    }
}

/// Takes over the entries of an array. Of two with the same key, the last one
/// stays.
@[unsafe]
pub fun HashMap![K, V].from![N: usize](items: [N](K, V)) -> Self {
    const all = core.Items![(K, V)].over(items.& as RawPtr, N);
    forget(move items);
    return HashMap![K, V].from_items(move all);
}

fun HashMap![K, V].from_items(entries: core.Items![(K, V)]) -> Self {
    var out = HashMap![K, V](cap: entries.left);
    for key, value <- move entries {
        _ = out.insert(move key, move value);
    }
    return out;
}

/// Where the keys and the values start in one block of `slots` slots, and the
/// size of the block: control bytes, then keys, then values. More than a `usize`
/// can say gives the largest number as the size, for which no memory is found
/// (RT0003) in any build.
fun HashMap![K, V].block_layout(slots: usize) -> (usize, usize, usize) {
    // The size of a slot and the gaps before the keys and the values.
    const most = (1 + size_of![K]() + size_of![V]()).checked_mul(slots).unwrap_or(-1 as usize);
    if most > most_slots() {
        return (0, 0, -1 as usize);
    }
    const keys_at = align_up(slots, align_of![K]());
    const vals_at = align_up(keys_at + slots * size_of![K](), align_of![V]());
    return (keys_at, vals_at, vals_at + slots * size_of![V]());
}

/// The alignment of that block. The control bytes are read as numbers, eight at
/// a time.
fun HashMap![K, V].block_align() -> usize {
    return core.larger(align_of![u64](), core.larger(align_of![K](), align_of![V]()));
}

/// Gives an empty map new memory, in one block.
@[unsafe]
fun HashMap![K, V].take_slots(self: *mut Self, slots: usize) {
    const (keys_at, vals_at, total) = HashMap![K, V].block_layout(slots);
    self.states = self.arena.alloc(total, HashMap![K, V].block_align());
    slang_rt_mem_set(self.states, EMPTY as i32, slots as i64);
    self.keys = ptr_offset(self.states, keys_at);
    self.vals = ptr_offset(self.states, vals_at);
    self.slots = slots;
    self.length = 0;
    self.tombstones = 0;
}

pub fun HashMap![K, V].len(self: *Self) -> usize {
    return self.length;
}

/// How many entries fit before it takes more memory.
pub fun HashMap![K, V].cap(self: *Self) -> usize {
    return self.slots - self.slots / 8;
}

pub fun HashMap![K, V].is_empty(self: *Self) -> bool {
    return self.len() == 0;
}

/// 1 when slot `idx` holds an entry, 0 when it was never used, 2 when its entry
/// was removed.
@[unsafe]
fun HashMap![K, V].state(self: *Self, idx: usize) -> u8 {
    const c = ptr_read![u8](ptr_offset(self.states, idx));
    return if c < EMPTY { yield 1; } else if c == EMPTY { yield 0; } else { yield 2; };
}

/// Marks the entry of slot `idx` removed, without destroying it.
@[unsafe]
fun HashMap![K, V].mark_deleted(self: *mut Self, idx: usize) {
    ptr_write![u8](ptr_offset(self.states, idx), DELETED);
}

/// The control bytes of group `g`.
@[unsafe]
@[inline]
fun HashMap![K, V].group(self: *Self, g: usize) -> u64 {
    return ptr_read![u64](ptr_offset(self.states, g * 8));
}

@[unsafe]
fun HashMap![K, V].key_slot(self: *Self, idx: usize) -> RawPtr {
    return ptr_offset(self.keys, idx * size_of![K]());
}

@[unsafe]
fun HashMap![K, V].val_slot(self: *Self, idx: usize) -> RawPtr {
    return ptr_offset(self.vals, idx * size_of![V]());
}

/// Returns the slot holding `key`, or `slots` when it is absent.
@[unsafe]
fun HashMap![K, V].find![Q](self: *Self, key: *Q) -> usize {
    self.arena.check();
    if self.slots == 0 {
        return 0;
    }
    return self.find_hashed(key, core.hash_of_key(key, self.seed));
}

/// As `find`, for a key whose hash is `hash`.
@[unsafe]
fun HashMap![K, V].find_hashed![Q](self: *Self, key: *Q, hash: u64) -> usize {
    if self.slots == 0 {
        return 0;
    }
    const tag = (hash >> 57) as u8;
    const mask = self.slots / 8 - 1;
    var g = (hash as usize) & mask;
    // Steps of 1, 2, 3 ... groups visit every group once in a power of two.
    for var step: usize = 1; step <= mask + 1; step += 1 {
        const group = self.group(g);
        var hits = matching(group, tag);
        for hits != 0 {
            const idx = g * 8 + (hits.trailing_zeros() / 8) as usize;
            if core.is_same_key(self.key_slot(idx) as *K, key) {
                return idx;
            }
            hits &= hits - 1;
        }
        if empties(group) != 0 {
            break;
        }
        g = (g + step) & mask;
    }
    return self.slots;
}

/// Gives back the block of a table with `slots` slots, without destroying entries.
@[unsafe]
fun HashMap![K, V].free_table(self: *mut Self, states: RawPtr, slots: usize) {
    if slots != 0 {
        const (_, _, total) = HashMap![K, V].block_layout(slots);
        self.arena.free(states, total);
    }
}

/// Moves the entries to a table of `new_slots` slots.
///
/// They are copied from slot to slot and never held in a variable: a key whose destructor can wait
/// would make this a place where a task can be cancelled, with half of the entries in each table.
@[unsafe]
fun HashMap![K, V].rehash(self: *mut Self, new_slots: usize) {
    const ksz = size_of![K]();
    const vsz = size_of![V]();
    const old_states = self.states;
    const old_keys = self.keys;
    const old_vals = self.vals;
    const old_slots = self.slots;

    self.take_slots(new_slots);

    for var i: usize = 0; i < old_slots; i += 1 {
        if ptr_read![u8](ptr_offset(old_states, i)) < EMPTY {
            const key = ptr_offset(old_keys, i * ksz);
            const to = self.claim_slot(core.hash_of_key(key as *K, self.seed));
            slang_rt_mem_copy(self.key_slot(to), key, ksz as i64);
            slang_rt_mem_copy(self.val_slot(to), ptr_offset(old_vals, i * vsz), vsz as i64);
        }
    }
    self.free_table(old_states, old_slots);
}

/// Marks the first free slot for `hash` as used, and returns it. There must be one.
@[unsafe]
fun HashMap![K, V].claim_slot(self: *mut Self, hash: u64) -> usize {
    const mask = self.slots / 8 - 1;
    var g = (hash as usize) & mask;
    var step: usize = 1;
    var free = self.group(g) & HIGH_BITS;
    for free == 0 {
        g = (g + step) & mask;
        step += 1;
        free = self.group(g) & HIGH_BITS;
    }
    const idx = g * 8 + (free.trailing_zeros() / 8) as usize;
    if self.state(idx) == 2 {
        self.tombstones -= 1;
    }
    ptr_write![u8](ptr_offset(self.states, idx), (hash >> 57) as u8);
    self.length += 1;
    return idx;
}

/// Adds or replaces the value of `key` and returns the replaced value.
@[unsafe]
pub fun HashMap![K, V].insert(self: *mut Self, key: K, val: V) -> Option![V] {
    self.arena.check();
    const hash = core.hash_of_key(key.&, self.seed);
    const found = self.find_hashed(key.&, hash);
    if found < self.slots {
        const old = ptr_read![V](self.val_slot(found));
        ptr_write![V](self.val_slot(found), move val);
        return Option![V].Some(old);
    }
    // Removed entries count too: lookups only stop at a group with an EMPTY slot.
    if self.length + self.tombstones + 1 > self.cap() {
        self.rehash(if (self.length + 1) * 2 > self.cap() { yield core.grown(self.slots, LEAST_SLOTS); } else { yield self.slots; });
    }
    const idx = self.claim_slot(hash);
    ptr_write![K](self.key_slot(idx), move key);
    ptr_write![V](self.val_slot(idx), move val);
    return Option![V].None;
}

@[unsafe]
pub fun HashMap![K, V].get(self: *Self, key: core.Lent![K]) -> Option![*V] {
    const idx = self.find(key.&);
    if idx == self.slots {
        return Option![*V].None;
    }
    return Option![*V].Some(self.val_slot(idx) as *V);
}

@[unsafe]
pub fun HashMap![K, V].get_mut(self: *mut Self, key: core.Lent![K]) -> Option![*mut V] {
    const idx = self.find(key.&);
    if idx == self.slots {
        return Option![*mut V].None;
    }
    return Option![*mut V].Some(self.val_slot(idx) as *mut V);
}

/// The address of the value of `key`; the program stops when there is none.
@[unsafe]
fun HashMap![K, V].checked_slot(self: *Self, key: core.Lent![K]) -> RawPtr {
    const idx = self.find(key.&);
    if idx == self.slots {
        slang_rt_panic(str_ptr("RT0019"), str_ptr("the HashMap has no such key"));
    }
    return self.val_slot(idx);
}

pub fun HashMap![K, V].contains(self: *Self, key: core.Lent![K]) -> bool {
    return self.find(key.&) < self.slots;
}

/// Removes `key` and returns its value.
@[unsafe]
pub fun HashMap![K, V].remove(self: *mut Self, key: core.Lent![K]) -> Option![V] {
    const idx = self.find(key.&);
    if idx == self.slots {
        return Option![V].None;
    }
    self.mark_deleted(idx);
    self.length -= 1;
    self.tombstones += 1;
    drop_in_place![K](self.key_slot(idx));
    return Option![V].Some(ptr_read![V](self.val_slot(idx)));
}

@[unsafe]
pub fun HashMap![K, V].clear(self: *mut Self) {
    self.arena.check();
    if self.slots == 0 {
        return;
    }
    for var i: usize = 0; i < self.slots; i += 1 {
        if self.state(i) == 1 {
            // Before its end, where the task can be cancelled: it must not end twice.
            self.mark_deleted(i);
            self.length -= 1;
            self.tombstones += 1;
            drop_in_place![K](self.key_slot(i));
            drop_in_place![V](self.val_slot(i));
        }
    }
    slang_rt_mem_set(self.states, EMPTY as i32, self.slots as i64);
    self.length = 0;
    self.tombstones = 0;
}

/// Writes the entries in no certain order: `{"a": 1, "b": 2}`.
@[unsafe]
pub fun HashMap![K, V].fmt(self: *Self, buf: *mut FmtBuf) {
    self.arena.check();
    var left = self.length;
    buf.write_str("{");
    for var i: usize = 0; left > 0; i += 1 {
        if self.state(i) == 1 {
            buf.write_part(self.key_slot(i) as *K);
            buf.write_str(": ");
            buf.write_part(self.val_slot(i) as *V);
            left -= 1;
            if left > 0 { buf.write_str(", "); }
        }
    }
    buf.write_str("}");
}

/// Writes the call that makes an equal one: `collections.HashMap![str, i64].from([("a", 1)])`.
@[unsafe]
pub fun HashMap![K, V].repr(self: *Self, buf: *mut FmtBuf) {
    self.arena.check();
    var left = self.length;
    buf.write_str(f"{type_name![HashMap![K, V]]()}.from([" as str);
    for var i: usize = 0; left > 0; i += 1 {
        if self.state(i) == 1 {
            buf.write_str("(");
            buf.write_code(self.key_slot(i) as *K);
            buf.write_str(", ");
            buf.write_code(self.val_slot(i) as *V);
            buf.write_str(")");
            left -= 1;
            if left > 0 { buf.write_str(", "); }
        }
    }
    buf.write_str("])");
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
    for var i: usize = 0; i < self.slots; i += 1 {
        if self.state(i) == 1 and not other.holds(self.key_slot(i) as *K, self.val_slot(i) as *V) {
            return false;
        }
    }
    return true;
}

@[unsafe]
fun HashMap![K: Eq + Hash, V: Eq].holds(self: *Self, key: *K, value: *V) -> bool {
    const idx = self.find(key);
    return idx < self.slots and (self.val_slot(idx) as *V).* == value.*;
}

pub struct HashSet![T: Eq + Hash] {
    inner: HashMap![T, u8];

    /// Has room for `cap` elements before it takes more memory; none at first.
    pub fun new(cap: usize = 0) -> Self {
        return HashSet![T].{ inner: HashMap![T, u8](cap: cap) };
    }

    /// Takes over the elements of an array. Equal ones are kept once.
    @[unsafe]
    pub fun from![N: usize](items: [N]T) -> Self {
        const all = core.Items![T].over(items.& as RawPtr, N);
        forget(move items);
        return HashSet![T].from_items(move all);
    }

    fun from_items(items: core.Items![T]) -> Self {
        var out = HashSet![T](cap: items.left);
        for item <- move items {
            _ = out.insert(move item);
        }
        return out;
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

    /// Writes the elements in no certain order: `{1, 2}`.
    @[unsafe]
    pub fun fmt(self: *Self, buf: *mut FmtBuf) {
        self.inner.arena.check();
        var left = self.len();
        buf.write_str("{");
        for var i: usize = 0; left > 0; i += 1 {
            if self.inner.state(i) == 1 {
                buf.write_part(self.inner.key_slot(i) as *T);
                left -= 1;
                if left > 0 { buf.write_str(", "); }
            }
        }
        buf.write_str("}");
    }

    /// Writes the call that makes an equal one: `collections.HashSet![i64].from([1, 2])`.
    @[unsafe]
    pub fun repr(self: *Self, buf: *mut FmtBuf) {
        self.inner.arena.check();
        var left = self.len();
        buf.write_str(f"{type_name![HashSet![T]]()}.from([" as str);
        for var i: usize = 0; left > 0; i += 1 {
            if self.inner.state(i) == 1 {
                buf.write_code(self.inner.key_slot(i) as *T);
                left -= 1;
                if left > 0 { buf.write_str(", "); }
            }
        }
        buf.write_str("])");
    }
}

fits core.Dup for HashMap![K: Eq + Hash + core.Dup, V: core.Dup] {
    @[unsafe]
    fun dup(self: *Self) -> Self {
        self.arena.check();
        var out = HashMap![K, V](cap: self.length);
        for var i: usize = 0; i < self.slots; i += 1 {
            if self.state(i) == 1 {
                const kp = self.key_slot(i) as *K;
                const vp = self.val_slot(i) as *V;
                _ = out.insert(kp.dup(), vp.dup());
            }
        }
        return out;
    }
}
